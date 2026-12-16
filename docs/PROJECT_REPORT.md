# Universal AI Vision - project report

**An open-vocabulary AI camera system for the ESP32-CAM AI Thinker.**
Live MJPEG streaming, grounded object detection (FAST + DEEP), a vision assistant that answers in
Arabic and English, and hashed API keys with rate limiting - all on a local network, with one
small ESP32 board and one PC.

| | |
|---|---|
| **Project folder** | `D:\كل المواد\micro\opj\universal-ai-vision` |
| **Hardware** | ESP32-CAM AI Thinker (OV2640, 4 MB PSRAM) + PC: Ryzen 7 8845HS, RTX 3050 6GB, 16 GB |
| **Stack** | Firmware: ESP32 Arduino core 3.3.12 (`esp32:esp32:esp32cam`) · Backend: FastAPI + SQLAlchemy 2 (async) + Alembic + PyTorch 2.14 (CUDA 12.6) + Ultralytics 8.4 + Transformers 5.24 · Frontend: React 19 + TypeScript + Vite 7 + Tailwind 4 + React Query |
| **Quality gates** | 60 automated tests (real GPU inference, a real ESP32 simulator over HTTP, a fake OpenAI-compatible provider), `tsc --noEmit`, a production frontend build, an `arduino-cli` compile check of the firmware |
| **Phases** | 1-9 implemented and measured (see the table below) |

---

## 1. What the system does

| Feature | What the user gets |
|---|---|
| **Live camera** | MJPEG from the ESP32 relayed by the backend to any number of browsers, with AI boxes drawn over the picture over a WebSocket |
| **Object detection** | Free-text detection ("a red bottle on the left") two ways: FAST (YOLO-World, real time) and DEEP (Grounding DINO + Florence-2, accurate) |
| **Scene description + OCR** | A caption of the scene and the text inside the frame (Florence-2) |
| **Vision assistant** | Ask questions about what the camera sees - in Arabic or English - answered by a vision model that is grounded in the detector's output |
| **Detection history** | Every detection with its photo, its latency and the model that produced it; CSV and ZIP export, thumbnails, and an automatic retention |
| **Device management** | Rename a camera, move it to another IP, rotate its token, change the frame size and the JPEG quality, with an automatic quality tuner |
| **API keys** | Hashed keys with a per-key rate limit, dashboard login with sessions, and an optional lock on the whole API |
| **Deployment** | `docker compose up -d --build`: PostgreSQL + the API + nginx, the models and the photos in volumes |

### The phases, as they were built and measured

| Phase | What it added | Status |
|---|---|---|
| 1 | React dashboard, Arabic RTL / English LTR, responsive, sample data behind a service layer | Done |
| 2 | Firmware v2.1: `/status`, `/capture`, `/control`, `/detect`, `/stream`, the heartbeat, the button upload | Done (built, not yet flashed on the board) |
| 3 | FastAPI backend, the device registry, the stream relay, the device WebSocket | Done |
| 4 | FAST mode: YOLO-World v2-S, the benchmark script, the live detection | Done |
| 4b | Live detection in DEEP mode (Grounding DINO) | Done |
| 4c | The auto-quality tuner (keeps the stream usable on a slow Wi-Fi) | Done |
| 5 | DEEP mode: Grounding DINO + Florence-2 + OWLv2 as an optional grounder | Done |
| 6 | The vision assistant (hosted provider or a local VLM) | Done |
| 7 | Login with sessions, hashed API keys, rate limiting, endpoint protection | Done |
| 8 | History polish, the request monitor, the automatic retention | Done |
| 9 | Docker, docker-compose, nginx, the production configuration | Done (the build could not be run here: no Docker on the machine) |

---

## 2. How it is built

