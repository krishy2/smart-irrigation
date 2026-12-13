# Master / zone extenders and Wi-Fi repeater (ESP32)

Not available on the Sonoff/ESP8285 firmware.

## Master and zone extenders

One Evapo unit is the **controller (master)**: it owns the schedule, programs, sequence editor, weather/ET, web UI, MQTT integrations and the cloud link. Up to **3** other units run as **zone extenders**: they have no schedule of their own and only switch their outputs when the master says so. Their outputs show up on the master as ordinary zones, so the sequence editor, history, Home Assistant discovery and Control4 see them like local zones.

### Why MQTT over the LAN (and not ESP-NOW)

The project rule is MQTT for device communication. The master runs a small built-in MQTT broker (`firmware/esp32/main/link_broker.c`, MQTT 3.1.1) on **TCP port 1884**, used only for the link; extenders connect to it as MQTT clients. This needs no broker on site, works across the normal Wi-Fi (or the master's repeater network, below) and keeps one protocol to debug with standard tools (`mosquitto_sub -p 1884 ...` with an extender's credentials).

ESP-NOW would work without a router and has longer range, but it is a second, non-MQTT transport; it was not used. If garden range becomes a problem, the Wi-Fi repeater below is the MQTT-compatible answer.

The broker is deliberately minimal: QoS 0 delivery (QoS 1 publishes are acknowledged), no retained messages, no wills, max 4 connections, 2 KB packets. Each client must log in and may only publish/subscribe below its own `evapo/link/<id>/` prefix. It is not a general broker for Home Assistant or Control4.

### Pairing

1. Master: Settings → Zone extenders → turn on **Accept zone extenders**, Save. The card shows the master's address and an 8-character **pairing code** (e.g. `K7PX-3MQA`).
2. Extender: in the setup wizard choose **Set up as a zone extender of another Evapo** (or Settings → Unit role → Zone extender) and enter the master address and the code. Changing the role restarts the unit.
3. The extender logs in as `ext-<its MAC>` with the code. The master gives it the first free slot and, on the first `hello`, **adds one zone per extender output** (next free zone ids, named after the extender, master valve off, lawn defaults). Rename/retype them on the Zones page as usual.

"New" code on the master: paired extenders are refused until the new code is entered on each. **Remove** an extender on the master deletes its zones and the program steps that used them.

### Zone numbering

Zones keep their ids (1..32 on the ESP32). Internally the zone's output number says where the valve is: `0..15` = the master's own board, `16 × (slot + 1) + channel` = extender slot 0..2 (e.g. 16..23 for the first 8-output extender). The zone editor lists extender outputs as "<extender name> · <n>".

### Topics (below `evapo/link/<extender MAC>/`, on the master's port 1884)

| Topic | Direction | Payload | When |
|---|---|---|---|
| `hello` | extender → master | `{"name","outputs","fw","board"}` | every connect |
| `state` | extender → master | `{"mask","rssi","failsafe","fault"}` | on change, every 10 s |
| `set` | master → extender | `{"mask","max","seq"}` | on change, every 2 s |

`mask` bit n = output n+1 on. `max` = the master's max run per zone + 60 s.

### Fail-safe

- Extender: all outputs off when the MQTT session drops or no `set` arrived for **10 s** (master sends every 2 s).
- Extender: each output also switches off by itself after `max` seconds on, and stays off until the master clears that bit.
- Master: an extender that stops answering is dropped after 15 s (1.5 × keepalive); its zones show **Extender offline** on Home and Zones. The schedule keeps running; a zone on an offline extender simply does not water (it is not retried).
- The master's own valves are unaffected by extenders.

### Security notes

Plain MQTT on the LAN: the pairing code travels unencrypted, like the existing LAN MQTT option. Someone on the same network who sniffs it could log in as that extender and receive its valve commands or report false state; they cannot change the schedule. Failed logins are limited to one per second. Keep the link on a trusted network; TLS on the link is a possible later step.

## Wi-Fi repeater

Settings → Wi-Fi repeater (**off by default**; needs a network name and a password of at least 8 characters). While the unit is connected to the home Wi-Fi, its access-point interface runs a second WPA2 network that is NAT-routed (lwIP NAPT) to the home network. Useful for a zone extender or a sensor at the far end of the garden: an extender joined to the master's repeater uses master address `192.168.4.1`.

Limits:
- One radio: the repeater network must use the home network's channel and shares air time with it. Expect a few Mbit/s, fine for valves, sensors and a phone; not for video streaming.
- Max 6 devices. Extra RAM use on the controller (lwIP buffers), slightly more power.
- NAT: repeater clients reach the home network and the internet; devices on the home network cannot open connections to repeater clients (no port forwarding).
- Subnet `192.168.4.0/24` (`192.168.44.0/24` if the home network itself is `192.168.4.x`).
- While the setup access point is needed (not provisioned, or home Wi-Fi lost for 5 min), the setup network replaces the repeater.
- Security: a separate WPA2 network whose clients can reach your LAN; use a strong password. The controller's web UI is reachable from it (login required).

## Tests

- `firmware/esp32/test/test_link_broker.py`: the broker against a real MQTT client (paho-mqtt) on a PC: auth, topic namespace, delivery, 1.5 KB payloads, duplicate client id, kick, garbage input, keepalive timeout.
  `cc -I../main ../main/link_broker.c broker_host.c -o /tmp/broker_host -lpthread && python3 test_link_broker.py /tmp/broker_host`
- Not yet run on hardware: pairing between two ESP32 units, fail-safe timing, the repeater (NAT throughput, client count, channel following).
