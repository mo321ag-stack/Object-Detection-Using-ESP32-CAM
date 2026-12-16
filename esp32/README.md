# ESP32-CAM firmware v2.3.0

Sketch: [esp32_cam_firmware/esp32_cam_firmware.ino](esp32_cam_firmware/esp32_cam_firmware.ino)
(Arduino needs the sketch inside a folder with the same name.)

### The address of the PC changes

The network gives the PC a new address whenever the hotspot restarts. Two ways to deal with it:

* **Run `python scripts/set-backend-url.py`** - it rewrites `BACKEND_URL` in the firmware files
  with the address the PC has right now (`--compile` also builds the firmware).
* **Flash firmware v2.3.0** - the camera then finds the backend by itself over UDP and never
  needs the address again.

The other direction needs nothing: the backend finds the camera in the local network by
itself (`services/camera_scan.py`).

## What is kept from your original firmware

- AI Thinker pin map, `xclk` 10 MHz, JPEG quality 12, sensor settings, start resolution QVGA.
- Push button on GPIO 13 → capture → CircuitDigest object-detection API → serial output. The code is the same, and it now also records the detection count and the measured round-trip time.
- `client.setInsecure()` for CircuitDigest, as before.

## What changed and why

| Change | Why |
|---|---|
| Wi-Fi and keys moved to `secrets.h` | Passwords and keys no longer live in the sketch; `secrets.h` is in `.gitignore`. |
| `serverName` is now `www.circuitdigest.cloud` | The pasted code had `[www.circuitdigest.cloud](https://...)`, a Markdown link left over from copy-paste. That is not a valid host name, so the connection would fail. |
| With PSRAM: `fb_count` 1 → 2, `grab_mode` → `CAMERA_GRAB_LATEST`, buffers sized for SVGA | The stream and the button can then take frames at the same time, and frames are always the newest. Both buffers are in PSRAM, so internal heap is unchanged. Without PSRAM the original single buffer is kept. |
| `WiFi.setSleep(false)`, `setAutoReconnect(true)` | Wi-Fi modem sleep adds a lot of stream latency. Auto-reconnect handles router restarts. |

## Push button (v2.1)

When `BACKEND_URL` is set (for example `"http://192.168.8.224:8000"`, your PC's IP on the same Wi-Fi - check it with `ipconfig`, a phone hotspot changes it from time to time), pressing the button does this:

1. The camera switches to **SVGA (800×600)** for a sharper photo, takes it, and goes back to the stream resolution.
2. It sends the photo to the backend (`POST /api/v1/device/upload`, authenticated with the device token).
3. The backend stores the photo, detects objects on the GPU, and adds it to the web app's **Photos** page and history.
4. The Serial Monitor prints what was found, for example: `Saved on the PC. Objects: person 91%, chair 80%`.

When `BACKEND_URL` is empty, the button uses the original CircuitDigest flow.

> **Phone hotspot:** the IP changes when the hotspot restarts. The firmware does not care any
> more: it broadcasts `UAV_DISCOVER?` on UDP port 8001 at boot (and every 30 s) and the backend
> answers with its own address, so the camera always finds the PC. `BACKEND_URL` is only the
> fallback used for the very first attempt. The backend can also reboot the camera by itself
> (`GET /reboot`, token protected) when the video stream stays dead.
> If the Serial Monitor shows `Backend upload failed: -1`, Windows Firewall is blocking port 8000. Allow Python on the network when Windows asks.

**Ready-to-upload single file:** [esp32_cam_ready/esp32_cam_ready.ino](esp32_cam_ready/esp32_cam_ready.ino). Wi-Fi, token and `BACKEND_URL` are already inside it. It's in `.gitignore`.

## Endpoints

All of them need the device token: `?token=<DEVICE_TOKEN>` or the header `X-Device-Token`.

| Port | Path | Returns |
|---|---|---|
| 80 | `/` | Info page (no token needed) |
| 80 | `/status` | JSON: device id, firmware, IP, RSSI, heap, PSRAM, uptime, frame size, JPEG quality, stream FPS measured on the device, frames streamed, last detection count and time |
| 80 | `/capture` | One JPEG, with headers `X-Capture-Ms`, `X-Width` and `X-Height` |
| 80 | `/control?var=framesize&val=qvga\|vga\|svga` | Changes resolution and returns the status JSON |
| 80 | `/control?var=quality&val=10..63` | Changes JPEG quality (lower number = better quality) |
| 80 | `/detect` | Queues the same capture → CircuitDigest flow as the button (`202`) |
| 81 | `/stream` | MJPEG. Only one client at a time; a second client gets `503 stream_busy` |

The heartbeat is a `POST {BACKEND_URL}/api/v1/device/heartbeat` with the status JSON, sent every `HEARTBEAT_MS`.
It is off while `BACKEND_URL` is empty. If the response contains `"detect"`, a detection is queued.
The backend side of this arrives in Phase 3.

## Flashing

1. Arduino IDE → Board **AI Thinker ESP32-CAM**, PSRAM **Enabled**. Tested to compile with ESP32 core 3.3.12.
2. Open `secrets.h`:
   - Check the Wi-Fi name and password.
   - Put your **CircuitDigest** key in `CD_API_KEY`.
   - `DEVICE_TOKEN` is already filled with a random value.
3. Upload. The Serial Monitor (115200) prints the IP address.
4. In the web app, go to **Settings** and enter:
   - Camera URL: `http://<IP>`
   - Device token: the value of `DEVICE_TOKEN`

   Then press **Test connection** and open **Live Camera**.

## Testing without the board

[`tools/esp32_simulator.py`](../tools/esp32_simulator.py) serves the same API, with generated frames instead of camera images:

```bash
pip install pillow
python tools/esp32_simulator.py --token sim-test-token --port 8080
```

In Settings, use `http://localhost:8080` with token `sim-test-token`.
Because the URL has a port, the web app looks for the stream on that port + 1 (8081).

## Security notes

- The token is sent in the URL so that MJPEG works with a plain GET and no CORS preflight. On your LAN this is acceptable. Do not expose the camera to the internet; from Phase 3 the backend relays the stream and keeps the token on the server.
- The HTTP server answers with `Access-Control-Allow-Origin: *`, so a page from another address can read the responses, but only with the token.
