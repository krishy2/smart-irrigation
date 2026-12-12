export type ZoneType = 'lawn' | 'shrubs' | 'trees' | 'drip' | 'vegetables' | 'custom';
export type AdjustMode = 'off' | 'percent' | 'water_balance';

export interface Zone {
  id: number;
  enabled: boolean;
  name: string;
  output: number;
  use_master: boolean;
  type: ZoneType;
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
}

export interface State {
  mode: 'auto' | 'off' | 'rain_delay';
  rain_delay_until: string | null;
  running: { phase: 'idle' | 'running' | 'soak' | 'master_lead'; zone: number; program: number; remaining: number; queue_remaining: number };
  master_on: boolean;
  next_run: { at: string; program: number } | null;
  zones: ZoneState[];
  sensors: { rain: boolean | null };
  last_skip: { reason: string; program: number } | null;
  season?: { dormant: boolean; tmax7?: number; et07?: number };
  time_valid: boolean;
  local_time?: string;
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
  uptime: number;
  free_heap: number;
  network: { connected: boolean; ssid: string; ip: string; rssi: number; ap: boolean; ap_ssid: string };
  /* absent = ESP32 defaults (all true) */
  caps?: { ws?: boolean; tokens?: boolean; history?: boolean; ota_two_step?: boolean };
  ota?: { free: number; size: number; minimal: boolean };
}

export interface HistoryEntry {
  ts: number;
  type: 'zone_stop' | 'program_start' | 'program_end' | 'skip' | 'safety_stop';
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
  tokens: { id: number; name: string; scope: number }[];
  irrigation: Irrigation;
}
