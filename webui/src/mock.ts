// In-browser simulation of the device API: used by `npm run dev`, the screenshot build and the
// hosted simulator (`npm run build:sim`). Compiled out of the production build (__MOCK__ = false).
//
// It is a small model of the controller, not canned replies: a simulated clock, a run queue built
// with the same planner the editor preview uses (cycle/soak, zone delay, weather factor), scheduled
// starts with skip rules, rain delay, winter shutdown (climate or dates), manual runs and history.
import type { HistoryEntry, Info, Program, Settings, State, Usage, Weather, WeatherDay, Zone } from './types';
import { planProgram, type Slot } from './plan';
import { applyProfile } from './util';

export type Board = 'esp32' | 'sonoff';
export interface Scenario {
  board: Board;
  winter: boolean; // cold weather sample (climate shutdown engages)
  idle: boolean; // nothing running at start
  rain: boolean; // heavy rain in today's forecast
  setup: boolean; // unprovisioned: setup wizard / AP mode
  login: boolean; // password required
  offline?: boolean; // no internet: last known forecast
  alert?: boolean; // flow meter: broken pipe alert
}

const q = new URLSearchParams(location.search);
export const initialScenario: Scenario = {
  board: q.get('board') === 'sonoff' ? 'sonoff' : 'esp32',
  winter: !!q.get('winter'),
  idle: !!q.get('idle'),
  rain: !!q.get('rain'),
  setup: !!q.get('setup'),
  login: !!q.get('login'),
  offline: !!q.get('offline'),
  alert: !!q.get('alert'),
};

/* ------------------------------------------------------------------ helpers */

