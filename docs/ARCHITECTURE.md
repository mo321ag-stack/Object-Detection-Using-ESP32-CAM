# Universal AI Vision — Architecture & Model Selection

## 1. System overview

```
 ┌────────────────────┐   MJPEG /stream (1 client)   ┌───────────────────────────────────────────┐
 │  ESP32-CAM         │ ───────────────────────────▶ │  FastAPI backend                          │
 │  AI Thinker        │   /capture  /status          │                                           │
 │  OV2640 + PSRAM    │ ◀─────────────────────────── │  ┌──────────────┐   ┌──────────────────┐  │
 │                    │   WebSocket /ws/device/{id}  │  │ Stream relay │──▶│ Frame sampler    │  │
 │  push button ──────┼──▶ heartbeat, remote capture │  │ (fan-out)    │   │ (latest frame,   │  │
 └────────────────────┘                              │  └──────┬───────┘   │  frame skipping) │  │
                                                     │         │           └────────┬─────────┘  │
                                                     │         │                    ▼            │
                                                     │         │           ┌──────────────────┐  │
                                                     │         │           │ Inference worker │  │
                                                     │         │           │ FAST  / DEEP     │  │
                                                     │         │           └────────┬─────────┘  │
                                                     │         │                    │            │
                                                     │   REST /api/v1/*      WebSocket results   │
                                                     │   PostgreSQL (SQLAlchemy + Alembic)       │
                                                     └─────────┼────────────────────┼────────────┘
                                                               ▼                    ▼
                                                     ┌───────────────────────────────────────────┐
                                                     │  React + TypeScript web app (Vite)        │
                                                     │  live view · detection · assistant · keys │
                                                     └───────────────────────────────────────────┘
```

### Key design decisions

| Decision | Reason |
|---|---|
| **The backend is the only client of the ESP32 `/stream`** and re-broadcasts it to browsers. | The ESP32 HTTP server handles one MJPEG client well; several browsers pulling it directly drop its FPS. Also, an HTTPS site cannot load an `http://` camera stream (mixed content), so production needs a relay anyway. On a LAN in development the browser may read the camera directly. |
| **Streaming and inference are separate pipelines.** | The relay forwards every frame. The sampler keeps only the *latest* frame and hands it to the inference worker when that worker is free. Slow inference never blocks the video; it only lowers the detection rate. |
| **"Latest frame wins" instead of a queue.** | A queue of frames makes results arrive later and later. Dropping stale frames keeps detections close to real time. |
| **Results are pushed over WebSocket.** | No polling; the UI draws boxes over the live view as results arrive. |
| **Two modes: FAST and DEEP.** | FAST runs one small detector continuously. DEEP runs heavier models on demand for one snapshot. |
| **Provider credentials live only in backend environment variables.** | The browser authenticates with the app's own hashed API keys / session; it never sees model-provider keys. |
| **Every performance number is measured.** | Latency is timed in the backend per stage (decode, preprocess, model, postprocess) and returned in the response; FPS is counted from frames actually received. Phase 1 uses sample values and marks them as such everywhere. |

## 2. Model selection

> Real measured numbers on this RTX 3050 are in section 3 below. Phase 5 (DEEP mode)
> is implemented; Grounding DINO + Florence-2 are loaded in the background after YOLO-World
> and reports real timings in every response. Licences must be re-checked at deploy time,
> because model licences change.

