#!/usr/bin/env python3
"""Print the PS3's UDP log lines, and save them to build/logs/. Ctrl+C stops it.

Usage: python tools/ps3log.py [--port 18194] [--seconds N]
"""
import argparse
import datetime
import pathlib
import socket
import sys
import time

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--port", type=int, default=18194)
ap.add_argument("--seconds", type=float, help="stop after this time")
args = ap.parse_args()
sys.stdout.reconfigure(errors="replace")  # a Windows pipe may not take every character

logs = pathlib.Path(__file__).resolve().parent.parent / "build" / "logs"
logs.mkdir(parents=True, exist_ok=True)
path = logs / f"{datetime.datetime.now():%Y%m%d-%H%M%S}.log"
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("", args.port))
sock.settimeout(0.5)  # lets Ctrl+C through on Windows
end = time.monotonic() + args.seconds if args.seconds else None
print(f"UDP port {args.port}, saving to {path}", flush=True)
with path.open("w", encoding="utf-8") as out:
    try:
        while end is None or time.monotonic() < end:
            try:
                data, peer = sock.recvfrom(65535)
            except socket.timeout:
                continue
            line = f"{datetime.datetime.now():%H:%M:%S.%f}"[:-3] + f" {peer[0]} " + data.decode("utf-8", "replace").rstrip()
            print(line, flush=True)
            out.write(line + "\n")
            out.flush()
    except KeyboardInterrupt:
        pass
