// Screenshots of the demo build (mock API). Needs Chrome: CHROME=/path/to/chrome
import { createServer } from 'node:http';
import { readFileSync } from 'node:fs';
import puppeteer from 'puppeteer-core';

const html = readFileSync('dist-demo/index.html');
const server = createServer((_, res) => { res.setHeader('Content-Type', 'text/html'); res.end(html); }).listen(4599);
const browser = await puppeteer.launch({ executablePath: process.env.CHROME ?? '/usr/bin/google-chrome', args: ['--no-sandbox'] });
const out = process.env.OUT ?? '../docs/screenshots';

const shots = [
  // name, query, hash, width, height, scheme, action
  ['dashboard-running', '', '/', 1280, 860],
  ['dashboard-phone', '', '/', 390, 844, 'light', null, 2],
  ['program-editor', '?idle=1', '/programs/1', 1280, 1250],
  ['program-editor-phone', '?idle=1', '/programs/2', 390, 1500, 'light', null, 2],
  ['programs', '?idle=1', '/programs', 1280, 900],
  ['zones', '', '/zones', 1280, 760],
  ['zone-edit', '', '/zones', 1280, 900, 'light', 'zone'],
  ['history', '', '/history', 1280, 760],
  ['settings', '', '/settings', 1280, 1180],
  ['setup-wifi', '?setup=1&step=1', '/', 390, 844, 'light', null, 2],
  ['setup-welcome', '?setup=1', '/', 390, 844, 'light', null, 2],
  ['dashboard-dark', '?idle=1', '/', 1280, 860, 'dark'],
  ['kiosk-control4', '?kiosk=1', '/', 1024, 600],
  ['settings-winter', '?idle=1', '/settings', 1280, 1400, 'light', 'winter'],
  // Sonoff 4CH R2 (ESP8285) firmware
  ['sonoff-dashboard', '?board=sonoff', '/', 1280, 860],
  ['sonoff-dashboard-winter', '?board=sonoff&idle=1&winter=1', '/', 1280, 860],
  ['sonoff-dashboard-phone', '?board=sonoff', '/', 390, 844, 'light', null, 2],
  ['sonoff-program-editor', '?board=sonoff&idle=1', '/programs/2', 1280, 1250],
  ['sonoff-zones', '?board=sonoff', '/zones', 1280, 640],
  ['sonoff-settings', '?board=sonoff&idle=1', '/settings', 1280, 1400],
];

for (const [name, query, hash, w, h, scheme = 'light', action = null, dpr = 1] of shots) {
  const page = await browser.newPage();
  await page.setViewport({ width: w, height: h, deviceScaleFactor: dpr });
  await page.emulateMediaFeatures([{ name: 'prefers-color-scheme', value: scheme }]);
  await page.goto(`http://localhost:4599/${query}#${hash}`, { waitUntil: 'networkidle0' });
  await new Promise((r) => setTimeout(r, 600));
  if (action === 'zone') {
    const items = await page.$$('.item.clickable');
    await items[0].click();
    await new Promise((r) => setTimeout(r, 300));
  }
  await page.screenshot({ path: `${out}/${name}.png` });
  await page.close();
  console.log('saved', name);
}
await browser.close();
server.close();
