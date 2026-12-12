import { useState } from 'preact/hooks';
import { api, refresh, useStore } from '../api';
import { Modal, Num, Toggle, toast } from '../components';
import type { Zone } from '../types';
import { ZONE_TYPES, dur } from '../util';

const TYPE_DEFAULTS: Record<Zone['type'], Partial<Zone>> = {
  lawn: { kc: 0.8, precip_rate: 35, efficiency: 0.7, taw: 25, max_cycle: 600, min_soak: 1200 },
  shrubs: { kc: 0.5, precip_rate: 15, efficiency: 0.75, taw: 40, max_cycle: 0, min_soak: 0 },
  trees: { kc: 0.6, precip_rate: 10, efficiency: 0.8, taw: 75, max_cycle: 0, min_soak: 0 },
  drip: { kc: 0.5, precip_rate: 5, efficiency: 0.9, taw: 30, max_cycle: 0, min_soak: 0 },
  vegetables: { kc: 0.9, precip_rate: 10, efficiency: 0.85, taw: 20, max_cycle: 0, min_soak: 0, mad: 0.4 },
  custom: {},
};

function ZoneEditor({ zone, onClose }: { zone: Zone; onClose: () => void }) {
  const { info } = useStore();
  const [z, setZ] = useState<Zone>({ ...zone });
  const [err, setErr] = useState('');
  const set = (p: Partial<Zone>) => setZ({ ...z, ...p });
  const save = async () => {
    try {
      await api('PUT', `/api/zones/${z.id}`, z);
      await refresh('zones');
      toast('Zone saved');
      onClose();
    } catch (e: any) {
      setErr(e.message);
    }
  };
  return (
    <Modal
      title={`Zone ${z.id}`}
      onClose={onClose}
      actions={
        <>
          <button class="btn" onClick={onClose}>Cancel</button>
          <button class="btn primary" onClick={save}>Save</button>
        </>
      }
    >
      <div class="stack">
        <div class="fields">
          <label class="field">
            Name
            <input type="text" value={z.name} maxLength={31} onInput={(e) => set({ name: (e.target as HTMLInputElement).value })} />
          </label>
          <label class="field">
            Plant / emitter type
            <select value={z.type} onChange={(e) => {
              const t = (e.target as HTMLSelectElement).value as Zone['type'];
              set({ type: t, ...TYPE_DEFAULTS[t] });
            }}>
              {Object.entries(ZONE_TYPES).map(([k, v]) => <option value={k}>{v.icon} {v.label}</option>)}
            </select>
          </label>
        </div>
        <div>
          <div class="setting">
            <div><div class="k">Enabled</div></div>
            <Toggle checked={z.enabled} onChange={(v) => set({ enabled: v })} />
          </div>
          <div class="setting">
            <div><div class="k">Use master valve / pump</div></div>
            <Toggle checked={z.use_master} onChange={(v) => set({ use_master: v })} />
          </div>
          <div class="setting">
            <div><div class="k">Output terminal</div><div class="d">Board has {info?.outputs} outputs</div></div>
            <select style="width:110px" value={z.output} onChange={(e) => set({ output: +(e.target as HTMLSelectElement).value })}>
              {Array.from({ length: info?.outputs ?? 8 }, (_, i) => <option value={i}>{`Output ${i + 1}`}</option>)}
            </select>
          </div>
        </div>
        <h3 style="margin-top:6px">Watering</h3>
        <div class="fields">
          <label class="field">Precipitation rate<Num value={z.precip_rate} step={1} min={1} unit="mm/h" onChange={(v) => set({ precip_rate: v })} /></label>
          <label class="field">Efficiency<Num value={z.efficiency} step={0.05} min={0.3} max={1} onChange={(v) => set({ efficiency: v })} /></label>
          <label class="field">Crop coefficient (Kc)<Num value={z.kc} step={0.05} min={0.1} max={1.5} onChange={(v) => set({ kc: v })} /></label>
          <label class="field">Root-zone water<Num value={z.taw} step={1} min={5} unit="mm" onChange={(v) => set({ taw: v })} /></label>
        </div>
        <h3 style="margin-top:6px">Cycle and soak</h3>
        <small>Splits long runs into shorter cycles so water soaks in instead of running off. 0 = off.</small>
        <div class="fields">
          <label class="field">Max cycle<Num value={z.max_cycle / 60} min={0} unit="min" onChange={(v) => set({ max_cycle: Math.round(v * 60) })} /></label>
          <label class="field">Min soak<Num value={z.min_soak / 60} min={0} unit="min" onChange={(v) => set({ min_soak: Math.round(v * 60) })} /></label>
        </div>
        {err && <div class="err">{err}</div>}
      </div>
    </Modal>
  );
}

export function Zones() {
  const { zones, state } = useStore();
  const [edit, setEdit] = useState<Zone | null>(null);
  if (!zones) return null;
  return (
    <div class="stack">
      <div class="page-head">
        <h1>Zones</h1>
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
                  {ZONE_TYPES[z.type].label} · {z.precip_rate} mm/h · Kc {z.kc}
                  {z.max_cycle ? ` · cycle ${dur(z.max_cycle)} / soak ${dur(z.min_soak)}` : ''}
                </div>
              </div>
              {st?.on && <span class="pill green">💧 {dur(st.remaining)}</span>}
              {!z.enabled && <span class="pill">Disabled</span>}
              {z.use_master && <span class="pill blue">Master</span>}
              <span class="muted">›</span>
            </div>
          );
        })}
      </div>
      {edit && <ZoneEditor zone={edit} onClose={() => setEdit(null)} />}
    </div>
  );
}
