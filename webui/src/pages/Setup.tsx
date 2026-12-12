import { useEffect, useState } from 'preact/hooks';
import { api, useStore } from '../api';
import { Num, SignalBars } from '../components';
import type { Zone } from '../types';
import { ZONE_TYPES } from '../util';

interface Net { ssid: string; rssi: number; secure: boolean }

export function Setup() {
  const { info, zones } = useStore();
  const [step, setStep] = useState(new URLSearchParams(location.search).get('step') ? +new URLSearchParams(location.search).get('step')! : 0);
  const [nets, setNets] = useState<Net[] | null>(null);
  const [ssid, setSsid] = useState('');
  const [wpass, setWpass] = useState('');
  const [lat, setLat] = useState(0);
  const [lon, setLon] = useState(0);
  const [zs, setZs] = useState<Pick<Zone, 'id' | 'name' | 'type'>[]>([]);
  const [pw, setPw] = useState('');
  const [pw2, setPw2] = useState('');
  const [err, setErr] = useState('');
  const [done, setDone] = useState(false);

  useEffect(() => {
    api<Net[]>('GET', '/api/wifi/scan').then((n) => {
      setNets(n);
      if (new URLSearchParams(location.search).get('step')) setSsid(n[0]?.ssid ?? '');
    });
  }, []);
  useEffect(() => {
    if (zones && !zs.length) setZs(zones.map((z) => ({ id: z.id, name: z.name, type: z.type })));
  }, [zones]);

  const steps = ['Welcome', 'Wi-Fi', 'Location', 'Zones', 'Password'];
  const next = () => { setErr(''); setStep(step + 1); };
  const finish = async () => {
    if (pw.length < 8) return setErr('Use at least 8 characters.');
    if (pw !== pw2) return setErr('Passwords do not match.');
    try {
      await api('POST', '/api/setup', {
        wifi_ssid: ssid, wifi_pass: wpass, admin_password: pw, lat, lon, weather_enabled: lat !== 0 || lon !== 0,
        utc_offset: -new Date().getTimezoneOffset() * 60, tz_name: Intl.DateTimeFormat().resolvedOptions().timeZone,
        zones: zs.map((z) => ({ id: z.id, name: z.name, type: z.type })),
      });
      setDone(true);
    } catch (e: any) {
      setErr(e.message);
    }
  };

  let body;
  if (done) {
    body = (
      <div class="stack" style="text-align:center">
        <div style="font-size:44px">✅</div>
        <h2>All set</h2>
        <p class="muted">The controller is restarting and joining <b>{ssid}</b>. Reconnect your phone to that network, then open the address shown on the controller's display.</p>
      </div>
    );
  } else if (step === 0) {
    body = (
      <div class="stack" style="text-align:center">
        <div style="font-size:44px">💧</div>
        <h2>Set up your irrigation controller</h2>
        <p class="muted">Takes about two minutes: connect to Wi-Fi, set the location for the weather forecast, name your zones and choose a password.</p>
        <small>{info?.board} · {info?.outputs} outputs · firmware {info?.fw}</small>
        <button class="btn primary" onClick={next}>Start</button>
      </div>
    );
  } else if (step === 1) {
    body = (
      <div class="stack">
        <h2>Choose your Wi-Fi</h2>
        <div class="card flush list netlist">
          {nets === null && <div class="item muted">Scanning…</div>}
          {nets?.map((n) => (
            <div class={`item clickable ${ssid === n.ssid ? 'sel' : ''}`} onClick={() => setSsid(n.ssid)}>
              <div class="grow"><div class="title">{n.ssid}</div></div>
              {n.secure && <small>🔒</small>}
              <SignalBars rssi={n.rssi} />
            </div>
          ))}
        </div>
        <label class="field">Network name<input type="text" value={ssid} onInput={(e) => setSsid((e.target as HTMLInputElement).value)} /></label>
        <label class="field">Password<input type="password" value={wpass} onInput={(e) => setWpass((e.target as HTMLInputElement).value)} /></label>
        <button class="btn primary" disabled={!ssid} onClick={next}>Next</button>
      </div>
    );
  } else if (step === 2) {
    body = (
      <div class="stack">
        <h2>Where is the garden?</h2>
        <p class="muted" style="margin:0">Used for the local weather forecast and sunrise/sunset start times. Nothing else leaves the device.</p>
        <button class="btn" onClick={() => navigator.geolocation?.getCurrentPosition((p) => { setLat(+p.coords.latitude.toFixed(4)); setLon(+p.coords.longitude.toFixed(4)); }, () => setErr('Location not available; enter it below.'))}>⌖ Use my location</button>
        <div class="fields">
          <label class="field">Latitude<Num value={lat} step={0.0001} onChange={setLat} /></label>
          <label class="field">Longitude<Num value={lon} step={0.0001} onChange={setLon} /></label>
        </div>
        <button class="btn primary" onClick={next}>{lat || lon ? 'Next' : 'Skip for now'}</button>
      </div>
    );
  } else if (step === 3) {
    body = (
      <div class="stack">
        <h2>Name your zones</h2>
        <div class="stack" style="gap:8px">
          {zs.map((z, i) => (
            <div class="row" style="flex-wrap:nowrap">
              <span class="zbadge">{z.id}</span>
              <input type="text" value={z.name} onInput={(e) => setZs(zs.map((x, j) => (j === i ? { ...x, name: (e.target as HTMLInputElement).value } : x)))} />
              <select style="width:130px" value={z.type} onChange={(e) => setZs(zs.map((x, j) => (j === i ? { ...x, type: (e.target as HTMLSelectElement).value as Zone['type'] } : x)))}>
                {Object.entries(ZONE_TYPES).map(([k, v]) => <option value={k}>{v.icon} {v.label}</option>)}
              </select>
            </div>
          ))}
        </div>
        <button class="btn primary" onClick={next}>Next</button>
      </div>
    );
  } else {
    body = (
      <div class="stack">
        <h2>Choose an admin password</h2>
        <p class="muted" style="margin:0">Needed to change settings from any phone, tablet or Control4 screen.</p>
        <label class="field">Password<input type="password" value={pw} onInput={(e) => setPw((e.target as HTMLInputElement).value)} /></label>
        <label class="field">Repeat<input type="password" value={pw2} onInput={(e) => setPw2((e.target as HTMLInputElement).value)} /></label>
        <button class="btn primary" onClick={finish}>Finish setup</button>
      </div>
    );
  }

  return (
    <div class="center">
      <div class="wizard">
        {!done && step > 0 && (
          <div class="spread">
            <button class="btn ghost sm" onClick={() => setStep(step - 1)}>‹ Back</button>
            <small>Step {step} of {steps.length - 1}</small>
          </div>
        )}
        <div class="dots">{steps.map((_, i) => <i class={i === step ? 'on' : ''} />)}</div>
        <div class="card">{body}{err && <div class="err" style="margin-top:10px">{err}</div>}</div>
      </div>
    </div>
  );
}
