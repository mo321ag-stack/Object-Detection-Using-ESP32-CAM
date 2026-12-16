<div align="center">

# Universal AI Vision

### Open-vocabulary AI vision for the ESP32-CAM

**Live streaming · Detect anything you can describe · Ask questions in Arabic or English**

![ESP32](https://img.shields.io/badge/ESP32--CAM-AI%20Thinker-E7352C?logo=espressif&logoColor=white)
![FastAPI](https://img.shields.io/badge/FastAPI-backend-009688?logo=fastapi&logoColor=white)
![React](https://img.shields.io/badge/React-19-61DAFB?logo=react&logoColor=black)
![TypeScript](https://img.shields.io/badge/TypeScript-Vite-3178C6?logo=typescript&logoColor=white)
![PostgreSQL](https://img.shields.io/badge/PostgreSQL-18%20%7C%20SQLite-4169E1?logo=postgresql&logoColor=white)
![CUDA](https://img.shields.io/badge/CUDA-RTX%203050%206GB-76B900?logo=nvidia&logoColor=white)
![Tests](https://img.shields.io/badge/tests-60%20automated-success)

[Quick Start](#quick-start) · [Architecture](#architecture) · [Performance](#measured-performance) · [API](#api) · [Troubleshooting](#troubleshooting)

</div>

---

## Table of Contents

- [Overview](#overview)
- [Features](#features)
- [Architecture](#architecture)
- [Measured Performance](#measured-performance)
- [Quick Start](#quick-start)
- [Configuration](#configuration)
- [Firmware Endpoints](#firmware-endpoints)
- [API](#api)
- [Security](#security)
- [Testing](#testing)
- [Tech Stack](#tech-stack)
- [Project Structure](#project-structure)
- [Troubleshooting](#troubleshooting)
- [Known Limitations](#known-limitations)
- [Roadmap](#roadmap)
- [References](#references)

## Overview

An ESP32-CAM can take pictures, but it cannot understand them: 240 MHz, 4 MB of PSRAM and no neural accelerator.

**Universal AI Vision** splits the job. The camera only captures and streams JPEG frames. A PC with a consumer GPU runs modern vision models, and a web dashboard shows the result. You are not limited to a fixed class list: type *"red bottle"* or *"mobile phone"*, in English or Arabic.

Two rules guided every phase of the project:

> **Every speed figure is measured, never estimated.**
> **When the AI is not sure, it says so instead of inventing an object.**

## Features

| Feature | Description |
|---|---|
| **Live camera** | MJPEG stream with real FPS, snapshots, fullscreen, auto quality and auto reconnect |
| **FAST mode** | Continuous open-vocabulary detection with YOLO-World (about 15 ms per image on GPU) |
| **DEEP mode** (default) | Grounding DINO for free-text phrases, Florence-2 for captions and OCR, optional OWLv2 |
| **Vision assistant** | Grounded answers from a hosted OpenAI-compatible model or local SmolVLM-500M |
| **Bilingual UI** | Full English (LTR) and Arabic (RTL), responsive down to 375 px |
| **API keys** | Hashed storage, per-key rate limits and request monitoring |
| **History & photos** | Thumbnails, filters, CSV/ZIP export and automatic retention |
| **Device health** | RSSI, heap, PSRAM, uptime, firmware and heartbeat |

## Architecture

```mermaid
flowchart LR
    CAM["ESP32-CAM<br/>OV2640 · Firmware v2.1.0"]
    API["FastAPI backend<br/>Stream relay · Auth · Device manager"]
    AI["GPU models<br/>YOLO-World · Grounding DINO<br/>Florence-2 · VLM"]
    DB[("PostgreSQL / SQLite<br/>+ photo storage")]
    WEB["React dashboard<br/>English / العربية"]

    CAM -- "MJPEG + status" --> API
    API -- "control / capture" --> CAM
    CAM -- "button photo" --> API
    API <--> AI
    API <--> DB
    API -- "REST · MJPEG · WebSocket" --> WEB
```

### Streaming never waits for the AI

The ESP32 serves only one stream client well, so the backend is that single client and relays frames to any number of viewers. The relay keeps **only the newest frame**. If a model is busy, older frames are skipped: detection slows down, the video does not.

### Design decisions

| Decision | Why |
|---|---|
| Backend is the only camera client | One stable connection; also avoids loading `http://` video inside an HTTPS page |
| Latest frame wins, no queue | Results stay close to real time |
| WebSocket push | Boxes are drawn as soon as they exist, without polling |
| Two detection modes | Continuous detection must be cheap; detailed analysis can take about a second |
| Provider keys stay in the backend | The browser never sees model credentials |

## Measured Performance

Test machine: **RTX 3050 6 GB · Ryzen 7 8845HS**

| Stage | Measured |
|---|---|
| YOLO-World small, GPU (median of 30 runs) | **14.6–16.2 ms** |
| YOLO-World small, CPU | 83.4 ms |
| Grounding DINO (24 phrases) | 600–850 ms |
| Florence-2 caption | 550–600 ms |
| Prompt change (after optimization) | **7–43 ms**, down from about 2 s |
| Local assistant answer (after GPU fix) | **1.7–1.8 s**, down from 16–18 s |

### Why two modes?

One blurred close-up frame from the real camera:

| Mode | Result |
|---|---|
| FAST, 105 default classes | bottle 0.80, keyboard 0.28: neither was in the frame |
| DEEP, explicit phrases | mobile phone 0.83, person 0.45, bed 0.40: all present |

> **Bottleneck:** the Wi-Fi link and JPEG size, not the AI. On a phone hotspot the stream reached 2–15 FPS at QVGA and 0.4–2 FPS at VGA.

## Quick Start

### Option A: try the dashboard (no hardware, no backend)

Requires **Node.js 20+**.

```bash
git clone <your-repo-url> universal-ai-vision
cd universal-ai-vision/frontend
cp .env.example .env      # keep VITE_USE_MOCK=true
npm install
npm run dev               # http://localhost:5173
```

Mock mode shows a yellow banner and labels its numbers as **Sample data**.

### Option B: full stack with Docker

```bash
docker compose up -d --build   # PostgreSQL + API + nginx
```

Configure `backend/.env` first: see [backend/README.md](backend/README.md). To use the real backend in frontend development, set `VITE_USE_MOCK=false`.

### Connect the camera

1. Flash the firmware: see [esp32/README.md](esp32/README.md).
2. Open **Settings** and enter the camera URL and device token.
3. Press **Test connection**.

No board? `tools/esp32_simulator.py` serves the same API as the firmware.

## Configuration

| Setting | Where | Purpose |
|---|---|---|
| `VITE_USE_MOCK` | `frontend/.env` | `true` for sample data, `false` for the real backend |
| `SECRET_KEY` | `backend/.env` | Derives the keys that protect API keys and device tokens |
| `AI_DEVICE` | `backend/.env` | Device for the AI models (`auto` resolves to the GPU) |
| `BACKEND_URL` | Firmware | Where button photos are uploaded |
| `DEVICE_TOKEN` | Firmware (`secrets.h`) | Authenticates calls to and from the camera |
| `BACKEND_ROOT_CA` | Firmware | Verifies the server certificate over HTTPS |

Never commit `.env` files or `secrets.h`. The full list is in [backend/README.md](backend/README.md) and [esp32/README.md](esp32/README.md).

## Firmware Endpoints

| Port | Path | Purpose |
|---|---|---|
| 80 | `/` | Information page (no token) |
| 80 | `/status` | RSSI, heap, PSRAM, uptime, frame settings, FPS |
| 80 | `/capture` | Single JPEG |
| 80 | `/control` | Frame size (QVGA/VGA/SVGA) and JPEG quality |
| 80 | `/detect` | Trigger the button flow remotely |
| 81 | `/stream` | MJPEG stream (one client) |

A push button on **GPIO13** takes an SVGA photo and uploads it to the backend for analysis.

## API

| Method | Endpoint | Purpose |
|---|---|---|
| `POST` | `/api/v1/device` | Register a camera |
| `GET` | `/api/v1/device/{id}/stream` | MJPEG relay |
| `POST` | `/api/v1/device/upload` | Photo from the camera button |
| `POST` | `/api/v1/vision/detect` | FAST or DEEP detection |
| `POST` | `/api/v1/vision/describe` | Caption, text in image, objects |
| `POST` | `/api/v1/vision/ask` | Ask the assistant |
| `POST` | `/api/v1/vision/live/{id}` | Start or stop live detection |
| `GET` | `/api/v1/vision/history` | Detection history (`.zip` for photos + CSV) |
| `POST` | `/api/v1/auth/generate-key` | Create an API key (shown once) |
| `GET` | `/api/v1/system/health` | Model health |
| `GET` | `/api/v1/system/usage` | Usage per hour |
| `WS` | `/ws/device/{id}` | Live status and detections |

## Security

- Passwords: PBKDF2-SHA256, 200,000 rounds; signed, expiring session tokens.
- API keys: shown once, stored only as HMAC-SHA256 hashes, with sliding-window rate limits (`429`).
- Device tokens: encrypted at rest (Fernet) and compared in constant time on the camera.
- Every `/api/v1` request is logged with key, status and latency.
- For HTTPS uploads, set `BACKEND_ROOT_CA` in the firmware; without it the server certificate is not verified.

## Testing

**60 automated tests** against a real server, an ESP32 simulator and real models on the GPU.

| Suite | Tests | Covers |
|---|:---:|---|
| `test_devices.py` | 23 | Registration, relay, reconnection, heartbeat, WebSocket |
| `test_auth.py` | 10 | Login, keys, revocation, rate limits |
| `test_detection.py` | 9 | Real YOLO-World, Arabic prompts |
| `test_assistant.py` | 7 | End-to-end with a fake provider |
| `test_deep.py` | 6 | Grounding DINO, Florence-2, uploads |
| `test_vocabulary.py` | 5 | Prompt parsing |

## Tech Stack

| Layer | Technologies |
|---|---|
| Firmware | Arduino-ESP32 3.3.12, esp32-camera |
| Backend | FastAPI, SQLAlchemy, Alembic, WebSocket |
| AI | YOLO-World, Grounding DINO, Florence-2, OWLv2, SmolVLM |
| Frontend | React 19, TypeScript, Vite, Tailwind CSS, React Query |
| Deployment | Docker Compose, Nginx, PostgreSQL |

## Project Structure

```
universal-ai-vision/
├── frontend/    React + TypeScript dashboard
├── backend/     FastAPI, database, AI engines, tests
├── esp32/       ESP32-CAM firmware v2
├── tools/       ESP32 simulator
└── docs/        Architecture
```

More detail: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)

## Troubleshooting

| Symptom | Cause | Solution |
|---|---|---|
| Stream returns `503 stream_busy` | Another client is connected to the camera | View through the backend relay |
| Slow stream at VGA | Large frames over a weak link | Use QVGA with auto quality, or a better router |
| Assistant takes about 17 s | Model running on the CPU | Make sure it runs on the GPU in FP16 |
| Board will not enter flashing mode | Programmer has no auto-reset | Use the manual IO0 + RST sequence |
| Camera stops uploading after reconnecting | PC IP address changed | Update `BACKEND_URL` or set a static IP |

## Known Limitations

- The ESP32-CAM lens cannot focus closer than about one metre.
- The local assistant is weak in Arabic; a hosted model is recommended.
- Frame rate depends heavily on the Wi-Fi link.
- The physical button upload is covered by an automated test but was not yet confirmed on the board at the time of the report.

## Roadmap

- [ ] Static IP for the PC so `BACKEND_URL` stays fixed
- [ ] Token-by-token streaming of assistant answers
- [ ] OWLv2 in live mode for unusual objects
- [ ] HTTPS deployment with Docker Compose

## References

- [YOLO-World](https://arxiv.org/abs/2401.17270): real-time open-vocabulary detection
- [Grounding DINO](https://arxiv.org/abs/2303.05499): open-set detection from text
- [Florence-2](https://arxiv.org/abs/2311.06242): captioning and OCR
- [OWLv2](https://arxiv.org/abs/2306.09683): open-vocabulary detection at scale
- [SmolVLM](https://arxiv.org/abs/2504.05299): compact vision-language model
- [esp32-camera](https://github.com/espressif/esp32-camera): camera driver

---

<div dir="rtl" align="right">

## نبذة بالعربي

مشروع بيحوّل كاميرا <span dir="ltr">ESP32-CAM</span> الرخيصة لنظام رؤية ذكي متكامل: بث مباشر، واكتشاف أي جسم توصفه بالعربي أو الإنجليزي، ومساعد يجاوب على أسئلتك عن المشهد، ولوحة تحكم فيها إدارة للمفاتيح والأجهزة والسجل.

</div>
