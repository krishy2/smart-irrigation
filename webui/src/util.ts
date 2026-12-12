import type { Program, Start, Zone } from './types';

export const WEEKDAYS = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'];
export const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

export const ZONE_TYPES: Record<Zone['type'], { label: string; icon: string }> = {
  lawn: { label: 'Lawn (spray)', icon: '🌱' },
  shrubs: { label: 'Shrubs', icon: '🌿' },
  trees: { label: 'Trees', icon: '🌳' },
  drip: { label: 'Drip', icon: '💧' },
  vegetables: { label: 'Vegetables', icon: '🥬' },
  custom: { label: 'Custom', icon: '⚙️' },
};

export const SKIP_TEXT: Record<string, string> = {
  rain_sensor: 'Rain sensor is wet',
  rain_forecast: 'Rain forecast',
  rain_past: 'It rained yesterday',
  freeze: 'Freezing temperature',
  wind: 'Too windy',
  rain_delay: 'Rain delay active',
  mode_off: 'Controller is off',
  season: 'Out of season',
  no_water_needed: 'Soil still has enough water',
  overlap: 'Another program was running',
  season_off: 'Winter shutdown',
};

export const pad = (n: number) => String(n).padStart(2, '0');

export function hhmm(minute: number) {
  const m = ((minute % 1440) + 1440) % 1440;
  return `${pad(Math.floor(m / 60))}:${pad(m % 60)}`;
}

export function dur(sec: number) {
  sec = Math.round(sec);
  if (sec < 60) return `${sec}s`;
  const h = Math.floor(sec / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  if (h) return `${h}h ${pad(m)}m`;
  return s ? `${m}:${pad(s)}` : `${m} min`;
}

export function startText(s: Start) {
  if (s.type === 'fixed') return hhmm(s.minute);
  const off = s.minute === 0 ? '' : s.minute > 0 ? ` +${s.minute}m` : ` −${-s.minute}m`;
  return `${s.type === 'sunrise' ? 'Sunrise' : 'Sunset'}${off}`;
}

export function daysText(p: Program) {
  switch (p.days.mode) {
    case 'weekdays':
      if (p.days.weekdays.length === 7) return 'Every day';
      return p.days.weekdays.map((d) => WEEKDAYS[d]).join(' ') || 'No days';
    case 'interval':
      return p.days.interval === 1 ? 'Every day' : `Every ${p.days.interval} days`;
    case 'odd':
      return 'Odd days';
    case 'even':
      return 'Even days';
  }
}

export const totalDuration = (p: Program) => p.steps.reduce((a, s) => a + s.duration, 0);

export function relDay(iso: string) {
  const d = new Date(iso + (iso.length <= 10 ? 'T00:00' : ''));
  const today = new Date();
  today.setHours(0, 0, 0, 0);
  const diff = Math.round((new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() - today.getTime()) / 86400000);
  if (diff === 0) return 'Today';
  if (diff === 1) return 'Tomorrow';
  if (diff === -1) return 'Yesterday';
  return d.toLocaleDateString(undefined, { weekday: 'short', day: 'numeric', month: 'short' });
}

export function timeOf(iso: string) {
  return iso.slice(11, 16);
}
