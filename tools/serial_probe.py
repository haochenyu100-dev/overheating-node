"""Capture N seconds of serial output verbatim (for debugging hardware/firmware state).

Usage:
    python tools/serial_probe.py --port COM7 --seconds 15
    python tools/serial_probe.py --port COM7 --seconds 15 --reset   # Reset via DTR/RTS first
"""

from __future__ import annotations

import argparse
import sys
import time

import serial


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--seconds", type=float, default=15.0)
    ap.add_argument("--reset", action="store_true", help="Reset board before capturing (shows boot logs)")
    args = ap.parse_args()

    try:
        ser = serial.Serial(args.port, 115200, timeout=0.2)
    except serial.SerialException as e:
        print(f"[error] Cannot open {args.port}: {e}")
        print("        Is the VS Code Serial Monitor still open? Close it and try again.")
        return 1

    if args.reset:
        ser.setDTR(False)
        ser.setRTS(True)
        time.sleep(0.12)
        ser.setRTS(False)
        time.sleep(0.02)

    t_end = time.time() + args.seconds
    n = 0
    try:
        while time.time() < t_end:
            line = ser.readline()
            if not line:
                continue
            text = line.decode("utf-8", errors="replace").rstrip()
            if text:
                n += 1
                print(text)
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()
    print(f"--- {n} lines / {args.seconds:.0f} s ---")
    return 0


if __name__ == "__main__":
    sys.exit(main())
