# Handoff prompt: Universal AI Vision (copy everything below into a new session)

---

You are continuing an existing project called **Universal AI Vision**: a web app for an **ESP32-CAM AI Thinker** with live streaming, open-vocabulary AI detection, a vision assistant that answers in Arabic and English, and hashed API keys with rate limiting. The user writes in **Egyptian Arabic**; answer them in Egyptian Arabic, keep code/docs in English.

**Project folder:** `D:\كل المواد\micro\opj\universal-ai-vision` (Windows 11, Git Bash + PowerShell).
The path contains Arabic characters, so the ESP32 toolchain must compile a copy in an ASCII temp folder.
Read `README.md`, `docs/ARCHITECTURE.md`, `backend/README.md` and `esp32/README.md` first - they are up to date.

## Ground rules the user agreed to
- Build in phases. Test each phase for real (no pseudocode, no untested claims).
- **Never show fake numbers.** Every FPS/latency is measured. Sample data is always labelled "Sample data".
- AI must report uncertainty instead of inventing objects.
- Model-provider keys stay in backend env vars; device tokens are stored encrypted (Fernet, key from `SECRET_KEY`); API keys are stored as hashes only.
- Downloads go over the user's **phone hotspot (MO)** sometimes. Ask before multi-GB downloads (mobile data).
- Don't print secrets: the Wi-Fi password and `DEVICE_TOKEN` are in `esp32/esp32_cam_firmware/secrets.h` and `esp32/esp32_cam_ready/esp32_cam_ready.ino` (both gitignored); `SECRET_KEY` is in `backend/.env`.

## Hardware / environment
- PC: Ryzen 7 8845HS, 16 GB RAM, **NVIDIA RTX 3050 6GB Laptop** (driver CUDA 12.7), Python **3.14.2**, Node 24.
- Backend venv: `backend\.venv`. FastAPI 0.165, SQLAlchemy 2.1, Alembic, asyncpg, **torch 2.14.1+cu126**, **ultralytics 8.4.219**, CLIP (ultralytics fork), **transformers 5.24.1** (native Florence2 / GroundingDino / Owlv2).
- Arduino: IDE installed. CLI at `C:\Users\mo321\AppData\Local\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe`. Core esp32 **3.3.12**, FQBN `esp32:esp32:esp32cam`, camera USB adapter CH340 on **COM5**. Auto-reset does **not** work: the user must hold IO0, tap RST, release IO0, then press RST after flashing.
- PostgreSQL 18 runs locally (the password is not known to the agent; the user must set it). The dev DB is SQLite `backend/uav.db`.
- Networks: **MO** = the phone hotspot the camera and the PC share. **The subnet changes every time the hotspot restarts** (it was `10.73.195.x`, on 30 Nov it became `172.23.116.x`: camera `192.168.8.198`, PC `192.168.8.224`). Firmware v2.3.0 solves this with the UDP discovery (`services/discovery.py` answers `UAV_DISCOVER?` on port 8001 with its own address); until it is flashed, update the device in the app (`PATCH /api/v1/device/cam-01` with the new `base_url`) and `BACKEND_URL` in `secrets.h`. **The backend finds the camera by itself** (`services/camera_scan.py`): after 8 s offline it scans the local /24 for a host that answers `/status` with the device token, saves the address and follows the camera whenever the hotspot gives it a new one - no manual 
- `python scripts/set-backend-url.py` rewrites the firmware's `BACKEND_URL` with the PC's current address (`--compile` builds the firmware too). The backend finds the camera by itself; only the camera->backend direction needs this script (until firmware v2.3.0 is flashed).editing, no flash.

## What is DONE (phases 1-9 implemented, 60 tests pass)
1. **Frontend** (`frontend/`, React 19 + TS + Vite 7 + Tailwind 4 + React Query + axios + recharts + lucide):
   - Pages: Dashboard, Live Camera, AI Vision Assistant, Object Detection, Photos, Detection History, API Keys, Devices, Settings.
   - Arabic RTL / English LTR, responsive, `AppContext` with settings + `t(key, params)` interpolation.
   - `services/api.ts` has a `LIVE` flag per feature; `VITE_USE_MOCK=false` means everything is real now (system, devices, history, detect, assistant, keys).
   - Live Camera: MJPEG through `fetch()` (`components/MjpegPlayer.tsx`); the AI boxes arrive over the WebSocket; a Fast/Deep model switch; an **Auto quality** card.
   - Detection History: thumbnails (`/media/{image_ref}`) + the real image in the detail dialog + a CSV export + a "clear the history" button.
   - API Keys: real login (session token in `sessionStorage`) + real key management.
