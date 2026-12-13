import { useState } from 'preact/hooks';
import { advanced, api, refresh, useStore } from '../api';
import { Modal, Num, Toggle, toast } from '../components';
import { t } from '../i18n';
import type { Zone } from '../types';
import { SLOPES, SOILS, ZONE_TYPES, applyProfile, dur } from '../util';

// Emitter defaults per type (precipitation rate, efficiency); the profile fills in the rest.
const TYPE_DEFAULTS: Record<Zone['type'], Partial<Zone>> = {
  lawn: { kc: 0.8, precip_rate: 35, efficiency: 0.7, taw: 25, max_cycle: 600, min_soak: 1200 },
  shrubs: { kc: 0.5, precip_rate: 15, efficiency: 0.75, taw: 40, max_cycle: 0, min_soak: 0 },
  trees: { kc: 0.6, precip_rate: 10, efficiency: 0.8, taw: 75, max_cycle: 0, min_soak: 0 },
  drip: { kc: 0.5, precip_rate: 5, efficiency: 0.9, taw: 30, max_cycle: 0, min_soak: 0 },
  vegetables: { kc: 0.9, precip_rate: 10, efficiency: 0.85, taw: 20, max_cycle: 0, min_soak: 0, mad: 0.4 },
  custom: {},
};

function ZoneEditor({ zone, onClose }: { zone: Zone; onClose: () => void }) {
  const { info, state } = useStore();
  const [z, setZ] = useState<Zone>({ ...zone });
  const [err, setErr] = useState('');
  const set = (p: Partial<Zone>) => {
    const n = { ...z, ...p };
    setZ(n.profile ? applyProfile(n) : n);
  };
  const learned = state?.flow?.learned?.[zone.id - 1] ?? 0;
  const save = async () => {
    try {
      await api('PUT', `/api/zones/${z.id}`, z);
      await refresh('zones');
      toast(t('Zone saved'));
      onClose();
    } catch (e: any) {
      setErr(e.message);
    }
  };
  return (
    <Modal
      title={t('Zone {0}', z.id)}
      onClose={onClose}
      actions={
        <>
          <button class="btn" onClick={onClose}>{t('Cancel')}</button>
          <button class="btn primary" onClick={save}>{t('Save')}</button>
        </>
      }
    >
      <div class="stack">
        <div class="fields">
          <label class="field">
            {t('Name')}
            <input type="text" value={z.name} maxLength={31} onInput={(e) => set({ name: (e.target as HTMLInputElement).value })} />
          </label>
          <label class="field">
            {t('Plant / emitter type')}
            <select value={z.type} onChange={(e) => {
              const t = (e.target as HTMLSelectElement).value as Zone['type'];
              set({ type: t, ...TYPE_DEFAULTS[t] });
            }}>
              {Object.entries(ZONE_TYPES).map(([k, v]) => <option value={k}>{v.icon} {v.label}</option>)}
            </select>
          </label>
          {z.soil !== undefined && (
            <>
              <label class="field">
                {t('Soil')}
                <select value={z.soil} onChange={(e) => set({ soil: (e.target as HTMLSelectElement).value as Zone['soil'] })}>
                  {Object.entries(SOILS).map(([k, v]) => <option value={k}>{v}</option>)}
                </select>
              </label>
              <label class="field">
                {t('Slope')}
                <select value={z.slope} onChange={(e) => set({ slope: (e.target as HTMLSelectElement).value as Zone['slope'] })}>
                  {Object.entries(SLOPES).map(([k, v]) => <option value={k}>{v}</option>)}
                </select>
              </label>
            </>
          )}
        </div>
        <div>
          <div class="setting">
            <div><div class="k">{t('Enabled')}</div></div>
            <Toggle checked={z.enabled} onChange={(v) => set({ enabled: v })} />
          </div>
          <div class="setting">
            <div><div class="k">{t('Use master valve / pump')}</div></div>
            <Toggle checked={z.use_master} onChange={(v) => set({ use_master: v })} />
          </div>
          <div class="setting">
            <div><div class="k">{t('Output terminal')}</div><div class="d">{!advanced() ? t('Set by the installer') : info?.ext_outputs?.length ? t('This unit or a zone extender') : t('Board has {0} outputs', info?.outputs ?? 0)}</div></div>
            <select disabled={!advanced()} style={info?.ext_outputs?.length ? 'width:170px' : 'width:110px'} value={z.output} onChange={(e) => set({ output: +(e.target as HTMLSelectElement).value })}>
              {Array.from({ length: info?.outputs ?? 8 }, (_, i) => <option value={i}>{t('Output {0}', i + 1)}</option>)}
              {info?.ext_outputs?.map((o) => <option value={o.output}>{o.label}{o.online ? '' : t(' (offline)')}</option>)}
            </select>
          </div>
        </div>
        <h3 style="margin-top:6px">{t('Watering')}</h3>
        <div class="fields">
          <label class="field">{t('Precipitation rate')}<Num value={z.precip_rate} step={1} min={1} unit="mm/h" onChange={(v) => set({ precip_rate: v })} /></label>
          <label class="field">{t('Efficiency')}<Num value={z.efficiency} step={0.05} min={0.3} max={1} onChange={(v) => set({ efficiency: v })} /></label>
        </div>
        {z.profile !== undefined && (
          <div class="setting">
            <div><div class="k">{t('Use plant and soil profile')}</div><div class="d">{t('Crop coefficient, root-zone water and cycle and soak follow the plant, soil and slope.')}</div></div>
            <Toggle checked={z.profile} onChange={(v) => set({ profile: v })} />
          </div>
        )}
        {z.profile ? (
          <div class="banner info" style="margin:0">
            {t('Kc {0} · root-zone water {1} mm · ', z.kc, z.taw)}
            {z.max_cycle ? t('cycle {0}, soak {1}', dur(z.max_cycle), dur(z.min_soak)) : t('no cycle and soak needed')}
          </div>
        ) : (
          <>
            <div class="fields">
              <label class="field">{t('Crop coefficient (Kc)')}<Num value={z.kc} step={0.05} min={0.1} max={1.5} onChange={(v) => set({ kc: v })} /></label>
              <label class="field">{t('Root-zone water')}<Num value={z.taw} step={1} min={5} unit="mm" onChange={(v) => set({ taw: v })} /></label>
            </div>
            <h3 style="margin-top:6px">{t('Cycle and soak')}</h3>
            <small>{t('Splits long runs into shorter cycles so water soaks in instead of running off. 0 = off.')}</small>
            <div class="fields">
              <label class="field">{t('Max cycle')}<Num value={z.max_cycle / 60} min={0} unit={t('min')} onChange={(v) => set({ max_cycle: Math.round(v * 60) })} /></label>
              <label class="field">{t('Min soak')}<Num value={z.min_soak / 60} min={0} unit={t('min')} onChange={(v) => set({ min_soak: Math.round(v * 60) })} /></label>
            </div>
          </>
        )}
        {info?.caps?.flow && (
          <div class="setting">
            <div>
              <div class="k">{t('Normal flow')}</div>
              <div class="d">{learned ? t('0 = learned by the flow meter (now {0} l/min)', learned) : t('0 = learned by the flow meter. Also used to estimate water use.')}</div>
            </div>
            <Num value={z.flow_expected} step={0.5} min={0} width={80} unit="l/min" onChange={(v) => set({ flow_expected: v })} />
          </div>
        )}
        {err && <div class="err">{err}</div>}
      </div>
    </Modal>
  );
}

