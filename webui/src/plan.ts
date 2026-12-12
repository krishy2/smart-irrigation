// Client-side copy of irr_plan_program() (core/src/engine.c) for the live editor preview.
// Water-balance mode is approximated with the base durations (the device decides per day).
import type { Program, Zone } from './types';

export interface Slot {
  zone: number; // 0 = pause (soak / zone delay)
  seconds: number;
}

const MIN_STEP_S = 60;

export function planProgram(p: Program, zones: Zone[], factorPct: number, month: number, maxRuntime: number): Slot[] {
  let factor = p.adjust === 'percent' ? factorPct / 100 : 1;
  if (p.adjust !== 'water_balance' && month >= 1 && month <= 12) factor *= (p.monthly[month - 1] ?? 100) / 100;

  type PS = { zone: number; cycle: number; last: number; left: number; soak: number; ready: number };
  const st: PS[] = [];
  for (const s of p.steps) {
    const z = zones.find((x) => x.id === s.zone);
    if (!z || !z.enabled) continue;
    let secs = Math.min(Math.round(s.duration * factor), maxRuntime);
    if (secs < MIN_STEP_S) continue;
    const mc = s.max_cycle || z.max_cycle;
    const soak = s.min_soak || z.min_soak;
    if (mc && soak && secs > mc) {
      const n = Math.ceil(secs / mc);
      const c = Math.floor(secs / n);
      st.push({ zone: z.id, cycle: c, last: secs - c * (n - 1), left: n, soak, ready: 0 });
    } else {
      st.push({ zone: z.id, cycle: secs, last: secs, left: 1, soak, ready: 0 });
    }
  }

  const out: Slot[] = [];
  const emit = (zone: number, seconds: number) => {
    if (!seconds) return;
    const last = out[out.length - 1];
    if (zone === 0 && last && last.zone === 0) last.seconds += seconds;
    else out.push({ zone, seconds });
  };
  let t = 0;
  let rr = 0;
  let first = true;
  for (;;) {
    let any = false;
    let earliest = Infinity;
    let pick = -1;
    for (let k = 0; k < st.length; k++) {
      const i = (rr + k) % st.length;
      if (!st[i].left) continue;
      any = true;
      if (st[i].ready <= t) {
        pick = i;
        break;
      }
      earliest = Math.min(earliest, st[i].ready);
    }
    if (!any) break;
    if (pick < 0) {
      emit(0, earliest - t);
      t = earliest;
      continue;
    }
    const ps = st[pick];
    if (!first && p.zone_delay) {
      emit(0, p.zone_delay);
      t += p.zone_delay;
    }
    first = false;
    const secs = ps.left === 1 ? ps.last : ps.cycle;
    emit(ps.zone, secs);
    t += secs;
    ps.left--;
    ps.ready = t + ps.soak;
    rr = (pick + 1) % st.length;
  }
  while (out.length && out[out.length - 1].zone === 0) out.pop();
  return out;
}
