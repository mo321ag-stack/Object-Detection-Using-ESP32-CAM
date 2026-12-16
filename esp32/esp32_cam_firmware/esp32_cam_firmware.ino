// =====================================================
// UNIVERSAL AI VISION - ESP32-CAM AI THINKER FIRMWARE  v2.0.0
// =====================================================
// Built on the original working firmware. Kept unchanged:
//   - AI Thinker pin map and camera initialisation (two values changed when
//     PSRAM is present so streaming works; see section 6)
//   - push button on GPIO 13 -> capture -> CircuitDigest object-detection API
//
// Added:
//   port 80  GET /           info page (links)
//            GET /capture    single JPEG
//            GET /status     JSON: Wi-Fi, heap, PSRAM, uptime, camera, stream FPS
//            GET /control    change frame size / JPEG quality
//            GET /detect     queue a button-style detection remotely
//   port 81  GET /stream     MJPEG live stream (one client at a time)
//   heartbeat to the backend (when BACKEND_URL is set), which can send commands
//
// Every endpoint except "/" needs the device token:
//   ?token=<DEVICE_TOKEN>   or the header   X-Device-Token: <DEVICE_TOKEN>
//
// Board: "AI Thinker ESP32-CAM", PSRAM: Enabled.
// Tested to compile with Arduino-ESP32 core 3.3.x.
// =====================================================

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_timer.h"

#include "secrets.h"  // copy secrets.example.h to secrets.h and fill it in

#define FIRMWARE_VERSION "2.1.0"

// =====================================================
// 1. WIFI CONFIGURATION  (values now in secrets.h)
// =====================================================

const char* ssid = WIFI_SSID;
const char* password = WIFI_PASSWORD;

// =====================================================
// 2. CIRCUITDIGEST API CONFIGURATION
// =====================================================

const char* serverName = "www.circuitdigest.cloud";

const char* serverPath = "/api/v1/object-detection/detect";

const int serverPort = 443;

const char* apiKey = CD_API_KEY;

const char* classes = "[]";

const char* confidence = "0.2";

// =====================================================
// 3. BUTTON CONFIGURATION
// =====================================================

#define TRIGGER_BTN 13

unsigned long lastTriggerTime = 0;

const unsigned long debounceDelay = 500;

// =====================================================
// 4. ESP32-CAM AI THINKER PIN CONFIGURATION
// =====================================================

#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1

#define XCLK_GPIO_NUM 0

#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27

#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36

#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5

#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22

// =====================================================
// 5. HTTPS CLIENT + SHARED STATE
// =====================================================

WiFiClientSecure client;

// Updated by the stream task, read by /status (32-bit values: atomic on ESP32).
volatile bool streamActive = false;
volatile uint32_t framesStreamed = 0;
volatile float streamFps = 0.0f;

// Set by /detect or a backend command, handled in loop() so the HTTP server
// task is never blocked by the slow HTTPS upload.
volatile bool pendingDetect = false;

int lastDetectionCount = -1;          // -1 = no detection yet
unsigned long lastDetectionMs = 0;    // measured CircuitDigest round trip

httpd_handle_t controlServer = nullptr;
httpd_handle_t streamServer = nullptr;

// =====================================================
// 6. CAMERA INITIALIZATION
// =====================================================