```
  ESP32-CAM AI Thinker                 PC (FastAPI + PyTorch)                  Browser
 ┌──────────────────────┐   ┌───────────────────────────────────────┐   ┌──────────────────┐
 │ /status  /capture    │   │  DeviceManager                         │   │  React SPA       │
 │ /control /detect     │◄─►│   poll 3 s · heartbeat · command queue │◄─►│  Live (MJPEG +   │
 │ /stream (MJPEG) :81  │   │   StreamRelay (latest frame wins)      │   │  WS boxes)       │
 │ X-Device-Token auth  │   │        │                              │   │  Assistant       │
 │ button → POST upload │   │        ▼                              │   │  History/Photos  │
 └──────────────────────┘   │  Inference                             │   │  Devices/Keys    │
        firm. v2.1.0        │   ├─ engine.py   YOLO-World v2-S (GPU) │   └──────────────────┘
                            │   ├─ deep.py     Grounding DINO+Florence│
                            │   ├─ assistant  hosted VLM / local VLM │
                            │   ├─ quality_tuner  auto JPEG/framesize│
                            │   ├─ auth_guard  sessions · keys · limit│
                            │   ├─ retention   history + photos      │
                            │   └─ usage       every request counted │
                            └───────────────────────────────────────┘
                                     PostgreSQL / SQLite · Fernet-encrypted
                                     device tokens · hashed API keys
```

### The backend

* **FastAPI** with three routers (`system`, `devices`, `vision`) plus `auth`, one Alembic migration
  pair (`0001` the schema, `0002` `users.is_admin`) and a pure-ASGI middleware stack:
  `AuthGuard` (outer) → `UsageMiddleware` → CORS.
* **`services/device_manager.py`** polls `/status` every 3 s, keeps one *stream relay* per camera
  (the newest frame wins, so a slow viewer never queues up old frames), sends the heartbeat with a
  command queue, and pushes events over `/ws/device/{id}` (`status`, `detections`, `capture`).
* **`inference/engine.py`** runs YOLO-World v2-S on the GPU in FP16 with its own single-thread
  executor, so the request path and the live path never fight over the model.
* **`inference/deep.py`** loads Grounding DINO tiny, Florence-2 base and (lazily) OWLv2 in the
  background, each in its own executor.
* **`inference/assistant.py`** builds the grounded prompt, calls a hosted OpenAI-compatible
  provider or a local VLM, and refuses to answer when neither is available.
* **`services/quality_tuner.py`** measures the real frame rate and steps the camera's JPEG quality
  (10..30) and frame size (svga → vga → qvga), keeping a step only when it measurably helped.
* **`services/retention.py`** deletes the detection records, the photos and the request log older
  than `HISTORY_RETENTION_DAYS` (30 by default) - the media folder is what grows.

### The frontend

React 19 + TypeScript + Vite 7 + Tailwind 4 + React Query. `services/api.ts` holds one `LIVE`
flag per feature, so the whole UI can run on sample data (`VITE_USE_MOCK=true`) or on the real
backend; right now every feature is real. The camera pages read the MJPEG with `fetch()` (so the
FPS and the resolution are measured, not estimated) and the AI boxes arrive over the WebSocket.

### The firmware (v2.1.0)

Ports 80 (`/`, `/status`, `/capture`, `/control`, `/detect`, `/upload` endpoint for the button) and
81 (`/stream`, one client at a time). The device token is accepted as `?token=` or in the
`X-Device-Token` header, the heartbeat carries the queued commands, and the button (GPIO13) takes
a high-resolution photo and POSTs it to the backend. Built with `arduino-cli` for
`esp32:esp32:esp32cam`: **1 163 581 bytes of flash (36%)** and **60 888 bytes of RAM (18%)**.

---

## 3. The models and what they actually cost

