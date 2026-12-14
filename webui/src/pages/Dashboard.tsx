import { useEffect, useState } from 'preact/hooks';
import { api, refresh, useStore } from '../api';
import { Modal, Num, Seg, toast } from '../components';
import { t } from '../i18n';
import { InstallBanner } from '../install';
import type { Zone } from '../types';
import { ALERT_TEXT, SKIP_TEXT, ZONE_TYPES, dur, isoLocal, relDay, timeOf } from '../util';

function ago(ts: number) {
  const m = Math.round((Date.now() / 1000 - ts) / 60);
  if (m < 120) return t('Open-Meteo · {0} min ago', m);
  if (m < 48 * 60) return t('Open-Meteo · {0} h ago', Math.round(m / 60));
  return t('Open-Meteo · {0} days ago', Math.round(m / 1440));
}

function Budget({ pct, onSet }: { pct: number; onSet: (v: number) => void }) {
  const [v, setV] = useState(pct);
  useEffect(() => setV(pct), [pct]);
  return (
    <div>
      <div class="spread"><b style="font-weight:600">{t('Water budget')}</b><small>{t('Scales all weather-adjusted runs')}</small></div>
      <div class="budget">
        <small>50%</small>
        <input type="range" min={50} max={150} step={5} value={v} onInput={(e) => setV(+(e.target as HTMLInputElement).value)} onChange={(e) => onSet(+(e.target as HTMLInputElement).value)} />
        <small>150%</small>
        <b>{v}%</b>
      </div>
    </div>
  );
}

function wxIcon(rain: number, prob: number, tmax: number) {
  if (rain >= 5 && prob >= 50) return '🌧️';
  if (rain >= 1) return '🌦️';
  if (tmax >= 28) return '☀️';
  return '⛅';
}

function Gauge({ pct }: { pct: number }) {
  const r = 27;
  const c = 2 * Math.PI * r;
  const v = Math.min(pct, 200) / 200;
  return (
    <div class="gauge">
      <svg width="64" height="64">
        <circle cx="32" cy="32" r={r} fill="none" stroke="var(--line)" stroke-width="7" />
        <circle cx="32" cy="32" r={r} fill="none" stroke="var(--accent)" stroke-width="7" stroke-linecap="round" stroke-dasharray={`${c * v} ${c}`} />
      </svg>
      <span>{pct}%</span>
    </div>
  );
}