bool initCamera() {

  camera_config_t config = {};

  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;

  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;

  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;

  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;

  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;

  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;

  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;

  config.xclk_freq_hz = 10000000;

  config.pixel_format = PIXFORMAT_JPEG;

  // Reduce memory consumption

  config.frame_size = FRAMESIZE_QVGA;

  config.jpeg_quality = 12;

  config.fb_count = 1;

  // Use PSRAM

  config.fb_location = CAMERA_FB_IN_PSRAM;

  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  // --- Streaming upgrade (only when PSRAM is present) ---
  // * Buffers are sized for SVGA so the web app can switch QVGA/VGA/SVGA at runtime
  //   without overflowing the buffer; the camera still starts at QVGA (set below).
  // * Two frame buffers + GRAB_LATEST let the stream and the button capture run
  //   at the same time, and always give the newest frame (no stale images).
  // Both buffers live in PSRAM; internal heap use is unchanged.
  if (psramFound()) {
    config.frame_size = FRAMESIZE_SVGA;
    config.fb_count = 2;
    config.grab_mode = CAMERA_GRAB_LATEST;
  } else {
    // No PSRAM: keep the original single small buffer, in internal RAM.
    config.fb_location = CAMERA_FB_IN_DRAM;
  }

  Serial.println("\nInitializing camera...");

  Serial.printf(
    "Free PSRAM: %u bytes\n",
    ESP.getFreePsram()
  );

  Serial.printf(
    "Free Heap: %u bytes\n",
    ESP.getFreeHeap()
  );

  esp_err_t err = esp_camera_init(&config);

  if (err != ESP_OK) {

    Serial.printf(
      "Camera init failed: 0x%x\n",
      err
    );

    return false;
  }

  // Camera sensor configuration

  sensor_t* s = esp_camera_sensor_get();

  if (s != nullptr) {

    s->set_brightness(s, 1);

    s->set_contrast(s, 1);

    s->set_saturation(s, 0);

    s->set_whitebal(s, 1);

    s->set_exposure_ctrl(s, 1);

    s->set_gain_ctrl(s, 1);

    // Start at the original resolution (buffers allow up to SVGA).
    s->set_framesize(s, FRAMESIZE_QVGA);
  }

  Serial.printf("Camera initialized successfully! (PSRAM: %s, frame buffers: %d)\n",
                psramFound() ? "yes" : "no", config.fb_count);

  return true;
}

// =====================================================
// 7. WIFI CONNECTION
// =====================================================

void connectWiFi() {

  WiFi.mode(WIFI_STA);

  WiFi.setSleep(false);          // modem sleep adds large stream latency

  WiFi.setAutoReconnect(true);   // reconnect after router/network drops

  WiFi.begin(ssid, password);

  Serial.print("Connecting to WiFi");

  unsigned long startAttempt = millis();

  while (WiFi.status() != WL_CONNECTED) {

    delay(500);

    Serial.print(".");

    if (millis() - startAttempt > 30000) {

      Serial.println("\nWiFi connection timeout!");

      ESP.restart();
    }
  }

  Serial.println("\nWiFi connected!");

  Serial.print("IP Address: ");

  Serial.println(WiFi.localIP());
}

// =====================================================
// 8. SEND IMAGE TO CIRCUITDIGEST API  (original logic)
// =====================================================

String sendImageToAPI(camera_fb_t* fb) {

  if (fb == nullptr) {

    return "Invalid camera frame";
  }

  Serial.println("\nConnecting to API...");

  if (!client.connect(serverName, serverPort)) {

    Serial.println("API connection failed!");

    return "Connection failed";
  }

  String boundary = "----ESP32Boundary";

  // IMAGE HEADER

  String head = "--" + boundary + "\r\n";

  head +=
    "Content-Disposition: form-data; "
    "name=\"imageFile\"; filename=\"photo.jpg\"\r\n";

  head += "Content-Type: image/jpeg\r\n\r\n";

  // CLASSES DATA

  String classesPart = "\r\n--" + boundary + "\r\n";

  classesPart +=
    "Content-Disposition: form-data; name=\"classes\"\r\n\r\n";

  classesPart += String(classes) + "\r\n";

  // CONFIDENCE DATA

  String confPart = "--" + boundary + "\r\n";

  confPart +=
    "Content-Disposition: form-data; name=\"confidence\"\r\n\r\n";

  confPart += String(confidence) + "\r\n";

  // FINAL BOUNDARY

  String tail = "--" + boundary + "--\r\n";

  // CALCULATE CONTENT LENGTH

  size_t contentLen =
    head.length() +
    fb->len +
    classesPart.length() +
    confPart.length() +
    tail.length();

  // HTTP POST REQUEST

  client.println(
    "POST " + String(serverPath) + " HTTP/1.1"
  );

  client.println(
    "Host: " + String(serverName)
  );

  client.println(
    "X-API-Key: " + String(apiKey)
  );

  client.println(
    "Content-Type: multipart/form-data; boundary=" + boundary
  );

  client.println(
    "Content-Length: " + String(contentLen)
  );

  client.println("Connection: close");

  client.println();

  // SEND IMAGE

  client.print(head);

  client.write(fb->buf, fb->len);

  client.print(classesPart);

  client.print(confPart);

  client.print(tail);

  Serial.println("Image uploaded successfully.");

  Serial.println("Waiting for API response...");

  // WAIT FOR RESPONSE

  unsigned long timeout = millis();

  while (!client.available()) {

    if (!client.connected()) {

      break;
    }

    if (millis() - timeout > 20000) {

      client.stop();

      return "API response timeout";
    }

    delay(10);
  }

  // READ RESPONSE

  String response = "";

  timeout = millis();

  while (client.connected() || client.available()) {

    while (client.available()) {

      char c = client.read();

      response += c;

      timeout = millis();
    }

    if (millis() - timeout > 5000) {

      break;
    }

    delay(1);
  }

  client.stop();

  // EXTRACT RESPONSE BODY

  int jsonStart = response.indexOf("\r\n\r\n");

  if (jsonStart != -1) {

    return response.substring(jsonStart + 4);
  }

  return response;
}

