// In-browser mock of the device API, for development (`npm run dev`) and screenshots.
// Compiled out of the production build (__MOCK__ = false).
import type { HistoryEntry, Info, Program, Settings, State, Weather, Zone } from './types';
import { planProgram } from './plan';

const q = new URLSearchParams(location.search);

function zone(id: number, name: string, type: Zone['type'], extra: Partial<Zone> = {}): Zone {
  const d: Record<Zone['type'], Partial<Zone>> = {
    lawn: { kc: 0.8, precip_rate: 35, efficiency: 0.7, taw: 25, max_cycle: 600, min_soak: 1200 },
    shrubs: { kc: 0.5, precip_rate: 15, efficiency: 0.75, taw: 40, max_cycle: 0, min_soak: 0 },
    trees: { kc: 0.6, precip_rate: 10, efficiency: 0.8, taw: 75, max_cycle: 0, min_soak: 0 },
    drip: { kc: 0.5, precip_rate: 5, efficiency: 0.9, taw: 30, max_cycle: 0, min_soak: 0 },
    vegetables: { kc: 0.9, precip_rate: 10, efficiency: 0.85, taw: 20, max_cycle: 0, min_soak: 0 },
    custom: { kc: 0.7, precip_rate: 20, efficiency: 0.75, taw: 30, max_cycle: 0, min_soak: 0 },
  };
  return { id, enabled: true, name, output: id - 1, use_master: true, type, mad: 0.5, flow_expected: 0, ...d[type], ...extra } as Zone;
}

const zones: Zone[] = [
  zone(1, 'Front lawn', 'lawn'),
  zone(2, 'Back lawn', 'lawn'),
  zone(3, 'Hedges', 'shrubs'),
  zone(4, 'Vegetable beds', 'vegetables'),
  zone(5, 'Fruit trees', 'trees'),
  zone(6, 'Flower beds', 'drip'),
  zone(7, 'Side path', 'shrubs', { enabled: false }),
  zone(8, 'Terrace pots', 'drip'),
];

const sonoff = q.get('board') === 'sonoff';
if (sonoff) zones.splice(4);    // Sonoff 4CH: 4 relays

const programs: Program[] = [
  {
    id: 1, enabled: true, name: 'Lawns early', starts: [{ type: 'sunrise', minute: -90 }],
    days: { mode: 'weekdays', weekdays: [1, 3, 5], interval: 2, anchor: '2026-12-01' }, season: null,
    monthly: [60, 70, 90, 100, 110, 120, 130, 130, 110, 90, 70, 60],
    steps: [
      { zone: 1, duration: 1500, max_cycle: 0, min_soak: 0 },
      { zone: 2, duration: 1800, max_cycle: 0, min_soak: 0 },
    ],
    zone_delay: 10, adjust: 'percent', overlap: 'queue',
  },
  {
    id: 2, enabled: true, name: 'Beds and trees', starts: [{ type: 'fixed', minute: 6 * 60 + 30 }, { type: 'sunset', minute: 30 }],
    days: { mode: 'interval', weekdays: [], interval: 2, anchor: '2026-12-01' }, season: null,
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
    days: { mode: 'odd', weekdays: [], interval: 1, anchor: '2026-12-01' }, season: { from: '06-01', to: '08-31' },
    monthly: Array(12).fill(100),
    steps: [{ zone: 1, duration: 600, max_cycle: 0, min_soak: 0 }, { zone: 2, duration: 600, max_cycle: 0, min_soak: 0 }],
    zone_delay: 5, adjust: 'off', overlap: 'skip',
  },
];

