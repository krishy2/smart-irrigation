import type { ComponentChildren } from 'preact';
import { useState } from 'preact/hooks';
import { t } from './i18n';

export function Toggle(p: { checked: boolean; onChange: (v: boolean) => void; disabled?: boolean }) {
  return (
    <label class="toggle">
      <input type="checkbox" checked={p.checked} disabled={p.disabled} onChange={(e) => p.onChange((e.target as HTMLInputElement).checked)} />
      <span />
    </label>
  );
}

export function Seg<T extends string>(p: { value: T; options: [T, string][]; onChange: (v: T) => void }) {
  return (
    <div class="seg">
      {p.options.map(([v, l]) => (
        <button type="button" class={v === p.value ? 'on' : ''} onClick={() => p.onChange(v)}>
          {l}
        </button>
      ))}
    </div>
  );
}

export function Modal(p: { title: string; children: ComponentChildren; onClose: () => void; actions?: ComponentChildren }) {
  return (
    <div class="modal-bg" onClick={(e) => e.target === e.currentTarget && p.onClose()}>
      <div class="modal">
        <div class="spread" style="margin-bottom:14px">
          <h2>{p.title}</h2>
          <button class="btn ghost icon" onClick={p.onClose} aria-label={t('Close')}>
            ✕
          </button>
        </div>
        {p.children}
        {p.actions && <div class="actions">{p.actions}</div>}
      </div>
    </div>
  );
}

export function Setting(p: { k: string; d?: ComponentChildren; children: ComponentChildren }) {
  return (
    <div class="setting">
      <div>
        <div class="k">{p.k}</div>
        {p.d && <div class="d">{p.d}</div>}
      </div>
      {p.children}
    </div>
  );
}

export function Num(p: { value: number; onChange: (v: number) => void; step?: number; min?: number; max?: number; unit?: string; width?: number }) {
  return (
    <span class="row" style="gap:6px;flex-wrap:nowrap">
      <input
        type="number"
        value={p.value}
        step={p.step ?? 1}
        min={p.min}
        max={p.max}
        style={p.width ? `width:${p.width}px` : undefined}
        onInput={(e) => {
          const v = parseFloat((e.target as HTMLInputElement).value);
          if (!Number.isNaN(v)) p.onChange(v);
        }}
      />
      {p.unit && <small>{p.unit}</small>}
    </span>
  );
}

export function SignalBars({ rssi }: { rssi: number }) {
  const n = rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
  return (
    <span class="bars">
      {[5, 8, 11, 14].map((h, i) => (
        <i class={i < n ? 'on' : ''} style={`height:${h}px`} />
      ))}
    </span>
  );
}

let toastSet: ((s: string) => void) | undefined;
export function toast(msg: string) {
  toastSet?.(msg);
}
export function Toaster() {
  const [msg, setMsg] = useState('');
  toastSet = (s) => {
    setMsg(s);
    setTimeout(() => setMsg(''), 2600);
  };
  return msg ? <div class="toast">{msg}</div> : null;
}

export const ZONE_COLORS = ['#0f766e', '#2563eb', '#9333ea', '#c2410c', '#15803d', '#be185d', '#0891b2', '#a16207', '#4f46e5', '#b91c1c', '#0d9488', '#7c3aed', '#ca8a04', '#db2777', '#059669', '#1d4ed8'];
export const zoneColor = (id: number) => ZONE_COLORS[(id - 1) % ZONE_COLORS.length];
