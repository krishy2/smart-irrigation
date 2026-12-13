import { api, refresh, useStore } from '../api';
import { Toggle, toast, zoneColor } from '../components';
import { t } from '../i18n';
import { daysText, dur, startText, totalDuration } from '../util';

const ADJ: Record<string, [string, string]> = {
  off: [t('Fixed'), ''],
  percent: [t('Weather %'), 'green'],
  water_balance: [t('Water balance'), 'blue'],
};

export function Programs() {
  const { programs, zones } = useStore();
  if (!programs || !zones) return null;

  const create = async () => {
    const p = await api('POST', '/api/programs', {});
    await refresh('programs');
    location.hash = `#/programs/${p.id}`;
  };
  const toggle = async (id: number, enabled: boolean) => {
    await api('PUT', `/api/programs/${id}`, { enabled });
    await refresh('programs', 'state');
    toast(enabled ? t('Program enabled') : t('Program disabled'));
  };
  const runNow = async (id: number) => {
    await api('POST', `/api/programs/${id}/run`, { adjust: true });
    await refresh('state');
    toast(t('Program started'));
  };

  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('Programs')}</h1>
        <button class="btn primary" onClick={create}>{t('+ New program')}</button>
      </div>
      {programs.length === 0 && <div class="card muted">{t('No programs yet. Create one to start watering on a schedule.')}</div>}
      {programs.map((p) => (
        <div class="card stack">
          <div class="spread">
            <a href={`#/programs/${p.id}`} style="color:inherit">
              <h2>{p.name}</h2>
            </a>
            <Toggle checked={p.enabled} onChange={(v) => toggle(p.id, v)} />
          </div>
          <div class="row">
            {p.starts.map((s) => <span class="pill">⏰ {startText(s)}</span>)}
            <span class="pill">📅 {daysText(p)}</span>
            <span class={`pill ${ADJ[p.adjust][1]}`}>{ADJ[p.adjust][0]}</span>
            {p.season && <span class="pill warn">{p.season.from} → {p.season.to}</span>}
          </div>
          <div class="timeline" style="height:22px">
            {p.steps.map((s) => (
              <div style={`flex:${s.duration};background:${zoneColor(s.zone)}`} title={zones.find((z) => z.id === s.zone)?.name}>
                {s.zone}
              </div>
            ))}
          </div>
          <div class="spread">
            <small>
              {t(p.steps.length === 1 ? '{0} zone' : '{0} zones', p.steps.length)} · {t('{0} base time', dur(totalDuration(p)))}
            </small>
            <div class="row">
              <button class="btn sm" onClick={() => runNow(p.id)}>{t('▶ Run now')}</button>
              <a class="btn sm" href={`#/programs/${p.id}`}>{t('Edit')}</a>
            </div>
          </div>
        </div>
      ))}
    </div>
  );
}
