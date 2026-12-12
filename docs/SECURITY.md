# Provisioning, security and OTA

## 1. Factory provisioning (per unit)

Done once at the end of production by a script over USB:

1. Flash bootloader, partition table and signed firmware.
2. Generate on the PC and write to the device: serial number, device ID, unique setup password, claim code, cloud client certificate + key (signed by our device CA).
3. Burn eFuses: secure boot v2 key digest, flash encryption (release mode), disable JTAG, disable UART download mode (or set to secure).
4. Print label: model, serial, QR (setup Wi-Fi SSID + password, claim code).

Records (serial, device ID, certificate fingerprint) go into the backend database. Private keys never leave the unit.

## 2. First setup (client side)

1. Power on unprovisioned → SoftAP `Irrigation-XXXX`, WPA2 with the label password (not open). OLED shows SSID and a QR.
2. Phone joins (scan QR) → captive portal opens the setup wizard (also at `http://192.168.4.1`).
3. Wizard: Wi-Fi network (scan list) or Ethernet, admin password, location (map pin or browser geolocation), time zone (auto from location), zones (count, names, type), optional cloud claim, optional MQTT broker.
4. Device joins Wi-Fi, shows its IP and `irrigation-XXXX.local` on the OLED and in the wizard.

AP fallback: if the configured Wi-Fi is unavailable for 5 min, the AP comes back up (with the label password) while the device keeps retrying the station connection and keeps watering on schedule. A long button press (10 s) also starts the AP; 30 s does a factory reset (config wipe, keys kept).

Control4 tablets can do the setup too: same wizard, opened in the WebView or a browser on the AP.

## 3. Local access control

- Admin password required for config changes; `viewer` role optional.
- API tokens (Control4 WebView login, scripts) with scopes; revocable.
- Login rate limiting, session timeout.
- LAN traffic is HTTP by default. HTTPS with a self-signed certificate is offered as an option, but browsers warn on it, so it is not the default. Credentials are never sent in URLs except the Control4 kiosk token (scope `control`, revocable).
- Local MQTT: username/password; TLS optional if the broker supports it.

## 4. Device hardening (ESP32)

- Secure Boot v2 (RSA-3072 or ECDSA) and flash encryption in release mode on production units. Dev units: development mode.
- NVS encryption for credentials.
- Anti-rollback via eFuse security version for security fixes.
- No debug console on production builds; logs only via the web UI (admin).
- Watchdogs on all tasks; outputs off on reset.

## 5. OTA

- Two app partitions; `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`: new image must pass a self-test (Wi-Fi, outputs off, config readable) within 60 s or the bootloader rolls back.
- Images signed (secure boot key); the device rejects unsigned or downgraded images.
- **Cloud OTA**: device checks a manifest (`/ota/<model>/<channel>.json`: version, URL, SHA-256, min version) daily over HTTPS; channels `stable`, `beta`; staged rollout by percentage in the backend.
- **Local OTA**: upload `.bin` in the web UI (admin). Same signature check.
- Never updates while a zone is running; defers to a quiet window (default 02:00–04:00, avoiding scheduled runs).
- The web UI is embedded in the firmware image, so UI and API versions always match.

## 6. Cloud

- Device ↔ broker: mTLS, device certificate CN = device ID; ACL limits a device to `irrig/<own id>/#`.
- User ↔ broker: JWT, ACL to the claimed devices only.
- Device can be unclaimed by factory reset or from the account.
- Backups of config optional (client opt-in).
