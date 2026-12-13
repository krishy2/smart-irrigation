// Installer mode (ESP32): a PIN hides the wiring test and advanced setup from the client.
import { useEffect, useState } from 'preact/hooks';
import { api, loadInstaller, setInstaller, useStore } from '../api';
import { Setting, toast } from '../components';
import { t } from '../i18n';
import type { InstallerState } from '../types';
import { dur } from '../util';

const TEST_SECS = [10, 30, 60, 300];

function PinInput(p: { value: string; onInput: (v: string) => void; onEnter?: () => void; placeholder?: string }) {
  return (
    <input
      type="password"
      inputMode="numeric"
      autoComplete="off"
      maxLength={8}
      style="width:120px"
      placeholder={p.placeholder ?? 'PIN'}
      value={p.value}
      onInput={(e) => p.onInput((e.target as HTMLInputElement).value.replace(/\D/g, ''))}
      onKeyDown={(e) => e.key === 'Enter' && p.onEnter?.()}
    />
  );
}

function WiringTest({ inst }: { inst: InstallerState }) {
  const { info, zones, state } = useStore();
  const [secs, setSecs] = useState(30);
  const test = state ? state.test ?? null : inst.test ?? null;
  const watering = !!state && state.running.phase !== 'idle';
  const n = inst.outputs ?? info?.outputs ?? 0;
  const outs: { output: number; label: string; online?: boolean }[] = Array.from({ length: n }, (_, i) => ({ output: i, label: t('Output {0}', i + 1) }));
  for (const o of info?.ext_outputs ?? []) outs.push(o);

  const run = async (output: number, seconds: number) => {
    try {
      setInstaller(await api<InstallerState>('POST', '/api/installer/test', { output, seconds }));
    } catch (e: any) {
      toast(e.message);
    }
  };
  const usedBy = (o: number) => {
    const zs = zones?.filter((z) => z.output === o) ?? [];
    if (o === inst.master_output) return t('Master valve / pump');
    return zs.length ? zs.map((z) => `${z.id} ${z.name}`).join(', ') : t('Not used by a zone');
  };

  return (
    <div class="card">
      <h3>{t('Zone wiring test')}</h3>
      <p class="muted" style="margin-top:0">
        {t('Switches one output directly, so you can check each valve and its wiring. The master valve / pump opens with it. One output at a time.')}
      </p>
      <Setting k={t('Test time')}>
        <select value={secs} onChange={(e) => setSecs(+(e.target as HTMLSelectElement).value)}>
          {TEST_SECS.map((s) => <option value={s}>{dur(s)}</option>)}
        </select>
      </Setting>
      {watering && <div class="err">{t('Watering is running: stop it before testing.')}</div>}
      {outs.map((o) => {
        const on = test?.output === o.output;
        return (
          <Setting k={o.label} d={`${usedBy(o.output)}${o.online === false ? t(' (offline)') : ''}`}>
            {on ? (
              <span class="row" style="flex-wrap:nowrap">
                <span class="pill green">💧 {dur(test!.remaining)}</span>
                <button class="btn sm danger" onClick={() => run(o.output, 0)}>{t('Stop')}</button>
              </span>
            ) : (
              <button class="btn sm" disabled={watering || o.online === false} onClick={() => run(o.output, secs)}>{t('Test')}</button>
            )}
          </Setting>
        );
      })}
    </div>
  );
}

export function Installer() {
  const { installer: inst, info } = useStore();
  const [pin, setPin] = useState('');
  const [newPin, setNewPin] = useState('');
  useEffect(() => {
    loadInstaller();
  }, []);
  if (!inst || !info) return null;

  const call = async (method: string, path: string, body?: unknown, ok?: string) => {
    try {
      setInstaller(await api<InstallerState>(method, path, body));
      setPin('');
      setNewPin('');
      if (ok) toast(ok);
    } catch (e: any) {
      toast(e.message);
    }
  };
  const unlock = () => pin.length >= 4 && call('POST', '/api/installer/unlock', { pin });
  const open = !inst.pin_set || inst.unlocked;

  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('Installer')}</h1>
        {inst.pin_set && inst.unlocked && <button class="btn" onClick={() => call('POST', '/api/installer/lock', undefined, t('Locked'))}>🔒 {t('Lock')}</button>}
      </div>

      {!open && (
        <div class="card">
          <h3>{t('Installer PIN')}</h3>
          <p class="muted" style="margin-top:0">{t('The wiring test and advanced setup are for the installer.')}</p>
          <div class="row">
            <PinInput value={pin} onInput={setPin} onEnter={unlock} />
            <button class="btn primary" disabled={pin.length < 4} onClick={unlock}>{t('Unlock')}</button>
          </div>
        </div>
      )}

      {open && (
        <div class="grid">
          <div class="card">
            <h3>{t('Installer PIN')}</h3>
            <p class="muted" style="margin-top:0">
              {inst.pin_set
                ? t('Unlocked for {0}. The client sees only the simple controls while it is locked.', dur(inst.expires_in))
                : t('Set a PIN to hide the wiring test and advanced setup (outputs, master valve, MQTT, integrations, zone extenders, firmware) from the client. The client keeps the simple controls.')}
            </p>
            <Setting k={inst.pin_set ? t('Change PIN') : t('Set PIN')} d={t('4 to 8 digits')}>
              <span class="row" style="flex-wrap:nowrap">
                <PinInput value={newPin} onInput={setNewPin} placeholder={t('New PIN')} />
                <button class="btn sm" disabled={newPin.length < 4} onClick={() => call('PUT', '/api/installer/pin', { pin: newPin }, t('PIN saved'))}>{t('Set')}</button>
              </span>
            </Setting>
            {inst.pin_set && (
              <Setting k={t('Remove PIN')} d={t('Everything is shown to everyone with the password')}>
                <button class="btn sm danger" onClick={() => confirm(t('Remove the installer PIN?')) && call('PUT', '/api/installer/pin', { pin: '' }, t('PIN removed'))}>{t('Remove')}</button>
              </Setting>
            )}
            <Setting k={t('Forgot the PIN?')} d={t('A factory reset (hold the button 30 s) clears it, with all settings.')}><span /></Setting>
          </div>
          <WiringTest inst={inst} />
        </div>
      )}
    </div>
  );
}