// =====================================================
// 9. DETECTION RESULT
// =====================================================

void processDetectionResult(String result) {

  Serial.println("\n========== API RESPONSE ==========");

  Serial.println(result);

  int idx = result.indexOf("\"detection_count\":");

  if (idx != -1) {

    int valStart = result.indexOf(':', idx) + 1;

    int valEnd = result.indexOf(',', valStart);

    if (valEnd == -1) {

      valEnd = result.indexOf('}', valStart);
    }

    if (valEnd != -1) {

      String count = result.substring(
        valStart,
        valEnd
      );

      count.trim();

      Serial.print("\nObjects detected: ");

      Serial.println(count);

      lastDetectionCount = count.toInt();
    }

  } else {

    Serial.println("\nDetection count not found.");
  }

  Serial.println("==================================");
}

// =====================================================
// 10b. SEND PHOTO TO UNIVERSAL AI VISION BACKEND (button)
// =====================================================
// The backend stores the photo, detects objects (YOLO-World on the PC's GPU),
// adds it to the web app's history/gallery and returns a short summary.

String uploadToBackend(camera_fb_t* fb, const char* source) {
  String url = String(BACKEND_URL) + "/api/v1/device/upload?source=" + source;
  bool https = url.startsWith("https://");
  WiFiClientSecure secureClient;
  WiFiClient plainClient;
  HTTPClient http;
  http.setTimeout(15000);
  bool ok;
  if (https) {
    if (BACKEND_ROOT_CA != nullptr) secureClient.setCACert(BACKEND_ROOT_CA);
    else secureClient.setInsecure();
    ok = http.begin(secureClient, url);
  } else {
    ok = http.begin(plainClient, url);
  }
  if (!ok) return "Backend URL invalid";
  http.addHeader("Content-Type", "image/jpeg");
  http.addHeader("X-Device-Id", DEVICE_ID);
  http.addHeader("X-Device-Token", DEVICE_TOKEN);
  int code = http.POST(fb->buf, fb->len);
  String body = code > 0 ? http.getString() : String("");
  http.end();
  if (code != 200) {
    return "Backend upload failed: " + String(code) + " " + body;
  }
  // Pull "count" and "summary" out of the JSON reply without a JSON library.
  int c = body.indexOf("\"count\":");
  if (c != -1) lastDetectionCount = body.substring(c + 8).toInt();
  int s = body.indexOf("\"summary\":\"");
  String summary = s == -1 ? body : body.substring(s + 11, body.indexOf('"', s + 11));
  return "Saved on the PC. Objects: " + summary;
}

// =====================================================
// 10. CAPTURE IMAGE
// =====================================================

