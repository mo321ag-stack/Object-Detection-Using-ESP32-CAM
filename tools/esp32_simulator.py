"""ESP32-CAM simulator for developing the web app without hardware.

Serves the same HTTP API as esp32/esp32_cam_firmware (v2.0.0):
  control port   GET /status  /capture  /control?var=framesize|quality&val=..  /detect
  stream port    GET /stream  (MJPEG, one client at a time, 503 when busy)
All endpoints need ?token=... or the X-Device-Token header, like the firmware.

The frames are generated images (moving bar + clock), not camera footage.

Usage:
  pip install pillow
  python tools/esp32_simulator.py --token <token> [--port 8080] [--fps 15]
  -> control on :8080, stream on :8081 (the web app uses control port + 1 for the
     stream when the camera URL has an explicit port, and port 81 otherwise)
"""

from __future__ import annotations

import argparse
import hmac
import io
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

from PIL import Image, ImageDraw

SIZES = {"qvga": (320, 240), "vga": (640, 480), "svga": (800, 600)}


class State:
    def __init__(self, token: str, fps: float) -> None:
        self.token = token
        self.fps = fps
        self.framesize = "qvga"
        self.quality = 12
        self.lock = threading.Lock()
        self.stream_active = False
        self.frames_streamed = 0
        self.stream_fps = 0.0
        self.started = time.time()
        self.last_detection_count = -1

    def frame(self) -> bytes:
        w, h = SIZES[self.framesize]
        t = time.time()
        img = Image.new("RGB", (w, h), (30, 41, 59))
        d = ImageDraw.Draw(img)
        x = int((t * 80) % w)
        d.rectangle([x, 0, x + w // 10, h], fill=(6, 182, 212))
        d.rectangle([w // 4, h // 3, w // 2, h * 2 // 3], outline=(52, 211, 153), width=3)
        d.text((8, 8), f"ESP32 SIMULATOR {self.framesize.upper()} {w}x{h}", fill=(255, 255, 255))
        d.text((8, h - 20), time.strftime("%H:%M:%S") + f".{int((t % 1) * 1000):03d}", fill=(255, 255, 255))
        buf = io.BytesIO()
        # Map ESP32 quality (10 = best .. 63 = worst) roughly onto Pillow quality.
        img.save(buf, "JPEG", quality=max(5, 100 - self.quality))
        return buf.getvalue()

    def status(self, host_ip: str) -> dict:
        w, h = SIZES[self.framesize]
        return {
            "device_id": "sim-01",
            "firmware": "2.0.0-simulator",
            "ip": host_ip,
            "wifi_connected": True,
            "rssi_dbm": -55,
            "free_heap": 150_000,
            "min_free_heap": 120_000,
            "psram_found": True,
            "free_psram": 3_800_000,
            "psram_total": 4_194_304,
            "uptime_s": int(time.time() - self.started),
            "framesize": self.framesize,
            "width": w,
            "height": h,
            "jpeg_quality": self.quality,
            "stream_active": self.stream_active,
            "stream_fps": round(self.stream_fps, 1),
            "frames_streamed": self.frames_streamed,
            "last_detection_count": self.last_detection_count,
            "last_detection_ms": 0,
        }


def make_handler(state: State, stream: bool):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):  # quieter log
            print(f"[{'stream' if stream else 'control'}] {self.address_string()} {fmt % args}")

        def _headers(self, code: int, ctype: str, length: int | None = None) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Cache-Control", "no-store")
            if length is not None:
                self.send_header("Content-Length", str(length))
            else:
                self.send_header("Connection", "close")

        def _json(self, code: int, obj: dict) -> None:
            body = json.dumps(obj).encode()
            self._headers(code, "application/json", len(body))
            self.end_headers()
            self.wfile.write(body)

        def _authorized(self, query: dict) -> bool:
            if not state.token:
                return True
            given = self.headers.get("X-Device-Token") or (query.get("token") or [""])[0]
            return hmac.compare_digest(given.encode(), state.token.encode())

        def do_GET(self) -> None:  # noqa: N802
            url = urlparse(self.path)
            q = parse_qs(url.query)
            if url.path != "/" and not self._authorized(q):
                return self._json(401, {"error": "unauthorized", "detail": "missing or wrong device token"})

            if stream:
                if url.path != "/stream":
                    return self._json(404, {"error": "not_found"})
                return self._stream()

            if url.path == "/":
                return self._json(200, {"device": "esp32 simulator", "endpoints": ["/status", "/capture", "/control", "/detect", ":+1/stream"]})
            if url.path == "/status":
                return self._json(200, state.status(self.server.server_address[0]))
            if url.path == "/capture":
                t0 = time.perf_counter()
                jpg = state.frame()
                w, h = SIZES[state.framesize]
                self._headers(200, "image/jpeg", len(jpg))
                self.send_header("Access-Control-Expose-Headers", "X-Capture-Ms, X-Width, X-Height")
                self.send_header("X-Capture-Ms", f"{(time.perf_counter() - t0) * 1000:.1f}")
                self.send_header("X-Width", str(w))
                self.send_header("X-Height", str(h))
                self.end_headers()
                self.wfile.write(jpg)
                return
            if url.path == "/control":
                var, val = (q.get("var") or [""])[0], (q.get("val") or [""])[0]
                if var == "framesize" and val in SIZES:
                    state.framesize = val
                elif var == "quality" and val.isdigit() and 10 <= int(val) <= 63:
                    state.quality = int(val)
                else:
                    return self._json(400, {"error": "use ?var=framesize|quality&val=..."})
                return self._json(200, state.status(self.server.server_address[0]))
            if url.path == "/detect":
                return self._json(202, {"queued": True})
            return self._json(404, {"error": "not_found"})

        def _stream(self) -> None:
            with state.lock:
                if state.stream_active:
                    return self._json(503, {"error": "stream_busy", "detail": "another client is already streaming"})
                state.stream_active = True
            self._headers(200, "multipart/x-mixed-replace;boundary=uavframe")
            self.end_headers()
            window_start, window_frames = time.perf_counter(), 0
            try:
                while True:
                    t0 = time.perf_counter()
                    jpg = state.frame()
                    part = (
                        b"\r\n--uavframe\r\nContent-Type: image/jpeg\r\n"
                        + f"Content-Length: {len(jpg)}\r\nX-Timestamp: {int(time.time() * 1000)}\r\n\r\n".encode()
                    )
                    self.wfile.write(part + jpg)
                    self.wfile.flush()
                    state.frames_streamed += 1
                    window_frames += 1
                    now = time.perf_counter()
                    if now - window_start >= 1:
                        state.stream_fps = window_frames / (now - window_start)
                        window_start, window_frames = now, 0
                    time.sleep(max(0.0, 1 / state.fps - (time.perf_counter() - t0)))
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                pass
            finally:
                state.stream_active = False
                state.stream_fps = 0.0

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--token", default="", help="device token (empty = no auth)")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080, help="control port; stream uses port+1")
    ap.add_argument("--fps", type=float, default=15)
    args = ap.parse_args()

    state = State(args.token, args.fps)
    control = ThreadingHTTPServer((args.host, args.port), make_handler(state, stream=False))
    stream = ThreadingHTTPServer((args.host, args.port + 1), make_handler(state, stream=True))
    threading.Thread(target=stream.serve_forever, daemon=True).start()
    print(f"ESP32 simulator: control http://{args.host}:{args.port}  stream http://{args.host}:{args.port + 1}/stream")
    try:
        control.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
