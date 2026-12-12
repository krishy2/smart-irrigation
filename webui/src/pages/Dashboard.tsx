import { useState } from 'preact/hooks';
import { api, refresh, useStore } from '../api';
import { Modal, Num, Seg, toast } from '../components';
import type { Zone } from '../types';
import { SKIP_TEXT, ZONE_TYPES, dur, relDay, timeOf } from '../util';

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
        <h1>Home</h1>
        <Seg
          value={state.mode === 'off' ? 'off' : 'auto'}
          options={[['auto', 'Auto'], ['off', 'Off']]}
          onChange={(m) => act('POST', '/api/mode', { mode: m }, m === 'off' ? 'Controller switched off' : 'Automatic watering on')}
        />
      </div>

      {state.mode === 'off' && <div class="banner warn">⏸ The controller is off. Scheduled programs will not run.</div>}
      {state.season?.dormant && state.mode !== 'off' && (
        <div class="banner info">❄ Winter shutdown: scheduled programs are paused{state.season.tmax7 !== undefined ? ` (7-day high ${state.season.tmax7} °C)` : ''}. Manual runs still work.</div>
      )}
      {state.rain_delay_until && <div class="banner info">☔ Rain delay until {relDay(state.rain_delay_until)}.</div>}

      <div class="grid">
        <div class="card hero stack">
          {active ? (
            <>
              <div class="row">
                <div class="drop pulse">💧</div>
                <div style="flex:1">
                  <div class="label">{run.phase === 'soak' ? 'Soaking between cycles' : prog ? `Running · ${prog.name}` : 'Manual run'}</div>
                  <div class="zone-name">{run.phase === 'soak' ? 'Waiting' : `Zone ${run.zone} · ${zone?.name}`}</div>
                </div>
              </div>
              <div class="spread" style="align-items:flex-end">
                <div>
                  <div class="big mono">{dur(run.remaining)}</div>
                  <div class="label">left in this zone · {dur(run.queue_remaining)} in total</div>
                </div>
              </div>
              <div class="progress">
                <i style={`width:${pct}%`} />
              </div>
              <div class="row">
                <button class="btn" onClick={() => act('POST', '/api/stop', undefined, 'Stopped')}>
                  ■ Stop all
                </button>
                {state.master_on && <span class="label">Master valve open</span>}
              </div>
            </>
          ) : (
            <>
              <div class="row">
                <div class="drop">🌿</div>
                <div>
                  <div class="label">Idle</div>
                  <div class="zone-name">Nothing is watering</div>
                </div>
              </div>
              {state.next_run ? (
                <div>
                  <div class="label">Next run</div>
                  <div class="big">{timeOf(state.next_run.at)}</div>
                  <div class="label">
                    {relDay(state.next_run.at.slice(0, 10))} · {nextProg?.name}
                  </div>
                </div>
              ) : (
                <div class="label">No program scheduled in the next 14 days.</div>
              )}
            </>
          )}
          {state.last_skip && !active && (
            <div class="label">Last skipped: {SKIP_TEXT[state.last_skip.reason] ?? state.last_skip.reason}</div>
          )}
        </div>

        <div class="card stack">
          <div class="spread">
            <h3>Weather</h3>
            {weather?.valid && <small>Open-Meteo · {Math.round((Date.now() / 1000 - weather.fetched) / 60)} min ago</small>}
          </div>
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
                <Gauge pct={weather.factor} />
                <div>
                  <div style="font-weight:600">{weather.skip ? `Skipping: ${SKIP_TEXT[weather.skip] ?? weather.skip}` : 'Watering adjusted to weather'}</div>
                  <small>
                    Run times today are {weather.factor}% of the programmed time (percent mode). Water-balance programs use each zone's soil-water deficit.
                  </small>
                </div>
              </div>
            </>
          ) : (
            <div class="muted">{weather?.error || 'No forecast yet. Set the location in Settings.'}</div>
          )}
          <div class="row">
            <small>Rain delay:</small>
            {[0, 1, 2, 3, 7].map((d) => (
              <button class="btn sm" onClick={() => act('POST', '/api/rain-delay', { days: d }, d ? `Rain delay ${d} day${d > 1 ? 's' : ''}` : 'Rain delay cleared')}>
                {d ? `${d}d` : 'None'}
              </button>
            ))}
          </div>
        </div>
      </div>

      <div class="card">
        <div class="spread" style="margin-bottom:12px">
          <h3 style="margin:0">Zones</h3>
          <small>Tap a zone to run it manually</small>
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
                <div class="s">{st?.on ? `${dur(st.remaining)} left` : z.enabled ? `Soil deficit ${st?.deficit.toFixed(1)} mm` : 'Disabled'}</div>
              </button>
            );
          })}
        </div>
      </div>

      {runZone && (
        <Modal
          title={`Run ${runZone.name}`}
          onClose={() => setRunZone(null)}
          actions={
            <>
              <button class="btn" onClick={() => setRunZone(null)}>
                Cancel
              </button>
              <button
                class="btn primary"
                onClick={() => {
                  act('POST', `/api/zones/${runZone.id}/run`, { duration: mins * 60 }, `${runZone.name} running for ${mins} min`);
                  setRunZone(null);
                }}
              >
                ▶ Start
              </button>
            </>
          }
        >
          <div class="stack">
            <div class="chips">
              {[2, 5, 10, 15, 20, 30].map((m) => (
                <button class={`chip ${mins === m ? 'on' : ''}`} onClick={() => setMins(m)}>
                  {m} min
                </button>
              ))}
            </div>
            <label class="field">
              Duration
              <Num value={mins} min={1} max={120} unit="minutes" onChange={setMins} width={100} />
            </label>
            <small>A manual run replaces whatever is running now. Weather rules do not apply.</small>
          </div>
        </Modal>
      )}
    </div>
  );
}