void captureAndDetect() {

  Serial.println("\nCapturing image...");

  // Button photos for the backend are taken at SVGA (800x600) for better detection,
  // then the camera goes back to the stream resolution.
  sensor_t* sensor = esp_camera_sensor_get();
  framesize_t streamSize = sensor ? (framesize_t)sensor->status.framesize : FRAMESIZE_QVGA;
  bool hiRes = strlen(BACKEND_URL) > 0 && psramFound() && sensor && streamSize != FRAMESIZE_SVGA;
  if (hiRes) {
    sensor->set_framesize(sensor, FRAMESIZE_SVGA);
    for (int i = 0; i < 3; i++) {  // let exposure settle and flush old-size frames
      camera_fb_t* old = esp_camera_fb_get();
      if (old) esp_camera_fb_return(old);
    }
  }

  camera_fb_t* fb = esp_camera_fb_get();

  if (fb == nullptr) {

    Serial.println("Camera capture failed!");

    if (hiRes) sensor->set_framesize(sensor, streamSize);
    return;
  }

  Serial.print("Image size: ");

  Serial.print(fb->len);

  Serial.println(" bytes");

  Serial.print("Image width: ");

  Serial.println(fb->width);

  Serial.print("Image height: ");

  Serial.println(fb->height);

  // SEND IMAGE TO API

  unsigned long t0 = millis();

  if (strlen(BACKEND_URL) > 0) {
    // Universal AI Vision backend: photo is stored + analysed on the PC
    Serial.println("\nSending photo to Universal AI Vision backend...");
    String result = uploadToBackend(fb, "button");
    lastDetectionMs = millis() - t0;
    esp_camera_fb_return(fb);
    if (hiRes) sensor->set_framesize(sensor, streamSize);
    Serial.printf("Round trip: %lu ms\n", lastDetectionMs);
    Serial.println(result);
    return;
  }

  // No backend configured: original CircuitDigest flow
  Serial.println("\nSending image to Object Detection API...");
  String result = sendImageToAPI(fb);
  lastDetectionMs = millis() - t0;
  Serial.printf("API round trip: %lu ms\n", lastDetectionMs);
  esp_camera_fb_return(fb);
  processDetectionResult(result);
}

// =====================================================
// 11. HTTP SERVER HELPERS
// =====================================================

static const char* framesizeName(framesize_t fs) {
  switch (fs) {
    case FRAMESIZE_QVGA: return "qvga";
    case FRAMESIZE_VGA: return "vga";
    case FRAMESIZE_SVGA: return "svga";
    default: return "other";
  }
}

// Constant-time comparison so the token cannot be guessed from response timing.
static bool tokenEquals(const char* given) {
  const char* expected = DEVICE_TOKEN;
  size_t a = strlen(given), b = strlen(expected);
  uint8_t diff = (a != b);
  for (size_t i = 0; i < b; i++) {
    diff |= (uint8_t)(expected[i] ^ (i < a ? given[i] : 0));
  }
  return diff == 0;
}

static bool isAuthorized(httpd_req_t* req) {
  if (strlen(DEVICE_TOKEN) == 0) return true;  // authentication disabled in secrets.h

  char value[80];
  if (httpd_req_get_hdr_value_str(req, "X-Device-Token", value, sizeof(value)) == ESP_OK) {
    return tokenEquals(value);
  }
  char query[160];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
      httpd_query_key_value(query, "token", value, sizeof(value)) == ESP_OK) {
    return tokenEquals(value);
  }
  return false;
}

