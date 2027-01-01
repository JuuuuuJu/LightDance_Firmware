# Communication tests

Test tools for the `communication` component: sync between boards, behaviour under Wi-Fi
load, and a PC simulation of the scheduler. Nothing here is part of the show firmware.

All tests ran on our own boards and our own router (SSID `lightdance`), in a space with no
other devices nearby.

| Path | What it is |
| --- | --- |
| `scheduler_sim/` | PC simulation of `scheduler.c` with fake clocks. No board needed. |
| `sync_rx/` | Test firmware: the normal boot plus `GET /at?<tsf>` and serial markers. Builds against `LightDance-ESP32/components`, so it always tests the current code. |
| `load_gen/` | Test firmware that keeps the router's channel busy in timed phases. |
| `sniffer/` | Test firmware that listens to the channel and prints frames and airtime heard per second. |
| `sync.py` | Two `sync_rx` boards: how far apart they fire the same play. |
| `interference.py` | One `load_gen` + one `sync_rx`: HTTP success, latency and plays fired per load phase. |
| `gen_mon.py` | Reset `load_gen` and print its markers. |
| `airtime.py` | One `load_gen` + one `sniffer`: airtime each load phase really uses. Needs no router. |

At most 4 boards are tested at a time (USB ports on one PC).

Python scripts need `pyserial` (`pip install pyserial`).

## scheduler_sim

Runs `scheduler.c` against fake `esp_timer` / TSF clocks in `stubs/`: delays from 20 ms to
300 s (the longest a show needs) at -40/0/+40 ppm drift, range errors, replace, resend, cancel, Wi-Fi loss, `user_ctx`
(seek's `from_ms`) in pending and last fire, and a router restart (assumed never to happen: the
play follows the new TSF). Prints `PASS`/`FAIL` per case and `N failed` at the end.

From `LightDance-ESP32/test/scheduler_sim`:

```
gcc -std=gnu11 -Wall -Wno-format -Istubs -I../../components/communication/include sim.c ../../components/communication/scheduler.c -lm -o sim
./sim
```

## sync_rx

Extra serial output, parsed by the scripts:

| Line | Meaning |
| --- | --- |
| `@F <target_tsf> <local_us> <tsf_us>` | the test task fired |
| `@B <beacon_tsf> <local_us> 0` | a beacon from our router arrived |
| `@T <local_before> <tsf> <local_after>` | a TSF read, to see how long it takes |

`GET /at?<tsf>` schedules the test task at that TSF and replies with the scheduler's result,
e.g. `ESP_OK`. The normal `/api/*` endpoints still work.

`sdkconfig.defaults` turns off NVS use by Wi-Fi, so boards with old NVS data still start
(`main.c` does not erase NVS).

```
cd LightDance-ESP32/test/sync_rx
idf.py build
idf.py -p COM3 flash
```

## load_gen

Finds the channel of `lightdance` (channel 6 if the router is not found), then repeats: off 6 s, low 15 s, off 6 s, med 15 s,
off 6 s, high 15 s, off 6 s (one cycle = 69 s). Sends 1200-byte frames at 1 Mbps (about 9.8 ms
of air each): low waits 100 ms and med 30 ms between frames, high sends back to back. It does
not join the router.

Send `o`, `l`, `m` or `h` on its serial port to stay in that phase (a `@STAT` line every 10 s),
and `c` to cycle again. Use this for long tests under one load, such as 1000 requests or an upload.

Serial markers: `@CYCLE <n> channel <ch>`, `@PHASE <name>`,
`@STAT <name> sent <n> nomem <n> err <n> in <s>s`, `@NOAP using channel 6` (router not found),
`@HOLD <name>` / `@HOLD cycle`.

```
cd LightDance-ESP32/test/load_gen
idf.py build
idf.py -p COM4 flash
python ../gen_mon.py COM4 12    # first line should show the router's channel
```

## sniffer

Finds the channel the same way as `load_gen`, then listens in promiscuous mode (all frame
types) and prints once a second:

```
@S <sec> pkts <n> bytes <n> air_us <n> occ <percent> mgmt <n> data <n> ctrl <n> gen <n> rssi <dBm>
```

`air_us` adds up each frame's airtime from its PHY rate and length (802.11b/g/n, no SIFS or
ACK). `gen` counts frames from `load_gen`. Only frames the radio decoded are counted, so
collisions and frames from far away are missing: `occ` is a lower bound.

```
cd LightDance-ESP32/test/sniffer
idf.py build
idf.py -p COM3 flash
```

## Running the measurements

```
# two sync_rx boards
python sync.py --ports COM3 COM4

# load_gen on COM4, sync_rx on COM3 (get its IP from its boot log: "sta ip: ...")
python interference.py --gen COM4 --rx COM3 --ip 192.168.50.58
python interference.py --gen COM4 --rx COM3 --ip 192.168.50.58 --lead 4
```

`--lead` is how far ahead plays are scheduled (default 1.5 s). `--hold h` keeps load_gen in one
phase (`o` / `l` / `m` / `h`) for the whole run; `--hold c` sends it back to cycling.

```
# load_gen on COM4, sniffer on COM3; no router needed
python airtime.py --gen COM4 --sniff COM3
```

## Results so far

| Test | Result |
| --- | --- |
| scheduler_sim | all cases pass; fires within 30 µs of target at ±40 ppm, up to 300 s ahead |
| sync.py, 22 plays | boards within 22 µs median, 51 µs max |
| interference.py, load off | 98% OK, 35 ms median, 7/7 plays fired |
| interference.py, load on | 80-100% OK, 0.6-1.5 s median, 14/19 plays fired (lead 1.5 s) |
| airtime.py, ch 6, no router | heard: off 21%, low 30% (+10/s), med 59% (+33/s), high 96% (+71/s); sniffer hears every frame sent |