export function Dashboard() {
  const { state, weather, zones, programs } = useStore();
  const [runZone, setRunZone] = useState<Zone | null>(null);
  const [mins, setMins] = useState(10);
  if (!state || !zones) return null;

  const run = state.running;
  const zone = zones.find((z) => z.id === run.zone);
  const prog = programs?.find((p) => p.id === run.program);
  const nextProg = programs?.find((p) => p.id === state.next_run?.program);
  const zs = state.zones.find((z) => z.id === run.zone);
  const active = run.phase !== 'idle';
  const stepTotal = prog?.steps.find((s) => s.zone === run.zone)?.duration ?? 0;
  const pct = zs && stepTotal ? Math.max(0, Math.min(100, 100 - (zs.remaining / (stepTotal * (weather?.factor ?? 100) / 100)) * 100)) : 0;

  const act = async (method: string, path: string, body?: unknown, msg?: string) => {
    try {
      await api(method, path, body);
      if (msg) toast(msg);
      refresh('state');
    } catch (e: any) {
      toast(e.message);
    }
  };

  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('Home')}</h1>
        <Seg
          value={state.mode === 'off' ? 'off' : 'auto'}
          options={[['auto', t('Auto')], ['off', t('Off')]]}
          onChange={(m) => act('POST', '/api/mode', { mode: m }, m === 'off' ? t('Controller switched off') : t('Automatic watering on'))}
        />
      </div>

      <InstallBanner />
      {state.mode === 'off' && <div class="banner warn">{t('⏸ The controller is off. Scheduled programs will not run.')}</div>}
      {state.season?.dormant && state.mode !== 'off' && (
        <div class="banner info">{t('❄ Winter shutdown: scheduled programs are paused{0}. Manual runs still work.', state.season.tmax7 !== undefined ? t(' (7-day high {0} °C)', state.season.tmax7) : '')}</div>
      )}
      {state.alert && (
        <div class="banner danger">
          <span>
            ⚠ {ALERT_TEXT[state.alert.type] ?? state.alert.type}
            {state.alert.zone ? t(' · zone {0}', state.alert.zone) : ''}
            {t(' · {0} l/min', state.alert.lpm)}
            {state.alert.lockout ? t('. Scheduled programs are paused.') : ''}
          </span>
          <button class="btn sm" onClick={() => act('POST', '/api/alerts/clear', undefined, t('Alert cleared'))}>{t('Clear')}</button>
        </div>
      )}
      {state.plan?.source === 'last_known' && (
        <div class="banner info">
          {state.plan.days_left > 0
            ? t('📡 No internet: watering from the last forecast ({0}), good for {1} more days.', relDay(isoLocal(state.plan.fetched)), state.plan.days_left)
            : t('📡 No internet: watering from the last forecast ({0}). It ends today.', relDay(isoLocal(state.plan.fetched)))}
        </div>
      )}
      {state.plan?.source === 'programmed' && weather?.enabled && state.plan.fetched > 0 && (
        <div class="banner warn">{t('📡 No forecast for today: programs run their programmed times.')}</div>
      )}
      {state.rain_delay_until && <div class="banner info">{t('☔ Rain delay until {0}.', relDay(state.rain_delay_until))}</div>}

      <div class="grid">
        <div class="card hero stack">
          {active ? (
            <>
              <div class="row">
                <div class="drop pulse">💧</div>
                <div style="flex:1">
                  <div class="label">{run.phase === 'soak' ? t('Soaking between cycles') : prog ? t('Running · {0}', prog.name) : t('Manual run')}</div>
                  <div class="zone-name">{run.phase === 'soak' ? t('Waiting') : t('Zone {0} · {1}', run.zone, zone?.name ?? '')}</div>
                </div>
              </div>
              <div class="spread" style="align-items:flex-end">
                <div>
                  <div class="big mono">{dur(run.remaining)}</div>
                  <div class="label">{t('left in this zone · {0} in total', dur(run.queue_remaining))}</div>
                </div>
              </div>
              <div class="progress">
                <i style={`width:${pct}%`} />
              </div>
              <div class="row">
                <button class="btn" onClick={() => act('POST', '/api/stop', undefined, t('Stopped'))}>
                  {t('■ Stop all')}
                </button>
                {state.master_on && <span class="label">{t('Master valve open')}</span>}
                {state.flow && <span class="label">{t('Flow {0} l/min', state.flow.lpm)}</span>}
              </div>
            </>
          ) : (
            <>
              <div class="row">
                <div class="drop">🌿</div>
                <div>
                  <div class="label">{t('Idle')}</div>
                  <div class="zone-name">{t('Nothing is watering')}</div>
                </div>
              </div>
              {state.next_run ? (
                <div>
                  <div class="label">{t('Next run')}</div>
                  <div class="big">{timeOf(state.next_run.at)}</div>
                  <div class="label">
                    {relDay(state.next_run.at.slice(0, 10))} · {nextProg?.name}
                  </div>
                </div>
              ) : (
                <div class="label">{t('No program scheduled in the next 14 days.')}</div>
              )}
            </>
          )}
          {state.last_skip && !active && (
            <div class="label">{t('Last skipped: {0}', SKIP_TEXT[state.last_skip.reason] ?? state.last_skip.reason)}</div>
          )}
        </div>

        <div class="card stack">
          <div class="spread">
            <h3>{t('Weather')}</h3>
            {weather?.valid && <small>{ago(weather.fetched)}</small>}
          </div>
          {state.sensors.temp !== undefined && (
            <div class="row">
              <small>{t('🌡 Garden now:')}</small>
              <b>{state.sensors.temp !== null ? `${state.sensors.temp.toFixed(1)} °C` : state.sensors.temp_error ? t('sensor not found') : '…'}</b>
            </div>
          )}
          {(state.probes ?? []).filter((p) => p.status !== 'off').map((p) => {
            const cfgZones = (zones ?? []).filter((z) => p.zones.includes(z.id)).map((z) => z.name).join(', ');
            return (
              <div class="row">
                <small>{t('🌱 Soil{0}:', cfgZones ? ` (${cfgZones})` : '')}</small>
                <b>{p.status === 'ok' ? `${p.pct} % · ${p.level === 'wet' ? t('wet, skipping') : p.level === 'dry' ? t('dry') : t('ok')}` : t('probe fault, using the forecast')}</b>
              </div>
            );
          })}
          {weather?.valid && weather.days ? (
            <>
              <div class="wx">
                {weather.days.map((d, i) => (
                  <div class={i === 1 ? 'today' : ''}>
                    <div class="d">{relDay(d.date)}</div>
                    <div class="i">{wxIcon(d.rain, d.rain_prob, d.tmax)}</div>
                    <div class="t">
                      {Math.round(d.tmax)}° <small>{Math.round(d.tmin)}°</small>
                    </div>
                    <div class="r">
                      {d.rain.toFixed(1)} mm{i > 0 ? ` · ${d.rain_prob}%` : ''}
                    </div>
                    <div class="e">ET₀ {d.et0.toFixed(1)} mm</div>
                  </div>
                ))}
              </div>
              <div class="factor">
                <Gauge pct={Math.round((weather.factor * (state.budget_pct ?? 100)) / 100)} />
                <div>
                  <div style="font-weight:600">{weather.skip ? t('Skipping: {0}', SKIP_TEXT[weather.skip] ?? weather.skip) : t('Watering adjusted to weather')}</div>
                  <small>
                    {t("Run times today are {0}% of the programmed time (percent mode). Water-balance programs use each zone's soil-water deficit.", Math.round((weather.factor * (state.budget_pct ?? 100)) / 100))}
                  </small>
                </div>
              </div>
            </>
          ) : (
            <div class="muted">{weather?.error || t('No forecast yet. Set the location in Settings.')}</div>
          )}
          {state.budget_pct !== undefined && (
            <Budget pct={state.budget_pct} onSet={(v) => act('POST', '/api/budget', { pct: v }, t('Water budget {0}%', v))} />
          )}
          <div class="row">
            <small>{t('Rain delay:')}</small>
            {[0, 1, 2, 3, 7].map((d) => (
              <button class="btn sm" onClick={() => act('POST', '/api/rain-delay', { days: d }, d ? t(d > 1 ? 'Rain delay {0} days' : 'Rain delay {0} day', d) : t('Rain delay cleared'))}>
                {d ? t('{0}d', d) : t('None')}
              </button>
            ))}
          </div>
        </div>
      </div>

      <div class="card">
        <div class="spread" style="margin-bottom:12px">
          <h3 style="margin:0">{t('Zones')}</h3>
          <small>{t('Tap a zone to run it manually')}</small>
        </div>
        <div class="tiles">
          {zones.map((z) => {
            const st = state.zones.find((x) => x.id === z.id);
            return (
              <button class={`tile ${st?.on ? 'on' : ''} ${z.enabled ? '' : 'off'}`} onClick={() => z.enabled && setRunZone(z)}>
                <div class="spread">
                  <span class="zbadge">{z.id}</span>
                  <span>{st?.on ? '💧' : ZONE_TYPES[z.type].icon}</span>
                </div>
                <div class="n" style="margin-top:8px">{z.name}</div>
                <div class="s">{st?.offline ? <span style="color:var(--danger)">{t('Extender offline')}</span> : st?.on ? t('{0} left', dur(st.remaining)) : z.enabled ? t('Soil deficit {0} mm', st?.deficit.toFixed(1) ?? '') : t('Disabled')}</div>
              </button>
            );
          })}
        </div>
      </div>

      {runZone && (
        <Modal
          title={t('Run {0}', runZone.name)}
          onClose={() => setRunZone(null)}
          actions={
            <>
              <button class="btn" onClick={() => setRunZone(null)}>
                {t('Cancel')}
              </button>
              <button
                class="btn primary"
                onClick={() => {
                  act('POST', `/api/zones/${runZone.id}/run`, { duration: mins * 60 }, t('{0} running for {1} min', runZone.name, mins));
                  setRunZone(null);
                }}
              >
                {t('▶ Start')}
              </button>
            </>
          }
        >
          <div class="stack">
            <div class="chips">
              {[2, 5, 10, 15, 20, 30].map((m) => (
                <button class={`chip ${mins === m ? 'on' : ''}`} onClick={() => setMins(m)}>
                  {t('{0} min', m)}
                </button>
              ))}
            </div>
            <label class="field">
              {t('Duration')}
              <Num value={mins} min={1} max={120} unit={t('minutes')} onChange={setMins} width={100} />
            </label>
            <small>{t('A manual run replaces whatever is running now. Weather rules do not apply.')}</small>
          </div>
        </Modal>
      )}
    </div>
  );
}
