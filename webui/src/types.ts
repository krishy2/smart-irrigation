export type ZoneType = 'lawn' | 'shrubs' | 'trees' | 'drip' | 'vegetables' | 'custom';
export type AdjustMode = 'off' | 'percent' | 'water_balance';
export type Soil = 'sand' | 'sandy_loam' | 'loam' | 'clay_loam' | 'clay';
export type Slope = 'flat' | 'gentle' | 'moderate' | 'steep';

export interface Zone {
  id: number;
  enabled: boolean;
  name: string;
  output: number;
  use_master: boolean;
  type: ZoneType;
  soil: Soil;
  slope: Slope;
  /* true: kc, taw, mad, max_cycle, min_soak follow type + soil + slope */
  profile: boolean;
  kc: number;
  precip_rate: number;
  efficiency: number;
  taw: number;
  mad: number;
  max_cycle: number;
  min_soak: number;
  flow_expected: number;
}

export interface Start {
  type: 'fixed' | 'sunrise' | 'sunset';
  minute: number;
}

export interface Step {
  zone: number;
  duration: number;
  max_cycle: number;
  min_soak: number;
}

export interface Program {
  id: number;
  enabled: boolean;
  name: string;
  starts: Start[];
  days: { mode: 'weekdays' | 'interval' | 'odd' | 'even'; weekdays: number[]; interval: number; anchor: string };
  season: { from: string; to: string } | null;
  monthly: number[];
  steps: Step[];
  zone_delay: number;
  adjust: AdjustMode;
  overlap: 'queue' | 'skip';
}

export interface ZoneState {
  id: number;
  on: boolean;
  remaining: number;
  deficit: number;
  /* true = zone is on a zone extender that is not connected */
  offline?: boolean;
}

export interface State {
  mode: 'auto' | 'off' | 'rain_delay';
  rain_delay_until: string | null;
  running: { phase: 'idle' | 'running' | 'soak' | 'master_lead'; zone: number; program: number; remaining: number; queue_remaining: number };
  master_on: boolean;
  next_run: { at: string; program: number } | null;
  zones: ZoneState[];
  /* temp: DS18B20 °C (absent = no sensor configured, null = no reading); temp_error: 'not_found' | 'crc' */
  sensors: { rain: boolean | null; temp?: number | null; temp_error?: string };
  last_skip: { reason: string; program: number } | null;
  /* installer wiring test running */
  test?: OutputTest;
  season?: { dormant: boolean; tmax7?: number; et07?: number };
  time_valid: boolean;
  local_time?: string;
  budget_pct?: number;
  /* null = no flow meter */
  flow?: { lpm: number; total_l: number; learned: number[] } | null;
  alert?: { type: 'no_flow' | 'leak' | 'high_flow'; zone: number; lpm: number; lockout: boolean } | null;
  /* soil probe slots: status off = no input; pct/level only when ok */
  probes?: ProbeState[];
  /* live = fresh forecast, last_known = offline, using the stored forecast, programmed = no forecast */
  plan?: { source: 'live' | 'last_known' | 'programmed'; fetched: number; days_left: number };
}

export interface ProbeState {
  id: number;
  status: 'off' | 'ok' | 'stale' | 'low' | 'high';
  zones: number[];
  mv: number | null;
  pct: number | null;
  level: 'dry' | 'ok' | 'wet' | null;
}

export interface ProbeCfg {
  zones: number[];
  dry_mv: number;
  wet_mv: number;
  dry_pct: number;
  wet_pct: number;
  correct: boolean;
}

export interface UsageRec {
  date?: string;
  month?: string;
  s: number[];
  l: number[];
  other: number;
  metered: boolean;
}

export interface Usage {
  metered: boolean;
  days: UsageRec[];
  months: UsageRec[];
  zones: { id: number; name: string; lpm: number }[];
}

export interface OutputTest {
  output: number;
  remaining: number;
  master_output?: number;
}

/* GET /api/installer (ESP32) */
export interface InstallerState {
  pin_set: boolean;
  unlocked: boolean;
  expires_in: number;
  outputs?: number;
  master_output?: number;
  test?: OutputTest | null;
}

export interface WeatherDay {
  date: string;
  et0: number;
  rain: number;
  rain_prob: number;
  tmin: number;
  tmax: number;
  wind: number;
}

export interface Weather {
  valid: boolean;
  enabled: boolean;
  fetched: number;
  error: string;
  days?: WeatherDay[];
  factor: number;
  skip: string | null;
  sunrise: number;
  sunset: number;
}

