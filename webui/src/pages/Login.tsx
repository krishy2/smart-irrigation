import { useState } from 'preact/hooks';
import { api, loggedIn, useStore } from '../api';
import { t } from '../i18n';

export function Login() {
  const { info } = useStore();
  const [pw, setPw] = useState('');
  const [err, setErr] = useState('');
  const submit = async (e: Event) => {
    e.preventDefault();
    try {
      await api('POST', '/api/login', { password: pw });
      loggedIn();
    } catch (x: any) {
      setErr(x.message);
    }
  };
  return (
    <div class="center">
      <form class="wizard" onSubmit={submit}>
        <div class="card stack">
          <div style="font-size:36px;text-align:center">💧</div>
          <h2 style="text-align:center">{info?.name}</h2>
          <label class="field">{t('Admin password')}<input type="password" autoFocus value={pw} onInput={(e) => setPw((e.target as HTMLInputElement).value)} /></label>
          {err && <div class="err">{err}</div>}
          <button class="btn primary" type="submit">{t('Sign in')}</button>
        </div>
      </form>
    </div>
  );
}
