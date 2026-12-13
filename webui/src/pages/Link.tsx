// Master / zone extender link and Wi-Fi repeater (docs/LINK.md). ESP32 only (info.caps.link / caps.repeater).
import { useEffect, useState } from 'preact/hooks';
import { api, refresh, useStore } from '../api';
import { Setting, SignalBars, Toggle, toast } from '../components';
import { t } from '../i18n';
import type { Extender, LinkStatus, Settings } from '../types';

export const fmtCode = (c: string) => (c.length === 8 ? `${c.slice(0, 4)}-${c.slice(4)}` : c);

/** Polls GET /api/link while mounted. */
export function useLink(ms = 3000): [LinkStatus | null, (l: LinkStatus) => void] {
  const [l, setL] = useState<LinkStatus | null>(null);
  useEffect(() => {
    let alive = true;
    const tick = () => api<LinkStatus>('GET', '/api/link').then((x) => alive && setL(x)).catch(() => {});
    tick();
    const h = setInterval(tick, ms);
    return () => { alive = false; clearInterval(h); };
  }, []);
  return [l, setL];
}

function Outputs({ n, mask }: { n: number; mask: number }) {
  return (
    <span class="row" style="gap:4px;flex-wrap:wrap">
      {Array.from({ length: n }, (_, i) => (
        <span class={`zbadge ${(mask >> i) & 1 ? 'on' : ''}`} style={(mask >> i) & 1 ? 'background:var(--accent);color:#fff' : 'opacity:.55'}>{i + 1}</span>
      ))}
    </span>
  );
}

/** Home page of a unit in zone extender role. */
export function ExtenderHome() {
  const { info } = useStore();
  const [l] = useLink(2000);
  const x = l?.role === 'extender' ? l : null;
  return (
    <div class="stack">
      <div class="page-head"><h1>{t('Zone extender')}</h1></div>
      <div class="card">
        <p class="muted" style="margin-top:0">{t('This unit adds its outputs as zones to a master controller. Schedules, programs and weather are on the master.')}</p>
        <Setting k={t('Master|controller')} d={x?.host || t('Not set: enter it in Settings')}>
          {!x ? '…' : x.connected ? <span class="pill green">{t('Connected')}</span> : <span class="pill red">{t('Not connected')}</span>}
        </Setting>
        {x?.fault === 'refused' && <div class="err">{t('The master refused this unit: check the pairing code, and that the master accepts zone extenders and has a free slot.')}</div>}
        {x?.fault?.startsWith('max_on') && <div class="err">{t('An output was switched off by the safety limit (on longer than the max run per zone).')}</div>}
        <Setting k={t('Outputs')} d={x?.failsafe ? t('All off: no command from the master for {0} s', 10) : t('Switched by the master')}>
          {x && <Outputs n={x.outputs} mask={x.mask} />}
        </Setting>
        <Setting k={t('Wi-Fi')} d={info?.network.ip}><span class="row">{info?.network.ssid} <SignalBars rssi={info?.network.rssi ?? -100} /></span></Setting>
        <Setting k={t('Unit ID')} d={t('Shown on the master')}><small>{x?.id}</small></Setting>
      </div>
    </div>
  );
}

