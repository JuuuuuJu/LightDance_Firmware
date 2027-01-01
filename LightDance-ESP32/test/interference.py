"""Measure how one receiver board copes while load_gen floods the router's channel.

Setup: load_gen on one board, sync_rx on another, both near the router.
The script follows load_gen's phases on its serial port, keeps polling the receiver's
/api/time, and schedules a test play through /at every 2 s. At the end it prints a table
per phase: request success, latency, and how many scheduled plays actually fired.

    python interference.py --gen COM4 --rx COM3 --ip 192.168.50.58
"""

import argparse
import http.client
import json
import re
import threading
import time

import serial

PHASES = ("off", "low", "med", "high")

phase = "?"
fires = set()  # target TSFs reported by @F on the receiver
resets = 0
disconnects = 0
gen_stats = []


def open_port(name):
    port = serial.Serial(name, 115200, timeout=0.2)
    port.dtr = False
    port.rts = True  # pulse EN to reset the board
    time.sleep(0.1)
    port.rts = False
    return port


def read_gen(name, hold):
    global phase
    port = serial.Serial(name, 115200, timeout=0.2)
    if hold:
        port.write(hold.encode())  # o / l / m / h: load_gen stays in that phase
    while True:
        line = port.readline().decode("utf8", "replace").strip()
        m = re.match(r"@PHASE (\w+)", line)
        if m:
            phase = m.group(1)
        if line.startswith("@STAT"):
            gen_stats.append(line)


def read_rx(name):
    global resets, disconnects
    port = open_port(name)
    while True:
        line = port.readline().decode("utf8", "replace").strip()
        m = re.match(r"@F (-?\d+)", line)
        if m:
            fires.add(int(m.group(1)))
        if "rst:0x" in line:
            resets += 1
        if "Disconnected" in line:
            disconnects += 1


def request(ip, method, path, timeout):
    """Returns (latency_ms, status or None, body or None)."""
    start = time.perf_counter()
    try:
        conn = http.client.HTTPConnection(ip, timeout=timeout)
        conn.request(method, path)
        resp = conn.getresponse()
        body = resp.read().decode()
        conn.close()
        return (time.perf_counter() - start) * 1e3, resp.status, body
    except Exception:
        return (time.perf_counter() - start) * 1e3, None, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gen", default="COM4", help="serial port of the load_gen board")
    ap.add_argument("--rx", default="COM3", help="serial port of the sync_rx board")
    ap.add_argument("--ip", required=True, help="IP address of the sync_rx board")
    ap.add_argument("--seconds", type=float, default=78, help="one load_gen cycle is 69 s")
    ap.add_argument("--lead", type=float, default=1.5, help="schedule plays this many s ahead")
    ap.add_argument("--timeout", type=float, default=1.5, help="HTTP timeout in s")
    ap.add_argument("--hold", choices="olmhc", help="keep load_gen in one phase (c = cycle again)")
    args = ap.parse_args()

    threading.Thread(target=read_gen, args=(args.gen, args.hold), daemon=True).start()
    threading.Thread(target=read_rx, args=(args.rx,), daemon=True).start()
    time.sleep(1)

    polls = {}  # phase -> [(latency_ms, ok)]
    plays = {}  # phase -> [target_tsf]
    end = time.time() + args.seconds
    next_play = 0

    while time.time() < end:
        ph = phase
        lat, status, body = request(args.ip, "GET", "/api/time", args.timeout)
        polls.setdefault(ph, []).append((lat, status == 200))

        if time.time() >= next_play:
            next_play = time.time() + 2.0
            if status == 200:
                target = json.loads(body)["tsf_us"] + int(args.lead * 1e6)
                request(args.ip, "GET", f"/at?{target}", args.timeout)
                plays.setdefault(ph, []).append(target)

        time.sleep(0.05)

    time.sleep(args.lead + 1)  # let the last plays fire

    print("phase    GET  ok%   lat_md lat_p95 lat_max  plays fired")
    for ph in PHASES:
        samples = polls.get(ph, [])
        n = len(samples)
        ok = sum(s[1] for s in samples)
        lats = sorted(s[0] for s in samples if s[1])
        md = lats[len(lats) // 2] if lats else 0
        p95 = lats[int(len(lats) * 0.95)] if lats else 0
        mx = lats[-1] if lats else 0
        scheduled = plays.get(ph, [])
        fired = sum(t in fires for t in scheduled)
        print(f"{ph:<6} {n:5d} {100 * ok / max(n, 1):4.0f}% {md:6.0f} {p95:6.0f} {mx:6.0f}"
              f" {len(scheduled):6d} {fired:5d}")

    print("receiver resets:", resets, " disconnects:", disconnects)
    for line in gen_stats:
        print(line)


if __name__ == "__main__":
    main()