export function Zones() {
  const { zones, state, info } = useStore();
  const [edit, setEdit] = useState<Zone | null>(null);
  if (!zones) return null;
  return (
    <div class="stack">
      <div class="page-head">
        <h1>{t('Zones')}</h1>
      </div>
      <div class="card flush list">
        {zones.map((z) => {
          const st = state?.zones.find((x) => x.id === z.id);
          return (
            <div class="item clickable" onClick={() => setEdit(z)}>
              <span class="zbadge">{z.id}</span>
              <div class="grow">
                <div class="title">{ZONE_TYPES[z.type].icon} {z.name}</div>
                <div class="sub">
                  {ZONE_TYPES[z.type].label}{z.soil ? ` · ${SOILS[z.soil]}` : ''} · {z.precip_rate} mm/h · Kc {z.kc}
                  {z.output >= 16 ? ` · ${info?.ext_outputs?.find((o) => o.output === z.output)?.label ?? t('extender output')}` : ''}
                  {z.max_cycle ? t(' · cycle {0} / soak {1}', dur(z.max_cycle), dur(z.min_soak)) : ''}
                </div>
              </div>
              {st?.on && <span class="pill green">💧 {dur(st.remaining)}</span>}
              {st?.offline && <span class="pill red">{t('Extender offline')}</span>}
              {!z.enabled && <span class="pill">{t('Disabled')}</span>}
              {z.use_master && <span class="pill blue">{t('Master')}</span>}
              <span class="muted">›</span>
            </div>
          );
        })}
      </div>
      {edit && <ZoneEditor zone={edit} onClose={() => setEdit(null)} />}
    </div>
  );
}
