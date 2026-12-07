# -*- coding: utf-8 -*-
"""Actuator linkage scenario test: enable simulation -> wait for WARNING/ALARM -> verify AUTO engages ->
   attempt to turn fan OFF in ALARM state (should be rejected by interlock)."""
import time, serial

PORT = "COM7"

def main():
    ser = serial.Serial(PORT, 115200, timeout=0.2)
    time.sleep(6); ser.reset_input_buffer()

    def send(c): ser.write(c.encode()); ser.flush()
    def pump(sec):
        t0 = time.time(); buf = []
        while time.time() - t0 < sec:
            ln = ser.readline().decode("utf-8", "replace").strip()
            if ln: buf.append(ln)
        return buf

    send("s"); pump(1)          # Enable simulation
    send("1"); pump(1)          # 5-min cycle (fast)
    send("T"); pump(1)          # Simulate wiring: drive actual output pins
    send("F"); pump(1)          # Fan AUTO
    send("H"); pump(1)          # Dehumidifier AUTO
    print("Simulation enabled + Fan/Dehumidifier AUTO + Wiring simulated\n")

    events, last_mode, alarm_seen = [], None, False
    t0 = time.time()
    while time.time() - t0 < 420:
        send("a")
        out = pump(2.0)
        mode = None
        for ln in out:
            if "[state]" in ln:
                events.append(ln); mode = ln.split("->")[-1].strip()
            if "[act]" in ln and ("-> ON" in ln or "-> OFF" in ln):
                events.append("      " + ln)
        # Reading mode from JSON is more reliable
        send("j"); js = pump(1.2)
        for ln in js:
            if ln.startswith("[json]"):
                import json as J
                try:
                    d = J.loads(ln[6:].strip()); mode = d.get("mode")
                except Exception: pass
        if mode and mode != last_mode:
            print(f"[t={int(time.time()-t0):3d}s] mode={mode}  act={[ (a['i'], a['s']) for a in (d.get('act') or []) ]}")
            last_mode = mode
        if mode == "ALARM" and not alarm_seen:
            alarm_seen = True
            print("  --> Entered ALARM, attempting to force fan OFF (should be rejected)")
            send("F"); send("F")           # AUTO -> ON -> OFF
            r = pump(1.5)
            for ln in r:
                if "[act]" in ln: print("      " + ln)
        time.sleep(1)
    print("\n=== Key Events ===")
    for e in events[:40]:
        print(" ", e)
    ser.close()

if __name__ == "__main__":
    main()
