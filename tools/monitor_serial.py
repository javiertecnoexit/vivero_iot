#!/usr/bin/env python3
"""Lector de serie acotado, para verificar el arranque de un equipo.

Uso:
    python tools/monitor_serial.py COM7
    python tools/monitor_serial.py COM7 --seconds 45
    python tools/monitor_serial.py COM7 --no-reset      # no reinicia la placa
    python tools/monitor_serial.py COM7 --baud 115200

Requiere pyserial (viene con PlatformIO):
    python -m pip install pyserial
"""
import argparse
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("Falta pyserial. Instalalo con: python -m pip install pyserial")


def main() -> int:
    ap = argparse.ArgumentParser(description="Lee el puerto serie por N segundos.")
    ap.add_argument("port", help="p. ej. COM7")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=25.0)
    ap.add_argument("--no-reset", action="store_true",
                    help="no pulsa RTS (no reinicia la placa)")
    args = ap.parse_args()

    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

    try:
        s = serial.Serial(args.port, args.baud, timeout=0.1)
    except Exception as exc:
        print(f"No pude abrir {args.port}: {exc}", file=sys.stderr)
        return 2

    if not args.no_reset:
        s.dtr = False
        s.rts = True
        time.sleep(0.15)
        s.rts = False
        time.sleep(0.05)
    s.reset_input_buffer()

    end = time.time() + args.seconds
    total = 0
    while time.time() < end:
        data = s.read(4096)
        if data:
            total += len(data)
            sys.stdout.write(data.decode("utf-8", "replace"))
            sys.stdout.flush()

    s.close()
    print(f"\n[fin: {total} bytes en {args.seconds:.0f} s]")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