| Model | Licence | Job | Measured on the RTX 3050 |
|---|---|---|---|
| YOLO-World v2-S | AGPL-3.0 | FAST detection | 14.6-15.8 ms @640 (63-69 FPS), 83 ms on the CPU |
| YOLO-World v2-M | AGPL-3.0 | benchmarked and **rejected** | 10-20% slower on the GPU, ~2x on the CPU, the same quality |
| Grounding DINO tiny | Apache-2.0 | DEEP grounding of free-text phrases | 600-850 ms |
| Florence-2 base | MIT | captions + OCR | 550-600 ms (caption), ~500 ms (OCR) |
| OWLv2 base | Apache-2.0 | optional second grounder (`deep_grounder="owlv2"`) | 1.6 s to load, 184 ms warm |
| SmolVLM-500M (or 2.2B) | Apache-2.0 | the local assistant | 1.6-5 s per answer |
| Gemini / any OpenAI-compatible API | - | the hosted assistant | 2-8 s per answer (network bound) |

**Ultralytics/YOLO-World is AGPL-3.0**: a closed-source commercial product needs an Ultralytics
licence. Everything else is permissive.

---

## 4. The measurements that shaped the design

Everything below was measured on the real camera over the campus/hotspot Wi-Fi, not estimated.

| Question | Answer | How it was measured |
|---|---|---|
| Where does the delay come from? | The Wi-Fi and the JPEG size, **not** the code - the relay itself adds 0 ms | `/capture` round trip: 144-1448 ms, median 384 ms |
| Why was the stream slow? | 15 KB per JPEG (VGA) on a busy network = 0.4-2 FPS; 4.4 KB (QVGA) = 2-15 FPS | the relay FPS per frame size and quality |
| Can the delay be fixed automatically? | Yes - the auto-quality tuner lifted VGA from 0.4 to 2.9 FPS, and stepping to QVGA reached 6.5-17 FPS | the tuner keeps a step only when the measured FPS improves |
| How slow is DEEP on a live stream? | A fresh capture (142-244 ms) + grounding (632-780 ms) ≈ 1 AI frame/s | `timing_ms` of every live detection |
| Why were the objects wrong? | The camera was close, dark and blurred, and the detector only knows 105 classes | the same frame seen by both models (below) |

**The same frame, two models** (person on a bed, dim light, 640x480):

| Model | What it said |
|---|---|
| YOLO-World (FAST, default vocabulary) | `bottle 0.80` (**not in the picture**), `keyboard 0.28` (**not in the picture**) |
| Grounding DINO (DEEP) | `mobile phone 0.83`, `person 0.45`, `bed 0.40` ✅ |

That single comparison is why the live camera defaults to DEEP mode, and why the product ships an
explicit "what to detect" field: *"a person, a mobile phone, earphones"* beats a fixed vocabulary.

---

## 5. Security

| What | How it is stored |
|---|---|
| The device token | Fernet-encrypted at rest; the key is `SHA256("device-token:" + SECRET_KEY)` |
| The API key | `HMAC-SHA256(pepper, key)` with `pepper = HMAC-SHA256(SECRET_KEY, "uav-api-key")` - **a lost key cannot be recovered, only revoked or replaced**; the raw key is shown once |
| The password | PBKDF2-HMAC-SHA256, 200 000 rounds, a random salt per user |
| The session | HMAC-SHA256 signed, expiring (240 min), kept in `sessionStorage` (it dies with the tab) |
| The model providers' keys | Only in the backend environment variables; they never reach the browser |

`AuthGuard` sits in front of every `/api/v1` request: it resolves the token (key first, then
session), enforces the per-key rate limit (a sliding window, `429` with `Retry-After`), and with
`AUTH_REQUIRED=true` answers `401` to anything without a valid token - the login, the first-run
setup, the status endpoint and the health check stay public. An unknown or revoked key is always a
`401`, never "no key at all".

---

## 6. The problems that had to be solved

