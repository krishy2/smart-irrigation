# Remote access: cloud relay vs VPN

## Options

| | Cloud relay (recommended) | VPN (WireGuard/Tailscale) |
|---|---|---|
| How | Device keeps one outbound MQTT-over-TLS connection to our broker. Remote UI (same SPA, hosted) talks to it via MQTT RPC. | Client's phone joins a VPN into the home LAN, then opens the device's local page. |
| Works behind CGNAT / mobile router | Yes (outbound only) | Needs a relay (Tailscale DERP) or a router with a public IP |
| Client setup | Log in, scan QR on device to claim it | Install VPN app, router or device config per site |
| Device firmware work | MQTT client with mTLS (already needed), RPC handler | WireGuard on ESP32 is possible but adds code, RAM and key management; or none if done on the router |
| Push notifications, fleet OTA, remote support | Yes, same channel | No |
| Running cost | Broker + small backend (~€10–50/month for the first thousand devices on a VPS or managed broker) | None for us |
| Privacy | Data passes our server (encrypted in transit) | Stays in client's network |
| Security risk | Our backend is a target; must be run well | Client's VPN config quality varies |

## Recommendation

**Cloud relay as the product feature, VPN as a documented alternative.** The relay is the only option that works for a non-technical client in two minutes, and it gives fleet OTA and notifications for free. VPN needs no firmware work (the device just serves its local page), so installers can use the client's existing VPN/router when the client does not want a cloud account.

## Relay design

Superseded in detail by [SHARED_BACKEND.md](SHARED_BACKEND.md) (one backend shared with LG Remote). Summary:

- **Broker**: MQTT 3.1.1/5 with per-device X.509 client certificates (mTLS) and per-user ACLs. EMQX or Mosquitto self-hosted for the pilot; AWS IoT Core is a drop-in alternative if we want managed fleet provisioning and jobs. Keep the device side broker-neutral.
- **Backend** (small): user accounts, device claim (QR = device ID + one-time claim code), user↔device ACLs, OTA manifest, notifications (email/push), hosts the SPA.
- **Browser** ↔ broker via MQTT over WebSocket with a short-lived JWT; REST API for login, claiming and management. The MQTT-only rule applies to ESP devices, not to apps and web pages.
- Device can disable cloud entirely (privacy mode). Local operation never depends on it.
