"""One load_gen + one sniffer: how busy each load phase really makes the channel.

    python airtime.py --gen COM4 --sniff COM3 --cycles 1

Resets both boards, follows load_gen's phases, and for each phase compares the airtime
load_gen should have used (frames sent x airtime of one frame) with what the sniffer heard.
"""

import argparse
import re
import statistics
import threading
import time

import serial

# load_gen: 1200-byte probe request + 4-byte FCS at 1 Mbps, long preamble.
GEN_FRAME_US = 192 + (1200 + 4) * 8

S_LINE = re.compile(
    r"@S (\d+) pkts (\d+) bytes (\d+) air_us (\d+) occ [\d.]+ mgmt (\d+) data (\d+) "
    r"ctrl (\d+) gen (\d+) rssi (-?\d+)")


def open_reset(name):
    port = serial.Serial(name, 115200, timeout=0.2)
    port.dtr = False
    port.rts = True
    time.sleep(0.1)
    port.rts = False
    return port


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gen", required=True)
    ap.add_argument("--sniff", required=True)
    ap.add_argument("--cycles", type=int, default=1, help="load_gen cycles of 69 s")
    args = ap.parse_args()

    phase = {"name": None}
    seconds = []  # (phase, fields) per sniffer second
    stats = []  # (phase, sent, secs)
    lock = threading.Lock()
    done = threading.Event()
    channels = {}

    def read_gen(port):
        cycles = 0
        while not done.is_set():
            line = port.readline().decode("utf8", "replace").strip()
            m = re.search(r"@CYCLE (\d+) channel (\d+)", line)
            if m:
                channels["gen"] = int(m[2])
                cycles += 1
                if cycles > args.cycles:
                    done.set()
            m = re.search(r"@PHASE (\w+)", line)
            if m:
                with lock:
                    phase["name"] = m[1]
            m = re.search(r"@STAT (\w+) sent (\d+) nomem (\d+) err (\d+) in (\d+)s", line)
            if m:
                with lock:
                    stats.append((m[1], int(m[2]), int(m[5])))

    def read_sniff(port):
        while not done.is_set():
            line = port.readline().decode("utf8", "replace").strip()
            m = re.search(r"@SNIFF channel (\d+)", line)
            if m:
                channels["sniff"] = int(m[1])
            m = S_LINE.search(line)
            if m:
                with lock:
                    if phase["name"]:
                        seconds.append((phase["name"], [int(x) for x in m.groups()]))

    sniff = open_reset(args.sniff)
    time.sleep(1.5)  # let the sniffer start first
    gen = open_reset(args.gen)
    threads = [threading.Thread(target=read_gen, args=(gen,), daemon=True),
               threading.Thread(target=read_sniff, args=(sniff,), daemon=True)]
    for t in threads:
        t.start()
    done.wait(timeout=args.cycles * 69 + 60)
    done.set()

    print("channels:", channels)
    print(f"{'phase':6} {'sent/s':>7} {'expect%':>8} {'heard%':>7} {'gen heard/s':>11} "
          f"{'other/s':>8} {'rssi':>5}")
    for name in ["off", "low", "med", "high"]:
        secs = [f for p, f in seconds if p == name][1:]  # drop the first second: phase edge
        sent = [s / n for p, s, n in stats if p == name]
        if not secs:
            continue
        sent_rate = statistics.mean(sent) if sent else 0
        heard_occ = statistics.mean(f[3] for f in secs) / 1e4
        gen_heard = statistics.mean(f[7] for f in secs)
        other = statistics.mean(f[1] - f[7] for f in secs)
        heard = [f[8] for f in secs if f[1]]
        rssi = statistics.mean(heard) if heard else 0
        print(f"{name:6} {sent_rate:7.0f} {sent_rate * GEN_FRAME_US / 1e4:8.1f} {heard_occ:7.1f} "
              f"{gen_heard:11.0f} {other:8.0f} {rssi:5.0f}")


if __name__ == "__main__":
    main()
