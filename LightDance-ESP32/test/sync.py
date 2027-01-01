"""Measure how closely two sync_rx boards fire the same play.

Both boards print the local time at which each router beacon arrived (@B), and the local
time at which the test task fired (@F). From the beacons, each board's local clock is
mapped onto the router's TSF, so both fire times can be compared on one clock.

    python sync.py --ports COM3 COM4

The boards' IPs are read from their boot log, so start the script before they reset
(it resets them itself).
"""

import argparse
import http.client
import json
import re
import statistics as st
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import serial

# 20 plays 1 s ahead, then 2 plays 10 s ahead (long enough for the resync step to matter).
DELAYS_S = [1.0] * 20 + [10, 10]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ports", nargs=2, default=["COM3", "COM4"])
    args = ap.parse_args()
    ports = args.ports

    ips = [None, None]
    events = [{"B": [], "F": [], "T": []} for _ in ports]
    raw = [[], []]

    def reader(i):
        port = serial.Serial(ports[i], 115200, timeout=0.2)
        port.dtr = False
        port.rts = True  # pulse EN to reset the board
        time.sleep(0.1)
        port.rts = False
        while True:
            line = port.readline().decode("utf8", "replace").strip()
            raw[i].append(line)
            m = re.fullmatch(r"@([BFT]) (-?\d+) (-?\d+) (-?\d+)", line)
            if m:
                events[i][m[1]].append(tuple(map(int, m.groups()[1:])))
            m = re.search(r"sta ip: ([\d.]+)", line)
            if m:
                ips[i] = m[1]
                print(ports[i], line, flush=True)

    for i in (0, 1):
        threading.Thread(target=reader, args=(i,), daemon=True).start()

    def ready():
        return all(ips) and all(len(e["B"]) > 20 for e in events)

    deadline = time.time() + 30
    while time.time() < deadline and not ready():
        time.sleep(0.2)
    if not ready():
        print([r[-15:] for r in raw])
        sys.exit("boards not ready")

    http_ms = []

    def get(ip, path):
        t0 = time.perf_counter()
        conn = http.client.HTTPConnection(ip, timeout=3)
        conn.connect()
        t1 = time.perf_counter()
        conn.request("GET", path)
        resp = conn.getresponse()
        t2 = time.perf_counter()
        body = resp.read()
        t3 = time.perf_counter()
        conn.close()
        http_ms.append(((t1 - t0) * 1e3, (t2 - t1) * 1e3, (t3 - t2) * 1e3))
        return body.decode()

    pool = ThreadPoolExecutor(2)
    send_errors = 0
    for delay in DELAYS_S:
        target = json.loads(get(ips[0], "/api/time"))["tsf_us"] + int(delay * 1e6)
        replies = list(pool.map(lambda ip: get(ip, f"/at?{target}"), ips))
        send_errors += replies != ["ESP_OK"] * 2
        time.sleep(delay + 0.2)
    time.sleep(2.5)

    def to_router_time(i, local):
        """Maps board i's local time to router TSF, fitted on beacons within 2.5 s."""
        beacons = [b for b in events[i]["B"] if abs(b[1] - local) < 2.5e6]
        x0, y0 = beacons[0][0], beacons[0][1]
        xs = [b[0] - x0 for b in beacons]  # router TSF
        ys = [b[1] - y0 for b in beacons]  # local arrival time
        # Robust line fit: median slope over pairs far apart, then median offset.
        slope = st.median((ys[j] - ys[k]) / (xs[j] - xs[k])
                          for j in range(len(beacons)) for k in range(j)
                          if abs(xs[j] - xs[k]) > 1.5e6)
        offset = st.median(y - slope * x for x, y in zip(xs, ys))
        return x0 + (local - y0 - offset) / slope

    diffs = []
    errors = [[], []]
    for f0 in events[0]["F"]:
        match = [f for f in events[1]["F"] if f[0] == f0[0]]
        if match:
            u = to_router_time(0, f0[1])
            v = to_router_time(1, match[0][1])
            diffs.append(u - v)
            errors[0].append(u - f0[0])
            errors[1].append(v - f0[0])

    def summary(a):
        return f"median {st.median(a):.0f} min {min(a):.0f} max {max(a):.0f}"

    print("pairs", len(diffs), "of", len(DELAYS_S), "send errors", send_errors)
    print("board0-board1 us:", summary(diffs), [round(d) for d in diffs])
    print("board0 vs target us:", summary(errors[0]))
    print("board1 vs target us:", summary(errors[1]))
    for i in (0, 1):
        print(ports[i], "TSF read takes us:", summary([c - a for a, b, c in events[i]["T"]]))
    for i in (0, 1):
        z = [(b - to_router_time(i, a), b - to_router_time(i, c))
             for a, b, c in events[i]["T"][8:-8:5]]
        print(ports[i], "TSF value minus router time at start of read:",
              summary([x[0] for x in z]), "| at end:", summary([x[1] for x in z]))
    for name, values in zip(("connect", "first byte", "body"), zip(*http_ms)):
        print("http ms", name, f"median {st.median(values):.1f} max {max(values):.1f}")
    print("resets", [sum("rst:0x" in line for line in r) for r in raw])


if __name__ == "__main__":
    main()
