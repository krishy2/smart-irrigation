# Shared IoT backend (multi-product platform)

One backend for all our connected products: accounts, device registry, claiming, MQTT broker, API, web apps and OTA.
It is product-agnostic: a product is a row in the product registry plus its ACL templates, so new projects join
without backend code changes (see [Adding a product](#9-adding-a-product)). The first two products are **LG Remote**
and **Evapo**; each has a native app and a web page. The same file lives in three repositories:
`controlpro-iot-cloud/docs/SHARED_BACKEND.md` (the code), `LG-remote/docs/SHARED_BACKEND.md` and
`evapo/docs/SHARED_BACKEND.md`. Keep them identical.

> - Code: **`krishy2/controlpro-iot-cloud`** (private).
> - Hostname: **`mqtt.control-pro.co.uk`** for everything, with `lg-mqtt.control-pro.co.uk` kept as an alias
>   (both names on the certificate), so shipped LG apps and boards keep working.

Status: pilot stack in `controlpro-iot-cloud` (broker, database, product registry, device CA, admin CLI, schema for
sites, installer access and config backups; API not built yet). Nothing is deployed yet. The live LG broker is still `LG-remote/server`
(see [Migration](#8-migration)).

## 1. Rules

- **ESP devices talk MQTT only.** No HTTP or WebSocket API on the device side for cloud traffic.
  The two exceptions are downloads the device starts itself: the OTA image (HTTPS) and the weather forecast.
- **Apps and web pages may use anything** to reach the server: REST for accounts and management,
  MQTT (native apps over TLS, browsers over WebSocket) for live state and commands.
- The cloud is optional. Every device works fully on its LAN without it.
- **The platform core holds no product-specific code.** Topic roots, device auth mode, ACLs, claim method, OTA channels
  and branding come from the product registry (data). Product logic lives on the device and in the product's apps.
- Every product follows the platform topic conventions in §3 (`status`, `sys/#`, `claim/offer`, and optionally
  `summary`, `backup/…` and `notify`).
- **Config backups never contain secrets** (Wi-Fi passwords, credentials, keys, pairing codes), so a backup can be
  stored in the cloud, downloaded as a file and cloned to another unit safely.
- **Push notifications are sent by the backend to the apps.** Devices only report what happened (`notify`, §5.7).
- The Evapo Sonoff (ESP8285) is LAN-only, has no TLS and never connects to this backend.

## 2. Components

```
                        ┌──────────────────── one VPS (docker compose) ───────────────────┐
 mTLS devices (Evapo) ──┼─► :8884 MQTT + mTLS ─┐                                           │
 password devices (LG) ─┼─► :8883 MQTT + TLS ──┤                                           │
 Native apps ───────────┼─► :8883 MQTT + TLS ──┼─► Mosquitto 2 + go-auth ──► PostgreSQL ◄──┤
                        │                      │          ▲                     ▲          │
 Browsers ──── :443 ────┼─► Caddy ─ /mqtt (WSS) ┘          │ service account    │          │
 Native apps ─ :443 ────┼─►       ─ /api ──────────► API (Go) ──────────────────┘          │
                        │         ─ /<web_path>/ (one web app per product, static)        │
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
| **Device CA** (offline) | Signs Evapo device client certificates at the flash station. Its private key never goes on the server. |
| **Admin CLI** | Replaces `acremote-admin`: talks to the API (or the DB directly on the box). |

### Ports

| Port | Who | Auth |
|---|---|---|
| 443 | Browsers (REST + MQTT over WSS), native apps (REST) | JWT |
| 8883 | `password` devices (LG boards), native apps (JWT) | TLS server cert (Let's Encrypt) + username/password or JWT |
| 8884 | `mtls` devices (Evapo ESP32) | mTLS: client certificate from our device CA, CN = device id |
| 80 | Let's Encrypt HTTP-01, redirect to 443 | none |
| 1883 | localhost only (debugging) | password |

There is **no public plain-MQTT port**. Mosquitto cannot make client certificates optional on a listener,
which is why mTLS devices get their own port.

## 3. Products, devices and topics

### 3.1 Product registry

Each product is one row in `product` (see §4), managed through the admin API/CLI:

| Field | Meaning | LG Remote | Evapo |
|---|---|---|---|
| `id` | Stable product key | `lg-ac` | `evapo` |
| `display_name` | Shown in apps, emails | LG Remote | Evapo |
| `topic_root` | First topic level, unique | `lg` | `evapo` |
| `id_prefix` | Device id prefix, unique | `lg` | `ev` |
| `device_auth` | `password` (username = id, PBKDF2 hash) or `mtls` (client cert from our device CA, CN = id) | `password` | `mtls` |
| `claim_mode` | `label` (code printed on the unit) or `display` (one-time code shown by the device) | `label` | `display` |
| `ota_channels` | Allowed release channels | `stable`, `beta` | `stable`, `beta` |
| `web_path` | Hosted web app at `https://<host>/<web_path>/` | `lg` | `evapo` |
| `email_from`, `support_url` | Branding for account emails | per product | per product |
| `signup_open` | Whether new accounts can register from this product's apps | yes | yes |

Accounts are shared: one login sees the devices of every product it owns or was invited to. Each app filters
`GET /devices` by its own `product` id.

### 3.2 Platform topic conventions (all products)

Every device lives under `<topic_root>/<device id>/`. Device ids are globally unique serials assigned at the flash
station: `<id_prefix>` + 8 random base32 characters (not MAC suffixes, which collide at a few thousand units).

| Topic (relative to `<root>/<id>/`) | Direction | Use |
|---|---|---|
| `status` | device → | `online` / `offline` (last will), retained. Required. |
| `claim/offer` | device → | Claim code hash, or `{"reset":true}` after a factory reset (§5.3) |
| `sys/#` | backend → device | Claim result, OTA available, unclaim, `sys/backup`, `sys/restore`, future platform messages |
| `summary` | device → | One-line health for the multi-site view, retained (§5.5). Optional. |
| `backup/data` | device → | Config backup envelope (§5.6). Optional. |
| `backup/result` | device → | Result of `sys/backup` / `sys/restore` (§5.6). Optional. |
| `notify` | device → | Something the user may want a push notification for (§5.7). Optional. |
| everything else | product-defined | Described in the product's own topic contract |

Only the platform may publish `status`, `summary`, `notify`, `claim/…`, `backup/…` and `sys/…`: the database refuses
product templates that write there.

Topic contracts stay in each product repo: `LG-remote/docs/mqtt-topics.md` and `evapo/docs/MQTT.md`
(`krishy2/evapo`, formerly `smart-irrigation`).

### 3.3 ACL templates

ACLs are data, not code. Each product has rows in `acl_template (product_id, subject, pattern, acc)`:

- `subject`: `device`, `owner`, `installer` or `guest` (the user's effective role on the device, §5.5).
- `pattern`: an MQTT topic filter with placeholders `{root}`, `{id}` (the device id) and `{user}` (the user id).
- `acc`: bits 1 read, 2 write, 4 subscribe (as go-auth passes them).

The `mqtt_acl` view expands the templates for every active device and every row of the `device_access` view
(owners, guests and live access grants, §5.5). The platform adds its own rows for all products: device writes
`{root}/{id}/status`, `claim/offer`, `summary`, `notify`, `backup/data` and `backup/result`, device reads
`{root}/{id}/sys/+`; every user with access reads `{root}/{id}/summary`; the API service account reads
`+/+/claim/offer`, `+/+/status`, `+/+/summary`, `+/+/notify`, `+/+/backup/+` and writes `+/+/sys/+`.
Users never touch `backup/…`: backups and restores go through the API.
Products never get rights outside their own `{root}/{id}/`, which the admin API checks when a template is saved.

Current templates (platform rows not repeated):

| Product, subject | Read / subscribe | Write |
|---|---|---|
| LG, device | `{root}/{id}/+/+/command`, `{root}/{id}/+/+/+/command` | `{root}/{id}/+/+/state`, `{root}/{id}/+/+/+/state` |
| LG, owner + installer + guest | `{root}/{id}/#` | `{root}/{id}/+/+/command`, `{root}/{id}/+/+/+/command` |
| Evapo, device | `{root}/{id}/cmd/#`, `{root}/{id}/rpc/req` | `{root}/{id}/info`, `state/#`, `config/#`, `event/#`, `{root}/{id}/rpc/res/+/#` |
| Evapo, owner + installer + guest | `{root}/{id}/status`, `info`, `state/#`, `config/#`, `event/#`, `{root}/{id}/rpc/res/{user}/#` | `{root}/{id}/cmd/#`, `{root}/{id}/rpc/req` |

- Evapo RPC responses go to `evapo/<id>/rpc/res/<user id>/<session>`, so users of the same device cannot read
  each other's replies. The request carries `"reply":"<user id>/<session>"`; the device publishes there.
  (This replaces `rpc/res/<client>` in `evapo/docs/MQTT.md` once implemented.) Other products can reuse this RPC pattern.
- Guest and installer rights are whatever the product's `guest` and `installer` rows say (a product can make guests
  read-only). In the API, only owners can share, grant installer access, unclaim, hand over or change cloud settings;
  installers can also back up and restore (§5.5).
- go-auth caches ACL results for 60 s, so a revoke takes effect within a minute; the API also kicks revoked sessions (see §7).

## 4. Data model (PostgreSQL)

```sql
product        (id text PK, display_name, topic_root text UNIQUE, id_prefix text UNIQUE,
                device_auth text CHECK (device_auth IN ('password','mtls')),
                claim_mode text CHECK (claim_mode IN ('label','display')),
                ota_channels text[], web_path text UNIQUE, email_from, support_url,
                signup_open bool, is_active bool, created_at)                       -- see §3.1
acl_template   (product_id, subject text CHECK (subject IN ('device','owner','guest')),
                pattern text, acc int)                                              -- see §3.3
product_model  (product_id, model text, display_name)                               -- e.g. evapo/EVAPO-4, EVAPO-8
app_user       (id uuid PK, email citext UNIQUE, password_hash text,    -- Argon2id
                is_active bool, email_verified_at, created_at)
refresh_token  (id uuid PK, user_id, token_hash, device_name, expires_at, revoked_at)
device         (id text PK, product_id, model, name, password_hash NULL, -- device_auth = password
                cert_fingerprint NULL,                                  -- device_auth = mtls
                label_claim_hash NULL,                                  -- claim_mode = label
                firmware_version, is_active bool, created_at, last_seen_at,
                site_id NULL, summary jsonb, summary_at)                -- last `summary` message
user_device    (user_id, device_id, role text CHECK (role IN ('owner','guest')), created_at,
                PRIMARY KEY (user_id, device_id))
site           (id uuid PK, owner_id, name, address, lat, lon, timezone, notes, created_at)   -- a garden / house
org            (id uuid PK, name, code text UNIQUE, is_active, created_at)   -- installer / gardener company
org_member     (org_id, user_id, role text CHECK (role IN ('admin','tech')))
access_grant   (id uuid PK, device_id | site_id, grantee_user | grantee_org,
                role text CHECK (role IN ('installer','guest')), granted_by,
                created_at, accepted_at, expires_at, revoked_at)         -- delegated access (§5.5)
device_access  VIEW (user_id, device_id, role, via)                     -- effective role: owner > installer > guest
config_backup  (id uuid PK, product_id, model, source_device NULL, owner_user | owner_org,
                kind text CHECK (kind IN ('auto','manual','pre_restore','upload','template')),
                name, fw_version, schema_v, size (≤ 64 KB), sha256, data jsonb, created_by, created_at)
backup_job     (id uuid PK, device_id, kind ('backup'|'restore'), backup_id, requested_by,
                status ('sent','done','failed','timeout'), error, created_at, finished_at)
claim_offer    (device_id PK, code_hash text, expires_at)               -- claim_mode = display
ota_release    (product_id, model, channel, version, url, sha256, min_version, rollout_pct, created_at)
audit_log      (id bigserial, at, actor, action, target, detail jsonb)
mqtt_acl       VIEW (username, topic, acc)                              -- acc bits: 1 read, 2 write, 4 subscribe
```

The broker connects with a read-only role (`mqtt_auth`) that can only `SELECT` from the views `mqtt_password`,
`mqtt_acl` and `mqtt_jwt_user`.
No table has product-specific columns beyond the auth and claim modes above; a product that needs more per-device
metadata stores it in its own topics or in a future `device.attrs jsonb`.

## 5. Flows

### 5.1 User login (native app and web page)

1. `POST /api/v1/auth/login {email, password}` → access token (JWT, 15 min) + refresh token (30 days, rotating, stored hashed).
2. `POST /api/v1/mqtt/token` → MQTT JWT (HS256, `sub` = user id, `exp` = 10 min) plus broker URLs:
   `mqtts://<host>:8883` for native apps, `wss://<host>/mqtt` for browsers.
3. The client connects to MQTT with the JWT as username (go-auth `jwt` backend, `local` mode, user field = `sub`).
   Before `exp`, it fetches a new token and reconnects. A disabled user gets no new token, so it is cut off within 10 min.
4. The client subscribes per device, to the topics of `GET /api/v1/devices`. Wildcards across devices (`lg/+/…`) are
   expected to be refused (go-auth checks the subscription filter against the ACL rows; verify in the pilot).

### 5.2 Device connection

- **Evapo ESP32**: TLS to `:8884` with its client certificate; it verifies the server with the ISRG Root X1 and X2
  certificates bundled in the firmware. Mosquitto `use_identity_as_username true` makes the certificate CN the username.
- **LG board**: TLS to `:8883`, username = device id, password from the factory partition
  (a 256-byte blob `<device id>\n<password>\n`, zero padded, written by `iotctl device add` to `out/<id>/unit.bin`;
  the firmware reads it at boot). Ship ISRG Root X1 and X2 in the firmware.
- Both publish `status` = `online`, last will `offline`, retained.

### 5.3 Claiming

**Display claim** (`claim_mode = display`, e.g. Evapo: code on the OLED / local web UI)
1. The user taps *Connect to cloud* on the device's local web UI (or holds the button). The device generates a random
   8-character code (alphabet without 0/O/1/I, 40 bits), shows it on the OLED and in the web UI, and publishes
   `evapo/<id>/claim/offer {"hash":"<sha256(code)>","exp":<unix>}` (valid 10 min).
2. The API service account stores it in `claim_offer`.
3. The user enters the code in the app or web page: `POST /api/v1/devices/claim {code}`. The API finds the matching
   unexpired offer, adds `user_device(owner)`, deletes the offer and publishes `evapo/<id>/sys/claim {"result":"ok"}`.
   The device shows *Connected to <email>* (masked).
4. Claim attempts are rate limited per user and per IP (5 per 10 min).

**Label claim** (`claim_mode = label`, e.g. LG): QR = `<product id>:<device id>:<code>`, the hash is written to `device.label_claim_hash`
at the flash station. `POST /api/v1/devices/claim {device_id, code}`. One owner at a time; a second owner must be
invited or the first must unclaim.

**Unclaim**: from the app (`DELETE /api/v1/devices/{id}`) or by a factory reset on the device, which publishes
`<root>/<id>/claim/offer {"reset":true}`; the API then removes all owners and guests. Physical access wins.

**Sharing**: `POST /api/v1/devices/{id}/share {email, role}` (owner only). The invitee sees it after accepting.

### 5.4 OTA

1. Admin uploads an image and creates an `ota_release` (product, model, channel, version, sha256, rollout %).
2. The API publishes `<root>/<id>/sys/ota {"version","url","sha256"}` to the devices in the rollout.
3. The device downloads the image over HTTPS from `/ota/…`, checks SHA-256 and its signature (Evapo: secure boot),
   installs it in a quiet window and reports the new version in `info` / `status`.

### 5.5 Sites, installers and the multi-site view

**Roles on a device** (one effective role per user, highest wins):

| | owner | installer | guest |
|---|---|---|---|
| See state, history, usage | yes | yes | yes |
| Operate (run, stop, pause, rain delay) | yes | yes | product decides (`guest` ACL rows) |
| Setup (zones, programs, settings, installer pages) | yes | yes | product decides |
| Back up, restore, clone a backup onto the device | yes | yes | no |
| Share with guests, grant or revoke installers, unclaim, hand over, delete backups | yes | no | no |
| See the device's access and audit list | yes | own entries | no |

**Sites.** A site is a place (a garden, a house) owned by one account. It groups devices of any product (an Evapo and
two LG units at the same villa). Devices without a site appear under *No site*. Moving a device into a site needs
the owner of both.

**Installer companies (orgs).** An installer or gardener creates an org in the app and gets an 8-character org code
(same alphabet as claim codes). Org admins add technicians by email (`admin` manages members, grants and templates;
`tech` works on sites). One person can be in several orgs, and an installer can also work alone, without an org.

**Granting access.** The owner opens a site or device, taps *Give installer access* and enters the installer's email
or org code. That creates a pending `access_grant`; it gives no rights until the installer (or an org admin)
accepts it. A grant has an optional end date (for example a one-season contract). The owner can revoke it at any
time and sees every grant, its acceptance and the installer's backup and restore actions in the device's audit
list. A site grant covers the site's current and future devices. Guests can also be added per site this way.

**Handover (installer sets up a new client).** The installer claims the unit with their own account, creates the
site, sets everything up and then taps *Hand over to client* (`POST /sites/{id}/handover {email}`):
1. The client gets an email; when they accept (signing up first if needed), the site and its devices move to them
   as owner, together with the device backups.
2. An installer grant for the installer's org (or the installer) is created on that site, already accepted,
   unless the installer unticks *Keep access*. The client sees it and can revoke it.
3. Until the client accepts, nothing changes and the installer can cancel.

**Multi-site view** (`GET /sites`): every site the user owns or has a live grant on, directly or through an org,
with the role, the devices and, per device, online state, `last_seen_at` and the latest `summary`. Filters: org,
role, *needs attention* (offline over 1 hour, or summary state `warn` / `fault`). Live updates come from MQTT: the app
subscribes to `status` and `summary` of the listed devices.

**`summary` topic** (device → backend, retained, at most once a minute, ≤ 1 KB):
```json
{"state":"ok","text":"Next run Tue 05:00","next":1765947600,"alerts":0,"ts":1765900000}
```
`state` is `ok`, `active` (something running), `info`, `warn` or `fault`; `text` is a short line in the device's
UI language; the other fields are optional. The API service account stores it in `device.summary`, so the list
loads from the database without waking devices. The product decides what goes in the text.

### 5.6 Config backup, restore and clone

Backups live in the backend (`config_backup`). The same envelope is used for cloud backups, files downloaded from
the app and files saved from the device's local web page, so a file can move both ways.

**Envelope** (JSON, ≤ 64 KB; the platform reads only the header, `data` belongs to the product):
```json
{"format":"cp-backup","v":1,"product":"evapo","model":"EVAPO-8","fw":"0.4.0","schema":1,
 "created":1765900000,"device":"ev3mkgz0kz","name":"Villa garden","reason":"auto","req":null,
 "data":{ ... product config, no secrets ... }}
```

**Device side (MQTT only).**
- *Automatic*: after a config change the device waits 15 minutes without further changes, then publishes the
  envelope on `<root>/<id>/backup/data` (QoS 1, not retained) with `"reason":"auto"`. At most one an hour, and one
  after reconnecting if the config changed while offline (the device keeps the SHA-256 of the last upload).
- *On request*: the backend publishes `<root>/<id>/sys/backup {"req":"<job id>"}`; the device answers on
  `backup/data` with `"reason":"manual"` and the same `req`.
- *Restore*: the backend publishes `<root>/<id>/sys/restore {"req":"<job id>","backup":<envelope>}` (QoS 1, not
  retained). The device checks `product`, `schema` and whether the model fits (an 8-zone backup onto a 4-zone unit
  is refused unless the extra zones are disabled), first uploads its current config with `"reason":"pre_restore"`,
  then applies the backup and reports `backup/result {"req":"<job id>","ok":true}` or
  `{"req":…,"ok":false,"error":"model_mismatch"}`. Device-specific settings (Wi-Fi, network, cloud identity,
  pairing) are never in the envelope, so a restore never cuts the device off.

**Backend side.** The API service account receives `backup/data`, checks that `product` matches the device and the
size limit, drops an `auto` backup whose SHA-256 equals the latest one, and stores it owned by the device's
current owner. Retention: the last 10 `auto` backups per device and the last 3 `pre_restore`; `manual`, `upload` and
`template` backups stay until deleted; at most 100 backups per device and 64 KB each. Rate limit: 30 uploads per
device per day. A `backup_job` row tracks each request; jobs with no answer after 60 s become `timeout`. Backup and
restore are refused at once when the device is offline (restores are never queued).

**Clone to a new unit.** Pick any backup you can see and restore it onto another device of the same product where you
are owner or installer (`POST /devices/{id}/restore {backup_id}`). Typical uses: replacing a broken unit, and
installers rolling out a standard setup.

**Who sees which backups.** The owner sees all backups of their devices, including those of devices they have since
unclaimed (so a replacement unit can be restored). Installers see the backups of devices they currently have access
to. Org admins can save a backup as an org **template** (`kind = template`, owned by the org, no device), which every
member can clone onto devices they install. On handover, the backups of the site's devices move to the new owner;
on unclaim or factory reset they stay with the old owner and are not shown to a new owner.

**Files.** `GET /backups/{id}/file` downloads the envelope as `<product>-<device name>-<date>.json`;
`POST /devices/{id}/backups` with a file uploads it (`kind = upload`) after the same checks. The device's local web
page offers the same download and upload without the cloud.

### 5.7 Push notifications (hooks only, built with the apps)

- The device publishes `<root>/<id>/notify` (QoS 1, not retained):
  `{"id":"<unique>","kind":"run_done","severity":"info","params":{...},"ts":1765900000}`.
  `kind` and `params` are product-defined; the app renders the text from its own strings, so the device sends no
  language. `severity` is `info`, `warn` or `alert`.
- The backend (API service account) will fan out to the push tokens (APNs, FCM, Web Push) of every user with access
  to the device, filtered by each user's per-device and per-kind preferences; installers get `warn` and `alert` by
  default, owners everything. Tables to add then: `push_token (user_id, platform, token, app_product, last_used)` and
  `notify_pref (user_id, device_id NULL, kind, enabled)`.
- Until that exists, `notify` messages are accepted and dropped.

## 6. API (v1)

| Method | Path | What |
|---|---|---|
| POST | `/auth/register`, `/auth/login`, `/auth/refresh`, `/auth/logout` | Accounts and sessions |
| POST | `/auth/password/forgot`, `/auth/password/reset` | Email reset link |
| POST | `/mqtt/token` | Short-lived MQTT JWT and broker URLs |
| GET | `/products` | Public product list (id, name, web path, signup open), used by apps for branding |
| GET | `/devices?product=<id>` | The user's devices (all products, or one): id, product, model, name, role, online |
| PATCH | `/devices/{id}` | Rename |
| POST | `/devices/claim` | Claim with a code |
| DELETE | `/devices/{id}` | Unclaim (owner) or leave (guest) |
| POST / DELETE | `/devices/{id}/share` | Invite / remove a user |
| GET | `/ota/{product}/{model}/{channel}` | Current release manifest |
| GET / POST | `/sites` | Multi-site view (owned and granted sites, devices, summaries) / create a site |
| PATCH / DELETE | `/sites/{id}` | Edit / delete a site (owner; devices drop to *No site*) |
| PUT | `/devices/{id}/site` | Move a device into a site (owner of both) |
| POST | `/sites/{id}/handover`, `/devices/{id}/handover` | Installer hands a site or device to a client `{email, keep_access}` |
| POST | `/handovers/{id}/accept`, `/handovers/{id}/cancel` | Client accepts / installer cancels |
| GET / POST | `/grants` | Grants given and received / grant access `{site_id or device_id, email or org_code, role, expires_at}` (owner) |
| POST / DELETE | `/grants/{id}/accept`, `/grants/{id}` | Accept (grantee or org admin) / revoke (owner) or leave (grantee) |
| POST / GET | `/orgs`, `/orgs/mine` | Create an installer company (creator is admin) / my orgs and roles |
| POST / DELETE | `/orgs/{id}/members` | Add or remove a technician (org admin) |
| GET | `/devices/{id}/backups` | Backups of a device (owner, installer) |
| POST | `/devices/{id}/backups` | Back up now (sends `sys/backup`, returns a job) or upload a file |
| POST | `/devices/{id}/restore` | Restore or clone `{backup_id}` (owner, installer; returns a job) |
| GET | `/devices/{id}/jobs/{job}` | Backup / restore job status |
| GET / PATCH / DELETE | `/backups/{id}`, `/backups/{id}/file` | Details, rename, download, delete (owner) |
| POST | `/orgs/{id}/templates` | Save a backup as an org template `{backup_id, name}` (org admin) |
| GET | `/devices/{id}/audit` | Access and backup history of a device (owner) |
| * | `/admin/products`, `/admin/products/{id}/acl` | Create/edit products and ACL templates (platform admin) |
| * | `/admin/…` | Users, devices, releases, audit log (admin role; can be limited to one product) |

All under `/api/v1`. JSON. Access token in `Authorization: Bearer`. Web pages keep the refresh token in an
`HttpOnly; Secure; SameSite=Strict` cookie; native apps in the Keychain / Keystore.

## 7. Security

- No plaintext MQTT from the internet. TLS 1.2+ on every public port.
- Devices: unique credentials per unit. Evapo private keys are generated on the device at the flash station
  (CSR signed by the offline device CA), so they never leave the unit. LG passwords exist in plaintext only in the factory partition.
- Revocation: `device.is_active = false` or removing `user_device` rows denies within the 60 s ACL cache.
  The API also publishes nothing to revoked devices. A CRL for the device CA covers stolen certificates.
- Users: Argon2id passwords, rate-limited login, short-lived MQTT tokens (no long-lived broker passwords in apps).
- fail2ban on Mosquitto and API auth failures.
- Every change by a user or admin goes to `audit_log`, including grants, handovers, backups and restores; owners see
  the entries for their devices.
- Installer access is always granted by the owner (or created by a handover the owner accepts), can expire, and is
  revoked within the 60 s ACL cache. Org members lose access as soon as they are removed from the org.
- Backups: nightly `pg_dump`, encrypted, stored off the server; Mosquitto retained state is rebuilt by devices on reconnect.
- Host: SSH keys only, ufw (22, 80, 443, 8883, 8884), unattended security upgrades.

## 8. Migration

**LG Remote** (live today on `LG-remote/server`, flat-file accounts, `<name>/` topics, user passwords):
1. Build and deploy the new stack on a new VPS. Point `mqtt.control-pro.co.uk` at it; `lg-mqtt` stays on the old broker.
2. Release an app version that logs in through the API and uses JWTs, and firmware that uses `lg/<id>/` topics.
3. Import existing boards (`registry`) as devices, re-flash them with factory credentials, and create user accounts with
   a password-reset email.
4. Move `lg-mqtt` to the new server, retire the old broker. `LG-remote/server` then points to `controlpro-iot-cloud`.

**Evapo**: no live cloud yet. The ESP32 cloud client is built against this design from the start.

## 9. Adding a product

A new project joins without backend code changes:

1. **Pick the keys**: product `id`, `topic_root`, `id_prefix`, `web_path` (all unique; check `GET /admin/products`).
2. **Pick device auth**: `mtls` (preferred: ESP-IDF with a client certificate) or `password` (ESPHome and other
   clients that cannot hold a certificate). Plain MQTT is never offered.
3. **Pick a claim mode**: `display` if the device has a screen or a local web UI, otherwise `label`.
4. **Write the topic contract** in the product's own repo, using the platform conventions (§3.2): `status` with last
   will, `claim/offer`, subscribe to `sys/#`. Everything else under `<root>/<id>/` is yours.
   Optional platform features: publish `summary` for the multi-site view, handle `sys/backup` / `sys/restore` and
   publish `backup/…` for cloud backups (§5.6), publish `notify` for push notifications (§5.7).
5. **Write the ACL templates** (`device`, `owner`, `installer`, `guest` rows, §3.3): device publishes state, users publish commands,
   never both on the same topic. The admin API rejects patterns outside `{root}/{id}/`.
6. **Register it**: `POST /admin/products` and `/admin/products/{id}/acl` (or the admin CLI), plus `product_model` rows.
7. **Provision units** with the shared flash-station tool: it reads the product row and generates the id, credentials
   (certificate CSR or password) and the claim label if needed.
8. **Apps**: log in with the shared API, call `/mqtt/token`, filter `/devices?product=<id>`. A web app is deployed
   as static files under `/<web_path>/`.
9. **OTA** (optional): upload releases to the product's channels; devices handle `sys/ota`.

A product never needs its own broker, database or login. If one outgrows the shared box, the same stack can be
deployed per product from the same repo, because nothing in it is product-specific.

## 10. Sizing and operations

- Pilot: 2 vCPU / 2 GB. Low thousands of devices: 2 vCPU / 4 GB. MQTT traffic of the current products is tiny; Postgres and
  the API are the main memory users.
- One `docker compose` file; certbot on the host; deploy over SSH like `LG-remote/server/deploy.sh`.
- Health: `/api/healthz`, Mosquitto `$SYS` stats, disk and certificate expiry alerts.

## 11. Risks and open points

- Devices cannot tell an installer from an owner: commands arrive on the same topics. If a product needs that (for
  example to unlock installer pages over the cloud), the planned answer is a retained `sys/access` message listing
  user ids and roles, sent by the API when grants change; RPC replies already carry the user id.
- The retention numbers in §5.6 are first guesses; revisit after the pilot.

- **mosquitto-go-auth maintenance**: releases are old; active maintenance not confirmed. Fallbacks: a small custom
  Mosquitto plugin (C, PostgreSQL), or EMQX (now under a Business Source License, terms to check).
- To verify in the pilot: go-auth behaviour with `use_identity_as_username` on the mTLS listener, and JWT-as-username
  with ESP-IDF and CocoaMQTT clients.