| Role | Model | Why | Hardware | Licence (check before commercial use) |
|---|---|---|---|---|
| **FAST mode — continuous open-vocabulary detection** | **YOLO-World** (S or M, via Ultralytics) | Designed for real-time open-vocabulary detection. The text prompts are encoded once and cached ("prompt-then-detect"), so each frame costs about the same as a normal YOLO pass. | GPU strongly recommended for real time. Runs on CPU at low resolution and low FPS. Can be exported to ONNX / TensorRT. | Ultralytics package: **AGPL-3.0** (an enterprise licence is needed for closed-source commercial use). |
| **DEEP mode — referring expressions** ("the red bottle", "the tool on the left") | **Grounding DINO** (Tiny/Base, via Hugging Face `transformers`) | Strongest of the four at matching free-form phrases to boxes. | GPU recommended; on CPU expect seconds per image. | Apache-2.0 |
| **DEEP mode — rare / long-tail objects** | **OWLv2** (via `transformers`) | Good for unusual objects and supports image-guided (one-shot) search. | GPU recommended. | Apache-2.0 |
| **Captioning, OCR, phrase grounding** | **Florence-2** (base 0.23B / large 0.77B) | One small model does captions, OCR, region description and grounding. Small enough for a consumer GPU; base runs on CPU. | CPU possible (slow); GPU fast. | MIT |
| **Assistant (questions, Arabic + English, reasoning)** | **Vision-language model**: either a hosted model (for example Claude via the Anthropic API) **or** a local open VLM (for example Qwen2.5-VL-7B) | Detectors give boxes but cannot explain, compare or answer "what is it used for". The VLM answers, and the detector results are passed into its prompt so its answer stays grounded. | Hosted: no GPU, needs internet and a key on the backend. Local 7B VLM: about 16 GB VRAM (less with 4-bit quantisation). | Depends on the model/provider chosen. |

### How the models are combined

- **FAST mode:** YOLO-World on sampled frames using the user's vocabulary (default: a broad everyday list; the user can type their own). Results go out over WebSocket.
- **DEEP mode, for one snapshot:**
  1. Florence-2 makes a detailed caption (and OCR if asked).
  2. Grounding DINO (or OWLv2 for unusual objects) finds boxes for the phrases in the user's request.
  3. The VLM gets the image, the caption and the boxes, and answers the question.
- **Arabic prompts:** the detectors only understand English text. Arabic object prompts are translated to English first (by the VLM, or a small built-in dictionary for common objects), and the answer is returned in Arabic.
- **Uncertainty:** detections below the confidence threshold are not reported as facts. If nothing passes the threshold, the API returns `status: "uncertain"` with the best low-confidence candidates, and the assistant is told to say it is unsure instead of guessing. The app does **not** claim it can recognise everything.

## 3. Performance plan (measured, not assumed)

- The ESP32 sends JPEG at a configurable size (QVGA → SVGA) and quality.
- The backend resizes frames to the model's input size (for example 640 px) before inference.
- Models are loaded once at startup and warmed up with a dummy frame. Prompt embeddings are cached.
- Inference runs in a worker so the event loop is never blocked (`asyncio` + thread/process pool; CUDA if available, with FP16).
- Adjustable inference interval and frame skipping (Settings page).
- Each response includes `timing_ms: {decode, preprocess, inference, postprocess, total}`. The browser adds round-trip time, so network latency = round trip − backend total.

### Measured on the RTX 3050 6GB Laptop (this PC, real models, real bus.jpg, `scripts/benchmark.py`, 30 runs median)

| Model | Device | imgsz | Infer p50 (ms) | Total p50 (ms) | FPS |
|---|---|---|---|---|---|
| YOLO-World v2-S | GPU FP16 | 320 | 12.6 | 16.2 | 62 |
| YOLO-World v2-S | GPU FP16 | 480 | 11.4 | 14.6 | 69 |
| YOLO-World v2-S | GPU FP16 | 640 | 12.0 | 15.8 | 63 |
| **YOLO-World v2-S** | CPU | 640 | 80.7 | 83.4 | 12 |
| YOLO-World v2-M | GPU FP16 | 640 | 15.1 | 19.1 | 52 |
| YOLO-World v2-M | CPU | 640 | 176.9 | **179.8** | 5.6 |

Decision: **`YOLO_WEIGHTS` stays `yolov8s-worldv2.pt`**. v2-M is 10–20% slower on the GPU and ~2× slower on the CPU, and on bus.jpg both detect the same (5 detections, 2 classes: bus + ≥2 persons). v2-S keeps the live detector fast on the phone hotspot.

DEEP mode (Grounding DINO tiny + Florence-2 base, RTX 3050):

