// "Add to Home Screen": iOS gives pages no way to add themselves, so we show the steps.
// Android Chrome fires beforeinstallprompt only on HTTPS; on the plain-HTTP LAN page it normally
// doesn't, so the steps are the usual path there too. The prompt is used whenever it does fire.
import { useState } from 'preact/hooks';
import { kiosk, useStore } from './api';
import { Modal } from './components';
import { t } from './i18n';

const ua = navigator.userAgent;
const ios = /iPhone|iPad|iPod/.test(ua) || (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1);
const android = /Android/.test(ua);
export const phone = ios || android;

let deferred: any = null;
addEventListener('beforeinstallprompt', (e) => {
  e.preventDefault();
  deferred = e;
});

/** Already running from the home screen (or in a Control4 / kiosk view): nothing to offer. */
export const installed = () =>
  kiosk || (navigator as any).standalone === true || matchMedia('(display-mode: standalone)').matches;

const Share = () => (
  <svg width="16" height="18" viewBox="0 0 16 18" style="vertical-align:-3px" fill="none" stroke="currentColor" stroke-width="1.6">
    <path d="M8 12V1M4.5 4.5 8 1l3.5 3.5M5 7H2v10h12V7h-3" />
  </svg>
);

function Steps() {
  const other = /CriOS|FxiOS|EdgiOS/.test(ua);
  const host = useStore().info?.network.hostname;
  const byIp = /^[\d.]+$/.test(location.hostname);
  return (
    <div class="stack" style="gap:10px">
      {ios ? (
        <ol style="margin:0;padding-left:20px;line-height:1.7">
          <li>{other ? t('Tap the Share button') : t('In Safari, tap the Share button')} <Share /></li>
          <li>{t('Scroll down and tap “Add to Home Screen”')}</li>
          <li>{t('Tap “Add”')}</li>
        </ol>
      ) : android ? (
        <ol style="margin:0;padding-left:20px;line-height:1.7">
          <li>{t('In Chrome, tap the ⋮ menu (top right)')}</li>
          <li>{t('Tap “Add to Home screen”, then “Add”')}</li>
        </ol>
      ) : (
        <p style="margin:0">{t('Open this page on your phone or tablet and use “Add to Home Screen” from the browser menu.')}</p>
      )}
      {android && <small class="muted">{t('The icon opens Evapo in Chrome, not full screen: the controller has no HTTPS.')}</small>}
      {host && byIp ? (
        <small class="muted">{t('Tip: open {0} first and add that page instead, so the icon keeps working if the IP address changes (Android: depends on the phone).', `http://${host}.local`)}</small>
      ) : !host || byIp ? (
        <small class="muted">{t('The icon works only on your home Wi-Fi. Reserve the controller’s IP address in your router so it keeps working.')}</small>
      ) : (
        <small class="muted">{t('The icon works only on your home Wi-Fi.')}</small>
      )}
    </div>
  );
}

/** Button that installs or shows how to. Hidden once running from the home screen. */
export function InstallButton(p: { class?: string }) {
  const [open, setOpen] = useState(false);
  if (installed()) return null;
  const click = async () => {
    if (deferred) {
      deferred.prompt();
      deferred = null;
    } else setOpen(true);
  };
  return (
    <>
      <button class={p.class || 'btn sm'} onClick={click}>{t('Add to Home Screen')}</button>
      {open && <Modal title={t('Add Evapo to your Home Screen')} onClose={() => setOpen(false)}><Steps /></Modal>}
    </>
  );
}

/** One-time hint on phones, dismissible. */
export function InstallBanner() {
  const [hide, setHide] = useState(() => {
    try {
      return !!localStorage.getItem('a2hs');
    } catch {
      return true;
    }
  });
  if (hide || !phone || installed()) return null;
  const close = () => {
    try {
      localStorage.setItem('a2hs', '1');
    } catch {
      /* ignore */
    }
    setHide(true);
  };
  return (
    <div class="banner info">
      <span style="flex:1">{t('Open Evapo like an app from your Home Screen.')}</span>
      <InstallButton class="btn sm primary" />
      <button class="btn ghost icon sm" onClick={close} aria-label={t('Close')}>✕</button>
    </div>
  );
}