2. **Firmware** (`esp32/`): `esp32_cam_ready/esp32_cam_ready.ino` is **v2.3.0**, single file, inline settings, and **compiles cleanly** (1 171 521 bytes flash = 37%, 61 240 bytes RAM = 18%). v2.3.0 adds: `fb_count = 2` (a capture works while the stream runs), the **UDP discovery** (no more `BACKEND_URL` headaches), and `GET /reboot` (the backend reboots a stuck camera by itself). `BACKEND_URL` = `http://192.168.8.224:8000` (the PC's current IP, a fallback only). Port 80 `/ /status /capture /control /detect`, port 81 `/stream`, token via `?token=` or `X-Device-Token`, heartbeat to the backend, button (GPIO13) uploads a photo to `/api/v1/device/upload`. **The board still runs v2.0.0 - flashing is the user's job.**
3. **Backend** (`backend/`, FastAPI + SQLAlchemy async + Alembic):
   - Migrations `0001` (users, api_keys, devices, device_status, detection_records, detections, api_usage) and `0002` (users.is_admin).
   - `services/device_manager.py`: polls `/status`, one **stream relay** (latest frame wins) fanned out to many viewers, heartbeat + command queue, WebSocket `/ws/device/{id}`.
   - `inference/engine.py`: **YOLO-World v2-S** on the GPU (FP16). Keeps one CLIP on the GPU plus a per-word embedding cache (Ultralytics' `set_classes()` would rebuild CLIP on the CPU every call, ~2 s). A prompt change now costs 7-43 ms.
   - `inference/deep.py`: **Grounding DINO tiny** (grounding free-text phrases), **Florence-2 base** (caption + OCR), **OWLv2 base** as an optional second grounder (lazy, `deep_grounder="owlv2"`, box threshold 0.05).
   - `inference/assistant.py` (Phase 6): the vision assistant. Hosted provider (any OpenAI-compatible endpoint) or a local VLM; the frame is grounded first (the detector's findings + the Florence-2 caption/OCR) and the model is told to say "not sure" instead of inventing objects. **Without a provider it answers 503 - it never invents an answer.**
   - `services/quality_tuner.py` (Phase 4c): the **auto-quality tuner** - it measures the relay FPS and steps the camera's JPEG quality (10..30) and, if needed, the frame size (svga/vga/qvga). Every step is only kept when it measurably helped; a manual quality change switches it off.
   - `services/live_detection.py`: live detection, FAST or DEEP; in DEEP it takes a **fresh** capture instead of reusing an old frame.
   - `services/retention.py` (Phase 8): deletes the detection records and their photos older than `HISTORY_RETENTION_DAYS` (30).
   - `security/passwords.py`, `security/sessions.py`, `services/api_keys.py`, `services/auth_guard.py` (Phase 7): PBKDF2 passwords, signed expiring session tokens, API keys stored as `HMAC-SHA256(pepper, key)` with `pepper = HMAC-SHA256(SECRET_KEY, "uav-api-key")`, a sliding-window rate limit per key, and a middleware that resolves the token for every `/api/v1` request.
   - `services/usage.py`: every request is recorded in `api_usage` with the key it used.
4. **Tools / infra:** `tools/esp32_simulator.py` (the firmware's API for tests), `start.bat`, `backend/scripts/download_models.py`, `download_deep_models.py` (`--owlv2`, `--assistant`), `backend/scripts/benchmark.py`, and Docker files: `docker-compose.yml` (+ `.env.example`, `.dockerignore`), `backend/Dockerfile`, `frontend/Dockerfile`, `frontend/nginx.conf`.

## Measured numbers (do not change these without re-measuring)
| Thing | Measured |
|---|---|
| YOLO-World v2-S FP16 @640 | 14.6-15.8 ms (63-69 FPS) on the RTX 3050; 83 ms on the CPU |
| YOLO-World v2-M | 10-20% slower on the GPU, ~2x slower on the CPU, same quality on bus.jpg -> **v2-S stays** |
| Grounding DINO (DEEP) | ~600-850 ms per frame |
| Florence-2 caption / OCR | ~550-600 ms / ~500 ms |
| OWLv2 | 1.6 s to load, ~184 ms warm, ~2.0 s the first call |
| Camera `/capture` round trip | 144-1448 ms, median 384 ms on the campus/hotspot Wi-Fi |
| Stream, VGA 640x480 | 0.4-2 FPS, **15 KB** per JPEG |
| Stream, QVGA 320x240 | 2-15 FPS, **4.4 KB** per JPEG |
| Camera round trip | 98-809 ms (the Wi-Fi jumps) |

## What is NOT finished - do this next, in this order
1. **Flash firmware v2.3.0** (the user's job: IO0 -> RST -> release IO0 -> RST). It fixes the capture-vs-stream conflict, the changing IP and the stuck camera. After `BACKEND_URL` is set to the PC's current IP, the button should print `Saved on the PC. Objects: ...` in the Serial Monitor and the photo must appear on the Photos page. `Backend upload failed: -1` means the Windows Firewall blocks port 8000.
2. **Static IP for the PC on the hotspot** so `BACKEND_URL` stops changing (the user can set it once in the adapter settings).
3. Optional: a hosted assistant (`ASSISTANT_API_KEY` in `backend/.env`; Gemini's OpenAI-compatible endpoint is pre-filled) for good Arabic answers.
4. Optional polish: server-side history filters, streamed assistant answers, OWLv2 in live mode.

## Done in the last session
- The local assistant `HuggingFaceTB/SmolVLM-500M-Instruct` is fully downloaded (1015 MB) and set in `backend/.env` (`ASSISTANT_LOCAL_MODEL`).
- **Fix:** `AI_DEVICE=auto` was treated as the CPU by the assistant, so it ran in FP32 on the CPU. It now uses the GPU in FP16. Measured on bus.jpg: about **1.6-1.8 s** per English answer (it was 16-18 s).
- **Fix:** a race between the DEEP and assistant threads on transformers' lazy imports ("cannot import name 'AutoProcessor'"). The classes are now preloaded in `main.py` (`_preload_transformers`), and a failed load is retried instead of being remembered forever.
- **Fix:** `provider_status().local_ready` is only true when the weights are complete (not while downloading).
- The 500M model is weak in Arabic. When its Arabic answer is not useful, the backend answers in Arabic from the detector's results only and marks it `uncertain`.
- **Settings page:** a "Backend & AI status" card (`components/SystemStatusCard.tsx`) shows the backend, the YOLO/DEEP/OWLv2/assistant states, and the camera's resolution, JPEG quality and auto-quality controls.

## Tests (60 pass, all real)
```
cd backend
.venv\Scripts\python -m pytest tests -q
```
`test_devices.py` (23, the simulator over real HTTP) - `test_auth.py` (10, login/keys/rate limit/401) - `test_detection.py` (9, real YOLO-World on the GPU) - `test_assistant.py` (7, a fake OpenAI-compatible server end to end + the 503 without a provider) - `test_deep.py` (6, real Grounding DINO + Florence-2) - `test_vocabulary.py` (5).
**Kill the dev backend before running the suite** - two backends + the models exhaust the 16 GB page file on Windows ("The paging file is too small for this operation to complete").

## Known gotchas
- The user complained "most things are detected wrong". Two causes: (a) the camera pointed at dark fabric / too close (the ESP32 lens cannot focus closer than about 1 m) and (b) the default 105-class vocabulary. The DEEP mode with an explicit prompt (`a person, a mobile phone, earphones`) is far more accurate on a blurred close-up (measured: `mobile phone 0.83`, `person 0.45`, `bed 0.40` vs YOLO-World's invented `bottle 0.80`).
- The delay is the Wi-Fi and the JPEG size, not the code: the relay adds 0 ms. QVGA at 4.4 KB gives 10-17 FPS, VGA at 15 KB gives 0.4-2 FPS.
- React effects must not return a value (Chromium's `scrollIntoView` returns a Promise).
- pydantic-settings list env vars need `Annotated[list[str], NoDecode]`.
- In FastAPI 0.165 `route.path` is relative to the router prefix; the usage log adds `/api/v1`.
- SQLite returns naive datetimes: comparing them with `datetime.now(UTC)` raises "can't subtract offset-naive and offset-aware datetimes".
- The `write`/`edit` tools cannot reach `D:` paths: apply the changes with a Python patch script copied into the project and run it with `backend\.venv\Scripts\python.exe`.
- Ultralytics/YOLO-World is AGPL-3.0 - warn the user about closed-source commercial use.