static void addCommonHeaders(httpd_req_t* req) {
  // The web app runs on another origin (e.g. http://<pc>:5173) and reads these
  // responses with fetch(), so CORS must allow it. Access still requires the token.
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

static esp_err_t sendJson(httpd_req_t* req, const char* status, const char* json) {
  addCommonHeaders(req);
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t rejectUnauthorized(httpd_req_t* req) {
  return sendJson(req, "401 Unauthorized", "{\"error\":\"unauthorized\",\"detail\":\"missing or wrong device token\"}");
}

static size_t buildStatusJson(char* out, size_t cap) {
  sensor_t* s = esp_camera_sensor_get();
  framesize_t fs = s ? (framesize_t)s->status.framesize : FRAMESIZE_QVGA;
  int quality = s ? s->status.quality : -1;
  String ip = WiFi.localIP().toString();

  return snprintf(out, cap,
    "{\"device_id\":\"%s\",\"firmware\":\"%s\",\"ip\":\"%s\",\"wifi_connected\":%s,\"rssi_dbm\":%d,"
    "\"free_heap\":%u,\"min_free_heap\":%u,\"psram_found\":%s,\"free_psram\":%u,\"psram_total\":%u,"
    "\"uptime_s\":%lu,\"framesize\":\"%s\",\"width\":%u,\"height\":%u,\"jpeg_quality\":%d,"
    "\"stream_active\":%s,\"stream_fps\":%.1f,\"frames_streamed\":%lu,"
    "\"last_detection_count\":%d,\"last_detection_ms\":%lu}",
    DEVICE_ID, FIRMWARE_VERSION, ip.c_str(), WiFi.isConnected() ? "true" : "false", WiFi.RSSI(),
    ESP.getFreeHeap(), ESP.getMinFreeHeap(), psramFound() ? "true" : "false", ESP.getFreePsram(), ESP.getPsramSize(),
    (unsigned long)(esp_timer_get_time() / 1000000ULL), framesizeName(fs), resolution[fs].width, resolution[fs].height, quality,
    streamActive ? "true" : "false", streamFps, (unsigned long)framesStreamed,
    lastDetectionCount, lastDetectionMs);
}

// =====================================================
// 12. HTTP HANDLERS
// =====================================================

static esp_err_t indexHandler(httpd_req_t* req) {
  static const char page[] =
    "<!doctype html><meta name=viewport content='width=device-width'>"
    "<title>ESP32-CAM</title><body style='font-family:sans-serif;background:#0b1120;color:#e2e8f0'>"
    "<h2>Universal AI Vision - ESP32-CAM</h2>"
    "<p>Firmware " FIRMWARE_VERSION ", device " DEVICE_ID ".</p>"
    "<p>Endpoints (add <code>?token=...</code>): <code>/status</code>, <code>/capture</code>, "
    "<code>/control?var=framesize&amp;val=qvga|vga|svga</code>, <code>/detect</code>, "
    "and <code>:81/stream</code>.</p></body>";
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t statusHandler(httpd_req_t* req) {
  if (!isAuthorized(req)) return rejectUnauthorized(req);
  char json[640];
  buildStatusJson(json, sizeof(json));
  return sendJson(req, "200 OK", json);
}

static esp_err_t captureHandler(httpd_req_t* req) {
  if (!isAuthorized(req)) return rejectUnauthorized(req);

  int64_t t0 = esp_timer_get_time();
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    return sendJson(req, "503 Service Unavailable", "{\"error\":\"capture_failed\"}");
  }
  int64_t captureUs = esp_timer_get_time() - t0;

  addCommonHeaders(req);
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
  httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-Capture-Ms, X-Width, X-Height");
  char hdrMs[16], hdrW[8], hdrH[8];
  snprintf(hdrMs, sizeof(hdrMs), "%.1f", captureUs / 1000.0);
  snprintf(hdrW, sizeof(hdrW), "%u", fb->width);
  snprintf(hdrH, sizeof(hdrH), "%u", fb->height);
  httpd_resp_set_hdr(req, "X-Capture-Ms", hdrMs);
  httpd_resp_set_hdr(req, "X-Width", hdrW);
  httpd_resp_set_hdr(req, "X-Height", hdrH);

  esp_err_t res = httpd_resp_send(req, (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  return res;
}

static esp_err_t controlHandler(httpd_req_t* req) {
  if (!isAuthorized(req)) return rejectUnauthorized(req);

  char query[160], var[24], val[16];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "var", var, sizeof(var)) != ESP_OK ||
      httpd_query_key_value(query, "val", val, sizeof(val)) != ESP_OK) {
    return sendJson(req, "400 Bad Request", "{\"error\":\"use ?var=framesize|quality&val=...\"}");
  }

  sensor_t* s = esp_camera_sensor_get();
  if (!s) return sendJson(req, "503 Service Unavailable", "{\"error\":\"no_sensor\"}");

  int rc = -1;
  if (strcmp(var, "framesize") == 0) {
    framesize_t fs;
    if (strcmp(val, "qvga") == 0) fs = FRAMESIZE_QVGA;
    else if (strcmp(val, "vga") == 0) fs = FRAMESIZE_VGA;
    else if (strcmp(val, "svga") == 0) fs = FRAMESIZE_SVGA;
    else return sendJson(req, "400 Bad Request", "{\"error\":\"framesize must be qvga, vga or svga\"}");
    if (!psramFound() && fs != FRAMESIZE_QVGA) {
      return sendJson(req, "400 Bad Request", "{\"error\":\"without PSRAM only qvga is supported\"}");
    }
    rc = s->set_framesize(s, fs);
  } else if (strcmp(var, "quality") == 0) {
    int q = atoi(val);
    if (q < 10 || q > 63) return sendJson(req, "400 Bad Request", "{\"error\":\"quality must be 10..63 (lower = better)\"}");
    rc = s->set_quality(s, q);
  } else {
    return sendJson(req, "400 Bad Request", "{\"error\":\"unknown var\"}");
  }

  if (rc != 0) return sendJson(req, "500 Internal Server Error", "{\"error\":\"sensor rejected the setting\"}");
  return statusHandler(req);
}

static esp_err_t detectHandler(httpd_req_t* req) {
  if (!isAuthorized(req)) return rejectUnauthorized(req);
  pendingDetect = true;  // handled in loop(), same path as the push button
  return sendJson(req, "202 Accepted", "{\"queued\":true}");
}

#define PART_BOUNDARY "uavframe"
static const char* STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char* STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\nX-Timestamp: %lld\r\n\r\n";

static esp_err_t streamHandler(httpd_req_t* req) {
  if (!isAuthorized(req)) return rejectUnauthorized(req);

  // The ESP32 can only serve one MJPEG client well. Later clients get 503;
  // in production the backend is the single client and relays the stream.
  if (streamActive) {
    return sendJson(req, "503 Service Unavailable", "{\"error\":\"stream_busy\",\"detail\":\"another client is already streaming\"}");
  }
  streamActive = true;

  addCommonHeaders(req);
  httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
  httpd_resp_set_hdr(req, "X-Framerate", "auto");

  char partHeader[96];
  esp_err_t res = ESP_OK;
  uint32_t framesThisWindow = 0;
  int64_t windowStart = esp_timer_get_time();

  Serial.println("Stream client connected");

  while (res == ESP_OK) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
      Serial.println("Stream: capture failed");
      res = ESP_FAIL;
      break;
    }

    size_t hlen = snprintf(partHeader, sizeof(partHeader), STREAM_PART, fb->len, (long long)(fb->timestamp.tv_sec * 1000LL + fb->timestamp.tv_usec / 1000));
    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, partHeader, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    esp_camera_fb_return(fb);

    if (res == ESP_OK) {
      framesStreamed = framesStreamed + 1;
      framesThisWindow++;
      int64_t now = esp_timer_get_time();
      if (now - windowStart >= 1000000) {
        streamFps = framesThisWindow * 1000000.0f / (now - windowStart);
        framesThisWindow = 0;
        windowStart = now;
      }
    }
  }

  streamActive = false;
  streamFps = 0.0f;
  Serial.println("Stream client disconnected");
  return res;
}