| Stage | Measured (bus.jpg, median) |
|---|---|
| Grounding DINO (FP32, 24 phrases) | ~600–850 ms |
| OWLv2 (FP16, optional grounder) | ~184 ms warm, ~2.0 s on the very first call |
| OWLv2 model load (lazy, one time only) | ~1.6 s |
| Florence-2 caption (`<DETAILED_CAPTION>`) | ~550–600 ms |
| Florence-2 OCR (`<OCR>`) | ~500 ms |
| YOLO-World objects (used by `/describe`) | ~18 ms (re-uses the FAST engine) |

DEEP is intentionally slow — it runs on demand for one frame at a time. The fast engine keeps pushing live boxes meanwhile.

**OWLv2 (optional second grounder).** `POST /vision/detect` accepts `deep_grounder="owlv2"` beside `mode="deep"`.
It swaps Grounding DINO for OWLv2 (`google/owlv2-base-patch16`, Apache-2.0, 622 MB), which often finds rare
or unusual objects better. The weights are optional: `scripts/download_deep_models.py --owlv2` fetches them, the
first request that asks for OWLv2 loads it lazily (~1.6 s, once), and after that an image takes ~184 ms on this
GPU (measured through `POST /vision/detect`). Without the download the API answers 503 with a clear message instead of failing silently. OWLv2 scores are
lower than Grounding DINO's, so the raw cut is 0.05 and the user's confidence threshold still decides what is
"found" and what is only a candidate.

### Where the delay comes from (measured)

| Step | Measured on this PC (campus Wi-Fi, ESP32-CAM) |
|---|---|
| `/status` round trip to the camera | 98 - 809 ms (the Wi-Fi is congested and the numbers jump) |
| A fresh `/capture` (camera + network) | median 384 ms |
| The relay itself | 0 ms: it hands the newest frame straight to the browser, no queue |
| The DEEP live detection | fresh capture 142 ms + grounding 632 ms |

So the delay is the Wi-Fi and the frame size, not our code. One JPEG of 15 KB (VGA) over a busy
network is about 0.4-2 FPS; the same camera at QVGA (4.4 KB) reached 6.9-15 FPS in the best
window and 2-4 FPS in the bad ones.

**The auto-quality tuner** (`backend/app/services/quality_tuner.py`) turns this into an automatic
decision. It watches the measured relay frame rate and moves the camera along two ladders:

* JPEG quality 10 -> 30 (a higher number means a smaller, blurrier file),
* frame size svga -> vga -> qvga.

Every step is judged against the average frame rate of the last seconds and is only kept when it
really helped (measured: VGA quality 12 -> 30 lifted the stream from 0.4 to 2.9 FPS, and stepping
the frame size down to QVGA lifted it to 6.5-8 FPS). When a step does not help, the camera setting
is restored and the next ladder is tried; when nothing helps, the camera is reported as
`network_limited` and the picture is left alone - the tuner never destroys the picture chasing a
frame rate the Wi-Fi cannot deliver. `POST /device/{id}/auto-quality` turns it on and sets the
target; a manual JPEG quality change switches it off for that camera.

The trade-off the user has to choose is real and it is in the picture, not in the code:

| Setting | Stream | Detection quality (DEEP) |
|---|---|---|
| VGA 640x480 | 0.4 - 2 FPS | `mobile phone 0.83`, `person 0.45`, `bed 0.40` |
| QVGA 320x240 | 2 - 15 FPS | `mobile phone 0.28`, `person 0.27` - the object is there but the score is low |

For sharp pictures the camera has to be VGA and the stream is slow; for a fast stream it has to be
QVGA and the scores drop. The ESP32-CAM lens also cannot focus closer than about 1 m, so a camera
20 cm from its subject gives a soft picture that no model can fix.

### Running it with Docker (Phase 9)

```
copy .env.example .env      # put a long random SECRET_KEY in it
docker compose up -d --build

docker compose run --rm backend python scripts/download_models.py
docker compose run --rm backend python scripts/download_deep_models.py
docker compose run --rm backend python scripts/download_deep_models.py --assistant
```

* `frontend/Dockerfile` builds the React app and serves it with nginx, which also proxies
  `/api`, `/media` and `/ws` to the backend, so the browser talks to one origin.