/** Settings cards: unit role, zone extenders (controller), Wi-Fi repeater. */
export function LinkSettings({ s, set }: { s: Settings; set: (x: Partial<Settings>) => void }) {
  const { info } = useStore();
  const [l, setL] = useLink();
  const [code, setCode] = useState('');
  const [repPass, setRepPass] = useState('');
  if (!info) return null;
  const isExt = (s.role ?? 'controller') === 'extender';
  const ctl = l?.role === 'controller' ? l : null;

  const newCode = async () => {
    if (ctl?.extenders.length && !confirm(t('Paired extenders keep the old code and will be refused until you enter the new one on each. Continue?'))) return;
    setL(await api('POST', '/api/link/code'));
  };
  const rename = async (x: Extender) => {
    const name = prompt(t('Name for this extender'), x.name);
    if (!name) return;
    setL(await api('PUT', `/api/link/${x.slot}`, { name }));
    refresh('zones', 'info');
  };
  const remove = async (x: Extender) => {
    if (!confirm(t('Remove {0}? Its {1} zones and their program steps are deleted.', x.name, x.zones.length))) return;
    try {
      setL(await api('DELETE', `/api/link/${x.slot}`));
      refresh('zones', 'programs', 'info');
      toast(t('Extender removed'));
    } catch (e: any) {
      toast(e.message);
    }
  };

  return (
    <>
      {info.caps?.link && (
        <div class="card">
          <h3>{t('Unit role')}</h3>
          <Setting k={t('This unit is')} d={isExt ? t('Only switches its outputs for a master controller') : t('Runs the schedule; can use zone extenders')}>
            <select value={s.role ?? 'controller'} onChange={(e) => set({ role: (e.target as HTMLSelectElement).value as any })}>
              <option value="controller">{t('Controller (master)')}</option>
              <option value="extender">{t('Zone extender')}</option>
            </select>
          </Setting>
          {isExt && (
            <div class="fields" style="margin:8px 0">
              <label class="field">{t('Master address')}<input type="text" value={s.link_host ?? ''} placeholder="192.168.1.20" onInput={(e) => set({ link_host: (e.target as HTMLInputElement).value.trim() })} /></label>
              <label class="field">{t('Pairing code')}<input type="text" value={code} placeholder={s.link_code_set ? t('••••••• (unchanged)') : 'ABCD-EFGH'} onInput={(e) => { const v = (e.target as HTMLInputElement).value; setCode(v); set({ link_code: v }); }} /></label>
            </div>
          )}
          {(s.role ?? 'controller') !== (info.role ?? 'controller') && <small class="muted">{t('Saving restarts the unit in the new role.')}</small>}
        </div>
      )}

      {info.caps?.link && !isExt && (info.role ?? 'controller') === 'controller' && (
        <div class="card">
          <h3>{t('Zone extenders')}</h3>
          <Setting k={t('Accept zone extenders')} d={t('Other Evapo units add their outputs as zones here')}>
            <Toggle checked={!!s.link_enabled} onChange={(v) => set({ link_enabled: v })} />
          </Setting>
          {s.link_enabled && ctl && (
            <>
              <Setting k={t('Master address')} d={t('Enter on each extender (Settings → Unit role)')}><b>{ctl.ip || '—'}</b></Setting>
              <Setting k={t('Pairing code')} d={t('Port {0}, MQTT', ctl.port)}>
                <span class="row" style="flex-wrap:nowrap"><b style="font-family:monospace;letter-spacing:1px">{fmtCode(ctl.code)}</b><button class="btn sm" onClick={newCode}>{t('New')}</button></span>
              </Setting>
              {!ctl.listening && <small class="muted">{t('Starts after Save.')}</small>}
            </>
          )}
          {ctl?.extenders.map((x) => (
            <div class="setting">
              <div>
                <div class="k">{x.name} {x.online ? <span class="pill green">{t('online')}</span> : <span class="pill red">{t('offline')}</span>}</div>
                <div class="d">
                  {x.outputs ? t('{0} outputs · zones {1}', x.outputs, x.zones.join(', ') || '—') : t('Waiting for the first connection')}
                  {x.online && x.ip ? ` · ${x.ip}` : ''}{x.fw ? ` · ${x.fw}` : ''}
                  {x.fault ? ` · ${x.fault}` : ''}
                </div>
                {x.online && x.outputs > 0 && <div style="margin-top:4px"><Outputs n={x.outputs} mask={x.mask} /></div>}
              </div>
              <span class="row" style="flex-wrap:nowrap">
                {x.online && <SignalBars rssi={x.rssi} />}
                <button class="btn sm" onClick={() => rename(x)}>{t('Rename')}</button>
                <button class="btn sm danger" onClick={() => remove(x)}>{t('Remove')}</button>
              </span>
            </div>
          ))}
          {ctl && s.link_enabled && !ctl.extenders.length && <small class="muted">{t('No extenders yet. Up to {0}; each one adds its outputs as new zones.', ctl.slots)}</small>}
        </div>
      )}

      {info.caps?.repeater && (
        <div class="card">
          <h3>{t('Wi-Fi repeater')}</h3>
          <Setting k={t('Enabled')} d={info.network.repeater ? t('On · {0} devices connected', info.network.repeater_clients ?? 0) : t('Off by default')}>
            <Toggle checked={!!s.rep_enabled} onChange={(v) => set({ rep_enabled: v })} />
          </Setting>
          {s.rep_enabled && (
            <div class="fields" style="margin:8px 0">
              <label class="field">{t('Network name')}<input type="text" maxLength={32} value={s.rep_ssid ?? ''} onInput={(e) => set({ rep_ssid: (e.target as HTMLInputElement).value })} /></label>
              <label class="field">{t('Password')}<input type="password" value={repPass} placeholder={s.rep_pass_set ? t('••••••• (unchanged)') : t('At least 8 characters')} onInput={(e) => { const v = (e.target as HTMLInputElement).value; setRepPass(v); set({ rep_pass: v }); }} /></label>
            </div>
          )}
          <small class="muted">{t('A separate network that is routed (NAT) to your home Wi-Fi, for a sensor, camera or a zone extender out of range. One radio shares the channel: expect a few Mbit/s. Devices on it cannot be reached from the home network.')}</small>
          {s.rep_enabled && !s.rep_pass_set && repPass.length < 8 && <div class="err">{t('Set a password of at least 8 characters.')}</div>}
        </div>
      )}
    </>
  );
}
