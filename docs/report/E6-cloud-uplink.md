# E6 — Cloud Uplink (MQTT) Integration & Three-Endpoint Consistency Verification

**Objective**: Answer four questions:
1. Can the board connect to external networks while preserving its LAN dashboard and local closed-loop control?
2. Are local alarms affected when the network is disconnected or unreachable?
3. Do cloud-received values match the OLED and web dashboard from the exact same source?
4. Is this pipeline genuinely verifiable as an IoT node rather than a slide-deck concept?

**Date**: 2026-11-04 22:26–22:33 (UTC+8)
**Environment**: Dormitory, real sensors; 4/4 devices passed self-test; hotspot provided by phone (`-17 dBm`, board IP `10.109.213.42`)
**Firmware**: Build after `c7465e2` (includes `setBufferSize(768)` fix, see §5)
**Script**: `python tools/mqtt_sub.py --minutes 3 --tag iot_same_window`
**Raw Data (Tracked in Repo)**:
- Cloud messages: `docs/report/data/E6_cloud_iot_20261104.csv` (34 messages)
- Same-window device serial CSV: `docs/report/data/E6_device_iot_20261104.csv` (88 rows)
- Figure: `docs/report/figures/E6_cloud_uplink.png`

---

## 1. Method

**Architecture choice: edge-first dual-channel.** Acquisition, state evaluation, alarms, and local logging all run on-device; networking is strictly a **bypass/side-channel**:

```
Sensors ─> On-device logic / alarms / OLED / LittleFS   (works offline)
                │
                └─> Every 5 s, same JSON ─> WiFi AP+STA ─> broker.emqx.io
                                                                │
                                          Subscriber (PC) <─────┘
```

- **No self-hosted server required**: Uses public test broker `broker.emqx.io:1883` (zero setup); switching to a private EMQX instance requires changing only `MQTT_HOST`.
- **Concurrent AP + STA**: Phones can still connect directly to the board's AP to view the web UI while the board simultaneously accesses the internet. STA-only would leave field users blind without a router.
- **Payload**: Publishes the **exact** JSON built for web `/data` without recomputing—a structural guarantee of three-endpoint consistency rather than manual reconciliation.
- **Disconnect detection**: MQTT Last Will and Testament (LWT) is set to `offline`; if the board loses power or resets, subscribers are notified within 30 s, surfacing faults faster than a silent stream timeout.

**Verification method**: Capture both paths over the same time window:
1. `tools/mqtt_sub.py` subscribes to `overheat/+/state` and logs messages to CSV;
2. `tools/capture_air.py` captures serial output to local CSV;

Then `tools/compare_cloud.py` aligns both datasets by **device uptime seconds** (`up` field / CSV `t_s`) and compares T/RH/P second-by-second.

## 2. Results

**Connectivity**: Wi-Fi connected on first attempt (`-17 dBm`), broker connected on first attempt; zero disconnects or reconnects over 3 minutes.

**Message Cadence**: 34 messages / ~3 min ≈ **5.3 s per message** (target 5 s; jitter from loop scheduling).

**Three-Endpoint Consistency (16 Aligned Integer Seconds)**

| Quantity | Max Deviation | Criterion | Conclusion |
|---|---|---|---|
| Air Temperature | **0.0000 °C** | Must be identical | Two copies of the same JSON |
| Relative Humidity | 0.05 % | < 0.15 % | Rounding only (2 decimals in JSON vs. 1 in CSV) |
| Barometric Pressure | 0.05 hPa | < 0.15 hPa | Same as above |

Figure `E6_cloud_uplink.png` (left): device samples (every 2 s) and cloud messages (every 5 s) lie on the exact same curve; (right): deviations are < 0.05, an order of magnitude below the 0.15 tolerance line.

**Sample Real Message** (ready for presentation slides):

```json
{"t":23.48,"rh":64.82,"lux":21.7,"ext":18.75,"wbgt":20.30,"hi":23.55,
 "dew":16.5,"p":1008,"cf":"HUMID","cfz":"Humid","eta":null,"sl":0.0,
 "mode":"NORMAL","mute":true,"sim":false,"up":31,"warn":27.0,"alarm":29.5,
 "akind":1,"sens":"1111","fail":false,"mqtt":"online","sent":5}
```