* `backend/Dockerfile` installs PyTorch (the CPU build by default, `--build-arg
  TORCH_INDEX_URL=https://download.pytorch.org/whl/cu126` for an NVIDIA GPU) and the model
  code. The models are **not** in the image: they live in the `models` volume.
* The backend waits for PostgreSQL, runs `alembic upgrade head` and then serves the API on
  port 8000 (the firmware and the scripts use it directly).
* HTTPS: put Caddy or nginx + certbot in front of the `frontend` service. The ESP32 firmware
  accepts an `https://` `BACKEND_URL` with the CA certificate in `secrets.h`.

### Authentication and API keys (Phase 7)

Two ways in, and nothing secret is stored in a readable form:

| Who | How | What is stored |
|---|---|---|
| The dashboard | email + password -> a session token | the password as a **PBKDF2-SHA256** hash (200k rounds, a random salt) |
| A script or another app | `Authorization: Bearer uav_...` | the key as an **HMAC-SHA256** hash, peppered with `SECRET_KEY` |

```
password_hash = pbkdf2_sha256$<rounds>$<salt>$<hash>
key_hash      = HMAC-SHA256(pepper, key)     pepper = HMAC-SHA256(SECRET_KEY, "uav-api-key")
```

The session token is `base64(payload).signature`, signed with HMAC-SHA256 and expiring after
`SESSION_TTL_MIN` minutes; the browser keeps it in `sessionStorage`, so it dies with the tab.
The raw API key is shown **once**, when it is created or regenerated - after that only its
prefix (`uav_aBcD...`) exists, which is what the UI shows.

`AuthGuard` is a middleware in front of every `/api/v1` request:

* it resolves the token (key first, then session) and puts the result in the request scope,
* it enforces the rate limit of that key (a sliding window in memory); the answer is `429` with
  a `Retry-After` header,
* with `AUTH_REQUIRED=true` a request without a valid token gets `401` (the login, the first-run
  setup, the status endpoint and the health check stay public),
* a key that is unknown or revoked is always a `401`, never "no key at all".

The default is `AUTH_REQUIRED=false`: on a home network the dashboard keeps working, but the API
keys page asks for a login. Every request is recorded in `api_usage` together with the key it
used, so the usage chart and "requests today" per key are real numbers.

### The vision assistant (Phase 6)

`POST /vision/ask` answers a question about one frame. The order matters:

1. **The frame.** From `image_base64` or from the camera (`device_id`): the backend captures a
   fresh JPEG, it never reuses an old frame.
2. **The grounding.** YOLO-World lists the everyday objects (with the confidence) and Florence-2
   describes the scene and reads the text. This part is the evidence the model gets.
3. **The answer.** A vision-capable model receives the frame (when the provider supports images)
   plus the detector's findings and the caption, and it is told to say *"not sure"* instead of
   inventing objects.

Two providers:

| Provider | Needs | Good for |
|---|---|---|
| hosted (`ASSISTANT_API_KEY`) | a key in `backend/.env` | the best answers (Gemini / Groq / OpenAI / any OpenAI-compatible endpoint) |
| local (`download_deep_models.py --assistant`) | a 0.5-5 GB download | no key and nothing leaves the machine, but slower and weaker |

Measured on the RTX 3050 with `HuggingFaceTB/SmolVLM-500M-Instruct`: the model loads in about 2.5 s
and answers in **1.6 - 5 s** per question (the frame, the detector and the caption are included).
That small model is honest about a clear picture but it starts inventing things on a dark frame
("a man in a police uniform" on a nearly black picture), so the API marks the answer as
*uncertain* whenever the detector found nothing, and a reply that merely repeats the instructions
is replaced by "I cannot read this frame reliably".

The key never reaches the browser: the frontend only talks to the backend. When no provider is
available the API answers **503** with the reason and the page shows it - the assistant never makes
something up. The local model is only loaded when its files are complete (the assistant never
starts a download and never loads half a model). `GET /vision/assistant` reports which provider is configured (without the key).