// =====================================================
// 13. START HTTP SERVERS
// =====================================================

void startServers() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.ctrl_port = 32768;
  config.stack_size = 8192;
  config.lru_purge_enable = true;
  config.max_uri_handlers = 8;

  httpd_uri_t indexUri   = { "/",        HTTP_GET, indexHandler,   nullptr };
  httpd_uri_t statusUri  = { "/status",  HTTP_GET, statusHandler,  nullptr };
  httpd_uri_t captureUri = { "/capture", HTTP_GET, captureHandler, nullptr };
  httpd_uri_t controlUri = { "/control", HTTP_GET, controlHandler, nullptr };
  httpd_uri_t detectUri  = { "/detect",  HTTP_GET, detectHandler,  nullptr };

  if (httpd_start(&controlServer, &config) == ESP_OK) {
    httpd_register_uri_handler(controlServer, &indexUri);
    httpd_register_uri_handler(controlServer, &statusUri);
    httpd_register_uri_handler(controlServer, &captureUri);
    httpd_register_uri_handler(controlServer, &controlUri);
    httpd_register_uri_handler(controlServer, &detectUri);
    Serial.println("HTTP server on port 80");
  } else {
    Serial.println("Failed to start HTTP server on port 80");
  }

  // The stream runs on its own server (own task) so a long-running stream
  // never blocks /status or /capture.
  config.server_port = 81;
  config.ctrl_port = 32769;
  httpd_uri_t streamUri = { "/stream", HTTP_GET, streamHandler, nullptr };
  if (httpd_start(&streamServer, &config) == ESP_OK) {
    httpd_register_uri_handler(streamServer, &streamUri);
    Serial.println("Stream server on port 81");
  } else {
    Serial.println("Failed to start stream server on port 81");
  }
}

