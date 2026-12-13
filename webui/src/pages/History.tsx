import { useEffect, useState } from 'preact/hooks';
import { api, useStore } from '../api';
import { Seg } from '../components';
import { locale, t } from '../i18n';
import type { HistoryEntry, Usage, UsageRec } from '../types';
import { ALERT_TEXT, MONTHS, SKIP_TEXT, dur, litres } from '../util';

function UsageView() {
  const [u, setU] = useState<Usage | null>(null);
  const [period, setPeriod] = useState<'7' | '30' | '12m'>('7');
  useEffect(() => {
    api<Usage>('GET', '/api/usage').then(setU).catch(() => setU({ metered: false, days: [], months: [], zones: [] }));
  }, []);
  if (!u) return null;
  const recs: UsageRec[] = period === '12m' ? u.months.slice(0, 12) : u.days.slice(0, +period);
  const rows = u.zones.map((z) => {
    let s = 0, l = 0;
    for (const r of recs) { s += r.s[z.id - 1] ?? 0; l += r.l[z.id - 1] ?? 0; }
    return { ...z, s, l };
  });
  const other = recs.reduce((a, r) => a + r.other, 0);
  const totalL = rows.reduce((a, r) => a + r.l, 0);
  const totalS = rows.reduce((a, r) => a + r.s, 0);
  const anyL = totalL > 0;
  const max = Math.max(1, ...rows.map((r) => (anyL ? r.l : r.s)));
  const metered = recs.some((r) => r.metered);
  return (
    <div class="stack">
      <Seg value={period} options={[['7', t('7 days')], ['30', t('30 days')], ['12m', t('12 months')]]} onChange={(v) => setPeriod(v as any)} />
      <div class="stats">
        <div class="stat"><div class="v">{anyL ? litres(totalL + other) : '–'}</div><div class="k">{metered ? t('Water, measured') : t('Water, estimated')}</div></div>
        <div class="stat"><div class="v">{dur(totalS)}</div><div class="k">{t('Run time')}</div></div>
        {metered && <div class="stat"><div class="v">{litres(other)}</div><div class="k">{t('Outside watering')}</div></div>}
      </div>
      <div class="card ubars">
        {rows.map((r) => (
          <div class="ubar">
            <span>{r.name}</span>
            <span class="track"><i style={`width:${((anyL ? r.l : r.s) / max) * 100}%`} /></span>
            <small>{anyL ? `${litres(r.l)} · ${dur(r.s)}` : dur(r.s)}</small>
          </div>
        ))}
        {period === '12m' && u.months.length > 0 && (
          <small>{u.months.slice(0, 12).map((m) => `${MONTHS[+m.month!.slice(5) - 1]} ${litres(m.l.reduce((a, x) => a + x, 0) + m.other)}`).join(' · ')}</small>
        )}
      </div>
      <small class="muted">
        {u.metered
          ? t('Measured by the flow meter. "Outside watering" is water that flowed while no zone was on.')
          : t("Estimated from run time × each zone's normal flow (Zones). Fit a flow meter for measured values.")}
      </small>
    </div>
  );
}

export function History() {
  const [tab, setTab] = useState<'events' | 'usage'>('events');
  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('History')}</h1>
        <Seg value={tab} options={[['events', t('Events')], ['usage', t('Water usage')]]} onChange={(v) => setTab(v as any)} />
      </div>
      {tab === 'events' ? <Events /> : <UsageView />}
    </div>
  );
}

function Events() {
  const { zones, programs } = useStore();
  const [items, setItems] = useState<HistoryEntry[] | null>(null);
  useEffect(() => {
    api<HistoryEntry[]>('GET', '/api/history?limit=150').then(setItems);
  }, []);
  const zn = (id: number) => zones?.find((z) => z.id === id)?.name ?? t('Zone {0}', id);
  const pn = (id: number) => programs?.find((p) => p.id === id)?.name ?? t('Program {0}', id);
  const fmt = (ts: number) => new Date(ts * 1000).toLocaleString(locale, { weekday: 'short', hour: '2-digit', minute: '2-digit', day: 'numeric', month: 'short' });

  const week = items?.filter((e) => e.type === 'zone_stop' && e.ts > Date.now() / 1000 - 7 * 86400) ?? [];
  const runTime = week.reduce((a, e) => a + e.seconds, 0);
  const skips = items?.filter((e) => e.type === 'skip' && e.ts > Date.now() / 1000 - 7 * 86400).length ?? 0;

  return (
    <div class="stack">
      <div class="stats">
        <div class="stat"><div class="v">{dur(runTime)}</div><div class="k">{t('Watering, 7 days')}</div></div>
        <div class="stat"><div class="v">{week.length}</div><div class="k">{t('Zone runs')}</div></div>
        <div class="stat"><div class="v">{skips}</div><div class="k">{t('Skipped runs')}</div></div>
      </div>
      <div class="card flush list">
        {items?.map((e) => {
          let icon = '💧', title = '', sub = '';
          if (e.type === 'zone_stop') { title = zn(e.zone); sub = `${dur(e.seconds)} · ${e.program ? pn(e.program) : e.source === 'remote' ? t('Remote') : t('Manual')}`; }
          if (e.type === 'program_start') { icon = '▶'; title = t('{0} started', pn(e.program)); sub = t('{0} planned · weather {1}%', dur(e.seconds), e.factor ?? 100); }
          if (e.type === 'program_end') { icon = '✓'; title = t('{0} finished', pn(e.program)); }
          if (e.type === 'skip') { icon = '⤼'; title = t('{0} skipped', pn(e.program)); sub = SKIP_TEXT[e.reason ?? ''] ?? e.reason ?? ''; }
          if (e.type === 'safety_stop') { icon = '⚠'; title = t('{0} stopped by safety limit', zn(e.zone)); }
          if (e.type === 'alert') { icon = '🚨'; title = ALERT_TEXT[e.reason ?? ''] ?? e.reason ?? ''; sub = `${e.zone ? `${zn(e.zone)} · ` : ''}${t('{0} l/min', e.lpm ?? 0)}`; }
          return (
            <div class="item">
              <span style="width:24px;text-align:center">{icon}</span>
              <div class="grow">
                <div class="title">{title}</div>
                {sub && <div class="sub">{sub}</div>}
              </div>
              <small>{fmt(e.ts)}</small>
            </div>
          );
        })}
        {items?.length === 0 && <div class="item muted">{t('Nothing yet.')}</div>}
      </div>
    </div>
  );
}