| Symptom | Root cause | Fix |
|---|---|---|
| "Nothing is detected" | The camera pointed at dark fabric, 20 cm away | DEEP mode + explicit phrases; the lens cannot focus closer than ~1 m; add light |
| "Most things are detected wrongly" | The 105-class default vocabulary on a blurred close-up | Grounding DINO as the default live model + the free-text prompt field |
| "The camera has a delay" | 15 KB frames on a busy Wi-Fi | The auto-quality tuner + measuring the real FPS |
| Every prompt took 2 s | Ultralytics' `set_classes()` rebuilds CLIP on the CPU | A custom CLIP embedding cache: 7-43 ms per prompt change |
| The tests died with "the paging file is too small" | Two backends + the models on 16 GB | Kill the dev backend before running the suite |
| The API answered 500 on SQLite | SQLite returns naive datetimes | Normalise to UTC before comparing |
| The model download restarted from zero | The default 10 s read timeout on a flaky link | `HF_HUB_DOWNLOAD_TIMEOUT=900` so it resumes |
| The middleware broke the responses | `send()` was not awaited in the pure-ASGI guard | `await send(...)` |
| `/vision/assistant` returned 500 | The state leaked the model object into the JSON | Only plain data leaves the API |

---

## 7. How to run it

```bash
# the quickest way (Windows): double-click start.bat
#   - the website opens as soon as it answers (about 6 s)
#   - the API answers in about 16 s, the AI models load in the background

# or by hand
cd backend
.venv/Scripts/python.exe -m alembic upgrade head
.venv/Scripts/python.exe -m uvicorn app.main:app --host 0.0.0.0 --port 8000
cd ../frontend && npm run build && npm run preview      # or: npm run dev (live reload)

# the whole stack with Docker
cp .env.example .env          # put a long random SECRET_KEY in it
docker compose up -d --build
docker compose run --rm backend python scripts/download_models.py
docker compose run --rm backend python scripts/download_deep_models.py
```

The camera must be on the same network as the PC; `BACKEND_URL` in `secrets.h` must be the PC's
current address (the phone hotspot changes it from time to time - a static IP on the adapter
solves it).

---

## 8. Tests

```bash
cd backend && .venv/Scripts/python.exe -m pytest tests -q      # 60 passed
```

| File | Tests | What they cover |
|---|---|---|
| `test_devices.py` | 23 | the real ESP32 simulator over HTTP: the registry, the relay, the WebSocket, the uploads, the history, the clear |
| `test_detection.py` | 9 | real YOLO-World on the GPU, the vocabulary, the bounding boxes |
| `test_deep.py` | 6 | real Grounding DINO + Florence-2: grounding, no invented objects, the caption, the OCR, the ZIP export |
| `test_assistant.py` | 7 | a fake OpenAI-compatible server end to end, the `503` without a provider, the half-downloaded model guard |
| `test_auth.py` | 10 | the setup, the sign-in, the keys, the rate limit, the revocation, `AUTH_REQUIRED` |
| `test_vocabulary.py` | 5 | the prompt parsing and the Arabic dictionary |

---

## 9. The limits, honestly

* The board still runs firmware **v2.0.0** - the button upload needs **v2.1.0** flashed
  (IO0 → RST → release IO0 → RST; the auto-reset does not work on this board).
* The local assistant (SmolVLM-500M) is **weak on a dark frame**: it may describe things that are
  not there. The API marks such answers as uncertain and refuses to repeat its own instructions,
  but for real use the 2.2B model or a hosted provider is the answer.
* The Docker build was never executed (no Docker on this machine).
* The ESP32-CAM lens cannot focus closer than about 1 m, and the "auto-reset" of the board does
  not work over USB.
* YOLO-World is AGPL-3.0 - a closed-source commercial use needs a licence.

## 10. What comes next

1. Flash v2.1.0 and check the button → the photo appears on the Photos page.
2. A static IP for the PC on the hotspot, so `BACKEND_URL` stops changing.
3. A better assistant: SmolVLM2-2.2B locally (or a hosted key in `backend/.env`).
4. Streaming the assistant's answer token by token, and the history's server-side filters.
5. Multi-user management, and HTTPS in front of the frontend.
