"""Reset the load_gen board and print its markers for a while.

    python gen_mon.py COM4 12

Check that the first line says "@CYCLE 0 channel N" with N = the router's channel.
"""

import sys
import time

import serial


def main():
    name = sys.argv[1]
    seconds = float(sys.argv[2])

    port = serial.Serial(name, 115200, timeout=0.2)
    port.dtr = False
    port.rts = True  # pulse EN to reset the board
    time.sleep(0.1)
    port.rts = False

    end = time.time() + seconds
    while time.time() < end:
        line = port.readline().decode("utf8", "replace").strip()
        if line and ("@" in line or "gen:" in line or "rst:" in line or "Guru" in line):
            print(line, flush=True)


if __name__ == "__main__":
    main()
