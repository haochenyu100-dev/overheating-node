# Failure Modes & Mitigations (SAFETY / FMEA-lite)

> Delivery focus: **Functionality is complete; next is stability, safety, and reliability.**
> This document answers one question: how does this device behave when something breaks?
> An alarm that only ever reports "NORMAL" is more dangerous than having no alarm at all—because it lulls people into a false sense of security.

## 0. Three Hard Design Constraints

| ID | Constraint | Implementation |
|---|---|---|
| C1 | Use **air temperature only** for alarms and prediction; the probe (DS18B20) measures liquid/surface temperature and is display-only | `air_temp()` / `contact_temp()`, comments in `alarm_service()` |
| C2 | Fully non-blocking: no `delay()` in any function that could disrupt the sampling cadence | `alarm_service()` / `led_service()` / sampling scheduler |
| C3 | If data cannot be read, explicitly report "unavailable"—never reuse stale values or fabricate readings | `read_sht4()` / `read_bh1750()` / `read_ds18b20()` set `NAN` after 3 consecutive failures |

## 1. Failure Modes Table

| # | Failure Mode | Consequence (if unhandled) | Detection | Current System Behavior | Residual Risk |
|---|---|---|---|---|---|
| F1 | Air temp/humidity sensor disconnected / I2C bus hung / IC failure | **Silently stays NORMAL**—the most life-critical failure mode | `air_temp()` returns `NAN` for 30 consecutive seconds | `MODE_FAIL`: OLED status bar flashes inverted `FAIL`, green LED OFF + red LED 2.5 Hz, buzzer double-beep every 5 s, web UI purple "Sensor Fault", JSON `fail:true`, CSV `MODE=FAIL` | Only visual indicators remain when muted; after recovery, `update_mode()` must re-accumulate 3 s dwell |
| F2 | Probe (DS18B20) disconnected | Display freezes on stale number, misleading user about contact temp | 3 consecutive read failures / CRC failure / all-zero scratchpad | Displays `n/a` + `NO PROBE`; excluded from all alarms | None (display-only channel) |
| F3 | Probe reading unchanged for a long time (truly constant temp vs. stuck) | False "sensor stalled" alarm or missed stall | Identical-value counter | Warns only after 15 min without change (originally 2 min, which false-triggered in still air at 18.75 °C) | Stalls shorter than 15 min cannot be distinguished from steady temp |
| F4 | Stale slope remains after switching data source (sim ↔ real) | Quiet room falsely predicts "crossing threshold in 8 min"; observed lasting **6.3 min / 189 rows** | Clear window on source switch | `g_pred.reset(); g_pred_active = false;` and logs "window cleared" | None |
| F5 | Reusing stale readings (historical bug) | DS18B20 once froze on 32.8 °C for two days | Consecutive failure counter | Unified across all three read paths: 3 consecutive failures → `NAN` | None |
| F6 | Running serial diagnostic commands during operation | Pin-by-pin scanning blocks for seconds to tens of seconds, stalling sampling, alarms, and web UI | Command time window | `o/y/t/r/x` allowed only **within 5 minutes of boot**; rejected with explanation afterward | Requires reboot to run diagnostics later |
| F7 | Single `loop()` iteration stalls | Missed samples, sluggish alarm cadence (observed buzzer dropping to half frequency) | `loop()` start/end timing | Logs `[warn] loop blocked N ms` if `> 3 s` | Warns only; does not self-heal |
| F8 | Heap fragmentation / memory leak | Allocation failure and reboot after days of uptime | Logs `[mem] free_heap/min_water/max_block/frag%` every 5 min | Observed only | Watchdog enabled (see F14): a 20 s stall triggers reset, self-test, and resumption |
| F9 | Partition table vs. flash size mismatch | Infinite boot loop (`partition 3 invalid ... exceeds flash chip size 0x800000`) | Check serial output after flashing | Both `board_build.flash_size` and `board_upload.flash_size` set to `16MB` | Must reconfigure if switching boards |
| F10 | Buzzer / LED output runaway | Continuous buzzing at night or LEDs stuck ON | State-driven + mute flag | All outputs governed solely by `alarm_service()` / `led_service()`; `buzz_write()` is the single exit point and counts toggles | If `loop()` hangs mid-beep, buzzer holds its last level until watchdog resets |
| F11 | AP / web server startup failure | No web dashboard | `g_ap_on` | Does not affect sampling, alarms, serial, or OLED | No automatic retry; requires reboot |
| F12 | Power loss | Data loss / file corruption | Log file integrity | Line-buffered writes + flush every 6 rows (at most 30 s lost); rotates at >2 MB, max 8 files | Last few rows before power loss may not be flushed |
| F13 | Wall-clock time | Misaligned log timestamps | Header `wall_at_open` + `# WALLSYNC` anchor | Auto-synced when web UI opens; reverts to `unsynced` + boot seconds on power loss | No RTC; lost on power cycle |

## 2. Three Historical Incidents That "Looked Normal But Were Wrong" (From Real Testing)

1. **Probe in hot water → triggered "Room Overheat"**: `air_temp()` used to fall back to the probe temperature when no air sensor was attached, causing a 77 °C cup of hot water to trigger `ALARM`. The two channels are now physically isolated.
2. **Bitmask typo in `sens` string**: The web UI showed DS18B20 as online while OLED showed it offline (one bit was dropped in a ternary expression). Now constructed bit-by-bit via `sensor_bits()`.
3. **Manual 1-Wire bit-banging failed to read bytes → misdiagnosed as "dead probe"**: `READ_ROM` always returned `FF`, whereas switching to the `OneWire` library immediately read `28 4F 3D DC ...`. Lesson: attributing a protocol-layer read failure to hardware damage is premature elimination.

## 3. How to Verify (No Sound or Screen Required)

```bash
# 1) Fault injection: force air_temp() to return NAN (equivalent to unplugging AHT20)
#    Send 'z' over serial -> after 30 s, observe [fail] entering fail-safe state
# 2) Verify all three outputs agree at the same instant:
#    Serial 'j' -> {"t":null,...,"mode":"FAIL","fail":true}
#    Serial 'l' -> G=0, R alternating 0/1 (2.5 Hz)
# 3) Send 'z' again to recover -> [fail] air channel recovered -> returns to NORMAL
python tools/soak_log.py --minutes 30 --no-sim --mute
```

## 4. Residual Risks & Future Work (Honest List)

1. **Watchdog enabled** (2026-10-26, see STATUS §27): `esp_task_wdt_init(20 s)` + `esp_task_wdt_reset()` every loop; a 20 s hang resets with `reset=TASK_WDT`. Residual risk: reset is a reboot rather than graceful degradation, and **does not mute across resets**—if the MCU hangs during `ALARM`, it will re-evaluate and resume alarming after reboot.
2. **No boot-loop protection**: Repeated crash-reboots will cycle indefinitely. A boot counter in `Preferences` could enter a "sampling-only, no Wi-Fi" safe mode after N consecutive short runs.
3. **No automatic AP retry** on startup failure.
4. **Visual-only fail-safe when muted**: If a sensor fails during nighttime mute, no audible alert is sounded.
5. **No long-term burn-in**: Longest continuous run is 25–30 min (see `docs/report/E4-stability.md`); no 7×24 data, and heap trends are based on periodic snapshots.
6. **No electrical safety certification**: Breadboard + jumper wires are not production-grade; probe water ingress or reversed wiring can occur. Some waterproof DS18B20 probes use a different color code (Red=VCC, Yellow=GND, Black=DATA), which leaves the sensor unpowered if wired by standard assumptions.
