import { useEffect, useMemo, useState } from 'preact/hooks';
import { api, refresh, store, useStore } from '../api';
import { Num, Seg, Toggle, toast, zoneColor } from '../components';
import { t } from '../i18n';
import { planProgram } from '../plan';
import type { Program, Start, Step } from '../types';
import { MONTHS, WEEKDAYS, dur, hhmm } from '../util';

function StartRow({ s, onChange, onDelete }: { s: Start; onChange: (s: Start) => void; onDelete?: () => void }) {
  return (
    <div class="row" style="flex-wrap:nowrap">
      <select style="width:130px" value={s.type} onChange={(e) => {
        const t = (e.target as HTMLSelectElement).value as Start['type'];
        onChange({ type: t, minute: t === 'fixed' ? 330 : t === 'sunrise' ? -60 : 30 });
      }}>
        <option value="fixed">{t('At time')}</option>
        <option value="sunrise">{t('Sunrise')}</option>
        <option value="sunset">{t('Sunset')}</option>
      </select>
      {s.type === 'fixed' ? (
        <input type="time" style="width:130px" value={hhmm(s.minute)} onInput={(e) => {
          const [h, m] = (e.target as HTMLInputElement).value.split(':').map(Number);
          if (!Number.isNaN(h)) onChange({ ...s, minute: h * 60 + m });
        }} />
      ) : (
        <Num value={s.minute} min={-720} max={720} step={5} unit={t('min ±')} width={90} onChange={(v) => onChange({ ...s, minute: v })} />
      )}
      {onDelete && <button class="btn ghost icon" onClick={onDelete} aria-label={t('Remove start')}>✕</button>}
    </div>
  );
}

