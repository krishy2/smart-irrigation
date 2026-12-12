# Web UI

Preact + Vite + TypeScript single-page app. The build is one self-contained `index.html`, gzipped (~23 KB) and embedded in the ESP32 firmware. The same UI is meant to be served by the cloud relay and shown in the Control4 webview (`#kiosk`).

```sh
npm ci
npm run dev                       # mock data, no device needed
DEVICE=http://192.168.4.1 npm run dev   # proxy API to a real device
npm run build                     # dist/index.html + .gz for the firmware
npm run screenshots               # regenerates ../docs/screenshots (needs Chrome)
```

Pages: dashboard, zones, programs + sequence editor (start times, day modes, seasonal %, cycle/soak preview), history, settings, setup wizard, login.

Mock data lives in `src/mock.ts` and is only bundled in dev/demo builds.

## Simulator

`npm run sim` (dev server) or `npm run build:sim` (one file in `dist-sim/`) runs the real UI against
`src/mock.ts`, a simulated controller in the browser: simulated clock, scheduled starts with skip rules,
cycle/soak run queue, rain delay, winter shutdown, manual runs and history. A floating panel
(`src/sim.ts`) switches between the ESP32 8-zone and Sonoff 4CH R2 hardware, scenarios (watering, idle,
rain forecast, winter shutdown, first-time setup, password login), clock speed and the rain sensor.
Neither file is in the firmware build.
