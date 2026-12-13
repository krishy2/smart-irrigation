import { useEffect, useState } from 'preact/hooks';
import { api, useStore } from '../api';
import { Num, SignalBars } from '../components';
import { LANGS, lang, setLang, t, type Lang } from '../i18n';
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
  const [role, setRole] = useState<'controller' | 'extender'>('controller');
  const [host, setHost] = useState('');
  const [code, setCode] = useState('');

  useEffect(() => {
    api<Net[]>('GET', '/api/wifi/scan').then((n) => {
      setNets(n);
      if (new URLSearchParams(location.search).get('step')) setSsid(n[0]?.ssid ?? '');
    });
  }, []);
  useEffect(() => {
    if (zones && !zs.length) setZs(zones.map((z) => ({ id: z.id, name: z.name, type: z.type })));
  }, [zones]);

  const names = role === 'extender' ? ['Welcome', 'Wi-Fi', 'Master', 'Password'] : ['Welcome', 'Wi-Fi', 'Location', 'Zones', 'Password'];
  const steps = names.map((x) => t(x === 'Master' ? 'Master|controller' : x));
  const cur = names[step] ?? 'Password';
  const next = () => { setErr(''); setStep(step + 1); };
  const finish = async () => {
    if (pw.length < 8) return setErr(t('Use at least 8 characters.'));
    if (pw !== pw2) return setErr(t('Passwords do not match.'));
    try {
      await api('POST', '/api/setup', role === 'extender'
        ? { wifi_ssid: ssid, wifi_pass: wpass, admin_password: pw, role, link_host: host, link_code: code, weather_enabled: false }
        : {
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
        <h2>{t('All set')}</h2>
        {info?.network.hostname ? <>
          <p class="muted">{t('The controller is restarting and joining {0}. Reconnect your phone to that network, then open this address:', ssid)}</p>
          <p><a href={`http://${info.network.hostname}.local/`}><b>{info.network.hostname}.local</b></a></p>
          <p class="muted"><small>{t('If it does not open, use the IP address from your router or the display.')}</small></p>
        </> : <p class="muted">{t("The controller is restarting and joining {0}. Reconnect your phone to that network, then open the address shown on the controller's display.", ssid)}</p>}
      </div>
    );
  } else if (step === 0) {
    body = (
      <div class="stack" style="text-align:center">
        <div style="font-size:44px">💧</div>
        <h2>{t('Set up your Evapo controller')}</h2>
        <p class="muted">{t('Takes about two minutes: connect to Wi-Fi, set the location for the weather forecast, name your zones and choose a password.')}</p>
        <small>{t('{0} · {1} outputs · firmware {2}', info?.board ?? '', info?.outputs ?? 0, info?.fw ?? '')}</small>
        <div class="chips" style="justify-content:center">
          {LANGS.map(([v, l]) => <button class={`chip ${lang === v ? 'on' : ''}`} onClick={() => setLang(v as Lang)}>{l}</button>)}
        </div>
        <button class="btn primary" onClick={() => { setRole('controller'); next(); }}>{t('Start')}</button>
        {info?.caps?.link && <button class="btn ghost sm" onClick={() => { setRole('extender'); next(); }}>{t('Set up as a zone extender of another Evapo')}</button>}
      </div>
    );
  } else if (cur === 'Master') {
    body = (
      <div class="stack">
        <h2>{t('Connect to the master')}</h2>
        <p class="muted" style="margin:0">{t('On the master controller open Settings → Zone extenders, turn on "Accept zone extenders" and copy its address and pairing code.')}</p>
        <label class="field">{t('Master address')}<input type="text" value={host} placeholder="192.168.1.20" onInput={(e) => setHost((e.target as HTMLInputElement).value.trim())} /></label>
        <label class="field">{t('Pairing code')}<input type="text" value={code} placeholder="ABCD-EFGH" onInput={(e) => setCode((e.target as HTMLInputElement).value)} /></label>
        <button class="btn primary" disabled={!host || code.replace(/[-\s]/g, '').length < 6} onClick={next}>{t('Next')}</button>
      </div>
    );
  } else if (cur === 'Wi-Fi') {
    body = (
      <div class="stack">
        <h2>{t('Choose your Wi-Fi')}</h2>
        <div class="card flush list netlist">
          {nets === null && <div class="item muted">{t('Scanning…')}</div>}
          {nets?.map((n) => (
            <div class={`item clickable ${ssid === n.ssid ? 'sel' : ''}`} onClick={() => setSsid(n.ssid)}>
              <div class="grow"><div class="title">{n.ssid}</div></div>
              {n.secure && <small>🔒</small>}
              <SignalBars rssi={n.rssi} />
            </div>
          ))}
        </div>
        <label class="field">{t('Network name')}<input type="text" value={ssid} onInput={(e) => setSsid((e.target as HTMLInputElement).value)} /></label>
        <label class="field">{t('Password')}<input type="password" value={wpass} onInput={(e) => setWpass((e.target as HTMLInputElement).value)} /></label>
        <button class="btn primary" disabled={!ssid} onClick={next}>{t('Next')}</button>
      </div>
    );
  } else if (cur === 'Location') {
    body = (
      <div class="stack">
        <h2>{t('Where is the garden?')}</h2>
        <p class="muted" style="margin:0">{t('Used for the local weather forecast and sunrise/sunset start times. Nothing else leaves the device.')}</p>
        <button class="btn" onClick={() => navigator.geolocation?.getCurrentPosition((p) => { setLat(+p.coords.latitude.toFixed(4)); setLon(+p.coords.longitude.toFixed(4)); }, () => setErr(t('Location not available; enter it below.')))}>{t('⌖ Use my location')}</button>
        <div class="fields">
          <label class="field">{t('Latitude')}<Num value={lat} step={0.0001} onChange={setLat} /></label>
          <label class="field">{t('Longitude')}<Num value={lon} step={0.0001} onChange={setLon} /></label>
        </div>
        <button class="btn primary" onClick={next}>{lat || lon ? t('Next') : t('Skip for now')}</button>
      </div>
    );
  } else if (cur === 'Zones') {
    body = (
      <div class="stack">
        <h2>{t('Name your zones')}</h2>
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
        <button class="btn primary" onClick={next}>{t('Next')}</button>
      </div>
    );
  } else {
    body = (
      <div class="stack">
        <h2>{t('Choose an admin password')}</h2>
        <p class="muted" style="margin:0">{t('Needed to change settings from any phone, tablet or Control4 screen.')}</p>
        <label class="field">{t('Password')}<input type="password" value={pw} onInput={(e) => setPw((e.target as HTMLInputElement).value)} /></label>
        <label class="field">{t('Repeat')}<input type="password" value={pw2} onInput={(e) => setPw2((e.target as HTMLInputElement).value)} /></label>
        <button class="btn primary" onClick={finish}>{t('Finish setup')}</button>
      </div>
    );
  }

  return (
    <div class="center">
      <div class="wizard">
        {!done && step > 0 && (
          <div class="spread">
            <button class="btn ghost sm" onClick={() => setStep(step - 1)}>{t('‹ Back')}</button>
            <small>{t('Step {0} of {1}', step, steps.length - 1)}</small>
          </div>
        )}
        <div class="dots">{steps.map((_, i) => <i class={i === step ? 'on' : ''} />)}</div>
        <div class="card">{body}{err && <div class="err" style="margin-top:10px">{err}</div>}</div>
      </div>
    </div>
  );
}