`uncertain` is true whenever the detector found nothing or the detector could not run, and the UI
shows the answer with an *uncertain* badge, so a guess is never presented as a fact.

### Live detection: which model runs on the stream

The live detector can use either model, and the Live Camera page has a switch for it.
Measured on the real camera (a person sitting on a bed, dim light, 640x480):

| Live model | Inference | What it reported |
|---|---|---|
| FAST - YOLO-World (everyday vocabulary, 105 classes) | 13.6 - 17.2 ms | `bottle 0.80`, `keyboard 0.28` - neither was in the frame, and the person and the bed were missed |
| DEEP - Grounding DINO (free-text phrases) | 547 - 703 ms | `mobile phone 0.83`, `person 0.45`, `bed 0.40`, `earphone 0.31` - all of them really were there |

The camera sends only 0.7-3 frames per second on a Wi-Fi room or a phone hotspot, so the
slower model still keeps up with the stream (about 1 AI frame per second). DEEP is therefore
the default for the live view (`LIVE_DEFAULT_MODE = "deep"` in `app/services/live_detection.py`);
set it to "fast" to prefer the lowest latency.

**Why YOLO-World misfires here:** it was trained on whole scenes and it has to choose one of
105 everyday names, so on a blurred close-up it picks the closest text prior ("car", "airplane").
Grounding DINO reads the phrase, so it can say "a pair of earphones". Two things matter more than
the model: the camera setting (**640x480**, `jpeg_quality` 12 was measured at 26 KB per frame and
is sharp enough; 320x240 produced a visibly blurred frame and junk labels) and the distance
(the ESP32-CAM lens cannot focus closer than about 1 m, so a camera 20 cm from the subject gives
a soft image no model can fix).

### Camera-stream bottleneck

On the phone hotspot (WE_F9D906 not reachable) the ESP32 delivers a few frames per second at QVGA, so the AI is idle waiting for the next frame; the GPU itself is never the bottleneck in this project.

## 3b. The camera and the stream: what broke and why

* **One frame buffer.** The ESP32-CAM was configured with `fb_count = 1`. While the MJPEG stream
  is open the buffer belongs to the stream, so a `/capture` (the DEEP live detection needs a fresh
  frame) waited for a free buffer and finally timed out - the site showed "camera offline" and no
  AI boxes while the picture itself was fine. The firmware now uses **two** buffers (v2.3.0), and
  the backend additionally releases the camera for the duration of a capture
  (`StreamRelay.suspend()` / `resume()`: the upstream connection is closed, the camera frees its
  buffer, the capture runs, the relay reconnects). The browser keeps the last frame, so nothing
  looks broken.
* **A stuck stream after a backend restart.** The camera can end up holding the buffer for a dead
  session; it then accepts the connection but never sends a frame. Firmware v2.3.0 adds a
  token-protected `GET /reboot`, and the relay reboots the camera by itself after three failed
  attempts. Until v2.3.0 is flashed the only cure is to unplug the camera.
* **The PC moves, the camera moves.** The address of the PC is compiled into the firmware
  (`BACKEND_URL`). `scripts/set-backend-url.py` rewrites it with the address the PC has right
  now and can compile the firmware in the same step; firmware v2.3.0 removes the need for it
  (the camera finds the backend over UDP). The camera's own address never has to be edited:
  the backend looks for it (`services/camera_scan.py`).
* **The camera can be found without a flash.** The phone hotspot hands out a new subnet every
  time it restarts (10.73.195.x -> 172.23.116.x -> 10.105.137.x on 30 Nov), so the saved address
  of the camera goes stale and the device shows "offline". The backend now looks for the camera
  by itself: when a device has been offline for 8 seconds, `services/camera_scan.py` asks every
  host of the local /24 for `/status` **with the device token**, and the camera that answers with
  the right `device_id` is the real one - its address is then saved in the database and used from
  then on. No firmware change, no manual step.
* **The IP keeps changing.** A phone hotspot gives a new subnet every time it restarts, which
  breaks the hard-coded `BACKEND_URL`. Firmware v2.3.0 finds the backend on its own: it
  broadcasts `UAV_DISCOVER?` on UDP 8001 and the backend (`services/discovery.py`) answers with
  its address. The camera also refreshes the address every 30 s, so it survives a network change
  without a reflash.