export interface Info {
  model: string;
  board: string;
  outputs: number;
  fw: string;
  build: string;
  name: string;
  provisioned: boolean;
  rain_input: boolean;
  /* GPIOs that may carry a DS18B20; note 'rx' / 'tx' = serial pin (absent or empty = not supported) */
  temp_pins?: { gpio: number; note?: 'rx' | 'tx' }[];
  /* GPIOs usable for a flow meter */
  flow_pins?: { gpio: number; note?: 'rx' | 'tx' }[];
  /* ADC inputs for soil moisture probes (ESP32); switched = probe supply switched per reading */
  soil?: { pins: { gpio: number }[]; probes: number; switched: boolean };
  uptime: number;
  free_heap: number;
  network: { connected: boolean; ssid: string; ip: string; hostname?: string; rssi: number; ap: boolean; ap_ssid: string; repeater?: boolean; repeater_clients?: number };
  /* absent = ESP32 defaults (all true); link/repeater absent = not supported (Sonoff) */
  caps?: { ws?: boolean; flow?: boolean; tokens?: boolean; history?: boolean; ota_two_step?: boolean; link?: boolean; repeater?: boolean; installer?: boolean; oled?: boolean };
  /* installer PIN set: advanced setup hidden until unlocked (ESP32) */
  installer_pin?: boolean;
  /* master / zone extender (docs/LINK.md); absent = controller */
  role?: 'controller' | 'extender';
  /* controller: outputs on paired zone extenders, usable by zones */
  ext_outputs?: { output: number; label: string; online: boolean }[];
  ota?: { free: number; size: number; minimal: boolean };
}

export interface HistoryEntry {
  ts: number;
  type: 'zone_stop' | 'program_start' | 'program_end' | 'skip' | 'safety_stop' | 'alert';
  lpm?: number;
  zone: number;
  program: number;
  source: string;
  reason?: string;
  factor?: number;
  seconds: number;
}

export interface Irrigation {
  master: { enabled: boolean; output: number; lead: number; lag: number };
  skip: {
    rain_sensor: boolean;
    rain_forecast_mm: number;
    rain_forecast_prob: number;
    rain_past_mm: number;
    freeze: boolean;
    freeze_c: number;
    wind: boolean;
    wind_kmh: number;
  };
  dormancy: { mode: 'off' | 'climate' | 'dates'; tmax_c: number; et0_mm: number; margin_c: number; resume_days: number; from: string; to: string };
  flow: { enabled: boolean; pulses_per_l: number; leak_lpm: number; high_pct: number; low_pct: number; settle: number; alert_delay: number };
  probes?: ProbeCfg[];
  budget_pct: number;
  max_zone_runtime: number;
  et0_reference: number;
  max_adjust_pct: number;
}

export interface Settings {
  provisioned: boolean;
  device_name: string;
  wifi_ssid: string;
  lat: number;
  lon: number;
  location_name: string;
  utc_offset: number;
  tz_auto: boolean;
  tz_name: string;
  weather_enabled: boolean;
  mqtt_enabled: boolean;
  mqtt_uri: string;
  mqtt_user: string;
  mqtt_base: string;
  mqtt_ha_discovery: boolean;
  mqtt_pass_set: boolean;
  manual_default_min: number;
  /* OLED language (ESP32) */
  lang?: 'en' | 'hu';
  temp_pin?: number;       /* -1 = none */
  temp_offset?: number;    /* °C */
  flow_pin?: number;       /* -1 = none */
  soil_pins?: number[];    /* per probe slot, -1 = none */
  role?: 'controller' | 'extender';
  link_enabled?: boolean;
  link_host?: string;
  link_code?: string;      /* write only */
  link_code_set?: boolean;
  rep_enabled?: boolean;
  rep_ssid?: string;
  rep_pass?: string;       /* write only */
  rep_pass_set?: boolean;
  tokens: { id: number; name: string; scope: number }[];
  irrigation: Irrigation;
}

export interface Extender {
  slot: number;
  id: string;
  name: string;
  outputs: number;
  online: boolean;
  ip: string;
  rssi: number;
  fw: string;
  mask: number;
  failsafe: boolean;
  fault: string;
  zones: number[];
}

/* GET /api/link */
export type LinkStatus =
  | { role: 'controller'; enabled: boolean; listening: boolean; ip: string; port: number; code: string; slots: number; extenders: Extender[] }
  | { role: 'extender'; id: string; host: string; code_set: boolean; connected: boolean; failsafe: boolean; outputs: number; mask: number; last_cmd: number; fault: string };
