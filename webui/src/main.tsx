import { render } from 'preact';
import { useEffect, useState } from 'preact/hooks';
import './style.css';
import { connectSocket, kiosk, refresh, useStore } from './api';
import { Toaster } from './components';
import { t } from './i18n';
import { Dashboard } from './pages/Dashboard';
import { History } from './pages/History';
import { Login } from './pages/Login';
import { ProgramEditor } from './pages/ProgramEditor';
import { Programs } from './pages/Programs';
import { SettingsPage } from './pages/Settings';
import { Setup } from './pages/Setup';
import { Zones } from './pages/Zones';
import { ExtenderHome } from './pages/Link';
import { Installer } from './pages/Installer';

function useHash() {
  const [h, set] = useState(location.hash.slice(1) || '/');
  useEffect(() => {
    const f = () => set(location.hash.slice(1) || '/');
    addEventListener('hashchange', f);
    return () => removeEventListener('hashchange', f);
  }, []);
  return h;
}

const NAV: [string, string, string][] = [
  ['/', '◉', t('Home')],
  ['/programs', '☰', t('Programs')],
  ['/zones', '◫', t('Zones')],
  ['/history', '◷', t('History')],
  ['/settings', '⚙', t('Settings')],
];

function App() {
  const s = useStore();
  const path = useHash();
  useEffect(() => {
    refresh().then(connectSocket);
  }, []);

  if (!s.info) return <div class="center muted">{t('Connecting…')}</div>;
  if (!s.info.provisioned) return <Setup />;
  if (s.unauthorized) return <Login />;

  const ext = s.info.role === 'extender';
  const nav = ext ? NAV.filter(([p]) => p === '/' || p === '/settings') : NAV;
  let page;
  const m = path.match(/^\/programs\/(\w+)$/);
  if (ext) page = path === '/settings' ? <SettingsPage /> : <ExtenderHome />;
  else if (m) page = <ProgramEditor id={m[1]} />;
  else if (path === '/programs') page = <Programs />;
  else if (path === '/zones') page = <Zones />;
  else if (path === '/history') page = <History />;
  else if (path === '/settings') page = <SettingsPage />;
  else if (path === '/installer' && s.info.caps?.installer) page = <Installer />;
  else page = <Dashboard />;

  const active = (p: string) => (p === '/' ? path === '/' : path.startsWith(p) || (p === '/settings' && path === '/installer')) ? 'active' : '';
  return (
    <div class={`app ${kiosk ? 'kiosk' : ''}`}>
      <nav class="nav">
        <div class="brand">
          <div class="logo">💧</div>
          <div>
            <div>{s.info.name}</div>
            <small style="font-weight:400">{ext ? t('Zone extender') : s.info.model} · {s.connected ? t('online') : t('reconnecting')}</small>
          </div>
        </div>
        {nav.map(([p, i, l]) => (
          <a href={`#${p}`} class={active(p)}>
            <span>{i}</span> {l}
          </a>
        ))}
        <div class="foot">{t('Firmware {0}', s.info.fw)}</div>
      </nav>
      <main class="main">{page}</main>
      <nav class="tabbar">
        {nav.map(([p, i, l]) => (
          <a href={`#${p}`} class={active(p)}>
            <span class="ico">{i}</span>
            {l}
          </a>
        ))}
      </nav>
      <Toaster />
    </div>
  );
}

render(<App />, document.getElementById('app')!);
if (__SIM__) import('./sim');
