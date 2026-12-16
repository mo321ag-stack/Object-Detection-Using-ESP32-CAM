# Universal AI Vision

A web app for the **ESP32-CAM AI Thinker**: live MJPEG streaming, fast open-vocabulary object
detection, scene understanding, an AI vision assistant in Arabic and English, and private API key management.

- Architecture and model selection: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- Current state: **Phases 1–9 complete.** Backend: [backend/README.md](backend/README.md).
  Firmware: [esp32/README.md](esp32/README.md).
  Architecture + measured model numbers: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

  The dashboard runs against the real backend (`VITE_USE_MOCK=false`): Dashboard, Devices,
  Detection History, Photos, the Live Camera MJPEG and WebSocket boxes. Object Detection
  The live camera can run the FAST detector (YOLO-World) or the DEEP one (Grounding DINO); the
  Live Camera page switches between them, and DEEP is the default because it names the real
  objects on a blurred close-up where YOLO-World guessed wrong. The detection also uses real
  YOLO-World (FAST) and Grounding DINO + Florence-2 (DEEP); OWLv2 is available as an
  optional second grounder for rare objects (`deep_grounder="owlv2"`). The AI Vision Assistant
  asks a vision model about the frame (Arabic or English) after the detector grounds it; it needs
  a provider key in `backend/.env` (or the local model, measured at 1.6-5 s per answer on the GPU)
  and never invents an answer. The API keys
  are real: the dashboard signs in, the keys are stored as hashes and each one has its own rate
  limit. The history keeps its own photos tidy (an automatic retention), and `docker compose up
  -d --build` runs the whole stack (PostgreSQL + the API + nginx). 59 tests pass on the real
  models.

## Repository layout

```
universal-ai-vision/
├── frontend/            React + TypeScript + Vite + Tailwind  (Phase 1 ✔)
│   └── src/
│       ├── components/  UI kit, DetectionOverlay, DemoFeed
│       ├── context/     AppContext: settings, language, RTL/LTR, formatting
│       ├── hooks/       React Query hooks (queries.ts)
│       ├── i18n/        en.ts, ar.ts
│       ├── layouts/     AppLayout: sidebar, top bar, mobile drawer
│       ├── pages/       the 8 pages
│       ├── services/    api.ts (axios ↔ mock switch), mockApi.ts, demoScene.ts
│       └── types/       shared types, matching the backend JSON
├── backend/             FastAPI + SQLAlchemy + Alembic  (Phase 3 ✔)
├── esp32/               ESP32-CAM firmware v2  (Phase 2 ✔)
├── tools/               esp32_simulator.py: the same API as the firmware, for testing without hardware
└── docs/ARCHITECTURE.md
```

## Phase 1 — run the dashboard

Requirements: Node.js 20 or newer.

```bash
cd frontend
cp .env.example .env      # VITE_USE_MOCK=true -> sample data, no backend needed
npm install
npm run dev               # http://localhost:5173 (also on your LAN IP, so phones/tablets can open it)
```

Production build: `npm run build` (type-checks, then builds into `frontend/dist/`).

### What works in Phase 1

| Page | Works now |
|---|---|
| Dashboard | Status cards, live preview, latency chart, recent detections, API usage, top labels |
| Live Camera | Start/stop, fullscreen, snapshot download, QVGA/VGA/SVGA presets, **measured** FPS, connection indicator, reconnection with back-off (with a "simulate network drop" button) |
| Object Detection | Free-text prompts (English and Arabic), Fast/Deep mode, confidence threshold, bounding boxes, *uncertain* and *no match* results |
| AI Vision Assistant | Chat, suggested questions, identified objects with confidence, click an object to highlight its box, processing time, uncertainty tag |
| Detection History | Search, filter by mode and device, paging, details dialog with boxes, CSV export |
| API Keys | Generate (full key shown once), revoke, regenerate, edit rate limit, usage chart, request monitor showing errors and 429s |
| Devices | Health cards (RSSI, heap, PSRAM, uptime, firmware, heartbeat), add device with IP validation, remote capture |
| Settings | Language, camera URL, API URL, default mode, inference interval, frame skip, threshold, stream quality, GPU notes |

All pages are responsive (tested at 375 px with no horizontal scrolling) and support **Arabic RTL** and **English LTR**.

### What is sample data

While `VITE_USE_MOCK=true`, a yellow banner is shown on every page, and every number from the
mock backend has a **Sample data** badge. These numbers are not measurements:
latency, detections, confidences, devices, keys and usage.

The camera feed is a scene drawn in the browser, so boxes and snapshots can be shown without
hardware. Its **FPS readout is real**: it counts the frames that were actually drawn.
The mock assistant only understands a few kinds of question. It says so instead of guessing.

### Switching to the real backend (from Phase 3)

Set `VITE_USE_MOCK=false`. All pages call `services/api.ts`. That file sends requests through
axios to `/api/v1/*`, and the Vite dev server forwards them to `http://localhost:8000`.
No page needs to change.

## API endpoints

The ones from the specification:

| Method | Path |
|---|---|
| POST | `/api/v1/auth/generate-key` |
| POST | `/api/v1/vision/detect` |
| POST | `/api/v1/vision/ask` |
| POST | `/api/v1/vision/describe` |
| GET | `/api/v1/vision/history` |
| GET | `/api/v1/device/status` |
| GET | `/api/v1/system/health` |
| GET | `/api/v1/system/usage` |
| WS | `/ws/device/{device_id}` |

The dashboard also needs these extra endpoints. They will be added in Phase 3/7:

| Method | Path |
|---|---|
| GET | `/api/v1/system/overview` |
| GET | `/api/v1/system/events` |
| GET | `/api/v1/auth/keys` |
| POST | `/api/v1/auth/keys/{id}/revoke` |
| POST | `/api/v1/auth/keys/{id}/regenerate` |
| PATCH | `/api/v1/auth/keys/{id}` |
| POST | `/api/v1/device` |
| POST | `/api/v1/device/{id}/capture` |
| PATCH | `/api/v1/device/{id}` |

## Phase 2: live camera

Flash the firmware (see [esp32/README.md](esp32/README.md)). Then in **Settings**, enter the camera URL and device token,
and press **Test connection**.

The Live Camera page reads the MJPEG stream with `fetch()`. This lets it show:

- the real FPS (frames actually received)
- the real resolution
- snapshots taken from the latest frame
- automatic reconnection with back-off (1 s → 15 s) after errors or a 5-second stall
- a live device-status panel (RSSI, heap, PSRAM, uptime, FPS measured on the device, network round-trip time)

The quality buttons change the camera's resolution through `/control`.

With no camera URL set, the demo feed is used. The sample AI boxes are only drawn on the demo feed, never on a real camera.