const today = new Date();
const iso = (d: Date) => `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
const dayOff = (n: number) => iso(new Date(today.getTime() + n * 86400000));

const weather: Weather = {
  valid: true, enabled: true, fetched: Date.now() / 1000 - 1500, error: '',
  days: [
    { date: dayOff(-1), et0: 4.6, rain: 0, rain_prob: 5, tmin: 14.2, tmax: 27.9, wind: 14 },
    { date: dayOff(0), et0: 4.1, rain: 0.4, rain_prob: 20, tmin: 13.8, tmax: 26.1, wind: 18 },
    { date: dayOff(1), et0: 2.2, rain: 7.8, rain_prob: 80, tmin: 12.1, tmax: 19.4, wind: 26 },
  ],
  factor: 68, skip: null, sunrise: 7 * 60 + 12, sunset: 17 * 60 + 9,
};

let state: State = {
  mode: 'auto', rain_delay_until: null,
  running: { phase: 'running', zone: 2, program: 1, remaining: 754, queue_remaining: 754 },
  master_on: true,
  next_run: { at: `${dayOff(0)}T18:39`, program: 2 },
  zones: zones.map((z) => ({ id: z.id, on: z.id === 2, remaining: z.id === 2 ? 754 : 0, deficit: [9.5, 11.2, 14.1, 6.0, 22.3, 12.8, 0, 9.0][z.id - 1] })),
  sensors: { rain: false }, last_skip: null, time_valid: true, local_time: `${dayOff(0)}T05:58`,
};
if (sonoff) {
  programs[1].steps = programs[1].steps.filter((s) => s.zone <= 4);
  programs[2].steps = programs[2].steps.filter((s) => s.zone <= 4);
  state.zones = state.zones.slice(0, 4);
  state.master_on = false;
}
if (q.get('winter')) {
  state.season = { dormant: true, tmax7: 13.4, et07: 0.9 };
  state.next_run = null;
  state.last_skip = { reason: 'season_off', program: 1 };
}
if (q.get('idle')) {
  state.running = { phase: 'idle', zone: 0, program: 0, remaining: 0, queue_remaining: 0 };
  state.zones.forEach((z) => (z.on = false));
  state.master_on = false;
}

const info: Info = {
  model: 'IRR-8', board: 'ZoneFlow rev A', outputs: 9, fw: '0.1.0', build: 'Dec 12 2026', name: 'Garden controller',
  provisioned: !q.get('setup'), rain_input: true, uptime: 273840, free_heap: 182344,
  network: { connected: true, ssid: 'HomeNet', ip: '192.168.1.48', rssi: -58, ap: false, ap_ssid: 'Irrigation-3F2A' },
};
if (sonoff) {
  Object.assign(info, {
    model: 'SONOFF-4CH', board: 'Sonoff 4CH R2 (ESP8285)', outputs: 4, name: 'Sonoff irrigation', rain_input: false, free_heap: 21480,
    caps: { ws: false, tokens: true, history: true, ota_two_step: true }, ota: { free: 528384, size: 430080, minimal: false },
  });
}

const settings: Settings = {
  provisioned: true, device_name: 'Garden controller', wifi_ssid: 'HomeNet', lat: 41.3874, lon: 2.1686,
  location_name: 'Demo garden', utc_offset: 3600, tz_auto: true, tz_name: 'Europe/Madrid', weather_enabled: true,
  mqtt_enabled: true, mqtt_uri: 'mqtt://192.168.1.10:1883', mqtt_user: 'irrigation', mqtt_base: 'irrig/a13f2a',
  mqtt_ha_discovery: true, mqtt_pass_set: true, manual_default_min: 10,
  tokens: [{ id: 0, name: 'Control4', scope: 1 }],
  irrigation: {
    master: { enabled: true, output: 8, lead: 2, lag: 5 },
    skip: { rain_sensor: true, rain_forecast_mm: 5, rain_forecast_prob: 60, rain_past_mm: 0, freeze: true, freeze_c: 2, wind: false, wind_kmh: 30 },
    dormancy: { mode: 'climate', tmax_c: 15, et0_mm: 1, margin_c: 3, resume_days: 3, from: '11-01', to: '02-28' },
    max_zone_runtime: 7200, et0_reference: 6, max_adjust_pct: 200,
  },
};
if (sonoff) settings.irrigation.master = { enabled: false, output: 255, lead: 2, lag: 5 };

const now = Math.floor(Date.now() / 1000);
const history: HistoryEntry[] = [
  { ts: now - 340, type: 'zone_stop', zone: 1, program: 1, source: 'schedule', seconds: 1020 },
  { ts: now - 1370, type: 'program_start', zone: 0, program: 1, source: 'schedule', factor: 68, seconds: 2254 },
  { ts: now - 40000, type: 'program_end', zone: 0, program: 2, source: 'schedule', seconds: 0 },
  { ts: now - 40100, type: 'zone_stop', zone: 8, program: 2, source: 'schedule', seconds: 600 },
  { ts: now - 40700, type: 'zone_stop', zone: 6, program: 2, source: 'schedule', seconds: 1650 },
  { ts: now - 42400, type: 'zone_stop', zone: 5, program: 2, source: 'schedule', seconds: 2400 },
  { ts: now - 44000, type: 'zone_stop', zone: 3, program: 2, source: 'schedule', seconds: 840 },
  { ts: now - 87000, type: 'skip', zone: 0, program: 2, source: 'schedule', reason: 'rain_forecast', seconds: 0 },
  { ts: now - 120000, type: 'zone_stop', zone: 4, program: 0, source: 'remote', seconds: 300 },
  { ts: now - 170000, type: 'skip', zone: 0, program: 1, source: 'schedule', reason: 'no_water_needed', seconds: 0 },
];

const json = (status: number, body: unknown) => new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } });

export async function mockFetch(method: string, path: string, body?: any): Promise<Response> {
  await new Promise((r) => setTimeout(r, 40));
  if (q.get('login') && !path.startsWith('/api/login') && !path.startsWith('/api/info')) return json(401, { error: 'unauthorized', message: 'login required' });
  const [p] = path.split('?');
  const m = p.match(/^\/api\/(zones|programs)\/(\d+)(?:\/(\w+))?$/);
  if (p === '/api/info') return json(200, info);
  if (p === '/api/state') return json(200, state);
  if (p === '/api/weather') return json(200, weather);
  if (p === '/api/zones' && method === 'GET') return json(200, zones);
  if (p === '/api/programs' && method === 'GET') return json(200, programs);
  if (p === '/api/history') return json(200, history);
  if (p === '/api/settings' && method === 'GET') return json(200, settings);
  if (p === '/api/settings' && method === 'PUT') { Object.assign(settings, body); return json(200, settings); }
  if (p === '/api/wifi/scan') return json(200, [
    { ssid: 'HomeNet', rssi: -52, secure: true }, { ssid: 'HomeNet-Garden', rssi: -61, secure: true },
    { ssid: 'Neighbour 5G', rssi: -79, secure: true }, { ssid: 'Guest', rssi: -83, secure: false },
  ]);
  if (p === '/api/mode') { state = { ...state, mode: body.mode }; return json(200, { ok: true }); }
  if (p === '/api/stop') { state = { ...state, running: { phase: 'idle', zone: 0, program: 0, remaining: 0, queue_remaining: 0 }, master_on: false, zones: state.zones.map((z) => ({ ...z, on: false, remaining: 0 })) }; return json(200, { ok: true }); }
  if (p === '/api/programs' && method === 'POST') {
    const id = Math.max(0, ...programs.map((x) => x.id)) + 1;
    const np: Program = { id, enabled: true, name: `Program ${id}`, starts: [{ type: 'fixed', minute: 330 }], days: { mode: 'weekdays', weekdays: [0, 1, 2, 3, 4, 5, 6], interval: 2, anchor: dayOff(0) }, season: null, monthly: Array(12).fill(100), steps: [], zone_delay: 5, adjust: 'percent', overlap: 'queue', ...body };
    programs.push(np);
    return json(201, np);
  }
  if (m && m[1] === 'programs') {
    const prog = programs.find((x) => x.id === +m[2]);
    if (!prog) return json(404, { error: 'not_found' });
    if (m[3] === 'preview') {
      const slots = planProgram(prog, zones, weather.factor, today.getMonth() + 1, 7200);
      return json(200, { factor: weather.factor, skip: null, slots, total: slots.reduce((a, s) => a + s.seconds, 0) });
    }
    if (method === 'PUT') { Object.assign(prog, body, { id: prog.id }); return json(200, prog); }
    if (method === 'DELETE') { programs.splice(programs.indexOf(prog), 1); return json(200, { ok: true }); }
    return json(200, prog);
  }
  if (m && m[1] === 'zones') {
    const z = zones.find((x) => x.id === +m[2]);
    if (!z) return json(404, { error: 'not_found' });
    if (method === 'PUT') { Object.assign(z, body, { id: z.id }); return json(200, z); }
    if (m[3] === 'run') {
      const secs = body?.duration ?? 600;
      state = { ...state, running: { phase: 'running', zone: z.id, program: 0, remaining: secs, queue_remaining: secs }, zones: state.zones.map((s) => ({ ...s, on: s.id === z.id, remaining: s.id === z.id ? secs : 0 })) };
    }
    return json(200, { ok: true });
  }
  return json(200, { ok: true });
}

export function mockSocket(cb: (m: { topic: string; data: any }) => void) {
  const t = setInterval(() => {
    if (state.running.phase === 'running' && state.running.remaining > 0) {
      state = { ...state, running: { ...state.running, remaining: state.running.remaining - 1, queue_remaining: state.running.queue_remaining - 1 },
        zones: state.zones.map((z) => (z.on ? { ...z, remaining: z.remaining - 1 } : z)) };
      cb({ topic: 'state', data: state });
    }
  }, 1000);
  return { close: () => clearInterval(t) };
}
