import { useEffect, useState } from 'preact/hooks';
import { advanced, api, refresh, useStore } from '../api';
import { Modal, Num, Setting, SignalBars, Toggle, toast } from '../components';
import { LANGS, lang, setLang, t, type Lang } from '../i18n';
import { InstallButton, installed } from '../install';
import type { ProbeCfg, Settings } from '../types';
import { dur } from '../util';
import { LinkSettings } from './Link';

export function SettingsPage() {
  const { info, state, installer, zones } = useStore();
  const [live, setLive] = useState<(number | null)[] | null>(null);
  const [reading, setReading] = useState(false);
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
  const fl = irr.flow;
  const setFl = (x: Partial<Settings['irrigation']['flow']>) => setIrr({ flow: { ...fl, ...x } });
  const probes = irr.probes ?? [];
  const soilPins = s.soil_pins ?? [];
  const setProbe = (i: number, x: Partial<ProbeCfg>) => setIrr({ probes: probes.map((p, k) => (k === i ? { ...p, ...x } : p)) });
  const setSoilPin = (i: number, gpio: number) => set({ soil_pins: soilPins.map((p, k) => (k === i ? gpio : p)) });
  const readSoil = async () => {
    setReading(true);
    try {
      setLive((await api<{ mv: (number | null)[] }>('POST', '/api/soil/read')).mv);
    } catch (e: any) {
      toast(e.message);
    }
    setReading(false);
  };

  const save = async () => {
    try {
      const body: any = { ...dirty };
      if (mqttPass) body.mqtt_pass = mqttPass;
      const r = await api<Settings & { restarting?: boolean }>('PUT', '/api/settings', body);
      setS(r);
      setDirty({});
      setMqttPass('');
      if (r.restarting) {
        toast(t('Saved, restarting…'));
        setTimeout(() => location.reload(), 8000);
        return;
      }
      refresh('info', 'weather');
      toast(t('Settings saved'));
    } catch (e: any) {
      toast(e.message);
    }
  };
  const locate = () =>
    navigator.geolocation?.getCurrentPosition(
      (p) => set({ lat: +p.coords.latitude.toFixed(4), lon: +p.coords.longitude.toFixed(4) }),
      () => toast(t('Location not available')),
    );
  const addToken = async () => {
    const name = prompt(t('Name for this integration (e.g. Control4)'));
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
    toast(t('Uploading firmware…'));
    try {
      if (info?.caps?.ota_two_step) {
        // Sonoff/ESP8266: multipart upload; images larger than the free space need the minimal image first.
        const fd = new FormData();
        fd.append('fw', f, f.name);
        const res = await fetch('/api/ota', { method: 'POST', body: fd, credentials: 'same-origin' });
        const data = await res.json().catch(() => ({}));
        if (!res.ok) throw new Error(t(data.message ?? res.statusText));
      } else {
        await api('POST', '/api/ota', f);
      }
      toast(t('Update installed, restarting'));
    } catch (e: any) {
      toast(e.message);
    }
  };

  const hasChanges = Object.keys(dirty).length > 0 || mqttPass;
  const ext = info.role === 'extender';
  const adv = advanced();     // false: client view, installer mode locked
  const inst = installer;
  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('Settings')}</h1>
        <button class="btn primary" disabled={!hasChanges} onClick={save}>{t('Save')}</button>
      </div>

      <div class="grid">
        <div class="card">
          <h3>{t('Device')}</h3>
          <Setting k={t('Language')}>
            <select style="width:200px" value={lang} onChange={(e) => setLang((e.target as HTMLSelectElement).value as Lang)}>
              {LANGS.map(([v, l]) => <option value={v}>{l}</option>)}
            </select>
          </Setting>
          {info.caps?.oled && (
            <Setting k={t('Display language')} d={t('Text on the controller screen')}>
              <select style="width:200px" value={s.lang ?? 'en'} onChange={(e) => set({ lang: (e.target as HTMLSelectElement).value as Lang })}>
                {LANGS.map(([v, l]) => <option value={v}>{l}</option>)}
              </select>
            </Setting>
          )}
          {!installed() && <Setting k={t('Home screen app')} d={t('Open Evapo like an app from your Home Screen.')}><InstallButton /></Setting>}
          <Setting k={t('Name')}><input type="text" style="width:200px" value={s.device_name} onInput={(e) => set({ device_name: (e.target as HTMLInputElement).value })} /></Setting>
          <Setting k={t('Wi-Fi')} d={info.network.ip}>
            <span class="row">{info.network.ssid} <SignalBars rssi={info.network.rssi} /></span>
          </Setting>
          {info.network.connected && info.network.hostname && (
            <Setting k={t('Local address')} d={t('Works on phones and computers on the same Wi-Fi')}>
              <a href={`http://${info.network.hostname}.local/`}><small>{info.network.hostname}.local</small></a>
            </Setting>
          )}
          {adv && <Setting k={t('Board')} d={t('{0} outputs', info.outputs)}><small>{info.board}</small></Setting>}
          {adv && <Setting k={t('Firmware')} d={`${info.fw}${t(' · up {0}', dur(info.uptime))}${info.ota ? t(' · {0} KB free for updates', Math.floor(info.ota.free / 1024)) : ''}`}>
            <label class="btn sm">{t('Upload .bin')}<input type="file" accept=".bin,.gz" hidden onChange={(e) => { const f = (e.target as HTMLInputElement).files?.[0]; if (f) ota(f); }} /></label>
          </Setting>}
        </div>

        {!ext && <>
        <div class="card">
          <h3>{t('Location and weather')}</h3>
          <Setting k={t('Use forecast')} d={t('Open-Meteo, every 3 hours')}><Toggle checked={s.weather_enabled} onChange={(v) => set({ weather_enabled: v })} /></Setting>
          <div class="fields" style="margin:8px 0">
            <label class="field">{t('Latitude')}<Num value={s.lat} step={0.0001} onChange={(v) => set({ lat: v })} /></label>
            <label class="field">{t('Longitude')}<Num value={s.lon} step={0.0001} onChange={(v) => set({ lon: v })} /></label>
          </div>
          <button class="btn sm" onClick={locate}>{t("⌖ Use this device's location")}</button>
          <Setting k={t('Time zone')} d={s.tz_auto ? t('From location') : t('Manual')}><small>{s.tz_name || `UTC${s.utc_offset >= 0 ? '+' : ''}${s.utc_offset / 3600}`}</small></Setting>
          <Setting k={t('Reference ET₀')} d={t('Typical peak-season day; = 100% in Weather % mode')}><Num value={irr.et0_reference} step={0.1} unit="mm" onChange={(v) => setIrr({ et0_reference: v })} /></Setting>
        </div>

        <div class="card">
          <h3>{t('Skip rules')}</h3>
          <Setting k={t('Rain sensor')} d={info.rain_input ? t('Skip while wet') : t('Skip while wet (sensor over MQTT)')}><Toggle checked={irr.skip.rain_sensor} onChange={(v) => setSkip({ rain_sensor: v })} /></Setting>
          <Setting k={t('Forecast rain')} d={t('Skip if ≥ {0} mm with ≥ {1}% chance', irr.skip.rain_forecast_mm, irr.skip.rain_forecast_prob)}>
            <span class="row" style="flex-wrap:nowrap">
              <Num value={irr.skip.rain_forecast_mm} step={0.5} min={0} width={64} unit="mm" onChange={(v) => setSkip({ rain_forecast_mm: v })} />
              <Num value={irr.skip.rain_forecast_prob} step={5} min={0} max={100} width={64} unit="%" onChange={(v) => setSkip({ rain_forecast_prob: v })} />
            </span>
          </Setting>
          <Setting k={t('Freeze')} d={(s.temp_pin ?? -1) >= 0 ? t('Skip if the forecast low or the garden sensor is ≤ {0} °C', irr.skip.freeze_c) : t('Skip if the low is ≤ {0} °C', irr.skip.freeze_c)}>
            <span class="row" style="flex-wrap:nowrap"><Num value={irr.skip.freeze_c} step={0.5} width={64} unit="°C" onChange={(v) => setSkip({ freeze_c: v })} /><Toggle checked={irr.skip.freeze} onChange={(v) => setSkip({ freeze: v })} /></span>
          </Setting>
          <Setting k={t('Wind')} d={t('Skip if gusts ≥ {0} km/h', irr.skip.wind_kmh)}>
            <span class="row" style="flex-wrap:nowrap"><Num value={irr.skip.wind_kmh} step={5} width={64} unit="km/h" onChange={(v) => setSkip({ wind_kmh: v })} /><Toggle checked={irr.skip.wind} onChange={(v) => setSkip({ wind: v })} /></span>
          </Setting>
        </div>

        <div class="card">
          <h3>{t('Winter shutdown')}</h3>
          <Setting k={t('Mode')} d={dm.mode === 'climate' ? t('Off in the cold season, from the 7-day weather') : dm.mode === 'dates' ? t('Off between fixed dates') : t('Waters all year')}>
            <select value={dm.mode} onChange={(e) => setDm({ mode: (e.target as HTMLSelectElement).value as any })}>
              <option value="climate">{t('Weather')}</option>
              <option value="dates">{t('Dates')}</option>
              <option value="off">{t('Never')}</option>
            </select>
          </Setting>
          {dm.mode === 'climate' && (
            <>
              <Setting k={t('Stop below')} d={t('7-day average of the daily high')}>
                <Num value={dm.tmax_c} step={0.5} width={64} unit="°C" onChange={(v) => setDm({ tmax_c: v })} />
              </Setting>
              <Setting k={t('or ET₀ below')} d={t('7-day average; 0 = ignore')}>
                <Num value={dm.et0_mm} step={0.1} min={0} width={64} unit="mm" onChange={(v) => setDm({ et0_mm: v })} />
              </Setting>
              <Setting k={t('Restart|winter')} d={t('When ≥ {0} °C for {1} days', dm.tmax_c + dm.margin_c, dm.resume_days)}>
                <span class="row" style="flex-wrap:nowrap">
                  <Num value={dm.margin_c} step={0.5} min={0} width={60} unit="+°C" onChange={(v) => setDm({ margin_c: v })} />
                  <Num value={dm.resume_days} min={1} max={30} width={60} unit={t('{0}d', '').trim()} onChange={(v) => setDm({ resume_days: v })} />
                </span>
              </Setting>
            </>
          )}
          {dm.mode === 'dates' && (
            <Setting k={t('Off from / to')} d={s.lat < 0 ? t('Northern dates, shifted 6 months (southern hemisphere)') : t('MM-DD, inclusive')}>
              <span class="row" style="flex-wrap:nowrap">
                <input type="text" style="width:70px" value={dm.from} onInput={(e) => setDm({ from: (e.target as HTMLInputElement).value })} />
                <input type="text" style="width:70px" value={dm.to} onInput={(e) => setDm({ to: (e.target as HTMLInputElement).value })} />
              </span>
            </Setting>
          )}
        </div>

        {adv && !!info.temp_pins?.length && (
          <div class="card">
            <h3>{t('Garden temperature')}</h3>
            <Setting k={t('DS18B20 sensor')} d={t('Data pin, 4.7 kΩ pull-up to 3.3 V')}>
              <select value={s.temp_pin ?? -1} onChange={(e) => set({ temp_pin: +(e.target as HTMLSelectElement).value })}>
                <option value={-1}>{t('None')}</option>
                {info.temp_pins.filter((p) => p.gpio !== (s.flow_pin ?? -1)).map((p) => (
                  <option value={p.gpio}>{`GPIO${p.gpio}`}{p.note === 'rx' ? t(' (RX, serial input off)') : p.note === 'tx' ? t(' (TX, serial log off)') : ''}</option>
                ))}
              </select>
            </Setting>
            {(s.temp_pin ?? -1) >= 0 && (
              <>
                <Setting k={t('Reading')} d={t('Used by the freeze rule')}>
                  <b>{state?.sensors.temp != null ? `${state.sensors.temp.toFixed(1)} °C` : state?.sensors.temp_error === 'crc' ? t('Read error') : state?.sensors.temp_error ? t('Sensor not found') : '…'}</b>
                </Setting>
                <Setting k={t('Calibration')} d={t('Added to the reading')}>
                  <Num value={s.temp_offset ?? 0} step={0.1} min={-10} max={10} width={70} unit="°C" onChange={(v) => set({ temp_offset: v })} />
                </Setting>
              </>
            )}
          </div>
        )}

        {!!info.flow_pins?.length && fl && (
          <div class="card">
            <h3>{t('Flow meter')}</h3>
            <Setting k={t('Input')} d={t('Pulse or contact output to GND (hall sensor or water meter with reed contact)')}>
              <select value={s.flow_pin ?? -1} onChange={(e) => set({ flow_pin: +(e.target as HTMLSelectElement).value })}>
                <option value={-1}>{t('None')}</option>
                {info.flow_pins.filter((p) => p.gpio !== (s.temp_pin ?? -1)).map((p) => (
                  <option value={p.gpio}>{`GPIO${p.gpio}`}{p.note === 'rx' ? t(' (RX, serial input off)') : p.note === 'tx' ? t(' (TX, serial log off)') : ''}</option>
                ))}
              </select>
            </Setting>
            <Setting k={t('Enabled')} d={state?.flow ? t('Now {0} l/min · {1} since restart', state.flow.lpm, `${Math.round(state.flow.total_l)} l`) : t('Measures water use, learns each zone and raises leak alerts')}>
              <Toggle checked={fl.enabled} onChange={(v) => setFl({ enabled: v })} />
            </Setting>
            <Setting k={t('Pulses per litre')} d={t('From the meter label (e.g. 450; a 10 l/pulse meter = 0.1)')}>
              <Num value={fl.pulses_per_l} step={0.1} min={0.001} width={80} onChange={(v) => setFl({ pulses_per_l: v })} />
            </Setting>
            <Setting k={t('Leak alert')} d={t('Flow with all valves closed; 0 = off')}>
              <Num value={fl.leak_lpm} step={0.1} min={0} width={70} unit="l/min" onChange={(v) => setFl({ leak_lpm: v })} />
            </Setting>
            <Setting k={t('High flow alert')} d={t('Above the normal zone flow: stops everything; 0 = off')}>
              <Num value={fl.high_pct} step={5} min={0} max={250} width={70} unit="%" onChange={(v) => setFl({ high_pct: v })} />
            </Setting>
            <Setting k={t('Low flow alert')} d={t('Below the normal zone flow (valve not opening); 0 = off')}>
              <Num value={fl.low_pct} step={5} min={0} max={100} width={70} unit="%" onChange={(v) => setFl({ low_pct: v })} />
            </Setting>
            <Setting k={t('Settle / confirm time')} d={t('Ignored after a valve change / condition must last')}>
              <span class="row" style="flex-wrap:nowrap">
                <Num value={fl.settle} min={10} max={600} width={60} unit="s" onChange={(v) => setFl({ settle: v })} />
                <Num value={fl.alert_delay} min={5} max={3600} width={60} unit="s" onChange={(v) => setFl({ alert_delay: v })} />
              </span>
            </Setting>
          </div>
        )}

        {!!info.soil?.pins.length && probes.length > 0 && (
          <div class="card">
            <h3>{t('Soil moisture')}</h3>
            <p class="muted" style="margin-top:0">{t('Capacitive probe on an analogue input. Wet soil skips the zone, dry soil waters it, and the reading corrects the water balance. Without a valid reading the weather forecast decides alone.')}</p>
            {probes.map((pc, i) => {
              const pin = soilPins[i] ?? -1;
              if (!adv && pin < 0) return null;
              const ps = state?.probes?.[i];
              const mv = live?.[i] ?? ps?.mv ?? null;
              const used = soilPins.filter((g, k) => k !== i && g >= 0);
              const statusText = !ps || ps.status === 'off' ? '…'
                : ps.status === 'ok' ? `${ps.pct} % · ${ps.level === 'wet' ? t('wet') : ps.level === 'dry' ? t('dry') : t('ok')}`
                : ps.status === 'low' ? t('No signal: check wiring and supply')
                : ps.status === 'high' ? t('Reads too high: check wiring')
                : t('No recent reading');
              return (
                <div class="probe" key={i}>
                  {probes.length > 1 && <h4>{t('Probe {0}', i + 1)}</h4>}
                  {adv && (
                    <Setting k={t('Input')} d={info.soil!.switched ? t('Probe supply is switched on only while reading') : t('Analogue 0–3.3 V')}>
                      <select value={pin} onChange={(e) => setSoilPin(i, +(e.target as HTMLSelectElement).value)}>
                        <option value={-1}>{t('None')}</option>
                        {info.soil!.pins.filter((p) => !used.includes(p.gpio) && p.gpio !== (s.temp_pin ?? -1) && p.gpio !== (s.flow_pin ?? -1)).map((p) => (
                          <option value={p.gpio}>{`GPIO${p.gpio}`}</option>
                        ))}
                      </select>
                    </Setting>
                  )}
                  {pin >= 0 && (
                    <>
                      <Setting k={t('Reading')} d={mv !== null ? `${mv} mV` : undefined}>
                        <span class="row" style="flex-wrap:nowrap">
                          <b class={ps?.status === 'low' || ps?.status === 'high' ? 'err' : ''}>{statusText}</b>
                          <button class="btn sm" disabled={reading} onClick={readSoil}>{reading ? '…' : t('Read now')}</button>
                        </span>
                      </Setting>
                      <Setting k={t('Zones')} d={t('Zones this probe stands for')}>
                        <span class="chips">
                          {(zones ?? []).map((z) => {
                            const on = pc.zones.includes(z.id);
                            return (
                              <button class={`chip${on ? ' on' : ''}`} onClick={() => setProbe(i, { zones: on ? pc.zones.filter((x) => x !== z.id) : [...pc.zones, z.id].sort((a, b) => a - b) })}>{z.name}</button>
                            );
                          })}
                        </span>
                      </Setting>
                      <Setting k={t('Calibration: dry (in air)')} d={t('Hold the probe in the air, read, then set')}>
                        <span class="row" style="flex-wrap:nowrap">
                          <Num value={pc.dry_mv} step={10} min={0} max={3300} width={84} unit="mV" onChange={(v) => setProbe(i, { dry_mv: v })} />
                          <button class="btn sm" disabled={mv === null} onClick={() => mv !== null && setProbe(i, { dry_mv: mv })}>{t('Use reading')}</button>
                        </span>
                      </Setting>
                      <Setting k={t('Calibration: wet (in water)')} d={t('Put the probe in water up to the line, read, then set')}>
                        <span class="row" style="flex-wrap:nowrap">
                          <Num value={pc.wet_mv} step={10} min={0} max={3300} width={84} unit="mV" onChange={(v) => setProbe(i, { wet_mv: v })} />
                          <button class="btn sm" disabled={mv === null} onClick={() => mv !== null && setProbe(i, { wet_mv: mv })}>{t('Use reading')}</button>
                        </span>
                      </Setting>
                      <Setting k={t('Water below / skip above')} d={t('At or below the first value the zone is watered, at or above the second it is skipped')}>
                        <span class="row" style="flex-wrap:nowrap">
                          <Num value={pc.dry_pct} step={5} min={0} max={95} width={60} unit="%" onChange={(v) => setProbe(i, { dry_pct: v })} />
                          <Num value={pc.wet_pct} step={5} min={5} max={100} width={60} unit="%" onChange={(v) => setProbe(i, { wet_pct: v })} />
                        </span>
                      </Setting>
                      <Setting k={t('Correct the water balance')} d={t('The reading replaces the estimated soil water of its zones')}>
                        <Toggle checked={pc.correct} onChange={(v) => setProbe(i, { correct: v })} />
                      </Setting>
                    </>
                  )}
                </div>
              );
            })}
          </div>
        )}

        <div class="card">
          <h3>{t('Valves')}</h3>
          {adv && <>
          <Setting k={t('Master valve / pump')} d={irr.master.output >= 255 ? t('No output assigned') : t('Output {0}', irr.master.output + 1)}><Toggle checked={irr.master.enabled} onChange={(v) => setIrr({ master: { ...irr.master, enabled: v } })} /></Setting>
          <Setting k={t('Master lead / lag')} d={t('Opens before and closes after each zone')}>
            <span class="row" style="flex-wrap:nowrap">
              <Num value={irr.master.lead} min={0} max={60} width={60} unit="s" onChange={(v) => setIrr({ master: { ...irr.master, lead: v } })} />
              <Num value={irr.master.lag} min={0} max={60} width={60} unit="s" onChange={(v) => setIrr({ master: { ...irr.master, lag: v } })} />
            </span>
          </Setting>
          <Setting k={t('Max run per zone')} d={t('Hard safety limit')}><Num value={irr.max_zone_runtime / 60} min={1} max={480} width={70} unit={t('min')} onChange={(v) => setIrr({ max_zone_runtime: v * 60 })} /></Setting>
          </>}
          <Setting k={t('Manual run default')}><Num value={s.manual_default_min} min={1} max={240} width={70} unit={t('min')} onChange={(v) => set({ manual_default_min: v })} /></Setting>
        </div>

        {adv && <div class="card">
          <h3>MQTT</h3>
          <Setting k={t('Enabled')} d="Home Assistant, Node-RED, Control4 …"><Toggle checked={s.mqtt_enabled} onChange={(v) => set({ mqtt_enabled: v })} /></Setting>
          <div class="fields" style="margin:8px 0">
            <label class="field">{t('Broker')}<input type="text" value={s.mqtt_uri} placeholder="mqtt://192.168.1.10:1883" onInput={(e) => set({ mqtt_uri: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">{t('Base topic')}<input type="text" value={s.mqtt_base} onInput={(e) => set({ mqtt_base: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">{t('User')}<input type="text" value={s.mqtt_user} onInput={(e) => set({ mqtt_user: (e.target as HTMLInputElement).value })} /></label>
            <label class="field">{t('Password')}<input type="password" value={mqttPass} placeholder={s.mqtt_pass_set ? t('••••••• (unchanged)') : ''} onInput={(e) => setMqttPass((e.target as HTMLInputElement).value)} /></label>
          </div>
          <Setting k={t('Home Assistant discovery')}><Toggle checked={s.mqtt_ha_discovery} onChange={(v) => set({ mqtt_ha_discovery: v })} /></Setting>
        </div>}
        </>}

        {adv && <LinkSettings s={s} set={set} />}

        <div class="card">
          <h3>{t('Access')}</h3>
          {adv && info.caps?.tokens !== false && s.tokens.map((tk) => (
            <Setting k={tk.name} d={t('{0} token', [t('Read only'), t('Control'), t('Admin')][tk.scope])}>
              <button class="btn sm danger" onClick={() => delToken(tk.id)}>{t('Revoke')}</button>
            </Setting>
          ))}
          {adv && info.caps?.tokens !== false && <div style="margin:8px 0"><button class="btn sm" onClick={addToken}>{t('+ Integration token')}</button></div>}
          <Setting k={t('Admin password')}>
            <span class="row" style="flex-wrap:nowrap">
              <input type="password" style="width:150px" placeholder={t('New password')} value={pw} onInput={(e) => setPw((e.target as HTMLInputElement).value)} />
              <button class="btn sm" disabled={pw.length < 8} onClick={async () => { await api('POST', '/api/password', { password: pw }); setPw(''); toast(t('Password changed')); }}>{t('Set')}</button>
            </span>
          </Setting>
          <Setting k={t('Backup')}>
            <span class="row">
              <a class="btn sm" href="/api/backup" download>{t('Download')}</a>
              <button class="btn sm danger" onClick={() => confirm(t('Restart the controller?')) && api('POST', '/api/reboot')}>{t('Restart')}</button>
            </span>
          </Setting>
        </div>

        {info.caps?.installer && !ext && (
          <div class="card">
            <h3>{t('Installer')}</h3>
            <Setting
              k={t('Wiring test and advanced setup')}
              d={!inst?.pin_set ? t('No installer PIN: everything is shown') : inst.unlocked ? t('Unlocked') : t('Locked with a PIN')}
            >
              <a class="btn sm" href="#/installer">{inst?.pin_set && !inst.unlocked ? t('Unlock') : t('Open')}</a>
            </Setting>
          </div>
        )}
      </div>

      {newToken && (
        <Modal title={t('Integration token')} onClose={() => setNewToken(null)} actions={<button class="btn primary" onClick={() => setNewToken(null)}>{t('Done')}</button>}>
          <p>{t('Copy it now; it is not shown again. For the Control4 WebView, add it to the WebView URL.')}</p>
          <input type="text" readOnly value={newToken} onFocus={(e) => (e.target as HTMLInputElement).select()} />
        </Modal>
      )}
    </div>
  );
}
