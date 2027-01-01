# LightDance ESP32 HTTP API

HTTP API exposed by each LightDance ESP32 device through ESP-IDF's `esp_http_server`.

This document describes the **current firmware implementation** in [`http_handler.c`](http_handler.c), [`scheduler.c`](scheduler.c) and [`app.c`](../app/app.c), including endpoints that are not yet implemented.

## Base URL

```text
http://<device-ip>[:<port>]
```

The port is determined by the firmware's HTTP server configuration. The examples below assume port `80` and device IP `192.168.1.101`.

Endpoints with JSON request bodies use `Content-Type: application/json`. All responses, including errors, are JSON.

## Endpoints

| Method | Endpoint | Description | Implementation |
| --- | --- | --- | --- |
| `GET` | `/api/status` | Read signal, battery, pending and last play, upload progress, reset reason and firmware version | Implemented |
| `GET` | `/api/time` | Read the device's current Wi-Fi TSF time | Implemented |
| `POST` | `/api/play` | Schedule a playback command at a TSF timestamp | Implemented |
| `POST` | `/api/pause` | Pause playback | Not implemented (`501`) |
| `POST` | `/api/stop` | Cancel a scheduled play and stop | Implemented |
| `POST` | `/api/test` | Request a solid-color or rainbow LED test | Solid implemented; rainbow returns `501` until the app has it |
| `POST` | `/api/reset` | Reset the device/application | Not implemented (`501`) |
| `POST` | `/api/upload` | Download and check a pattern file from a URL | Download and checks implemented; the file is not stored yet |
| `POST` | `/api/update` | Request an OTA firmware update using a URL | Returns `501` until the app has OTA |

## Response conventions

Most POST endpoints return HTTP `200 OK` with:

```json
{"ok": true}
```

Every error, on every endpoint, returns a non-200 status with:

```json
{"ok": false, "error": "TSF_PAST", "msg": "play_at is past or within 20 ms"}
```

`error` is a fixed code for programs to compare; `msg` is human-readable and may change.

| Status | `error` | When |
| --- | --- | --- |
| `400` | `BAD_JSON` | Body is empty, 256 bytes or longer, or not valid JSON |
| `400` | `MISSING_FIELD` | A required field is missing or has the wrong type |
| `400` | `BAD_VALUE` | A field is out of range or not an allowed value |
| `400` | `TSF_PAST` | `play_at` is in the past or less than 20 ms away |
| `409` | `BAD_STATE` | Not possible right now, e.g. an upload while a play is scheduled or another upload is running |
| `500` | `SCHEDULE_FAIL` | The scheduler failed for another reason |
| `500` | `STATUS_FAIL` | The application could not read its status |
| `500` | `NO_MEMORY` | The device could not start the work |
| `501` | `NOT_IMPLEMENTED` | The endpoint or option exists but this firmware does not support it yet |
| `503` | `TSF_NOT_READY` | No Wi-Fi beacon received yet, so there is no TSF time |

**Important:** `{"ok": true}` means the request was accepted. For `play` it also means the playback timer is armed. It does **not** guarantee that an application command was executed or that an OTA update succeeded. Application command senders do not check whether `xQueueSend()` succeeds.

`GET /api/status` and `GET /api/time` return different response schemas, documented below.

## API reference

### `GET /api/status`

Return the device's signal, battery, scheduled and last playback, why it last restarted, and its firmware version.

**Request**

```bash
curl http://192.168.1.101/api/status
```

**Response — `200 OK`**

```json
{
  "rssi": -55,
  "battery_mV": null,
  "mac": "a8:42:e3:4c:6f:58",
  "pending": [{"cmd": "play", "target_tsf": 123556789, "remaining_us": 99667, "from_ms": 0}],
  "last_fire": {"cmd": "play", "target_tsf": 120000000, "fired_tsf": 120000012, "from_ms": 0},
  "job": {"type": "upload", "state": "running", "progress": 42, "error": null},
  "reset_reason": "POWERON",
  "fw": "a419658-dirty"
}
```