export function ProgramEditor({ id }: { id: string }) {
  const { programs, zones, weather } = useStore();
  const orig = programs?.find((p) => p.id === +id);
  const [p, setP] = useState<Program | null>(null);
  const [dirty, setDirty] = useState(false);
  const [err, setErr] = useState('');
  useEffect(() => {
    if (orig && !p) setP(JSON.parse(JSON.stringify(orig)));
  }, [orig]);

  const month = new Date().getMonth() + 1;
  const slots = useMemo(() => (p && zones ? planProgram(p, zones, weather?.factor ?? 100, month, 7200) : []), [p, zones, weather]);
  if (!programs || !zones) return null;
  if (!orig) return <div class="card">{t('Program not found.')} <a href="#/programs">{t('Back')}</a></div>;
  if (!p) return null;

  const set = (x: Partial<Program>) => {
    setP({ ...p, ...x });
    setDirty(true);
  };
  const setStep = (i: number, x: Partial<Step>) => set({ steps: p.steps.map((s, j) => (j === i ? { ...s, ...x } : s)) });
  const move = (i: number, d: number) => {
    const j = i + d;
    if (j < 0 || j >= p.steps.length) return;
    const s = [...p.steps];
    [s[i], s[j]] = [s[j], s[i]];
    set({ steps: s });
  };
  const save = async () => {
    setErr('');
    try {
      await api('PUT', `/api/programs/${p.id}`, p);
      await refresh('programs', 'state');
      setDirty(false);
      toast(t('Program saved'));
    } catch (e: any) {
      setErr(e.message);
    }
  };
  const del = async () => {
    if (!confirm(t('Delete "{0}"?', p.name))) return;
    await api('DELETE', `/api/programs/${p.id}`);
    await refresh('programs');
    location.hash = '#/programs';
  };

  const total = slots.reduce((a, s) => a + s.seconds, 0);
  const water = slots.filter((s) => s.zone).reduce((a, s) => a + s.seconds, 0);
  const usedZones = [...new Set(slots.filter((s) => s.zone).map((s) => s.zone))];
  const toggleDay = (d: number) => {
    const w = p.days.weekdays.includes(d) ? p.days.weekdays.filter((x) => x !== d) : [...p.days.weekdays, d].sort();
    set({ days: { ...p.days, weekdays: w } });
  };

  return (
    <div class="stack">
      <div class="page-head">
        <div class="row">
          <a class="btn ghost icon" href="#/programs" aria-label={t('Back')}>‹</a>
          <input type="text" value={p.name} maxLength={31} style="font-size:20px;font-weight:650;border-color:transparent;background:transparent;width:auto;min-width:0" onInput={(e) => set({ name: (e.target as HTMLInputElement).value })} />
        </div>
        <div class="row">
          <Toggle checked={p.enabled} onChange={(v) => set({ enabled: v })} />
          <button class="btn primary" disabled={!dirty} onClick={save}>{t('Save')}</button>
        </div>
      </div>
      {err && <div class="banner warn">{err}</div>}

      <div class="grid">
        <div class="card stack">
          <h3>{t('When')}</h3>
          <div class="stack" style="gap:8px">
            {p.starts.map((s, i) => (
              <StartRow s={s} onChange={(n) => set({ starts: p.starts.map((x, j) => (j === i ? n : x)) })} onDelete={p.starts.length > 1 ? () => set({ starts: p.starts.filter((_, j) => j !== i) }) : undefined} />
            ))}
            {p.starts.length < 6 && (
              <div><button class="btn sm" onClick={() => set({ starts: [...p.starts, { type: 'fixed', minute: 18 * 60 }] })}>{t('+ Start time')}</button></div>
            )}
          </div>
          <Seg value={p.days.mode} options={[['weekdays', t('Weekdays')], ['interval', t('Interval')], ['odd', t('Odd')], ['even', t('Even')]]} onChange={(m) => set({ days: { ...p.days, mode: m } })} />
          {p.days.mode === 'weekdays' && (
            <div class="chips">
              {[1, 2, 3, 4, 5, 6, 0].map((d) => (
                <button class={`chip ${p.days.weekdays.includes(d) ? 'on' : ''}`} onClick={() => toggleDay(d)}>{WEEKDAYS[d]}</button>
              ))}
            </div>
          )}
          {p.days.mode === 'interval' && (
            <div class="row">
              <span>{t('Every')}</span>
              <Num value={p.days.interval} min={1} max={30} width={70} unit={t('days, starting')} onChange={(v) => set({ days: { ...p.days, interval: v } })} />
              <input type="date" style="width:160px" value={p.days.anchor} onInput={(e) => set({ days: { ...p.days, anchor: (e.target as HTMLInputElement).value } })} />
            </div>
          )}
          {p.days.mode === 'odd' && <small>{t('Runs on odd dates; skips the 31st and 29 February so it never runs two days in a row.')}</small>}
          <div class="setting">
            <div><div class="k">{t('Season')}</div><div class="d">{t('Only run between two dates each year')}</div></div>
            <Toggle checked={!!p.season} onChange={(v) => set({ season: v ? { from: '04-01', to: '10-31' } : null })} />
          </div>
          {p.season && (
            <div class="row">
              <input type="text" style="width:90px" value={p.season.from} placeholder="MM-DD" onInput={(e) => set({ season: { ...p.season!, from: (e.target as HTMLInputElement).value } })} />
              <span>{t('to')}</span>
              <input type="text" style="width:90px" value={p.season.to} placeholder="MM-DD" onInput={(e) => set({ season: { ...p.season!, to: (e.target as HTMLInputElement).value } })} />
            </div>
          )}
        </div>

        <div class="card stack">
          <h3>{t('Weather adjustment')}</h3>
          <Seg value={p.adjust} options={[['off', t('Fixed')], ['percent', t('Weather %')], ['water_balance', t('Water balance')]]} onChange={(a) => set({ adjust: a })} />
          <small>
            {p.adjust === 'off' && t('Runs the programmed times (with the monthly %). Rain and freeze rules still skip runs.')}
            {p.adjust === 'percent' && t("Scales every zone by today's evapotranspiration against your reference. Today: {0}%.", weather?.factor ?? 100)}
            {p.adjust === 'water_balance' && t("Tracks each zone's soil water from ET₀ and rain (FAO-56). Waters a zone only when it needs it, up to the time below.")}
          </small>
          {p.adjust !== 'water_balance' && (
            <>
              <div class="spread"><small>{t('Monthly adjustment')}</small><small>{t('{0}% this month', p.monthly[month - 1])}</small></div>
              <div class="months">
                {p.monthly.map((v, i) => (
                  <div class="m" title={`${MONTHS[i]}: ${v}%`}>
                    <small>{v}</small>
                    <div class="bar" style={`height:${Math.max(4, (v / 200) * 70)}px;${i === month - 1 ? 'opacity:1;background:var(--accent-2)' : ''}`}
                      onClick={(e) => {
                        const r = (e.currentTarget as HTMLElement).parentElement!.getBoundingClientRect();
                        const val = Math.round(Math.max(0, Math.min(200, ((r.bottom - 20 - (e as MouseEvent).clientY) / 70) * 200)) / 10) * 10;
                        set({ monthly: p.monthly.map((x, j) => (j === i ? val : x)) });
                      }} />
                    <small>{MONTHS[i][0]}</small>
                  </div>
                ))}
              </div>
            </>
          )}
          <div class="setting">
            <div><div class="k">{t('If another program is running')}</div></div>
            <Seg value={p.overlap} options={[['queue', t('Queue')], ['skip', t('Skip')]]} onChange={(o) => set({ overlap: o })} />
          </div>
        </div>
      </div>

      <div class="card flush">
        <div class="spread" style="padding:14px 16px 6px">
          <h3 style="margin:0">{t('Sequence')}</h3>
          <div class="row">
            <small>{t('Delay between zones')}</small>
            <Num value={p.zone_delay} min={0} max={600} width={70} unit="s" onChange={(v) => set({ zone_delay: v })} />
          </div>
        </div>
        <div class="steps list">
          {p.steps.map((s, i) => {
            const z = zones.find((x) => x.id === s.zone);
            return (
              <div class="step">
                <div class="handle">
                  <button onClick={() => move(i, -1)} aria-label={t('Move up')}>▲</button>
                  <button onClick={() => move(i, 1)} aria-label={t('Move down')}>▼</button>
                </div>
                <div class="row" style="flex-wrap:nowrap">
                  <span class="zbadge" style={`background:${zoneColor(s.zone)};color:#fff`}>{s.zone}</span>
                  <select value={s.zone} onChange={(e) => setStep(i, { zone: +(e.target as HTMLSelectElement).value })}>
                    {zones.map((zz) => <option value={zz.id}>{zz.name}{zz.enabled ? '' : t(' (disabled)')}</option>)}
                  </select>
                </div>
                <div class="dur">
                  <input type="number" min={1} max={120} value={Math.round(s.duration / 60)} onInput={(e) => {
                    const v = parseInt((e.target as HTMLInputElement).value);
                    if (v > 0) setStep(i, { duration: v * 60 });
                  }} />
                  <small>{t('min')}</small>
                </div>
                <div class="row" style="flex-wrap:nowrap;gap:4px">
                  {z && (s.max_cycle || z.max_cycle) ? <span class="pill" title={t('cycle / soak')}>↻ {dur(s.max_cycle || z.max_cycle)}</span> : null}
                  <button class="btn ghost icon" onClick={() => set({ steps: p.steps.filter((_, j) => j !== i) })} aria-label={t('Remove')}>✕</button>
                </div>
              </div>
            );
          })}
        </div>
        <div style="padding:12px 16px" class="row">
          <button class="btn sm" disabled={p.steps.length >= 32} onClick={() => {
            const next = zones.find((z) => z.enabled && !p.steps.some((s) => s.zone === z.id)) ?? zones[0];
            set({ steps: [...p.steps, { zone: next.id, duration: 600, max_cycle: 0, min_soak: 0 }] });
          }}>{t('+ Add zone')}</button>
          <button class="btn sm ghost" onClick={() => set({ steps: zones.filter((z) => z.enabled).map((z) => ({ zone: z.id, duration: 600, max_cycle: 0, min_soak: 0 })) })}>{t('All zones, 10 min')}</button>
        </div>
      </div>

      <div class="card stack">
        <div class="spread">
          <h3 style="margin:0">{t('Preview, today')}</h3>
          <small>{t('{0} watering · {1} total', dur(water), dur(total))}{p.adjust === 'percent' ? t(' · at {0}%', Math.round((weather?.factor ?? 100) * p.monthly[month - 1] / 100)) : ''}</small>
        </div>
        {slots.length ? (
          <>
            <div class="timeline">
              {slots.map((s) => (
                <div class={s.zone ? '' : 'pause'} style={`flex:${s.seconds};${s.zone ? `background:${zoneColor(s.zone)}` : ''}`} title={`${s.zone ? t('Zone {0}', s.zone) : t('Soak / delay')}: ${dur(s.seconds)}`}>
                  {s.seconds / total > 0.05 ? (s.zone || '') : ''}
                </div>
              ))}
            </div>
            <div class="legend">
              {usedZones.map((zid) => <span><i style={`background:${zoneColor(zid)}`} />{zones.find((z) => z.id === zid)?.name}</span>)}
              <span><i style="background:var(--line)" />{t('Soak / delay')}</span>
            </div>
            <small>
              {p.starts.map((s) => {
                const sr = store.weather?.sunrise ?? 420;
                const ss = store.weather?.sunset ?? 1080;
                const m = s.type === 'fixed' ? s.minute : (s.type === 'sunrise' ? sr : ss) + s.minute;
                return `${hhmm(m)} → ${hhmm(m + Math.ceil(total / 60))}`;
              }).join('   ·   ')}
            </small>
          </>
        ) : (
          <small>{t('No zones would water today{0}.', p.adjust === 'percent' ? t(' at the current weather adjustment') : '')}</small>
        )}
        {p.adjust === 'water_balance' && <small>{t('Water-balance programs are shown at their maximum times; the controller shortens or skips zones each day.')}</small>}
      </div>

      <div class="row">
        <button class="btn danger" onClick={del}>{t('Delete program')}</button>
        <small>{t('Program #{0} · {1} steps', p.id, p.steps.length)}</small>
      </div>
    </div>
  );
}
