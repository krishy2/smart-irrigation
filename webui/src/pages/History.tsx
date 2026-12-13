import { useEffect, useState } from 'preact/hooks';
import { api, useStore } from '../api';
import { locale, t } from '../i18n';
import type { HistoryEntry } from '../types';
import { SKIP_TEXT, dur } from '../util';

export function History() {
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
      <div class="page-head"><h1>{t('History')}</h1></div>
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
