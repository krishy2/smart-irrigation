# Evapo vs competitors: functions Evapo lacks

Checked 2026-12-14 against: Rachio 3, Hunter Hydrawise (PRO-HC / HPC), Rain Bird ARC8 / ESP-ME3 + LNK2, Orbit B-hyve XR, Netro Sprite/Spark, OpenSprinkler 3.x (fw 2.2.1), Gardena smart / Bluetooth, Yardian Pro, Soildrops, Tuya/Smart Life 6/8-zone controllers.
Sources at the bottom. Vendor claims, not tested by us.

## Gaps, ranked by value to a client

| # | Function | Who has it | Effort for Evapo |
|---|---|---|---|
| 1 | **Native phone app with push alerts** (leak, valve fault, skipped run, offline) | All cloud brands (Rachio, Hydrawise, B-hyve, Netro, Rain Bird, Tuya) | Medium. Alert events already on MQTT; needs cloud push + app (or PWA web push). |
| 2 | **Voice assistants** (Alexa, Google Home; HomeKit on Rachio/Yardian) | Rachio, Hydrawise, B-hyve, Netro, Rain Bird (Alexa), Tuya | Medium. Cloud skill/action on the backend. Matter has no irrigation device type in wide use yet. |
| 3 | **Valve / wiring fault detection** (coil current: open/short, failed solenoid) | Hydrawise, OpenSprinkler (over/under-current), Rachio Valve Monitoring (paid) | Hardware: current sense on the output stage. ZoneFlow has it, cost-down board dropped it. Today only the flow-meter `no_flow` proxy. |
| 4 | **Wireless soil-moisture sensor** | Netro Whisperer, Gardena smart sensor, Soildrops, OpenSprinkler (binary) | Medium/high. Schema field `soil_sensor` exists, not implemented. Option: BLE/Zigbee sensor via HA/MQTT first. |
| 5 | **Certifications and rebates** (EPA WaterSense "smart controller" label, utility rebates) | Rachio, Hydrawise, B-hyve, Netro, Rain Bird, Yardian | Paperwork + test lab. Only relevant if selling in the US; EU needs CE/RED anyway. |
| 6 | **Contractor / installer portal** (all client sites, alerts, remote edits, customer management) | Hydrawise, Rachio Pro | Backend planned (multi-site view), API not written. |
| 7 | **Personal / local weather station input** (Tempest, Weather Underground PWS, several weather sources) | Rachio (Tempest, multiple sources), Hydrawise (public/personal/virtual stations), Netro, OpenSprinkler | Low/medium. Evapo has Open-Meteo only (also needs commercial licence or self-hosting). |
| 8 | **Battery hose-tap timer / battery valve** for gardens without wired valves | Rachio Smart Hose Timer, B-hyve hose timers, Gardena Bluetooth valves | New hardware product line. |
| 9 | **Grow-in / new lawn program** (extra watering for N weeks after seeding or turf) | Hydrawise | Low (software). |
| 10 | **Watering restrictions** (no-water hours/days, municipal rules such as OpenSprinkler "California rule") | OpenSprinkler, Hydrawise, Rachio | Low. Evapo has odd/even, interval, weekdays, season window; no blackout window. |
| 11 | **Emailed monthly water report** | Hydrawise | Low once backend exists (usage data already on device). |
| 12 | **Yard map / zone photos in app** | Rachio | Low (web UI + photo storage). |
| 13 | **More zones in one box** (12/16, expansion modules up to 22) | Rachio 16, B-hyve 16, Rain Bird ESP-ME3 (4 to 22), Netro 12 | Partly covered: master + 3 extenders = up to 32 zones, but as several boxes. |
| 14 | **IFTTT / SmartThings / webhooks** | Rachio, OpenSprinkler (IFTTT webhooks) | Low. Home Assistant + MQTT already cover power users. |
| 15 | **Landscape lighting outputs** | Hydrawise, Rachio | Low priority. |
| 16 | Built-in camera (Yardian), Ethernet port (Yardian) | Yardian | Not worth it. |

## Where Evapo is ahead (for the advert)

- Works fully without internet or cloud account: local web UI, last-known forecast plan for 7 days offline. Most cloud brands lose weather adjustment offline (Rain Bird LNK2 per review) and need the vendor cloud for the app.
- Native local MQTT, Home Assistant discovery and a full Control4 driver. Competitors reach Control4 through third-party drivers (not verified per brand); of those above, only OpenSprinkler has MQTT.
- Per-zone FAO-56 water balance with plant, soil and slope profiles and automatic cycle/soak.
- Flow meter with leak / broken-pipe shutoff and lockout without a subscription (Hydrawise gates some features behind its paid plan; Rachio Valve Monitoring is a paid upgrade).
- Installer tools on the device: PIN-locked installer mode, zone wiring test, QR code setup on the OLED, cloud backup/clone to the next client.
- Quick water from the device buttons without a phone.
- Zone extenders and built-in Wi-Fi repeater for far gardens.
- Hungarian UI (multi-language).

## Sources

- https://knowledgelib.io/home/smart-home/smart-sprinkler-controllers/2026 (comparison of 10 controllers, 2026)
- https://rachio.com/llms.txt (Rachio products, Valve Monitoring, flow meter, Tempest, Pro)
- https://www.hunterirrigation.com/sites/default/files/2024-08/RC-173-IR-RevA-Competitive%20Advantage%20Sheets-Hydrawise-US-Web.pdf (Hydrawise features)
- https://opensprinklershop.github.io/2.2.1/221_4_manual/ (OpenSprinkler firmware 2.2.1 manual)
- https://www.netrohome.com/shop/products/whisperer (Netro Whisperer soil sensor)
- https://www.gardena.com/uk/products/watering/water-controls/smart-sensor-control-set/967986601.html (Gardena smart sensor set)
- https://store.rainbird.com/arc8-120v-8-station-cp.html (Rain Bird ARC8)