// =====================================================
// 14. HEARTBEAT TO BACKEND (Phase 3 backend)
// =====================================================

unsigned long lastHeartbeat = 0;

void sendHeartbeat() {
  if (strlen(BACKEND_URL) == 0 || !WiFi.isConnected()) return;

  String url = String(BACKEND_URL) + "/api/v1/device/heartbeat";
  bool https = url.startsWith("https://");

  WiFiClientSecure secureClient;
  WiFiClient plainClient;
  HTTPClient http;
  http.setTimeout(2000);

  bool ok;
  if (https) {
    if (BACKEND_ROOT_CA != nullptr) secureClient.setCACert(BACKEND_ROOT_CA);
    else secureClient.setInsecure();  // encrypted but the server certificate is not verified
    ok = http.begin(secureClient, url);
  } else {
    ok = http.begin(plainClient, url);
  }
  if (!ok) return;

  char json[640];
  buildStatusJson(json, sizeof(json));
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Id", DEVICE_ID);
  http.addHeader("X-Device-Token", DEVICE_TOKEN);

  int code = http.POST((uint8_t*)json, strlen(json));
  if (code == 200) {
    // Response example: {"commands":["detect"]}
    String body = http.getString();
    if (body.indexOf("\"detect\"") != -1) pendingDetect = true;
  } else {
    Serial.printf("Heartbeat failed: %d\n", code);
  }
  http.end();
}

// =====================================================
// 15. SETUP
// =====================================================

void setup() {

  Serial.begin(115200);

  delay(1000);

  Serial.println("\n================================");

  Serial.println("ESP32-CAM OBJECT DETECTION v" FIRMWARE_VERSION);

  Serial.println("================================");

  pinMode(TRIGGER_BTN, INPUT_PULLUP);

  // INITIALIZE CAMERA FIRST

  if (!initCamera()) {

    Serial.println("\nCamera initialization failed!");

    while (true) {

      delay(1000);
    }
  }

  // CONNECT WIFI

  connectWiFi();

  // HTTPS CONFIGURATION

  client.setInsecure();

  // HTTP + STREAM SERVERS

  startServers();

  Serial.println("\n================================");

  Serial.println("SYSTEM READY!");

  Serial.println("Press button to detect objects.");

  Serial.printf("Status:  http://%s/status?token=...\n", WiFi.localIP().toString().c_str());

  Serial.printf("Stream:  http://%s:81/stream?token=...\n", WiFi.localIP().toString().c_str());

  Serial.println("================================");
}

// =====================================================
// 16. MAIN LOOP
// =====================================================

void loop() {

  if (digitalRead(TRIGGER_BTN) == LOW) {

    unsigned long currentTime = millis();

    if (currentTime - lastTriggerTime > debounceDelay) {

      lastTriggerTime = currentTime;

      Serial.println("\nButton pressed!");

      captureAndDetect();

      delay(300);
    }
  }

  // Remote detection request (/detect or backend command): same path as the button.
  if (pendingDetect) {

    pendingDetect = false;

    Serial.println("\nRemote detect command!");

    captureAndDetect();
  }

  if (millis() - lastHeartbeat > HEARTBEAT_MS) {

    lastHeartbeat = millis();

    sendHeartbeat();
  }

  delay(5);
}
