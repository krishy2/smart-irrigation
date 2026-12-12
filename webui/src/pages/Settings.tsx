import { useEffect, useState } from 'preact/hooks';
import { api, refresh, useStore } from '../api';
import { Modal, Num, Setting, SignalBars, Toggle, toast } from '../components';
import type { Settings } from '../types';
import { dur } from '../util';

export function SettingsPage() {
  const { info } = useStore();
  const [s, setS] = useState<Settings | null>(null);
  const [dirty, setDirty] = useState<Partial<Settings>>({});
  const [newToken, setNewToken] = useState<string | null>(null);
  const [pw, setPw] = useState('');
  const [mqttPass, setMqttPass] = useState('');
  useEffect(() => {
    api<Settings>('GET', '/api/settings').then(setS);
  }, []);
  if (!s || !info) return null;

  const set = (x: Partial<Settings>) => {
    setS({ ...s, ...x });
    setDirty({ ...dirty, ...x });
  };
  const irr = s.irrigation;
  const setIrr = (x: Partial<Settings['irrigation']>) => set({ irrigation: { ...irr, ...x } });
  const setSkip = (x: Partial<Settings['irrigation']['skip']>) => setIrr({ skip: { ...irr.skip, ...x } });
  const dm = irr.dormancy;
  const setDm = (x: Partial<Settings['irrigation']['dormancy']>) => setIrr({ dormancy: { ...dm, ...x } });

  const save = async () => {
    try {
      const body: any = { ...dirty };
      if (mqttPass) body.mqtt_pass = mqttPass;
      const r = await api<Settings>('PUT', '/api/settings', body);
      setS(r);
      setDirty({});
      setMqttPass('');
      refresh('info', 'weather');
      toast('Settings saved');
    } catch (e: any) {
      toast(e.message);
    }
  };
  const locate = () =>
    navigator.geolocation?.getCurrentPosition(
      (p) => set({ lat: +p.coords.latitude.toFixed(4), lon: +p.coords.longitude.toFixed(4) }),
      () => toast('Location not available'),
    );
  const addToken = async () => {
    const name = prompt('Name for this integration (e.g. Control4)');
    if (!name) return;
    const r = await api('POST', '/api/tokens', { name, scope: 1 });
    setNewToken(r.token);
    setS(await api('GET', '/api/settings'));
  };
  const delToken = async (id: number) => {
    await api('DELETE', `/api/tokens/${id}`);
    setS(await api('GET', '/api/settings'));
  };
  const ota = async (f: File) => {
    toast('Uploading firmware…');
    try {
      if (info?.caps?.ota_two_step) {
        // Sonoff/ESP8266: multipart upload; images larger than the free space need the minimal image first.
        const fd = new FormData();
        fd.append('fw', f, f.name);
        const res = await fetch('/api/ota', { method: 'POST', body: fd, credentials: 'same-origin' });
        const data = await res.json().catch(() => ({}));
        if (!res.ok) throw new Error(data.message ?? res.statusText);
      } else {
        await api('POST', '/api/ota', f);
      }
      toast('Update installed, restarting');
    } catch (e: any) {
      toast(e.message);
    }
  };

  const hasChanges = Object.keys(dirty).length > 0 || mqttPass;
  return (
    <div class="stack">
      <div class="page-head">
        <h1>Settings</h1>
        <button class="btn primary" disabled={!hasChanges} onClick={save}>Save</button>
      </div>

      <div class="grid">
        <div class="card">
          <h3>Device</h3>
          <Setting k="Name"><input type="text" style="width:200px" value={s.device_name} onInput={(e) => set({ device_name: (e.target as HTMLInputElement).value })} /></Setting>
          <Setting k="Wi-Fi" d={info.network.ip}>
            <span class="row">{info.network.ssid} <SignalBars rssi={info.network.rssi} /></span>
          </Setting>
          <Setting k="Board" d={`${info.outputs} outputs`}><small>{info.board}</small></Setting>
          <Setting k="Firmware" d={`${info.fw} · up ${dur(info.uptime)}${info.ota ? ` · ${Math.floor(info.ota.free / 1024)} KB free for updates` : ''}`}>
            <label class="btn sm">Upload .bin<input type="file" accept=".bin,.gz" hidden onChange={(e) => { const f = (e.target as HTMLInputElement).files?.[0]; if (f) ota(f); }} /></label>
          </Setting>
        </div>

        <div class="card">
          <h3>Location and weather</h3>
          <Setting k="Use forecast" d="Open-Meteo, every 3 hours"><Toggle checked={s.weather_enabled} onChange={(v) => set({ weather_enabled: v })} /></Setting>
          <div class="fields" style="margin:8px 0">
            <label class="field">Latitude<Num value={s.lat} step={0.0001} onChange={(v) => set({ lat: v })} /></label>
            <label class="field">Longitude<Num value={s.lon} step={0.0001} onChange={(v) => set({ lon: v })} /></label>
          </div>
          <button class="btn sm" onClick={locate}>⌖ Use this device's location</button>
          <Setting k="Time zone" d={s.tz_auto ? 'From location' : 'Manual'}><small>{s.tz_name || `UTC${s.utc_offset >= 0 ? '+' : ''}${s.utc_offset / 3600}`}</small></Setting>
          <Setting k="Reference ET₀" d="Typical peak-season day; = 100% in Weather % mode"><Num value={irr.et0_reference} step={0.1} unit="mm" onChange={(v) => setIrr({ et0_reference: v })} /></Setting>
        </div>

        <div class="card">
          <h3>Skip rules</h3>
          <Setting k="Rain sensor" d={info.rain_input ? 'Skip while wet' : 'Skip while wet (sensor over MQTT)'}><Toggle checked={irr.skip.rain_sensor} onChange={(v) => setSkip({ rain_sensor: v })} /></Setting>
          <Setting k="Forecast rain" d={`Skip if ≥ ${irr.skip.rain_forecast_mm} mm with ≥ ${irr.skip.rain_forecast_prob}% chance`}>
            <span class="row" style="flex-wrap:nowrap">
              <Num value={irr.skip.rain_forecast_mm} step={0.5} min={0} width={64} unit="mm" onChange={(v) => setSkip({ rain_forecast_mm: v })} />
              <Num value={irr.skip.rain_forecast_prob} step={5} min={0} max={100} width={64} unit="%" onChange={(v) => setSkip({ rain_forecast_prob: v })} />
            </span>
          </Setting>
          <Setting k="Freeze" d={`Skip if the low is ≤ ${irr.skip.freeze_c} °C`}>
            <span class="row" style="flex-wrap:nowrap"><Num value={irr.skip.freeze_c} step={0.5} width={64} unit="°C" onChange={(v) => setSkip({ freeze_c: v })} /><Toggle checked={irr.skip.freeze} onChange={(v) => setSkip({ freeze: v })} /></span>
          </Setting>
          <Setting k="Wind" d={`Skip if gusts ≥ ${irr.skip.wind_kmh} km/h`}>
            <span class="row" style="flex-wrap:nowrap"><Num value={irr.skip.wind_kmh} step={5} width={64} unit="km/h" onChange={(v) => setSkip({ wind_kmh: v })} /><Toggle checked={irr.skip.wind} onChange={(v) => setSkip({ wind: v })} /></span>
          </Setting>
        </div>

        <div class="card">
          <h3>Winter shutdown</h3>
          <Setting k="Mode" d={dm.mode === 'climate' ? 'Off in the cold season, from the 7-day weather' : dm.mode === 'dates' ? 'Off between fixed dates' : 'Waters all year'}>
            <select value={dm.mode} onChange={(e) => setDm({ mode: (e.target as HTMLSelectElement).value as any })}>
              <option value="climate">Weather</option>
              <option value="dates">Dates</option>
              <option value="off">Never</option>
            </select>
          </Setting>
          {dm.mode === 'climate' && (
            <>
              <Setting k="Stop below" d="7-day average of the daily high">
                <Num value={dm.tmax_c} step={0.5} width={64} unit="°C" onChange={(v) => setDm({ tmax_c: v })} />
              </Setting>
              <Setting k="or ET₀ below" d="7-day average; 0 = ignore">
                <Num value={dm.et0_mm} step={0.1} min={0} width={64} unit="mm" onChange={(v) => setDm({ et0_mm: v })} />
              </Setting>
              <Setting k="Restart" d={`When ≥ ${dm.tmax_c + dm.margin_c} °C for ${dm.resume_days} days`}>
                <span class="row" style="flex-wrap:nowrap">
                  <Num value={dm.margin_c} step={0.5} min={0} width={60} unit="+°C" onChange={(v) => setDm({ margin_c: v })} />
                  <Num value={dm.resume_days} min={1} max={30} width={60} unit="d" onChange={(v) => setDm({ resume_days: v })} />
                </span>
              </Setting>
            </>
          )}
          {dm.mode === 'dates' && (
            <Setting k="Off from / to" d={s.lat < 0 ? 'Northern dates, shifted 6 months (southern hemisphere)' : 'MM-DD, inclusive'}>
              <span class="row" style="flex-wrap:nowrap">
                <input type="text" style="width:70px" value={dm.from} onInput={(e) => setDm({ from: (e.target as HTMLInputElement).value })} />
                <input type="text" style="width:70px" value={dm.to} onInput={(e) => setDm({ to: (e.target as HTMLInputElement).value })} />
              </span>
            </Setting>
          )}
        </div>

        <div class="card">
          <h3>Valves</h3>
          <Setting k="Master valve / pump" d={irr.master.output >= 255 ? "No output assigned" : `Output ${irr.master.output + 1}`}><Toggle checked={irr.master.enabled} onChange={(v) => setIrr({ master: { ...irr.master, enabled: v } })} /></Setting>
          <Setting k="Master lead / lag" d="Opens before and closes after each zone">
            <span class="row" style="flex-wrap:nowrap">
              <Num value={irr.master.lead} min={0} max={60} width={60} unit="s" onChange={(v) => setIrr({ master: { ...irr.master, lead: v } })} />
              <Num value={irr.master.lag} min={0} max={60} width={60} unit="s" onChange={(v) => setIrr({ master: { ...irr.master, lag: v } })} />
            </span>
          </Setting>
          <Setting k="Max run per zone" d="Hard safety limit"><Num value={irr.max_zone_runtime / 60} min={1} max={480} width={70} unit="min" onChange={(v) => setIrr({ max_zone_runtime: v * 60 })} /></Setting>
          <Setting k="Manual run default"><Num value={s.manual_default_min} min={1} max={240} width={70} unit="min" onChange={(v) => set({ manual_default_min: v })} /></Setting>
        </div>

        <div class="card">
          <h3>MQTT</h3>
          <Setting k="Enabled" d="Home Assistant, Node-RED, Control4 …"><Toggle checked={s.mqtt_enabled} onChange={(v) => set({ mqtt_enabled: v })} /></Setting>
          <div class="fields" style="margin:8px 0">
            <label class="field">Broker<input type="text" value={s.mqtt_uri} placeholder="mqtt://192.168.1.10:1883" onInput={(e) => set({ mqtt_uri: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">Base topic<input type="text" value={s.mqtt_base} onInput={(e) => set({ mqtt_base: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">User<input type="text" value={s.mqtt_user} onInput={(e) => set({ mqtt_user: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">Password<input type="password" value={mqttPass} placeholder={s.mqtt_pass_set ? '••••••• (unchanged)' : ''} onInput={(e) => setMqttPass((e.target as HTMLInputElement).value)} /></label>
          </div>
          <Setting k="Home Assistant discovery"><Toggle checked={s.mqtt_ha_discovery} onChange={(v) => set({ mqtt_ha_discovery: v })} /></Setting>
        </div>

        <div class="card">
          <h3>Access</h3>
          {info.caps?.tokens !== false && s.tokens.map((t) => (
            <Setting k={t.name} d={['Read only', 'Control', 'Admin'][t.scope] + ' token'}>
              <button class="btn sm danger" onClick={() => delToken(t.id)}>Revoke</button>
            </Setting>
          ))}
          {info.caps?.tokens !== false && <div style="margin:8px 0"><button class="btn sm" onClick={addToken}>+ Integration token</button></div>}
          <Setting k="Admin password">
            <span class="row" style="flex-wrap:nowrap">
              <input type="password" style="width:150px" placeholder="New password" value={pw} onInput={(e) => setPw((e.target as HTMLInputElement).value)} />
              <button class="btn sm" disabled={pw.length < 8} onClick={async () => { await api('POST', '/api/password', { password: pw }); setPw(''); toast('Password changed'); }}>Set</button>
            </span>
          </Setting>
          <Setting k="Backup">
            <span class="row">
              <a class="btn sm" href="/api/backup" download>Download</a>
              <button class="btn sm danger" onClick={() => confirm('Restart the controller?') && api('POST', '/api/reboot')}>Restart</button>
            </span>
          </Setting>
        </div>
      </div>

      {newToken && (
        <Modal title="Integration token" onClose={() => setNewToken(null)} actions={<button class="btn primary" onClick={() => setNewToken(null)}>Done</button>}>
          <p>Copy it now; it is not shown again. For the Control4 WebView, add it to the WebView URL.</p>
          <input type="text" readOnly value={newToken} onFocus={(e) => (e.target as HTMLInputElement).select()} />
        </Modal>
      )}
    </div>
  );
}
