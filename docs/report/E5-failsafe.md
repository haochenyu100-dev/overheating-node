# E5 · Fail-Safe Experiment (Fault Injection)

**Objective**: Prove that when a sensor fails, the system explicitly reports the failure rather than continuing to display `NORMAL`.
**Time**: 2026-10-26 21:20 (CST) | **Firmware**: Build with `MODE_FAIL` (commit noted below)
**Method**: Send `z` over serial to inject a fault—forcing `air_temp()` to return `NAN`, equivalent to unplugging the AHT20 from the I2C bus. After 30 s, the system must enter `MODE_FAIL`; sending `z` again restores normal operation.

---

## 1. Why Test This Specifically

The most dangerous failure mode of an alarm device is not "beeping too much"—it is **reporting NORMAL when the sensor is dead**.
Three real lessons from this codebase:

| Incident | Symptom | Current Mitigation |
|---|---|---|
| DS18B20 reused stale value on read failure | Display froze at 32.8 °C for two days | Set `NAN` after 3 consecutive failures |
| Probe in hot water | A 77 °C cup of water put the "room" into ALARM | Air and contact channels physically isolated |
| Switching source without clearing predictor | Quiet 23.8 °C room predicted "crossing in 8 min" for 6.3 min | `g_pred.reset()` on source switch |

This fail-safe experiment verifies the fourth case: **what happens when the entire air channel fails**.

---

## 2. Reproducible Procedure

```bash
# Device flashed with current firmware, serial 115200 baud
python - <<'EOF'
import serial, time
p = serial.Serial('COM7', 115200, timeout=0.2)
time.sleep(2)
p.write(b'z')      # Inject fault
time.sleep(40)     # Wait for 30 s timeout + sampling
p.write(b'l'); time.sleep(0.4); print(p.read(3000).decode('utf-8','replace'))
p.write(b'j'); time.sleep(0.6); print(p.read(3000).decode('utf-8','replace'))
p.write(b'z')      # Recover
time.sleep(5)
p.close()
EOF
```

Pass criteria (all four must hold simultaneously):

1. Serial logs `[fail] air channel 30 s no valid reading -> entering fail-safe`
2. `l` reports `mode=FAIL`, with green LED steady 0 and red LED alternating 0/1 at 2.5 Hz
3. `j` (JSON) reports `"mode":"FAIL"`, `"t":null`, and `"fail":true`
4. Sending `z` again logs `[fail] air channel recovered -> returning to NORMAL (threshold evaluation restarted)`

---

## 3. Results (Measured)

**PASS.**

```
[fail] air channel 30 s no valid reading -> entering fail-safe
[led] G=0 R=1 mode=FAIL pred=0 mute=0 buzz=1 buzz_on=37 view=0
[led] G=0 R=0 mode=FAIL ...
[led] G=0 R=1 mode=FAIL ...
[json] {"t":null,"rh":71.04,"lux":3.33,"ext":20.62,"wbgt":null,"hi":null,
        "dew":null,"p":1016.88,"cf":"NO DATA",...,"mode":"FAIL","fail":true,...}
[fail] air channel recovered -> returning to NORMAL (threshold evaluation restarted)
```

8 consecutive `l` samples yielded red LED sequence `1,0,0,1,0,1,0,1` — a 400 ms toggle period matching `(now % 400) < 200` in code; green LED remained 0 throughout.

| Output Channel | Behavior in `FAIL` | Contrast vs. Normal States |
|---|---|---|
| OLED | Status bar flashes inverted `FAIL`, large `n/a` | Normal is dark-on-light `NORMAL` |
| Red LED | 2.5 Hz steady blink | OFF in NORMAL, 1 Hz in WARNING, 5 Hz in ALARM |
| Green LED | OFF | Solid ON in NORMAL |
| Buzzer | Double short beep every 5 s | 0.5 s long beep in ALARM, 10 s single long beep in early warning |
| Web UI | Status pill turns purple, text "Sensor Fault" | Green `NORMAL` normally |
| CSV / JSON | `MODE=FAIL` / `"fail":true` | Auditable post-hoc |

---

## 4. Limitations

1. **No audible alert when muted**: The mute switch overrides everything (to avoid waking users at night), leaving only visual and web indicators.
2. **Only tested total failure**: Did not test "stuck/drifting reading" (sensor alive but inaccurate), which `NAN` detection alone cannot catch.
3. **30 s timeout is a trade-off**: A single I2C NACK should not trigger `FAIL`, yet waiting minutes is too slow; 30 s means up to half a minute of uncertainty in the worst case.
4. **Recovery restarts from scratch**: Upon recovery, the state machine returns to `NORMAL` and re-accumulates the 3 s dwell rather than resuming `ALARM`. If a fault occurs during an actual overheat, recovery briefly shows `NORMAL` (~3 s). This is a known trade-off.
5. **Software-level injection**: `z` fakes `NAN`; a real I2C bus hang (SDA held low) would also affect BH1750, BMP280, and OLED simultaneously.

---

## Experiment E5b: Watchdog (2026-10-26 21:50–22:15)

**Objective**: Prove that a hung main loop triggers an automatic hardware reset rather than silent lockup.

**Setup & Method**: Firmware includes `w` (self-test) and `x` (diagnostic) serial commands; reset reason is printed on line 2 of the boot log (`reset=` from `esp_reset_reason()`).

| Scenario | Action | Expected | Measured |
|---|---|---|---|
| Normal operation | Idle 40 s | No reset | No reset (`up` climbed to 73 s) |
| True hang | `w`: `delay(25000)` | Reset at 20 s | Reset, `reset=TASK_WDT` |
| Long diagnostic | `x`: pin-by-pin scan (~10 s) | Completes without reset | Completed (`[scan] done, I2C restored`), no reset |

**Two real debugging detours (documented in code comments)**:
1. The first version called `esp_task_wdt_add(NULL)` without feeding the watchdog in `loop()`, causing **a reset every 20 s while idle**—root cause: Arduino 3.x sets `loopTaskWDTEnabled = false` by default (`cores/esp32/main.cpp:111`), so the framework never feeds the watchdog. Fix: explicit `esp_task_wdt_reset()` at the end of every `loop()`.
2. The second version used `esp_task_wdt_delete(NULL)` to "pause + resume" the watchdog around diagnostic commands, which failed to unsubscribe reliably ("ran `x` fine, then reset right after"). Fix: removed the pause mechanism entirely and instead **feed the watchdog during long tasks** (calling `esp_task_wdt_reset()` on each pin in the scan loop and once more at completion).

**Limitations**: (1) Reset ≠ graceful degradation—the state machine restarts from `NORMAL` after reboot; (2) if the MCU hangs during `ALARM`, the buzzer pauses during reboot and resumes once re-evaluated; (3) the 20 s timeout is a heuristic without sensitivity analysis across specific blocking paths.
