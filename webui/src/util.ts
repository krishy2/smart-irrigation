import { locale, t } from './i18n';
import type { Program, Start, Zone } from './types';

export const WEEKDAYS = t('Sun Mon Tue Wed Thu Fri Sat').split(' ');
export const MONTHS = t('Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec').split(' ');

export const ZONE_TYPES: Record<Zone['type'], { label: string; icon: string }> = {
  lawn: { label: t('Lawn (spray)'), icon: '🌱' },
  shrubs: { label: t('Shrubs'), icon: '🌿' },
  trees: { label: t('Trees'), icon: '🌳' },
  drip: { label: t('Drip'), icon: '💧' },
  vegetables: { label: t('Vegetables'), icon: '🥬' },
  custom: { label: t('Custom'), icon: '⚙️' },
};

export const SKIP_TEXT: Record<string, string> = {
  rain_sensor: t('Rain sensor is wet'),
  rain_forecast: t('Rain forecast'),
  rain_past: t('It rained yesterday'),
  freeze: t('Freezing temperature'),
  wind: t('Too windy'),
  rain_delay: t('Rain delay active'),
  mode_off: t('Controller is off'),
  season: t('Out of season'),
  no_water_needed: t('Soil still has enough water'),
  overlap: t('Another program was running'),
  season_off: t('Winter shutdown'),
  flow_alert: t('Flow alert not cleared'),
  soil_wet: t('Soil is wet (moisture probe)'),
};

export const ALERT_TEXT: Record<string, string> = {
  no_flow: t('No water flow'),
  leak: t('Leak: water flows with all valves closed'),
  high_flow: t('High flow: possible broken pipe'),
};

export const SOILS: Record<Zone['soil'], string> = {
  sand: t('Sand'),
  sandy_loam: t('Sandy loam'),
  loam: t('Loam'),
  clay_loam: t('Clay loam'),
  clay: t('Clay'),
};

export const SLOPES: Record<Zone['slope'], string> = {
  flat: t('Flat (< 5%)'),
  gentle: t('Gentle (5–8%)'),
  moderate: t('Moderate (8–12%)'),
  steep: t('Steep (> 12%)'),
};

/* Same tables as core/src/model.c irr_zone_apply_profile(), for the live preview. */
const ROOT_M: Record<Zone['type'], number> = { lawn: 0.15, shrubs: 0.45, trees: 0.75, drip: 0.3, vegetables: 0.3, custom: 0.3 };
const KC: Record<Zone['type'], number> = { lawn: 0.8, shrubs: 0.5, trees: 0.6, drip: 0.5, vegetables: 0.9, custom: 0.7 };
const AWC: Record<Zone['soil'], number> = { sand: 70, sandy_loam: 120, loam: 170, clay_loam: 180, clay: 170 };
const INTAKE: Record<Zone['soil'], number> = { sand: 30, sandy_loam: 20, loam: 12, clay_loam: 8, clay: 5 };
const SLOPE_F: Record<Zone['slope'], number> = { flat: 1, gentle: 0.8, moderate: 0.6, steep: 0.4 };

export function applyProfile(z: Zone): Zone {
  const soil = z.soil ?? 'loam', slope = z.slope ?? 'flat';
  const r = { ...z, kc: KC[z.type], mad: z.type === 'vegetables' || soil === 'sand' ? 0.4 : 0.5, taw: Math.round(AWC[soil] * ROOT_M[z.type]) };
  const ir = INTAKE[soil] * SLOPE_F[slope];
  const pr = z.precip_rate;
  if (pr <= ir) return { ...r, max_cycle: 0, min_soak: 0 };
  const cycle = Math.floor(Math.min(3600, Math.max(180, (3600 * 3) / (pr - ir))) / 60) * 60;
  const soak = Math.min(7200, Math.max(600, cycle * (pr / ir - 1)));
  return { ...r, max_cycle: cycle, min_soak: Math.ceil(Math.floor(soak) / 60) * 60 };
}

export function litres(l: number) {
  return l >= 10000 ? t('{0} m³', (l / 1000).toFixed(1)) : t('{0} l', Math.round(l));
}

export const pad = (n: number) => String(n).padStart(2, '0');

export function hhmm(minute: number) {
  const m = ((minute % 1440) + 1440) % 1440;
  return `${pad(Math.floor(m / 60))}:${pad(m % 60)}`;
}

export function dur(sec: number) {
  sec = Math.round(sec);
  if (sec < 60) return t('{0}s', sec);
  const h = Math.floor(sec / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  if (h) return t('{0}h {1}m', h, pad(m));
  return s ? `${m}:${pad(s)}` : t('{0} min', m);
}

export function startText(s: Start) {
  if (s.type === 'fixed') return hhmm(s.minute);
  const off = s.minute === 0 ? '' : s.minute > 0 ? ` +${s.minute}m` : ` −${-s.minute}m`;
  return `${s.type === 'sunrise' ? t('Sunrise') : t('Sunset')}${off}`;
}

export function daysText(p: Program) {
  switch (p.days.mode) {
    case 'weekdays':
      if (p.days.weekdays.length === 7) return t('Every day');
      return p.days.weekdays.map((d) => WEEKDAYS[d]).join(' ') || t('No days');
    case 'interval':
      return p.days.interval === 1 ? t('Every day') : t('Every {0} days', p.days.interval);
    case 'odd':
      return t('Odd days');
    case 'even':
      return t('Even days');
  }
}

export const totalDuration = (p: Program) => p.steps.reduce((a, s) => a + s.duration, 0);

export function relDay(iso: string) {
  const d = new Date(iso + (iso.length <= 10 ? 'T00:00' : ''));
  const today = new Date();
  today.setHours(0, 0, 0, 0);
  const diff = Math.round((new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() - today.getTime()) / 86400000);
  if (diff === 0) return t('Today');
  if (diff === 1) return t('Tomorrow');
  if (diff === -1) return t('Yesterday');
  return d.toLocaleDateString(locale, { weekday: 'short', day: 'numeric', month: 'short' });
}

export function timeOf(iso: string) {
  return iso.slice(11, 16);
}

/** Local YYYY-MM-DD of a UTC timestamp (seconds). */
export function isoLocal(ts: number) {
  const d = new Date(ts * 1000);
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
}