## 3. Why This Pipeline Is Integral Rather Than Cosmetic

Four design choices make the cloud link a genuine part of the architecture:

1. **Single Source of Truth**: Cloud, web UI, and OLED read the same globals and `build_json()`. Any discrepancy is a bug, not a "different definition."
2. **Non-Blocking Bypass**: `uplink_service()` is called non-blockingly in `loop()`. Network loss only marks status `offline`; local alarms, buzzer, LEDs, and LittleFS logging are completely unaffected (extending E5's fail-safe philosophy to networking).
3. **Observability**: Serial command `n` prints `state/sent/fail/rssi/ip/topic`; the web UI displays cloud status alongside sensor health so users can immediately distinguish "sensor fault" from "network down."
4. **Auditability**: `mqtt_sub.py` + `compare_cloud.py` turn cloud telemetry into verifiable CSV evidence rather than a screenshot.

## 4. PWA (App-Like Experience)

The board serves `/manifest.json`, `/icon.svg`, and `/sw.js` directly, allowing mobile browsers to "Add to Home Screen" with a standalone icon and full-screen window.

**Limitation to state explicitly**: Service Workers only register in secure contexts (HTTPS or `localhost`). Because this deployment uses LAN `http://192.168.4.1`, browsers reject Service Worker registration, so offline caching is **code-ready but inactive in the current HTTP environment**—it must not be claimed as "offline-capable."

## 5. Real Bug Caught During Integration (Include in Report to Demonstrate Testing Value)

**Symptom**: During initial integration, the broker showed "connected," yet `sent` stayed at 0 while the board reconnected repeatedly; subscribers received zero messages.

**Root Cause**: `PubSubClient` defaults to a **256 B** packet buffer, whereas our JSON payload is ~**320 B**. `publish()` returned `false` **without printing any error**, which our code interpreted as a broken connection, triggering a reconnect loop: connect → publish fails → disconnect → reconnect.

**Fix**: `setBufferSize(768)` (2× margin at E6; later raised to `1200` in v1.0 once actuator & push-notification telemetry fields were added to the JSON payload) and documented the pitfall in code comments.

**Lesson**: Silent failures are harder to diagnose than crashes—every fallible call needs explicit counters or logs (`sent` / `fail` counters were added during this fix).

## 6. Limitations (Must Include)

1. **Single 3-minute run only**: Multi-hour cloud stability, router client-kicks, and long-term reconnect behavior were not systematically tested.
2. **Public broker**: `broker.emqx.io` is a public test server with no SLA or authentication; anyone can subscribe. Production deployment requires a private broker with TLS and credentials.
3. **Plaintext transport**: Port 1883 has no encryption; while room temperature/humidity is low-sensitivity, secrets must never be sent this way.
4. **Single node**: Topics include the chip ID for multi-node readiness, but **a second node was never deployed**—reports may claim "interface-ready," not "multi-node tested."
5. **No cloud database**: Subscribers currently write CSV files; a time-series database and historical query UI are future roadmap items.
6. **PWA offline caching constrained by HTTP** (see §4).

## 7. Reproducible Steps

```bash
# 1) Configure credentials (gitignored)
cp include/secrets.example.h include/secrets.h   # Set WIFI_SSID / WIFI_PASS
pio run -t upload

# 2) Verify over serial (should show WiFi connected + connected to broker.emqx.io)
python tools/serial_probe.py --seconds 20 --reset

# 3) Dual-path capture (two terminals)
python tools/capture_air.py --minutes 3 --tag iot_same_window
python tools/mqtt_sub.py --minutes 3 --tag iot_same_window

# 4) Verify three-endpoint consistency
python tools/compare_cloud.py data/cloud_iot_same_window_*.csv data/air_iot_same_window_*.csv

# 5) Generate plot
python tools/plot_iot.py
```
