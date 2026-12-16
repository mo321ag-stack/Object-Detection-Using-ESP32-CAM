// Your real values. This file is in .gitignore: do not share or commit it.
// secrets.h is listed in .gitignore so your passwords and keys are never committed.
#pragma once

// ---------- Wi-Fi ----------
#define WIFI_SSID      "MO"
#define WIFI_PASSWORD  "123456789"

// ---------- CircuitDigest object-detection API (used by the push button) ----------
// Your key from circuitdigest.cloud. This is NOT a key from the Universal AI Vision dashboard.
#define CD_API_KEY     "YOUR_CIRCUITDIGEST_API_KEY"

// ---------- This device ----------
#define DEVICE_ID      "cam-01"
// Shared secret required on /stream, /capture, /status and /control.
// Use 32 random hex characters, e.g. from:  python -c "import secrets; print(secrets.token_hex(16))"
// Enter the same value in the web app: Settings -> Device token.
// Leave empty ("") to turn authentication off (not recommended).
#define DEVICE_TOKEN   "9a85e6158d5d5d2d0b4480635872116f"

// ---------- Universal AI Vision backend (Phase 3) ----------
// Leave empty until the backend is running. Example: "http://192.168.1.10:8000"
#define BACKEND_URL    "http://192.168.8.224:8000"
// Heartbeat interval in milliseconds.
#define HEARTBEAT_MS   10000
// Root CA (PEM) for an https:// BACKEND_URL. With nullptr the certificate is NOT checked.
#define BACKEND_ROOT_CA nullptr