| Field | Type | Description |
| --- | --- | --- |
| `rssi` | integer | Signal strength of the router in dBm, e.g. `-55`; `0` if unknown |
| `battery_mV` | integer (`uint32`) or `null` | Measured battery voltage in millivolts; this is not a battery percentage. Always `null` until the app reports it |
| `mac` | string | Station MAC address, a stable ID for the board even if its IP changes |
| `pending` | array | Scheduled commands; `[]` if none. At most one entry for now, since only one play can be pending |
| `pending[].cmd` | string | Always `"play"` for now |
| `pending[].target_tsf` | integer | The `play_at` it will fire at |
| `pending[].remaining_us` | integer | Microseconds until it fires, from the local clock, so it stays valid while Wi-Fi is down |
| `pending[].from_ms` | integer | Position in the pattern it will start from |
| `last_fire` | object or `null` | The last play that fired since boot; `null` if none yet |
| `last_fire.cmd` | string | Always `"play"` for now |
| `last_fire.target_tsf` | integer | The `play_at` that was requested |
| `last_fire.fired_tsf` | integer | The TSF read just before playback started; `fired_tsf - target_tsf` is the scheduling error |
| `last_fire.from_ms` | integer | Position in the pattern it started from |
| `job` | object or `null` | The latest upload since boot; `null` if none |
| `job.type` | string | Always `"upload"` for now |
| `job.state` | string | `running`, `done` or `failed` |
| `job.progress` | integer | Percent of the file received and checked, 0–100 |
| `job.error` | object or `null` | When `failed`: `{"error": <code>, "msg": <reason>}`, with codes listed under `POST /api/upload` |
| `reset_reason` | string | Why the device last restarted: `POWERON`, `SW` (restart or OTA), `PANIC`, `INT_WDT`, `TASK_WDT`, `WDT`, `BROWNOUT`, `DEEPSLEEP`, `EXT`, or `UNKNOWN` |
| `fw` | string | Firmware version from the app description (the build's `git describe` unless the project sets a version) |

`state` and `frame_ms` from the design draft are not included yet: they need playback state from the application.

**Error response — `500 Internal Server Error`**

If `app_get_status()` returns an error, the handler returns `STATUS_FAIL`. The current application implementation always returns `ESP_OK` and does not propagate ADC read errors, so a successful response does not guarantee a valid measurement.

### `GET /api/time`

Return the current Wi-Fi Timing Synchronization Function (TSF) timestamp from the device's station interface (`WIFI_IF_STA`).

**Request**

```bash
curl http://192.168.1.101/api/time
```

**Response — `200 OK`**

```json
{
  "tsf_us": 123456789
}
```

| Field | Type | Description |
| --- | --- | --- |
| `tsf_us` | integer (`int64`) | Current device Wi-Fi TSF timestamp, in microseconds |

The value is **not** a Unix timestamp. Its validity depends on the station's Wi-Fi/TSF state.

**Error response — `503 Service Unavailable`**

When the TSF value is `0` (no beacon received yet), the handler returns `TSF_NOT_READY`.

### `POST /api/play`

Schedule a playback command using an absolute target TSF timestamp.

**Request body**

```json
{
  "play_at": 123556789,
  "from_ms": 0
}
```

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `play_at` | JSON number | Yes | Target TSF timestamp in microseconds, in the same time base as `tsf_us` from `GET /api/time`. Must be at least 20 ms in the future; there is no upper limit. |
| `from_ms` | JSON number | No, default `0` | Position in the pattern to start from, in ms (seek). Use it to resume after a pause: every device starts from the same position at the same `play_at`. Currently only `0` is accepted, because the application cannot start mid-pattern yet; other values return `501`. |

**Example**

```bash
curl -X POST http://192.168.1.101/api/play \
  -H "Content-Type: application/json" \
  -d '{"play_at":123556789}'
```

**Responses**

- `200 OK` — `{"ok":true}`: the play is scheduled
- `400 Bad Request` — `BAD_JSON`, `MISSING_FIELD` (`play_at` is not a number), `BAD_VALUE` (`play_at` negative or above 2^53, or `from_ms` not a number from 0 to 2^32-1), or `TSF_PAST`
- `501 Not Implemented` — `NOT_IMPLEMENTED` if `from_ms` is not 0
- `500 Internal Server Error` — `SCHEDULE_FAIL`
- `503 Service Unavailable` — `TSF_NOT_READY`

**Behavior and limitations**

- The firmware converts `play_at` to the board's local timer and calls `app_send_play()` when the device's TSF reaches it. In testing, two boards fired within about 50 µs of each other.
- While waiting, the firmware reads the TSF again every 10 s and once more about 500 ms before the target, to correct for clock drift. Long delays are as accurate as short ones.
- The router is assumed **never to restart** during a show. If it did, its TSF would start over and a pending play would move with it (far into the future), so send `stop` and a new `play` after a router restart.
- Only one play can be pending. A new `play_at` **replaces** the pending one.
- Sending the **same** `play_at` and `from_ms` again does nothing and returns `200 OK`, so resending after a timeout is safe and will not play twice. The same `play_at` with a different `from_ms` replaces the pending play.
- Once scheduled, the play fires on time even if Wi-Fi drops before the target.
- Under heavy Wi-Fi interference a request can take more than 1 s to arrive. Leave enough margin (a few seconds) between sending and `play_at`, check each reply, and resend until every device returns `200 OK`.
- The current application play command sets all eight LED strips (100 LEDs each) to RGB `(31, 0, 0)`; it does not play uploaded animation data.

For client-side scheduling, retrieve `/api/time` first and calculate a future timestamp in that device's TSF time base. Do not assume timestamps taken from separate devices are interchangeable without verifying their synchronization.

### `POST /api/pause`

Reserved for pausing playback.

**Request**

```bash
curl -X POST http://192.168.1.101/api/pause
```

**Response — `501 Not Implemented`**

```json
{"ok": false, "error": "NOT_IMPLEMENTED", "msg": "not supported by this firmware yet"}
```

**Status:** Not implemented. Waiting for an application pause function.

### `POST /api/stop`

Cancel any scheduled play, then send a stop command to the application via `app_send_stop()`. When processed, it turns off all eight LED strips (100 LEDs each).

The scheduled play is cancelled **before** the stop is sent, so a play cannot start after a stop.

**Request**

```bash
curl -X POST http://192.168.1.101/api/stop
```

**Response — `200 OK`**

```json
{"ok": true}
```
