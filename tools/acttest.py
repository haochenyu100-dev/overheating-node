# -*- coding: utf-8 -*-
"""Actuator self-test: connect to serial port, send a/t/F/H, and inspect [act] lines and the act array in JSON."""
import sys, time, json, re
import serial

PORT = "COM7"

def main():
    ser = serial.Serial(PORT, 115200, timeout=0.2)
    time.sleep(6)                      # Wait for boot self-test
    ser.reset_input_buffer()

    def rd(sec):
        t0 = time.time(); out = []
        while time.time() - t0 < sec:
            ln = ser.readline().decode("utf-8", "replace").strip()
            if ln: out.append(ln)
        return "\n".join(out)

    print("=== Boot ===")
    boot = rd(4)
    for ln in boot.splitlines():
        if any(k in ln for k in ("[act]", "act", "PASS", "OK", "[wdt]")):
            print("  ", ln)

    for cmd, wait, label in (("a", 1.5, "a Print actuator table"),
                             ("T", 1.0, "T Simulate wiring"),
                             ("F", 1.0, "F Fan -> AUTO"),
                             ("H", 1.0, "H Dehumidifier -> AUTO"),
                             ("a", 1.5, "a Check again")):
        ser.write(cmd.encode()); ser.flush()
        out = rd(wait)
        print(f"--- {label} ---")
        for ln in out.splitlines():
            if "[act]" in ln or "actuator" in ln.lower() or "[0]" in ln or "[1]" in ln or "[2]" in ln:
                print("  ", ln)

    ser.write(b"j"); ser.flush()
    time.sleep(1.0)
    js = rd(1.5)
    m = [l for l in js.splitlines() if l.startswith("[json]")]
    if m:
        try:
            d = json.loads(m[0][len("[json]"):].strip())
            print("[json] act =", d.get("act"))
        except Exception as e:
            print("Parse failed:", e, m[0][:200])
    ser.close()

if __name__ == "__main__":
    main()
