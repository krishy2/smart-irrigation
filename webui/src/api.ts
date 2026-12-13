// HTTP API client (docs/HTTP_API.md) and a tiny global store fed by the WebSocket.
import { useEffect, useState } from 'preact/hooks';
import { t } from './i18n';
import type { Info, InstallerState, Program, State, Weather, Zone } from './types';

export class ApiError extends Error {
  constructor(public status: number, public code: string, message: string) {
    super(t(message));
  }
}

const params = new URLSearchParams(location.search);
export const kiosk = params.get('kiosk') === '1';
if (params.get('token')) sessionStorage.setItem('token', params.get('token')!);
const token = () => sessionStorage.getItem('token');

type Listener = () => void;
const listeners = new Set<Listener>();
let unauthorized = false;

export async function api<T = any>(method: string, path: string, body?: unknown): Promise<T> {
  const headers: Record<string, string> = {};
  if (body !== undefined && !(body instanceof Blob)) headers['Content-Type'] = 'application/json';
  if (token()) headers['Authorization'] = `Bearer ${token()}`;
  const init: RequestInit = {
    method,
    headers,
    credentials: 'same-origin',
    body: body === undefined ? undefined : body instanceof Blob ? body : JSON.stringify(body),
  };
  const res = __MOCK__ ? await (await import('./mock')).mockFetch(method, path, body) : await fetch(path, init);
  const data = await res.json().catch(() => ({}));
  if (res.status === 401) {
    unauthorized = true;
    emit();
  }
  if (res.status === 403 && data.error === 'installer_required' && !path.startsWith('/api/installer')) loadInstaller();
  if (!res.ok) throw new ApiError(res.status, data.error ?? 'error', data.message ?? res.statusText);
  return data as T;
}

/* ------------------------------------------------------------------ store */

interface Store {
  info?: Info;
  state?: State;
  weather?: Weather;
  zones?: Zone[];
  programs?: Program[];
  installer?: InstallerState;
  connected: boolean;
}

export const store: Store = { connected: false };

function emit() {
  listeners.forEach((l) => l());
}

export function useStore(): Store & { unauthorized: boolean } {
  const [, set] = useState(0);
  useEffect(() => {
    const l = () => set((n) => n + 1);
    listeners.add(l);
    return () => void listeners.delete(l);
  }, []);
  return { ...store, unauthorized };
}

export async function refresh(...what: ('info' | 'state' | 'weather' | 'zones' | 'programs')[]) {
  const all = what.length ? what : (['info', 'state', 'weather', 'zones', 'programs'] as const);
  await Promise.all(
    all.map(async (k) => {
      try {
        (store as any)[k] = await api('GET', `/api/${k}`);
      } catch (e) {
        if (!(e instanceof ApiError) || e.status !== 401) console.warn(k, e);
      }
    }),
  );
  if (store.info?.caps?.installer && store.info.provisioned) await loadInstaller();
  emit();
}

/* Installer mode (ESP32): with a PIN set, advanced setup is hidden until unlocked. */
export async function loadInstaller() {
  try {
    store.installer = await api<InstallerState>('GET', '/api/installer');
  } catch {
    /* not logged in */
  }
  emit();
}

export function setInstaller(i: InstallerState) {
  store.installer = i;
  if (store.info) store.info.installer_pin = i.pin_set;
  emit();
}

/** Advanced setup visible: device without installer mode, no PIN set, or unlocked. */
export function advanced(): boolean {
  const i = store.info;
  if (!i?.caps?.installer) return true;
  if (store.installer) return !store.installer.pin_set || store.installer.unlocked;
  return !i.installer_pin;
}

export function loggedIn() {
  unauthorized = false;
  refresh().then(connectSocket);
}

let ws: WebSocket | { close(): void } | undefined;
let poll: ReturnType<typeof setInterval> | undefined;
export function connectSocket() {
  ws?.close();
  if (poll) clearInterval(poll);
  if (store.info?.caps?.ws === false) {
    // Devices without WebSocket (Sonoff/ESP8285): poll the state.
    let lastSkip = '';
    const tick = async () => {
      try {
        store.state = await api<State>('GET', '/api/state');
        store.connected = true;
        const k = JSON.stringify(store.state?.last_skip) + store.state?.running.program;
        if (k !== lastSkip) { lastSkip = k; refresh('weather'); }
      } catch {
        store.connected = false;
      }
      emit();
    };
    tick();
    poll = setInterval(tick, 2000);
    ws = { close: () => poll && clearInterval(poll) };
    return;
  }
  const onMessage = (msg: { topic: string; data: any }) => {
    if (msg.topic === 'state') store.state = msg.data;
    if (msg.topic === 'event' && ['program_end', 'skip', 'zone_stop'].includes(msg.data.type)) refresh('weather');
    emit();
  };
  if (__MOCK__) {
    import('./mock').then((m) => (ws = m.mockSocket(onMessage)));
    store.connected = true;
    return;
  }
  const url = `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/api/ws${token() ? `?token=${token()}` : ''}`;
  const s = new WebSocket(url);
  ws = s;
  s.onopen = () => {
    store.connected = true;
    refresh('state');
  };
  s.onmessage = (e) => onMessage(JSON.parse(e.data));
  s.onclose = () => {
    store.connected = false;
    emit();
    if (ws === s) setTimeout(connectSocket, 3000);
  };
}
