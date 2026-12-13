// Control panel for the hosted simulator build (`npm run build:sim`): a floating card that says
// this is a simulation and lets the viewer switch board and scenario, speed up time and toggle the
// rain sensor. Not part of the device firmware or the dev/screenshot builds.
import { loggedIn } from './api';
import * as sim from './mock';
import type { Board, Scenario } from './mock';

// The hosted page runs in a sandbox where native dialogs are refused; answer them "yes".
window.confirm = () => true;
// Raw fetches to the device API (Sonoff firmware upload) go to the simulation too.
const nativeFetch = window.fetch.bind(window);
window.fetch = (input: RequestInfo | URL, init?: RequestInit) => {
  const url = typeof input === 'string' ? input : input instanceof URL ? input.pathname : input.url;
  if (url.startsWith('/api/')) return sim.mockFetch(init?.method ?? 'GET', url, undefined);
  return nativeFetch(input, init);
};

const SCENARIOS: [string, string, Partial<Scenario>][] = [
  ['watering', 'Watering now', {}],
  ['idle', 'Idle', { idle: true }],
  ['rain', 'Rain forecast', { idle: true, rain: true }],
  ['winter', 'Winter shutdown', { idle: true, winter: true }],
  ['offline', 'No internet', { idle: true, offline: true }],
  ['alert', 'Broken pipe alert', { idle: true, alert: true }],
  ['setup', 'First-time setup', { setup: true, idle: true }],
  ['login', 'Password login', { login: true }],
];
const SPEEDS = [1, 10, 60, 600];

let board: Board = sim.initialScenario.board;
let scen = 'watering';
let open = true;

const css = `
.sim{position:fixed;right:16px;bottom:16px;z-index:70;font:13px/1.4 system-ui,sans-serif;color:var(--text);background:var(--card);border:1px solid var(--line);border-radius:14px;box-shadow:0 8px 30px rgba(0,0,0,.18);width:300px;max-width:calc(100vw - 32px)}
.sim header{display:flex;align-items:center;gap:8px;padding:10px 12px;cursor:pointer;user-select:none}
.sim header b{flex:1}
.sim .dot{width:9px;height:9px;border-radius:50%;background:#e0115f}
.sim .body{padding:0 12px 12px;display:grid;gap:10px}
.sim .row{display:flex;flex-wrap:wrap;gap:6px}
.sim .lab{font-size:12px;color:var(--muted)}
.sim button{font:inherit;font-size:12px;padding:6px 9px;border-radius:8px;border:1px solid var(--line);background:transparent;color:inherit;cursor:pointer;min-height:32px}
.sim button.on{background:var(--accent);border-color:var(--accent);color:#fff}
.sim .note{font-size:12px;color:var(--muted)}
.sim .clock{font-variant-numeric:tabular-nums}
@media(max-width:820px){.sim{bottom:76px;right:8px}}
`;

const el = document.createElement('div');
el.className = 'sim';
const style = document.createElement('style');
style.textContent = css;
document.head.append(style);
document.body.append(el);

function clock() {
  const d = new Date(sim.simClock());
  return d.toLocaleString([], { weekday: 'short', hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23' });
}

function apply() {
  const s = SCENARIOS.find((x) => x[0] === scen)!;
  sim.seed({ board, winter: false, idle: false, rain: false, setup: false, login: false, offline: false, alert: false, ...s[2] });
  location.hash = '#/';
  loggedIn();
  render();
}

function render() {
  const sc = sim.scenario();
  const hasRain = board === 'esp32';
  el.innerHTML = `
    <header data-a="toggle"><span class="dot"></span><b>Simulation</b><span class="clock"></span><span>${open ? '▾' : '▸'}</span></header>
    ${open ? `<div class="body">
      <div class="note">No controller is connected. This is the real firmware web UI running against a simulated device in your browser. Changes are not saved.</div>
      <div><div class="lab">Hardware</div><div class="row">
        <button data-b="esp32" class="${board === 'esp32' ? 'on' : ''}">ESP32 · 8 zones</button>
        <button data-b="sonoff" class="${board === 'sonoff' ? 'on' : ''}">Sonoff 4CH R2</button>
      </div></div>
      <div><div class="lab">Scenario</div><div class="row">
        ${SCENARIOS.map(([k, l]) => `<button data-s="${k}" class="${scen === k ? 'on' : ''}">${l}</button>`).join('')}
      </div></div>
      <div><div class="lab">Clock speed</div><div class="row">
        ${SPEEDS.map((x) => `<button data-v="${x}" class="${sim.speed === x ? 'on' : ''}">${x}×</button>`).join('')}
        <button data-a="next">Skip to next start</button>
      </div></div>
      ${hasRain && !sc.setup ? `<div><div class="lab">Rain sensor input</div><div class="row">
        <button data-a="rain" class="${rainWet ? 'on' : ''}">${rainWet ? 'Wet (tap for dry)' : 'Dry (tap for wet)'}</button>
      </div></div>` : ''}
      ${sc.login ? '<div class="note">Any password logs in.</div>' : ''}
    </div>` : ''}`;
  tick();
}

let rainWet = false;
function tick() {
  const c = el.querySelector('.clock');
  if (c) c.textContent = clock();
}

el.addEventListener('click', (e) => {
  const b = (e.target as HTMLElement).closest('button,header') as HTMLElement | null;
  if (!b) return;
  if (b.dataset.a === 'toggle') { open = !open; return render(); }
  if (b.dataset.b) { board = b.dataset.b as Board; rainWet = false; return apply(); }
  if (b.dataset.s) { scen = b.dataset.s; rainWet = false; return apply(); }
  if (b.dataset.v) { sim.setSpeed(+b.dataset.v); return render(); }
  if (b.dataset.a === 'rain') { rainWet = !rainWet; sim.setRainSensor(rainWet); return render(); }
  if (b.dataset.a === 'next') { sim.skipToNextStart(); return render(); }
});

sim.hooks.onTick = tick;
sim.hooks.onReset = () => { loggedIn(); render(); };
render();
