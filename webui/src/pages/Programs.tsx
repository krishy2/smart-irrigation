import { api, refresh, useStore } from '../api';
import { Toggle, toast, zoneColor } from '../components';
import { daysText, dur, startText, totalDuration } from '../util';

const ADJ: Record<string, [string, string]> = {
  off: ['Fixed', ''],
  percent: ['Weather %', 'green'],
  water_balance: ['Water balance', 'blue'],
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
    toast(enabled ? 'Program enabled' : 'Program disabled');
  };
  const runNow = async (id: number) => {
    await api('POST', `/api/programs/${id}/run`, { adjust: true });
    await refresh('state');
    toast('Program started');
  };

  return (
    <div class="stack">
      <div class="page-head">
        <h1>Programs</h1>
        <button class="btn primary" onClick={create}>+ New program</button>
      </div>
      {programs.length === 0 && <div class="card muted">No programs yet. Create one to start watering on a schedule.</div>}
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
              {p.steps.length} zone{p.steps.length === 1 ? '' : 's'} · {dur(totalDuration(p))} base time
            </small>
            <div class="row">
              <button class="btn sm" onClick={() => runNow(p.id)}>▶ Run now</button>
              <a class="btn sm" href={`#/programs/${p.id}`}>Edit</a>
            </div>
          </div>
        </div>
      ))}
    </div>
  );
}