## 4. Phases

| Phase | Deliverable | Status |
|---|---|---|
| 1 | React dashboard, all pages, Arabic RTL / English LTR, responsive, sample data behind a service layer | **Done** |
| 2 | ESP32 firmware upgrade (`/stream`, `/capture`, `/status`, heartbeat), live MJPEG in the browser | **Done**, tested on the real board |
| 3 | FastAPI backend, PostgreSQL, Alembic, device WebSocket, stream relay | **Done.** 22 integration tests pass on SQLite and PostgreSQL 18, using the simulator. The Devices page can rename a device, move it to another IP[:port] and rotate its token (`PATCH /device/{id}`). |
| 4 | FAST mode (YOLO-World) + benchmark script | **Done.** Real detection on the GPU is covered by the test suite (60 tests in total now), and it runs live on the real camera |
| 4c | Auto-quality tuner (keep the stream responsive on slow Wi-Fi) | **Done.** The backend watches the measured relay FPS and steps the camera's JPEG quality (and, if needed, the frame size), keeping every step only when it really helps. Measured: VGA 0.4 -> 2.9 FPS, then QVGA -> 6.5-8 FPS. The Live Camera page shows the tuner, the target FPS, the camera round trip and the real frame age. |
| 4b | Live detection with Grounding DINO (DEEP) | **Done.** `POST /vision/live/{id}` accepts `mode="deep"`; the Live Camera page can switch between the two models. Measured on the real camera: YOLO-World named a "bottle" that was not there, Grounding DINO found the phone (0.83), the person (0.45) and the bed (0.40). |
| 5 | Open-vocabulary DEEP mode (Grounding DINO + Florence-2 caption / OCR) | **Done.** Grounding DINO tiny (FP32, Apache-2.0) + Florence-2 base (FP16 on GPU, MIT) load in the background after YOLO-World. `POST /vision/detect?mode=deep` returns boxes for free-text phrases ("the red bottle on the left") plus a scene caption; `POST /vision/describe` adds OCR and a YOLO-World everyday-vocabulary object list. OWLv2 is available as an optional second grounder (`deep_grounder="owlv2"`), loaded lazily on first use. 6 DEEP tests pass on the real models. |
| 6 | AI Vision Assistant (VLM) | **Done.** `POST /vision/ask` grounds the frame first (the detector's findings + the Florence-2 caption/OCR) and then a vision model answers in Arabic or English, on a hosted OpenAI-compatible provider (the key stays in `backend/.env`) or on a local VLM. Without a provider it answers 503 - it never invents an answer - and the answer is marked *uncertain* whenever the detector found nothing. |
| 7 | API keys (hashed), authentication, rate limiting | **Done.** The dashboard signs in with an email and a password (PBKDF2 hash) and gets a signed, expiring session token. API keys (`uav_...`) are stored as HMAC-SHA256 hashes with a pepper derived from `SECRET_KEY`, so a lost key cannot be recovered - only revoked or replaced. Every key has its own rate limit, and `AUTH_REQUIRED=true` locks the whole API behind a session or a key. |
| 8 | Detection history, monitoring, performance tuning | **Done.** The Detection History table shows a thumbnail of every stored photo and the detail dialog shows the real image. The history can be cleared, and a background job deletes the records (and their photos) older than `HISTORY_RETENTION_DAYS` (30 by default), because the media folder is what grows. Every request is recorded in `api_usage` with the key it used, so the usage chart and the request monitor are real. |
| 9 | Docker, HTTPS, production configuration | **Done (Docker).** `docker-compose.yml` runs PostgreSQL, the backend and the frontend (nginx) with the models and the photos in volumes. The API is published on 8000 for the firmware, the dashboard on 8080. HTTPS is a reverse proxy (Caddy or nginx + certbot) in front of the frontend; the firmware already supports an https `BACKEND_URL` with a CA certificate. The Docker build could not be tested on this machine (no Docker installed). |
