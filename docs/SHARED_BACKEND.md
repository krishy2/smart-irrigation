# Shared IoT backend (LG Remote + Smart Irrigation)

One backend serves both products: accounts, device registry, claiming, MQTT broker, API, web apps and OTA.
Both products have a native app and a web page. The same file lives in both repositories:
`LG-remote/docs/SHARED_BACKEND.md` and `smart-irrigation/docs/SHARED_BACKEND.md`. Keep them identical.

> **Pending Chris's confirmation**
> - Repository name: **`iot-cloud`** (working name, not created yet). The code described here goes there.
> - Hostname: **`mqtt.control-pro.co.uk`** for everything, with `lg-mqtt.control-pro.co.uk` kept as an alias
>   (both names on the certificate), so shipped LG apps and boards keep working.

Status: design. Nothing in this document is deployed yet. The live LG broker is still `LG-remote/server`
(see [Migration](#8-migration)).

## 1. Rules

- **ESP devices talk MQTT only.** No HTTP or WebSocket API on the device side for cloud traffic.
  The two exceptions are downloads the device starts itself: the OTA image (HTTPS) and the weather forecast.
- **Apps and web pages may use anything** to reach the server: REST for accounts and management,
  MQTT (native apps over TLS, browsers over WebSocket) for live state and commands.
- The cloud is optional. Every device works fully on its LAN without it.
- The irrigation Sonoff (ESP8285) is LAN-only, has no TLS and never connects to this backend.

## 2. Components

```
                        ┌──────────────────── one VPS (docker compose) ───────────────────┐
 ESP32 irrigation ──────┼─► :8884 MQTT + mTLS ─┐                                           │
 LG ESPHome board ──────┼─► :8883 MQTT + TLS ──┤                                           │
 Native apps ───────────┼─► :8883 MQTT + TLS ──┼─► Mosquitto 2 + go-auth ──► PostgreSQL ◄──┤
                        │                      │          ▲                     ▲          │
 Browsers ──── :443 ────┼─► Caddy ─ /mqtt (WSS) ┘          │ service account    │          │
 Native apps ─ :443 ────┼─►       ─ /api ──────────► API (Go) ──────────────────┘          │
                        │         ─ /lg/, /irrigation/ (web apps, static)                  │
                        │         ─ /ota/ (firmware images, static)                        │
                        └──────────────────────────────────────────────────────────────────┘
```

| Component | Job |
|---|---|
| **Mosquitto 2 + mosquitto-go-auth** | MQTT broker. go-auth checks device passwords and user JWTs against PostgreSQL, and every publish/subscribe against the ACL view. |
| **PostgreSQL 16** | Single source of truth: users, devices, ownership, claims, OTA releases, audit log. |
| **API (Go, one binary)** | Accounts, login, MQTT tokens, claiming, sharing, device list, OTA manifest, admin. Holds one MQTT service account for claim offers and fleet messages. |
| **Caddy** | HTTPS on 443: `/api` → API, `/mqtt` → Mosquitto WebSocket listener, static web apps and OTA files. |
| **certbot** (host) | One Let's Encrypt certificate for the hostname(s), used by Caddy and Mosquitto. The deploy hook reloads both. Kept from `LG-remote/server`. |
| **Device CA** (offline) | Signs irrigation device client certificates at the flash station. Its private key never goes on the server. |
| **Admin CLI** | Replaces `acremote-admin`: talks to the API (or the DB directly on the box). |

### Ports

| Port | Who | Auth |
|---|---|---|
| 443 | Browsers (REST + MQTT over WSS), native apps (REST) | JWT |
| 8883 | LG boards (password), native apps (JWT) | TLS server cert (Let's Encrypt) + username/password or JWT |
| 8884 | Irrigation ESP32 | mTLS: client certificate from our device CA, CN = device id |
| 80 | Let's Encrypt HTTP-01, redirect to 443 | none |
| 1883 | localhost only (debugging) | password |

There is **no public plain-MQTT port**. Mosquitto cannot make client certificates optional on a listener,
which is why mTLS devices get their own port.

## 3. Products, devices and topics

Each product has its own topic root. Device ids are globally unique serials assigned at the flash station
(not MAC suffixes, which collide at a few thousand units).

| Product | Root | Device auth | Device id example |
|---|---|---|---|
| `lg-ac` | `lg/<id>/…` | username = id, password from the factory partition (PBKDF2 in DB) | `lg7k2m9q4x` |
| `irrigation` | `irrig/<id>/…` | X.509 client cert, CN = id | `ir3h8w2c6n` |

Topic contracts stay in each product repo: `LG-remote/docs/mqtt-topics.md` and
`smart-irrigation/docs/MQTT.md`. The backend only needs the per-direction rules below.

### ACL rules (per device id)

| Who | Read / subscribe | Write |
|---|---|---|
| LG device | `lg/<id>/+/+/command`, `lg/<id>/+/+/+/command`, `lg/<id>/sys/#` | `lg/<id>/status`, `lg/<id>/+/+/state`, `lg/<id>/+/+/+/state`, `lg/<id>/claim/offer` |
| LG user (owner/guest) | `lg/<id>/#` | `lg/<id>/+/+/command`, `lg/<id>/+/+/+/command` |
| Irrigation device | `irrig/<id>/cmd/#`, `irrig/<id>/rpc/req`, `irrig/<id>/sys/#` | `irrig/<id>/status`, `info`, `state/#`, `config/#`, `event/#`, `irrig/<id>/rpc/res/+/#`, `irrig/<id>/claim/offer` |
| Irrigation user | `irrig/<id>/status`, `info`, `state/#`, `config/#`, `event/#`, `irrig/<id>/rpc/res/<user id>/#` | `irrig/<id>/cmd/#`, `irrig/<id>/rpc/req` |
| API service account | `+/+/claim/offer`, `+/+/status` | `+/+/sys/#` |

- `sys/#` carries backend → device messages: claim result, OTA available, unclaim.
- Irrigation RPC responses go to `irrig/<id>/rpc/res/<user id>/<session>`, so users of the same device cannot read
  each other's replies. The request carries `"reply":"<user id>/<session>"`; the device publishes there.
  (This replaces `rpc/res/<client>` in `smart-irrigation/docs/MQTT.md` once implemented.)
- Guests (role `guest`) get the same rights as owners but cannot share, unclaim or change cloud settings via the API.
- ACLs are rows of one SQL view (`mqtt_acl`), generated from `device`, `user_device` and `product`. go-auth caches
  results for 60 s, so a revoke takes effect within a minute; the API also kicks revoked sessions (see §7).

## 4. Data model (PostgreSQL)

```sql
product        (id text PK, topic_root text UNIQUE, device_auth text)   -- 'lg-ac'/'lg'/'password', 'irrigation'/'irrig'/'mtls'
app_user       (id uuid PK, email citext UNIQUE, password_hash text,    -- Argon2id
                is_active bool, email_verified_at, created_at)
refresh_token  (id uuid PK, user_id, token_hash, device_name, expires_at, revoked_at)
device         (id text PK, product_id, model, password_hash NULL,      -- LG only
                cert_fingerprint NULL,                                  -- irrigation only
                label_claim_hash NULL,                                  -- LG label code
                firmware_version, is_active bool, created_at, last_seen_at)
user_device    (user_id, device_id, role text CHECK (role IN ('owner','guest')), created_at,
                PRIMARY KEY (user_id, device_id))
claim_offer    (device_id PK, code_hash text, expires_at)               -- irrigation OLED codes
ota_release    (product_id, model, channel, version, url, sha256, min_version, rollout_pct, created_at)
audit_log      (id bigserial, at, actor, action, target, detail jsonb)
mqtt_acl       VIEW (username, topic, acc)                              -- acc bits: 1 read, 2 write, 4 subscribe
```

The broker connects with a read-only role (`mqtt_auth`) that can only `SELECT` from `device`, `app_user` and `mqtt_acl`.

## 5. Flows

### 5.1 User login (native app and web page)

1. `POST /api/v1/auth/login {email, password}` → access token (JWT, 15 min) + refresh token (30 days, rotating, stored hashed).
2. `POST /api/v1/mqtt/token` → MQTT JWT (HS256, `sub` = user id, `exp` = 10 min) plus broker URLs:
   `mqtts://<host>:8883` for native apps, `wss://<host>/mqtt` for browsers.
3. The client connects to MQTT with the JWT as username (go-auth `jwt` backend, `local` mode, user field = `sub`).
   Before `exp`, it fetches a new token and reconnects. A disabled user gets no new token, so it is cut off within 10 min.
4. The client subscribes to the topics of `GET /api/v1/devices` (or `lg/+/…` wildcards: the ACL filters delivery).

### 5.2 Device connection

- **Irrigation ESP32**: TLS to `:8884` with its client certificate; it verifies the server with the ISRG Root X1 and X2
  certificates bundled in the firmware. Mosquitto `use_identity_as_username true` makes the certificate CN the username.
- **LG board**: TLS to `:8883`, username = device id, password from the factory partition
  (`LG-remote/future/factory-credentials`). Ship ISRG Root X1 and X2 in the firmware.
- Both publish `status` = `online`, last will `offline`, retained.

### 5.3 Claiming

**Irrigation (code on the OLED / web UI)**
1. The user taps *Connect to cloud* on the device's local web UI (or holds the button). The device generates a random
   8-character code (alphabet without 0/O/1/I, 40 bits), shows it on the OLED and in the web UI, and publishes
   `irrig/<id>/claim/offer {"hash":"<sha256(code)>","exp":<unix>}` (valid 10 min).
2. The API service account stores it in `claim_offer`.
3. The user enters the code in the app or web page: `POST /api/v1/devices/claim {code}`. The API finds the matching
   unexpired offer, adds `user_device(owner)`, deletes the offer and publishes `irrig/<id>/sys/claim {"result":"ok"}`.
   The device shows *Connected to <email>* (masked).
4. Claim attempts are rate limited per user and per IP (5 per 10 min).

**LG (label code)**: as in `LG-remote/future`: QR = `lgac:<id>:<code>`, the hash is written to `device.label_claim_hash`
at the flash station. `POST /api/v1/devices/claim {device_id, code}`. One owner at a time; a second owner must be
invited or the first must unclaim.

**Unclaim**: from the app (`DELETE /api/v1/devices/{id}`) or by a factory reset on the device, which publishes
`<root>/<id>/claim/offer {"reset":true}`; the API then removes all owners and guests. Physical access wins.

**Sharing**: `POST /api/v1/devices/{id}/share {email, role}` (owner only). The invitee sees it after accepting.

### 5.4 OTA

1. Admin uploads an image and creates an `ota_release` (product, model, channel, version, sha256, rollout %).
2. The API publishes `<root>/<id>/sys/ota {"version","url","sha256"}` to the devices in the rollout.
3. The device downloads the image over HTTPS from `/ota/…`, checks SHA-256 and its signature (irrigation: secure boot),
   installs it in a quiet window and reports the new version in `info` / `status`.

## 6. API (v1)

| Method | Path | What |
|---|---|---|
| POST | `/auth/register`, `/auth/login`, `/auth/refresh`, `/auth/logout` | Accounts and sessions |
| POST | `/auth/password/forgot`, `/auth/password/reset` | Email reset link |
| POST | `/mqtt/token` | Short-lived MQTT JWT and broker URLs |
| GET | `/devices` | The user's devices of all products: id, product, model, name, role, online |
| PATCH | `/devices/{id}` | Rename |
| POST | `/devices/claim` | Claim with a code |
| DELETE | `/devices/{id}` | Unclaim (owner) or leave (guest) |
| POST / DELETE | `/devices/{id}/share` | Invite / remove a user |
| GET | `/ota/{product}/{model}/{channel}` | Current release manifest |
| * | `/admin/…` | Users, devices, releases, audit log (admin role) |

All under `/api/v1`. JSON. Access token in `Authorization: Bearer`. Web pages keep the refresh token in an
`HttpOnly; Secure; SameSite=Strict` cookie; native apps in the Keychain / Keystore.

## 7. Security

- No plaintext MQTT from the internet. TLS 1.2+ on every public port.
- Devices: unique credentials per unit. Irrigation private keys are generated on the device at the flash station
  (CSR signed by the offline device CA), so they never leave the unit. LG passwords exist in plaintext only in the factory partition.
- Revocation: `device.is_active = false` or removing `user_device` rows denies within the 60 s ACL cache.
  The API also publishes nothing to revoked devices. A CRL for the device CA covers stolen certificates.
- Users: Argon2id passwords, rate-limited login, short-lived MQTT tokens (no long-lived broker passwords in apps).
- fail2ban on Mosquitto and API auth failures.
- Every change by a user or admin goes to `audit_log`.
- Backups: nightly `pg_dump`, encrypted, stored off the server; Mosquitto retained state is rebuilt by devices on reconnect.
- Host: SSH keys only, ufw (22, 80, 443, 8883, 8884), unattended security upgrades.

## 8. Migration

**LG Remote** (live today on `LG-remote/server`, flat-file accounts, `<name>/` topics, user passwords):
1. Build and deploy the new stack on a new VPS. Point `mqtt.control-pro.co.uk` at it; `lg-mqtt` stays on the old broker.
2. Release an app version that logs in through the API and uses JWTs, and firmware that uses `lg/<id>/` topics.
3. Import existing boards (`registry`) as devices, re-flash them with factory credentials, and create user accounts with
   a password-reset email.
4. Move `lg-mqtt` to the new server, retire the old broker. `LG-remote/server` then points to `iot-cloud`.

**Smart Irrigation**: no live cloud yet. The ESP32 cloud client is built against this design from the start.

## 9. Sizing and operations

- Pilot: 2 vCPU / 2 GB. Low thousands of devices: 2 vCPU / 4 GB. MQTT traffic of both products is tiny; Postgres and
  the API are the main memory users.
- One `docker compose` file; certbot on the host; deploy over SSH like `LG-remote/server/deploy.sh`.
- Health: `/api/healthz`, Mosquitto `$SYS` stats, disk and certificate expiry alerts.

## 10. Risks and open points

- **mosquitto-go-auth maintenance**: releases are old; active maintenance not confirmed. Fallbacks: a small custom
  Mosquitto plugin (C, PostgreSQL), or EMQX (now under a Business Source License, terms to check).
- To verify in the pilot: go-auth behaviour with `use_identity_as_username` on the mTLS listener, and JWT-as-username
  with ESP-IDF and CocoaMQTT clients.
- Repository name and hostname (see the top of this file).