const pad = (n: number) => String(n).padStart(2, '0');
const iso = (d: Date) => `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
const isoMin = (d: Date) => `${iso(d)}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
const mmdd = (d: Date) => `${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
const inWindow = (from: string, to: string, d: Date) => {
  const x = mmdd(d);
  return from <= to ? x >= from && x <= to : x >= from || x <= to;
};
const avg = (a: number[]) => Math.round((a.reduce((s, v) => s + v, 0) / (a.length || 1)) * 10) / 10;

function zone(id: number, name: string, type: Zone['type'], extra: Partial<Zone> = {}): Zone {
  const d: Record<Zone['type'], Partial<Zone>> = {
    lawn: { kc: 0.8, precip_rate: 35, efficiency: 0.7, taw: 25, max_cycle: 600, min_soak: 1200 },
    shrubs: { kc: 0.5, precip_rate: 15, efficiency: 0.75, taw: 40, max_cycle: 0, min_soak: 0 },
    trees: { kc: 0.6, precip_rate: 10, efficiency: 0.8, taw: 75, max_cycle: 0, min_soak: 0 },
    drip: { kc: 0.5, precip_rate: 5, efficiency: 0.9, taw: 30, max_cycle: 0, min_soak: 0 },
    vegetables: { kc: 0.9, precip_rate: 10, efficiency: 0.85, taw: 20, max_cycle: 0, min_soak: 0 },
    custom: { kc: 0.7, precip_rate: 20, efficiency: 0.75, taw: 30, max_cycle: 0, min_soak: 0 },
  };
  const z = { id, enabled: true, name, output: id - 1, use_master: true, type, soil: 'loam', slope: 'flat', profile: true, mad: 0.5, flow_expected: 0, ...d[type], ...extra } as Zone;
  return z.profile ? applyProfile(z) : z;
}

/* ------------------------------------------------------------------ model */

let sc: Scenario;
let zones: Zone[];
let programs: Program[];
let weather: Weather;
let state: State;
let info: Info;
let settings: Settings;
let history: HistoryEntry[];
let loggedIn = false;

/** Simulated wall clock (ms). Starts today at 05:58 and runs `speed` times faster than real time. */
let clock = 0;
export let speed = 1;
let lastFired = '';

interface Run { zone: number; seconds: number; left: number }
let queue: Slot[] = [];
let cur: Run | null = null;
let curProgram = 0;
let curSource = 'schedule';
let programQueue: { program: number; source: string; slots: Slot[] }[] = [];

const today = () => new Date(clock);
const dayOff = (n: number) => iso(new Date(clock + n * 86400000));

function weatherDays(s: Scenario): WeatherDay[] {
  if (s.winter) return [
    { date: dayOff(-1), et0: 0.8, rain: 1.2, rain_prob: 40, tmin: 4.1, tmax: 13.9, wind: 12 },
    { date: dayOff(0), et0: 0.9, rain: 0, rain_prob: 10, tmin: 3.2, tmax: 13.2, wind: 9 },
    { date: dayOff(1), et0: 1.0, rain: 0.2, rain_prob: 15, tmin: 2.8, tmax: 13.1, wind: 11 },
  ];
  return [
    { date: dayOff(-1), et0: 4.6, rain: 0, rain_prob: 5, tmin: 14.2, tmax: 27.9, wind: 14 },
    { date: dayOff(0), et0: 4.1, rain: s.rain ? 9.5 : 0.4, rain_prob: s.rain ? 85 : 20, tmin: 13.8, tmax: 26.1, wind: 18 },
    { date: dayOff(1), et0: 2.2, rain: 7.8, rain_prob: 80, tmin: 12.1, tmax: 19.4, wind: 26 },
  ];
}

export function seed(s: Scenario) {
  sc = { ...s };
  const d0 = new Date();
  d0.setHours(5, 58, 0, 0);
  clock = d0.getTime();
  lastFired = '';
  loggedIn = false;
  const sonoff = s.board === 'sonoff';

  zones = [
    zone(1, 'Front lawn', 'lawn', { soil: 'clay_loam', slope: 'gentle' }),
    zone(2, 'Back lawn', 'lawn'),
    zone(3, 'Hedges', 'shrubs', { soil: 'sandy_loam' }),
    zone(4, 'Vegetable beds', 'vegetables'),
    zone(5, 'Fruit trees', 'trees'),
    zone(6, 'Flower beds', 'drip'),
    zone(7, 'Side path', 'shrubs', { enabled: false }),
    zone(8, 'Terrace pots', 'drip'),
  ];
  if (sonoff) zones.splice(4); // Sonoff 4CH: 4 relays

  programs = [
    {
      id: 1, enabled: true, name: 'Lawns early', starts: [{ type: 'sunrise', minute: -90 }],
      days: { mode: 'weekdays', weekdays: [1, 3, 5], interval: 2, anchor: dayOff(-11) }, season: null,
      monthly: [60, 70, 90, 100, 110, 120, 130, 130, 110, 90, 70, 60],
      steps: [
        { zone: 1, duration: 1500, max_cycle: 0, min_soak: 0 },
        { zone: 2, duration: 1800, max_cycle: 0, min_soak: 0 },
      ],
      zone_delay: 10, adjust: 'percent', overlap: 'queue',
    },
    {
      id: 2, enabled: true, name: 'Beds and trees', starts: [{ type: 'fixed', minute: 6 * 60 + 30 }, { type: 'sunset', minute: 30 }],
      days: { mode: 'interval', weekdays: [], interval: 2, anchor: dayOff(-10) }, season: null,
      monthly: Array(12).fill(100),
      steps: [
        { zone: 3, duration: 900, max_cycle: 0, min_soak: 0 },
        { zone: 4, duration: 1200, max_cycle: 0, min_soak: 0 },
        { zone: 5, duration: 2400, max_cycle: 0, min_soak: 0 },
        { zone: 6, duration: 1800, max_cycle: 0, min_soak: 0 },
        { zone: 8, duration: 600, max_cycle: 0, min_soak: 0 },
      ],
      zone_delay: 5, adjust: 'water_balance', overlap: 'queue',
    },
    {
      id: 3, enabled: false, name: 'Summer boost', starts: [{ type: 'fixed', minute: 21 * 60 }],
      days: { mode: 'odd', weekdays: [], interval: 1, anchor: dayOff(-11) }, season: { from: '06-01', to: '08-31' },
      monthly: Array(12).fill(100),
      steps: [{ zone: 1, duration: 600, max_cycle: 0, min_soak: 0 }, { zone: 2, duration: 600, max_cycle: 0, min_soak: 0 }],
      zone_delay: 5, adjust: 'off', overlap: 'skip',
    },
  ];
  if (sonoff) programs.forEach((p) => (p.steps = p.steps.filter((x) => x.zone <= 4)));

  weather = { valid: true, enabled: true, fetched: Date.now() / 1000 - 1500, error: '', days: weatherDays(s), factor: 68, skip: null, sunrise: 7 * 60 + 12, sunset: 17 * 60 + 9 };

  info = {
    model: 'IRR-8', board: 'ZoneFlow rev A', outputs: 9, fw: '0.1.0', build: 'Dec 12 2026', name: 'Garden controller',
    provisioned: !s.setup, rain_input: true, temp_pins: [{ gpio: 5 }, { gpio: 6 }], uptime: 273840, free_heap: 182344,
    network: s.setup
      ? { connected: false, ssid: '', ip: '192.168.4.1', hostname: 'evapo-a13f2a', rssi: 0, ap: true, ap_ssid: 'Evapo-3F2A' }
      : { connected: true, ssid: 'HomeNet', ip: '192.168.1.48', hostname: 'evapo-a13f2a', rssi: -58, ap: false, ap_ssid: 'Evapo-3F2A', repeater: false, repeater_clients: 0 },
    flow_pins: [{ gpio: 5 }, { gpio: 6 }],
    soil: { pins: [{ gpio: 1 }, { gpio: 2 }], probes: 2, switched: true },
    caps: { link: true, repeater: true, flow: true, installer: true, oled: true }, installer_pin: false, role: 'controller',
    ext_outputs: [1, 2, 3, 4].map((i) => ({ output: 15 + i, label: `Shed · ${i}`, online: true })),
  };
  if (sonoff) {
    Object.assign(info, {
      model: 'SONOFF-4CH', board: 'Sonoff 4CH R2 (ESP8285)', outputs: 4, name: 'Sonoff irrigation', rain_input: false, free_heap: 21480, temp_pins: [{ gpio: 2 }, { gpio: 3, note: 'rx' }, { gpio: 1, note: 'tx' }],
      flow_pins: [{ gpio: 2 }, { gpio: 3, note: 'rx' }, { gpio: 1, note: 'tx' }],
      caps: { ws: false, tokens: true, history: true, ota_two_step: true, flow: true }, ota: { free: 528384, size: 430080, minimal: false },
    });
  }

  settings = {
    provisioned: !s.setup, device_name: info.name, wifi_ssid: s.setup ? '' : 'HomeNet', lat: 41.3874, lon: 2.1686,
    location_name: 'Demo garden', utc_offset: 3600, tz_auto: true, tz_name: 'Europe/Madrid', weather_enabled: true,
    mqtt_enabled: true, mqtt_uri: 'mqtt://192.168.1.10:1883', mqtt_user: 'irrigation', mqtt_base: 'evapo/a13f2a',
    mqtt_ha_discovery: true, mqtt_pass_set: true, manual_default_min: 10, lang: 'en', temp_pin: sonoff ? 2 : 6, temp_offset: 0, flow_pin: sonoff ? 3 : 5,
    soil_pins: sonoff ? [-1, -1] : [1, -1],
    tokens: [{ id: 0, name: 'Control4', scope: 1 }],
    role: 'controller', link_enabled: !sonoff, link_host: '', link_code_set: true, rep_enabled: false, rep_ssid: 'Evapo-3F2A-Repeater', rep_pass_set: false,
    irrigation: {
      master: sonoff ? { enabled: false, output: 255, lead: 2, lag: 5 } : { enabled: true, output: 8, lead: 2, lag: 5 },
      skip: { rain_sensor: true, rain_forecast_mm: 5, rain_forecast_prob: 60, rain_past_mm: 0, freeze: true, freeze_c: 2, wind: false, wind_kmh: 30 },
      dormancy: { mode: 'climate', tmax_c: 15, et0_mm: 1, margin_c: 3, resume_days: 3, from: '11-01', to: '02-28' },
      flow: { enabled: true, pulses_per_l: 450, leak_lpm: 0.5, high_pct: 150, low_pct: 30, settle: 60, alert_delay: 30 },
      probes: [
        { zones: [1], dry_mv: 2600, wet_mv: 1100, dry_pct: 35, wet_pct: 70, correct: true },
        { zones: [], dry_mv: 2600, wet_mv: 1100, dry_pct: 35, wet_pct: 70, correct: true },
      ],
      budget_pct: 100,
      max_zone_runtime: 7200, et0_reference: 6, max_adjust_pct: 200,
    },
  };

  state = {
    mode: 'auto', rain_delay_until: null,
    running: { phase: 'idle', zone: 0, program: 0, remaining: 0, queue_remaining: 0 },
    master_on: false, next_run: null,
    zones: zones.map((z) => ({ id: z.id, on: false, remaining: 0, deficit: [9.5, 11.2, 14.1, 6.0, 22.3, 12.8, 0, 9.0][z.id - 1] })),
    sensors: { rain: info.rain_input ? false : null, temp: s.setup ? undefined : 14.6 }, last_skip: null, time_valid: !s.setup, local_time: isoMin(today()),
    budget_pct: 100, flow: null, alert: null, probes: [],
    plan: s.offline ? { source: 'last_known', fetched: Math.floor(clock / 1000) - 2 * 86400 - 3600, days_left: 4 } : { source: 'live', fetched: Math.floor(clock / 1000) - 1500, days_left: 6 },
  };
  if (s.offline) weather.fetched = state.plan!.fetched;
  if (s.alert) state.alert = { type: 'high_flow', zone: 2, lpm: 41.5, lockout: true };

  const now = Math.floor(clock / 1000);
  history = [
    { ts: now - 340, type: 'zone_stop', zone: 1, program: 1, source: 'schedule', seconds: 1020 },
    { ts: now - 1370, type: 'program_start', zone: 0, program: 1, source: 'schedule', factor: 68, seconds: 2254 },
    { ts: now - 40000, type: 'program_end', zone: 0, program: 2, source: 'schedule', seconds: 0 },
    { ts: now - 40100, type: 'zone_stop', zone: 8, program: 2, source: 'schedule', seconds: 600 },
    { ts: now - 40700, type: 'zone_stop', zone: 6, program: 2, source: 'schedule', seconds: 1650 },
    { ts: now - 42400, type: 'zone_stop', zone: 5, program: 2, source: 'schedule', seconds: 2400 },
    { ts: now - 44000, type: 'zone_stop', zone: 3, program: 2, source: 'schedule', seconds: 840 },
    { ts: now - 87000, type: 'skip', zone: 0, program: 2, source: 'schedule', reason: 'rain_forecast', seconds: 0 },
    { ts: now - 120000, type: 'zone_stop', zone: 4, program: 0, source: 'remote', seconds: 300 },
    ...(s.alert ? [{ ts: now - 200, type: 'alert', zone: 2, program: 1, source: 'schedule', reason: 'high_flow', lpm: 41.5, seconds: 0 }] : []),
    { ts: now - 170000, type: 'skip', zone: 0, program: 1, source: 'schedule', reason: 'no_water_needed', seconds: 0 },
  ].filter((h) => !sonoff || h.zone <= 4) as HistoryEntry[];

  queue = [];
  cur = null;
  programQueue = [];
  curProgram = 0;
  recompute();
  if (s.winter) {
    state.last_skip = { reason: 'season_off', program: 1 };
  } else if (!s.idle && !s.setup) {
    // "Lawns early" started at 05:42 and is on its second zone.
    curProgram = 1;
    curSource = 'schedule';
    cur = { zone: 2, seconds: 1224, left: 754 };
  }
  sync();
}

/* ------------------------------------------------------------------ engine */

/* Simulated probe voltages (mV): ~45 % moist on the default calibration. */
const PROBE_MV = [1930, 2210];
function mockProbes() {
  const pins = settings.soil_pins ?? [];
  state.probes = (settings.irrigation.probes ?? []).map((pc, i) => {
    if ((pins[i] ?? -1) < 0 || !info.soil) return { id: i + 1, status: 'off' as const, zones: pc.zones, mv: null, pct: null, level: null };
    const mv = PROBE_MV[i];
    const pct = Math.round(Math.max(0, Math.min(100, ((pc.dry_mv - mv) / (pc.dry_mv - pc.wet_mv)) * 100)));
    const level = pct >= pc.wet_pct ? ('wet' as const) : pct <= pc.dry_pct ? ('dry' as const) : ('ok' as const);
    return { id: i + 1, status: 'ok' as const, zones: pc.zones, mv, pct, level };
  });
}

function recompute() {
  mockProbes();
  const ir = settings.irrigation;
  const days = weather.days ?? [];
  const t = days[1] ?? days[0];
  // Percent mode factor: today's ET0 against the reference day.
  weather.enabled = settings.weather_enabled;
  weather.factor = weather.enabled && t ? Math.min(ir.max_adjust_pct, Math.round((t.et0 / ir.et0_reference) * 100)) : 100;
  weather.skip = null;
  if (weather.enabled && t) {
    if (t.rain >= ir.skip.rain_forecast_mm && t.rain_prob >= ir.skip.rain_forecast_prob) weather.skip = 'rain_forecast';
    else if (ir.skip.freeze && t.tmin <= ir.skip.freeze_c) weather.skip = 'freeze';
    else if (ir.skip.wind && t.wind >= ir.skip.wind_kmh) weather.skip = 'wind';
  }
  // Winter shutdown, with the firmware's hysteresis (engine.c dormancy_update).
  const d = ir.dormancy;
  const tmax7 = avg(days.map((x) => x.tmax));
  const et07 = avg(days.map((x) => x.et0));
  let dormant = state?.season?.dormant ?? false;
  if (d.mode === 'off') dormant = false;
  else if (d.mode === 'dates') dormant = inWindow(d.from, d.to, today());
  else if (weather.enabled) {
    const cold = tmax7 < d.tmax_c || (d.et0_mm > 0 && et07 < d.et0_mm);
    const warm = tmax7 >= d.tmax_c + d.margin_c && (d.et0_mm <= 0 || et07 >= d.et0_mm);
    if (cold) dormant = true;
    else if (warm) dormant = false;
  }
  if (state) state.season = d.mode === 'off' ? undefined : { dormant, ...(d.mode === 'climate' ? { tmax7, et07 } : {}) };
}

function runsOn(p: Program, d: Date) {
  if (p.season && !inWindow(p.season.from, p.season.to, d)) return false;
  switch (p.days.mode) {
    case 'weekdays': return p.days.weekdays.includes(d.getDay());
    case 'odd': return d.getDate() % 2 === 1;
    case 'even': return d.getDate() % 2 === 0;
    case 'interval': {
      const a = new Date(`${p.days.anchor}T00:00`);
      const n = Math.round((new Date(iso(d) + 'T00:00').getTime() - a.getTime()) / 86400000);
      return n >= 0 && n % Math.max(1, p.days.interval) === 0;
    }
  }
}

function startMinute(s: Program['starts'][number]) {
  if (s.type === 'sunrise') return weather.sunrise + s.minute;
  if (s.type === 'sunset') return weather.sunset + s.minute;
  return s.minute;
}

/** Next scheduled start after the simulated clock, over the coming week. */
function nextStart(after: number): { at: Date; program: number } | null {
  let best: { at: Date; program: number } | null = null;
  for (let k = 0; k < 8; k++) {
    const d = new Date(after + k * 86400000);
    d.setHours(0, 0, 0, 0);
    for (const p of programs) {
      if (!p.enabled || !p.steps.length || !runsOn(p, d)) continue;
      for (const s of p.starts) {
        const at = new Date(d.getTime() + startMinute(s) * 60000);
        if (at.getTime() > after && (!best || at < best.at)) best = { at, program: p.id };
      }
    }
    if (best) return best;
  }
  return best;
}

function slotsFor(p: Program, adjust = true) {
  const factor = adjust ? Math.round((weather.factor * settings.irrigation.budget_pct) / 100) : 100;
  return planProgram(adjust ? p : { ...p, adjust: 'off' }, zones, factor, today().getMonth() + 1, settings.irrigation.max_zone_runtime);
}

function log(e: Omit<HistoryEntry, 'ts'>) {
  history.unshift({ ts: Math.floor(clock / 1000), ...e });
  if (history.length > (sc.board === 'sonoff' ? 48 : 500)) history.pop();
}

function skip(program: number, reason: string) {
  state.last_skip = { reason, program };
  log({ type: 'skip', zone: 0, program, source: 'schedule', reason, seconds: 0 });
}

function startProgram(p: Program, source: string, adjust = true) {
  const slots = slotsFor(p, adjust);
  if (!slots.length) return skip(p.id, 'no_water_needed');
  const total = slots.reduce((a, s) => a + s.seconds, 0);
  log({ type: 'program_start', zone: 0, program: p.id, source, factor: p.adjust === 'percent' && adjust ? weather.factor : 100, seconds: total });
  if (cur || queue.length) {
    if (source === 'schedule' && p.overlap === 'skip') return skip(p.id, 'overlap');
    programQueue.push({ program: p.id, source, slots });
    return;
  }
  curProgram = p.id;
  curSource = source;
  queue = slots;
  advance();
}

function finishZone(stoppedEarly = false) {
  if (!cur) return;
  if (cur.zone) {
    const ran = Math.round(cur.seconds - cur.left);
    log({ type: 'zone_stop', zone: cur.zone, program: curProgram, source: curSource, seconds: ran });
    const z = zones.find((x) => x.id === cur!.zone);
    const zs = state.zones.find((x) => x.id === cur!.zone);
    if (z && zs) zs.deficit = Math.max(0, Math.round((zs.deficit - (ran / 3600) * z.precip_rate * z.efficiency) * 10) / 10);
  }
  cur = null;
  if (stoppedEarly) queue = [];
}

function advance() {
  for (;;) {
    const s = queue.shift();
    if (s) {
      cur = { zone: s.zone, seconds: s.seconds, left: s.seconds };
      return;
    }
    if (curProgram) log({ type: 'program_end', zone: 0, program: curProgram, source: curSource, seconds: 0 });
    curProgram = 0;
    const nx = programQueue.shift();
    if (!nx) return;
    curProgram = nx.program;
    curSource = nx.source;
    queue = nx.slots;
  }
}

function stopAll() {
  finishZone(true);
  if (curProgram) log({ type: 'program_end', zone: 0, program: curProgram, source: curSource, seconds: 0 });
  curProgram = 0;
  programQueue = [];
}

function fireSchedule(prevClock: number) {
  const n = nextStart(prevClock - 1);
  if (!n || n.at.getTime() > clock) return;
  const key = `${n.program}@${n.at.getTime()}`;
  if (key === lastFired) return;
  lastFired = key;
  const p = programs.find((x) => x.id === n.program)!;
  if (state.mode === 'off') return skip(p.id, 'mode_off');
  if (state.season?.dormant) return skip(p.id, 'season_off');
  if (state.rain_delay_until) return skip(p.id, 'rain_delay');
  if (settings.irrigation.skip.rain_sensor && state.sensors.rain) return skip(p.id, 'rain_sensor');
  if (weather.skip) return skip(p.id, weather.skip);
  startProgram(p, 'schedule');
}

function step(dt: number) {
  const prev = clock;
  clock += dt * 1000;
  if (state.rain_delay_until && iso(today()) > state.rain_delay_until) {
    state.rain_delay_until = null;
    if (state.mode === 'rain_delay') state.mode = 'auto';
  }
  if (iso(new Date(prev)) !== iso(today())) {
    weather.days = weatherDays(sc);
    recompute();
  }
  fireSchedule(prev);
  let left = dt;
  while (cur && left > 0) {
    const used = Math.min(left, cur.left);
    cur.left -= used;
    left -= used;
    if (cur.left <= 0.001) {
      finishZone();
      advance();
    }
  }
  sync();
}

/** Writes the engine state into the API's State object. */
function sync() {
  const rest = queue.reduce((a, s) => a + s.seconds, 0) + programQueue.reduce((a, p) => a + p.slots.reduce((b, s) => b + s.seconds, 0), 0);
  const left = cur ? Math.ceil(cur.left) : 0;
  const running = !!cur;
  state.running = running
    ? { phase: cur!.zone ? 'running' : 'soak', zone: cur!.zone, program: curProgram, remaining: left, queue_remaining: left + rest }
    : { phase: 'idle', zone: 0, program: 0, remaining: 0, queue_remaining: 0 };
  state.master_on = running && settings.irrigation.master.enabled;
  state.zones = state.zones.map((z) => ({ ...z, on: running && cur!.zone === z.id, remaining: running && cur!.zone === z.id ? left : 0 }));
  state.local_time = isoMin(today());
  const fz = running && cur!.zone ? zones.find((z) => z.id === cur!.zone) : undefined;
  const metered = settings.irrigation.flow.enabled && (settings.flow_pin ?? -1) >= 0;
  state.flow = metered ? { lpm: fz ? zoneLpm(fz) : 0, total_l: 18342, learned: zones.map(zoneLpm) } : null;
  state.budget_pct = settings.irrigation.budget_pct;
  state.test = testState();
  const n = state.mode === 'off' || state.season?.dormant ? null : nextStart(clock);
  state.next_run = n ? { at: isoMin(n.at), program: n.program } : null;
  info.uptime += 0;
  state = { ...state };
}

/** Simulated normal flow of a zone, l/min. */
function zoneLpm(z: Zone) {
  if (z.flow_expected) return z.flow_expected;
  return { lawn: 18.5, shrubs: 9.2, trees: 6.4, drip: 3.1, vegetables: 7.8, custom: 10 }[z.type];
}

/** 31 days / 13 months of plausible usage, derived from the programs. */
function usage(): Usage {
  const metered = settings.irrigation.flow.enabled && (settings.flow_pin ?? -1) >= 0;
  const days = Array.from({ length: 31 }, (_, i) => {
    const d = new Date(clock - i * 86400000);
    const s = zones.map((z) => (z.enabled && (i + z.id) % (z.type === 'lawn' ? 2 : 3) === 0 ? Math.round(900 + ((i * 37 + z.id * 101) % 900)) : 0));
    return { date: iso(d), s, l: s.map((x, k) => Math.round((x / 60) * zoneLpm(zones[k]) * 10) / 10), other: metered && i % 9 === 4 ? 12.5 : 0, metered };
  });
  const months = Array.from({ length: 13 }, (_, i) => {
    const d = new Date(clock);
    d.setDate(1);
    d.setMonth(d.getMonth() - i);
    const season = [0.2, 0.25, 0.45, 0.7, 0.9, 1.1, 1.25, 1.2, 0.95, 0.6, 0.3, 0.15][d.getMonth()];
    const s = zones.map((z) => (z.enabled ? Math.round(season * 15 * (z.type === 'lawn' ? 1500 : 1000)) : 0));
    return { month: `${d.getFullYear()}-${pad(d.getMonth() + 1)}`, s, l: s.map((x, k) => Math.round((x / 60) * zoneLpm(zones[k]))), other: metered ? 40 : 0, metered };
  });
  return { metered, days, months, zones: zones.map((z) => ({ id: z.id, name: z.name, lpm: zoneLpm(z) })) };
}

/* ------------------------------------------------------------------ HTTP */

const json = (status: number, body: unknown) => new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } });
const merge = (a: any, b: any) => {
  for (const k of Object.keys(b ?? {})) {
    if (b[k] && typeof b[k] === 'object' && !Array.isArray(b[k]) && a[k] && typeof a[k] === 'object') merge(a[k], b[k]);
    else a[k] = b[k];
  }
  return a;
};
const clone = <T>(x: T): T => JSON.parse(JSON.stringify(x));

/* installer mode (ESP32) */
let instPin = '';
let instUnlocked = false;
let testOut: { output: number; until: number; master_output?: number } | null = null;
function instView() {
  const open = !instPin || instUnlocked;
  const v: any = { pin_set: !!instPin, unlocked: open, expires_in: instPin && instUnlocked ? 1800 : 0 };
  if (open) {
    v.outputs = info.outputs;
    if (settings.irrigation.master.output < 255) v.master_output = settings.irrigation.master.output;
    v.test = testState() ?? null;
  }
  return v;
}
function testState() {
  if (!testOut) return undefined;
  const remaining = Math.ceil((testOut.until - clock) / 1000);
  if (remaining <= 0) { testOut = null; return undefined; }
  return { output: testOut.output, remaining, ...(testOut.master_output != null ? { master_output: testOut.master_output } : {}) };
}
function mockInstaller(method: string, p: string, body: any): Response {
  const open = !instPin || instUnlocked;
  if (method === 'GET') return json(200, instView());
  if (p.endsWith('/unlock')) {
    if (body?.pin !== instPin) return json(401, { error: 'bad_pin', message: 'wrong PIN' });
    instUnlocked = true;
    return json(200, instView());
  }
  if (p.endsWith('/lock')) { instUnlocked = false; testOut = null; return json(200, instView()); }
  if (!open) return json(403, { error: 'installer_required', message: 'installer PIN required' });
  if (p.endsWith('/pin')) {
    const pin = String(body?.pin ?? '');
    if (pin && !/^\d{4,8}$/.test(pin)) return json(400, { error: 'invalid', message: 'PIN must be 4 to 8 digits' });
    instPin = pin;
    instUnlocked = !!pin;
    info.installer_pin = !!pin;
    return json(200, instView());
  }
  if (p.endsWith('/test')) {
    if (state.running.phase !== 'idle') return json(409, { error: 'busy', message: 'stop watering first' });
    const m = settings.irrigation.master;
    sync();
    testOut = body.seconds > 0 ? { output: body.output, until: clock + body.seconds * 1000, master_output: m.enabled && m.output !== body.output && m.output < 255 ? m.output : undefined } : null;
    sync();
    subs.forEach((cb) => cb({ topic: 'state', data: state }));
    return json(200, instView());
  }
  return json(404, { error: 'not_found' });
}

export async function mockFetch(method: string, path: string, body?: any): Promise<Response> {
  await new Promise((r) => setTimeout(r, 40));
  const [p, qs] = path.split('?');
  if (p === '/api/login') {
    if (!body?.password) return json(401, { error: 'unauthorized', message: 'Wrong password' });
    loggedIn = true;
    return json(200, { ok: true });
  }
  if (sc.login && !loggedIn && p !== '/api/info') return json(401, { error: 'unauthorized', message: 'login required' });
  const m = p.match(/^\/api\/(zones|programs|tokens)\/(\d+)(?:\/(\w+))?$/);
  const ok = () => { sync(); return json(200, { ok: true }); };

  if (p === '/api/info') return json(200, info);
  if (p.startsWith('/api/installer')) return mockInstaller(method, p, body);
  if (p === '/api/state') return json(200, state);
  if (p === '/api/weather') return json(200, weather);
  if (p === '/api/zones' && method === 'GET') return json(200, zones);
  if (p === '/api/programs' && method === 'GET') return json(200, programs);
  if (p === '/api/history') return json(200, history.slice(0, +(new URLSearchParams(qs).get('limit') ?? 150)));
  if (p === '/api/settings' && method === 'GET') return json(200, settings);
  if (p === '/api/settings' && method === 'PUT') {
    merge(settings, clone(body));
    info.name = settings.device_name;
    state.sensors.temp = (settings.temp_pin ?? -1) >= 0 ? Math.round((14.6 + (settings.temp_offset ?? 0)) * 10) / 10 : undefined;
    recompute();
    sync();
    return json(200, settings);
  }
  if (p.startsWith('/api/link')) {
    // simulated master with one paired 4-output extender (ESP32 only)
    return json(200, {
      role: 'controller', enabled: !!settings.link_enabled, listening: !!settings.link_enabled, ip: info.network.ip, port: 1884, code: 'K7PX3MQA', slots: 3,
      extenders: [{ slot: 0, id: '24dcc3a1b2c4', name: 'Shed', outputs: 4, online: true, ip: '192.168.1.57', rssi: -67, fw: '0.1.0', mask: 0, failsafe: false, fault: '', zones: [] }],
    });
  }
  if (p === '/api/wifi/scan') return json(200, [
    { ssid: 'HomeNet', rssi: -52, secure: true }, { ssid: 'HomeNet-Garden', rssi: -61, secure: true },
    { ssid: 'Neighbour 5G', rssi: -79, secure: true }, { ssid: 'Guest', rssi: -83, secure: false },
  ]);
  if (p === '/api/setup') {
    if (info.provisioned) return json(403, { error: 'forbidden', message: 'already provisioned' });
    const b = body ?? {};
    Object.assign(settings, { wifi_ssid: b.wifi_ssid, lat: b.lat, lon: b.lon, weather_enabled: b.weather_enabled, tz_name: b.tz_name, utc_offset: b.utc_offset, provisioned: true });
    for (const z of b.zones ?? []) Object.assign(zones.find((x) => x.id === z.id) ?? {}, { name: z.name, type: z.type });
    recompute();
    // The real controller restarts and joins the home network; here it comes back after a few seconds.
    setTimeout(() => {
      info.provisioned = true;
      info.network = { connected: true, ssid: b.wifi_ssid || 'HomeNet', ip: '192.168.1.48', hostname: info.network.hostname, rssi: -58, ap: false, ap_ssid: info.network.ap_ssid };
      state.time_valid = true;
      sc.setup = false;
      hooks.onReset?.();
    }, 4000);
    return json(200, { ok: true });
  }
  if (p === '/api/mode') {
    state.mode = body.mode;
    if (body.mode === 'off') stopAll();
    if (body.mode === 'auto') state.rain_delay_until = null;
    return ok();
  }
  if (p === '/api/rain-delay') {
    const days = +body?.days || 0;
    state.rain_delay_until = days ? dayOff(days) : null;
    state.mode = days ? 'rain_delay' : state.mode === 'rain_delay' ? 'auto' : state.mode;
    return ok();
  }
  if (p === '/api/stop') { stopAll(); return ok(); }
  if (p === '/api/budget') {
    const v = +body?.pct;
    if (!(v >= 10 && v <= 200)) return json(400, { error: 'bad_request', message: 'pct must be 10..200' });
    settings.irrigation.budget_pct = v;
    return ok();
  }
  if (p === '/api/soil/read') return json(200, { mv: (settings.soil_pins ?? []).map((g, i) => (g >= 0 ? PROBE_MV[i] + Math.round(Math.random() * 20 - 10) : null)) });
  if (p === '/api/alerts/clear') { state.alert = null; return ok(); }
  if (p === '/api/usage') return json(200, usage());
  if (p === '/api/tokens' && method === 'POST') {
    const id = Math.max(-1, ...settings.tokens.map((t) => t.id)) + 1;
    settings.tokens.push({ id, name: body?.name || `Token ${id}`, scope: body?.scope ?? 1 });
    const token = Array.from({ length: 32 }, () => '0123456789abcdef'[Math.floor(Math.random() * 16)]).join('');
    return json(201, { id, token });
  }
  if (m && m[1] === 'tokens' && method === 'DELETE') {
    settings.tokens = settings.tokens.filter((t) => t.id !== +m[2]);
    return json(200, { ok: true });
  }
  if (p === '/api/ota') return json(400, { error: 'simulation', message: 'Simulation: nothing to flash. On a real controller the update installs and it restarts.' });
  if (p === '/api/reboot' || p === '/api/password') return json(200, { ok: true });
  if (p === '/api/programs' && method === 'POST') {
    const id = Math.max(0, ...programs.map((x) => x.id)) + 1;
    const np: Program = { id, enabled: true, name: `Program ${id}`, starts: [{ type: 'fixed', minute: 330 }], days: { mode: 'weekdays', weekdays: [0, 1, 2, 3, 4, 5, 6], interval: 2, anchor: dayOff(0) }, season: null, monthly: Array(12).fill(100), steps: [], zone_delay: 5, adjust: 'percent', overlap: 'queue', ...body };
    programs.push(np);
    sync();
    return json(201, np);
  }
  if (m && m[1] === 'programs') {
    const prog = programs.find((x) => x.id === +m[2]);
    if (!prog) return json(404, { error: 'not_found', message: 'No such program' });
    if (m[3] === 'preview') {
      const slots = slotsFor(prog);
      return json(200, { factor: weather.factor, skip: weather.skip, slots, total: slots.reduce((a, s) => a + s.seconds, 0) });
    }
    if (m[3] === 'run') { startProgram(prog, 'manual', body?.adjust !== false); return ok(); }
    if (method === 'PUT') { Object.assign(prog, clone(body), { id: prog.id }); sync(); return json(200, prog); }
    if (method === 'DELETE') { programs.splice(programs.indexOf(prog), 1); sync(); return json(200, { ok: true }); }
    return json(200, prog);
  }
  if (m && m[1] === 'zones') {
    const z = zones.find((x) => x.id === +m[2]);
    if (!z) return json(404, { error: 'not_found', message: 'No such zone' });
    if (method === 'PUT') { Object.assign(z, clone(body), { id: z.id }); if (z.profile) Object.assign(z, applyProfile(z)); sync(); return json(200, z); }
    if (m[3] === 'run') {
      stopAll();
      const secs = Math.min(body?.duration ?? settings.manual_default_min * 60, settings.irrigation.max_zone_runtime);
      curProgram = 0;
      curSource = 'manual';
      cur = { zone: z.id, seconds: secs, left: secs };
      return ok();
    }
    if (m[3] === 'stop') {
      if (cur?.zone === z.id) { finishZone(); advance(); }
      return ok();
    }
    return json(200, z);
  }
  return json(404, { error: 'not_found', message: `Simulation has no ${method} ${p}` });
}

/* ------------------------------------------------------------------ clock and push */

const subs = new Set<(m: { topic: string; data: any }) => void>();
export const hooks: { onReset?: () => void; onTick?: () => void } = {};

export function setSpeed(x: number) {
  speed = x;
}
export function setRainSensor(wet: boolean) {
  if (state.sensors.rain === null) return;
  state.sensors = { ...state.sensors, rain: wet };
  if (wet && settings.irrigation.skip.rain_sensor && curProgram && curSource === 'schedule') {
    skip(curProgram, 'rain_sensor');
    stopAll();
  }
  sync();
  subs.forEach((cb) => cb({ topic: 'state', data: state }));
}
export const simClock = () => clock;
/** Moves the simulated clock to 10 s before the next scheduled start (winter shutdown included). */
export function skipToNextStart() {
  const n = nextStart(clock);
  if (n && n.at.getTime() - 10000 > clock) clock = n.at.getTime() - 10000;
  sync();
  subs.forEach((cb) => cb({ topic: 'state', data: state }));
}
export const scenario = () => ({ ...sc });

seed(initialScenario);

let last = Date.now();
setInterval(() => {
  const n = Date.now();
  const dt = Math.min(5, (n - last) / 1000) * speed;
  last = n;
  const before = JSON.stringify(state.running) + state.local_time + state.next_run?.at + JSON.stringify(state.test);
  step(dt);
  if (testOut) sync();
  if (JSON.stringify(state.running) + state.local_time + state.next_run?.at + JSON.stringify(state.test) !== before) subs.forEach((cb) => cb({ topic: 'state', data: state }));
  hooks.onTick?.();
}, 250);

export function mockSocket(cb: (m: { topic: string; data: any }) => void) {
  subs.add(cb);
  return { close: () => void subs.delete(cb) };
}
