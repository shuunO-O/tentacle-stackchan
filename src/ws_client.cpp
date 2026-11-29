#include "ws_client.h"

#include "ca_certs.h"
#include "camera_capture.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_task_wdt.h>
#include <mbedtls/base64.h>

TentacleWsClient::ParsedUrl TentacleWsClient::parseWsUrl(const String& raw) {
    ParsedUrl out;
    String s = raw;
    s.trim();
    if (s.startsWith("wss://")) {
        out.secure = true;
        out.port   = 443;
        s          = s.substring(6);
    } else if (s.startsWith("ws://")) {
        out.secure = false;
        out.port   = 80;
        s          = s.substring(5);
    } else if (s.startsWith("https://")) {
        out.secure = true;
        out.port   = 443;
        s          = s.substring(8);
    } else if (s.startsWith("http://")) {
        out.secure = false;
        out.port   = 80;
        s          = s.substring(7);
    } else {
        return out;
    }

    int slashIdx = s.indexOf('/');
    String hostPort;
    if (slashIdx < 0) {
        hostPort = s;
        out.path = "/api/plugins/ext/stackchan/ws";
    } else {
        hostPort = s.substring(0, slashIdx);
        out.path = s.substring(slashIdx);
        if (out.path == "/") {
            out.path = "/api/plugins/ext/stackchan/ws";
        }
    }

    int colonIdx = hostPort.lastIndexOf(':');
    if (colonIdx > 0) {
        out.host = hostPort.substring(0, colonIdx);
        int p    = hostPort.substring(colonIdx + 1).toInt();
        if (p > 0 && p <= 65535) {
            out.port = static_cast<uint16_t>(p);
        }
    } else {
        out.host = hostPort;
    }

    out.valid = !out.host.isEmpty();
    return out;
}

void TentacleWsClient::begin(
    const DeviceConfig& cfg,
    HardwareController& hw,
    FaceRenderer& face,
    LedPlayer& led,
    IdleBehavior& idle) {
    _cfg  = &cfg;
    _hw   = &hw;
    _face = &face;
    _led  = &led;
    _idle = &idle;
    _url  = parseWsUrl(cfg.server_url);

    _extraHeaders = "X-Tentacle-Device: " + cfg.device_id + "\r\n";
    _extraHeaders += "X-Tentacle-Device-Secret: " + cfg.device_secret;
    if (!cfg.device_cookie.isEmpty()) {
        _extraHeaders += "\r\nCookie: tentacle_device=" + cfg.device_cookie;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    // DTIM Modem-Sleep keeps WSS alive while cutting Wi-Fi radio draw by >50%
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    _face->setNetIndicator(NetIndicator::Connecting);
}

bool TentacleWsClient::isWifiConnected() const {
    return WiFi.status() == WL_CONNECTED;
}

void TentacleWsClient::maintainWifi(uint32_t now) {
    if (WiFi.status() == WL_CONNECTED) {
        if (_wifiConnecting) {
            _wifiConnecting   = false;
            _wifiFailedCycles = 0;
            Serial.printf("[wifi] Connected: %s (IP %s, RSSI %d)\n",
                          WiFi.SSID().c_str(),
                          WiFi.localIP().toString().c_str(),
                          WiFi.RSSI());
        }
        return;
    }

    if (_wsConnected) {
        _wsConnected = false;
        _face->setNetIndicator(NetIndicator::Connecting);
    }

    if (_wifiConnecting && (now - _wifiAttemptMs < 12000)) {
        return;
    }

    // Try next configured Wi-Fi slot
    for (int tried = 0; tried < DeviceConfig::kMaxWifiSlots; ++tried) {
        int idx              = _wifiSlotCursor % DeviceConfig::kMaxWifiSlots;
        _wifiSlotCursor      = (idx + 1) % DeviceConfig::kMaxWifiSlots;
        const WifiSlot& slot = _cfg->wifi[idx];
        if (slot.ssid.isEmpty()) continue;

        Serial.printf("[wifi] Connecting slot %d: %s...\n", idx, slot.ssid.c_str());
        WiFi.disconnect(false);
        WiFi.begin(slot.ssid.c_str(), slot.password.c_str());
        _wifiConnecting = true;
        _wifiAttemptMs  = now;
        if (idx == DeviceConfig::kMaxWifiSlots - 1 || tried == DeviceConfig::kMaxWifiSlots - 1) {
            _wifiFailedCycles++;
        }
        return;
    }
    _wifiFailedCycles++;
}

void TentacleWsClient::startWebSocket() {
    if (!_url.valid) {
        Serial.println(F("[ws] Invalid server_url; check config."));
        return;
    }

    _ws.onEvent([this](WStype_t type, uint8_t* payload, size_t length) {
        handleWsEvent(type, payload, length);
    });
    _ws.setExtraHeaders(_extraHeaders.c_str());
    _ws.setReconnectInterval(_reconnectDelayMs);
    _ws.enableHeartbeat(25000, 10000, 2);

    Serial.printf("[ws] Connecting to %s://%s:%u%s\n",
                  _url.secure ? "wss" : "ws",
                  _url.host.c_str(),
                  _url.port,
                  _url.path.c_str());

    if (_url.secure) {
        if (_cfg->tls_insecure) {
            _ws.beginSSL(_url.host.c_str(), _url.port, _url.path.c_str(), "", "");
        } else {
            _ws.beginSslWithCA(_url.host.c_str(), _url.port, _url.path.c_str(), kRootCaBundle, "");
        }
    } else {
        _ws.begin(_url.host.c_str(), _url.port, _url.path.c_str(), "");
    }
    _wsStarted = true;
}

void TentacleWsClient::handleWsEvent(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED:
            _wsConnected      = true;
            _reconnectDelayMs = 3000;
            _ws.setReconnectInterval(_reconnectDelayMs);
            _lastPingMs      = millis();
            _lastTelemetryMs = millis();
            _face->setNetIndicator(NetIndicator::Online);
            Serial.println(F("[ws] Connected to Tentacle."));
            sendHello();
            sendTelemetryNow();
            break;

        case WStype_DISCONNECTED:
            _wsConnected = false;
            _led->setHostThinking(false);
            _face->setThinking(false);
            _face->setNetIndicator(NetIndicator::Connecting);
            _reconnectDelayMs = min<uint32_t>(_reconnectDelayMs * 2, 30000);
            _ws.setReconnectInterval(_reconnectDelayMs);
            Serial.printf("[ws] Disconnected. Next reconnect in %lums\n", static_cast<unsigned long>(_reconnectDelayMs));
            break;

        case WStype_TEXT:
            handleTextMessage(reinterpret_cast<const char*>(payload), length);
            break;

        case WStype_ERROR:
            Serial.println(F("[ws] Socket error."));
            break;

        default:
            break;
    }
}

void TentacleWsClient::sendHello() {
    JsonDocument doc;
    doc["type"]     = "hello";
    doc["protocol"] = 1;
    doc["firmware"] = kFirmwareVersion;
    doc["board"]    = kBoardName;
    JsonArray caps  = doc["capabilities"].to<JsonArray>();
    caps.add("move_head");
    caps.add("set_expression");
    caps.add("led_script");
    caps.add("show_text");
    caps.add("sensors");
    caps.add("camera");
    String out;
    serializeJson(doc, out);
    _ws.sendTXT(out);
}

void TentacleWsClient::sendAck(const String& cmdId, const char* status, const char* detail, bool useTargetPose) {
    HardwareTelemetry t = _hw->readTelemetry();
    float reportPan     = useTargetPose ? _hw->targetPanDeg() : t.pan_deg;
    float reportTilt    = useTargetPose ? _hw->targetTiltDeg() : t.tilt_deg;

    JsonDocument doc;
    doc["type"]   = "ack";
    doc["id"]     = cmdId;
    doc["status"] = status;
    if (detail && detail[0] != '\0') {
        doc["detail"] = detail;
    }
    JsonObject st    = doc["state"].to<JsonObject>();
    st["pan"]        = roundf(reportPan * 10.0f) / 10.0f;
    st["tilt"]       = roundf(reportTilt * 10.0f) / 10.0f;
    st["mood"]       = _face->currentMood();
    st["led_script"] = _led->currentScriptName();
    st["power_mode"] = _idle->modeName();

    String out;
    serializeJson(doc, out);
    _ws.sendTXT(out);
}

void TentacleWsClient::sendTelemetryNow() {
    if (!_wsConnected) return;
    HardwareTelemetry t = _hw->readTelemetry();
    JsonDocument doc;
    doc["type"]        = "telemetry";
    doc["battery_pct"] = t.battery_pct;
    doc["charging"]    = t.charging;
    doc["wifi_rssi"]   = WiFi.RSSI();
    doc["pan"]         = roundf(t.pan_deg * 10.0f) / 10.0f;
    doc["tilt"]        = roundf(t.tilt_deg * 10.0f) / 10.0f;
    doc["mood"]        = _face->currentMood();
    doc["led_script"]  = _led->currentScriptName();
    doc["power_mode"]  = _idle->modeName();
    if (t.ambient_lux >= 0) doc["ambient_lux"] = t.ambient_lux;
    if (t.proximity >= 0) doc["proximity"]     = t.proximity;
    doc["uptime_s"] = millis() / 1000;

    String out;
    serializeJson(doc, out);
    _ws.sendTXT(out);
}

void TentacleWsClient::sendSensorEvent(const char* kind, const String& jsonData) {
    if (!_wsConnected) return;
    String out = "{\"type\":\"event\",\"kind\":\"";
    out += kind;
    out += "\",\"data\":";
    out += jsonData.isEmpty() ? "{}" : jsonData;
    out += ",\"ts\":";
    out += String(millis() / 1000);
    out += "}";
    _ws.sendTXT(out);
}

void TentacleWsClient::handleTextMessage(const char* text, size_t length) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, text, length);
    if (err) {
        Serial.printf("[ws] JSON error: %s\n", err.c_str());
        return;
    }

    const char* msgType = doc["type"] | "";
    if (strcmp(msgType, "welcome") == 0) {
        int intervalS = doc["heartbeat_interval_s"] | 25;
        _heartbeatMs  = static_cast<uint32_t>(constrain(intervalS, 10, 60)) * 1000;
        Serial.printf("[ws] Welcome from Tentacle (device=%s, heartbeat=%ds)\n",
                      doc["device_id"] | "?", intervalS);
        return;
    }
    if (strcmp(msgType, "ping") == 0) {
        JsonDocument pong;
        pong["type"] = "pong";
        pong["ts"]   = doc["ts"] | millis();
        String out;
        serializeJson(pong, out);
        _ws.sendTXT(out);
        return;
    }
    if (strcmp(msgType, "pong") == 0) {
        return;
    }
    if (strcmp(msgType, "cmd") != 0) {
        return;
    }

    String cmdId          = doc["id"] | "";
    String action         = doc["action"] | "";
    JsonObjectConst params = doc["params"].as<JsonObjectConst>();

    if (action == "set_host_state") {
        String state  = params["state"] | "idle";
        bool thinking = (state == "thinking");
        if (_idle->isLowBattery()) {
            // Stay locked in low-battery mode; do not wake LEDs or active animations
            return;
        }
        _face->setThinking(thinking);
        _led->setHostThinking(thinking);
        if (thinking) {
            _idle->notifyCloudCommand(15000);
        }
        return;
    }

    const bool lowBattery = _idle->isLowBattery();
    if (!lowBattery) {
        _idle->notifyCloudCommand(20000);
    }

    if (action == "move_head") {
        if (lowBattery) {
            sendAck(cmdId, "error", "low_battery_mode");
            return;
        }
        float speed       = params["speed"] | 0.5f;
        bool releaseAfter = params["release_after"] | true;
        bool ok           = false;
        bool useTarget = false;
        if (params["preset"].is<const char*>()) {
            ok = _hw->playPreset(params["preset"].as<const char*>(), speed, releaseAfter);
        } else {
            bool hasPan  = params["pan"].is<float>() || params["pan"].is<int>();
            bool hasTilt = params["tilt"].is<float>() || params["tilt"].is<int>();
            float pan    = params["pan"] | 0.0f;
            float tilt   = params["tilt"] | 0.0f;
            ok           = _hw->moveHead(hasPan, pan, hasTilt, tilt, speed, releaseAfter);
            useTarget    = ok;
        }
        sendAck(cmdId, ok ? "executed" : "error", ok ? "ok" : "invalid_head_params", useTarget);
        return;
    }

    if (action == "set_expression") {
        String mood    = params["mood"] | "neutral";
        float gx       = params["gaze_x"] | 0.0f;
        float gy       = params["gaze_y"] | 0.0f;
        uint32_t durMs = params["duration_ms"] | 0;
        _face->setMood(mood, gx, gy, durMs);
        sendAck(cmdId, "executed", "ok");
        return;
    }

    if (action == "run_led_script") {
        const char* reqName = params["name"] | "";
        if (lowBattery && strcmp(reqName, "off") != 0) {
            sendAck(cmdId, "error", "low_battery_mode");
            return;
        }
        String scriptName;
        bool ok = _led->playFromJson(params, scriptName);
        sendAck(cmdId, ok ? "executed" : "error", ok ? "ok" : "invalid_led_script");
        return;
    }

    if (action == "show_text") {
        bool clear     = params["clear"] | false;
        uint32_t durMs = params["duration_ms"] | 8000;
        if (clear) {
            _face->clearText();
        } else {
            _face->setText(params["text"] | "", durMs);
        }
        sendAck(cmdId, "executed", "ok");
        return;
    }

    if (action == "take_photo") {
        if (lowBattery) {
            sendAck(cmdId, "error", "low_battery_mode");
            return;
        }
        String resolution = params["resolution"] | "vga";
        resolution.toLowerCase();
        int quality = params["quality"] | 75;

        PhotoResult photo;
        bool ok = captureCameraJpeg(resolution, quality, photo);
        // Always restore internal I2C peripherals immediately after camera deinit
        _hw->reinitAfterCamera();

        if (!ok) {
            sendAck(cmdId, "error", photo.error.isEmpty() ? "capture_failed" : photo.error.c_str());
            return;
        }

        // Stream JPEG in ~6KB raw (~8KB base64) chunks to stay safely below WS/TLS frame limits
        constexpr size_t kChunkRaw = 6000;
        size_t totalChunks         = (photo.jpgLen + kChunkRaw - 1) / kChunkRaw;
        size_t b64BufCap           = ((kChunkRaw + 2) / 3) * 4 + 4;
        uint8_t* b64Buf            = static_cast<uint8_t*>(malloc(b64BufCap));
        if (!b64Buf) {
            photo.release();
            sendAck(cmdId, "error", "out_of_memory");
            return;
        }

        bool sendOk = true;
        for (size_t seq = 0; seq < totalChunks; ++seq) {
            esp_task_wdt_reset();
            size_t offset = seq * kChunkRaw;
            size_t n      = min(kChunkRaw, photo.jpgLen - offset);
            size_t b64Len = 0;
            if (mbedtls_base64_encode(b64Buf, b64BufCap, &b64Len, photo.jpgBuf + offset, n) != 0) {
                sendOk = false;
                break;
            }
            b64Buf[b64Len] = '\0';

            String msg;
            msg.reserve(b64Len + 180);
            msg += "{\"type\":\"photo_chunk\",\"id\":\"";
            msg += cmdId;
            msg += "\",\"seq\":";
            msg += String(static_cast<unsigned long>(seq));
            msg += ",\"total\":";
            msg += String(static_cast<unsigned long>(totalChunks));
            msg += ",\"width\":";
            msg += String(photo.width);
            msg += ",\"height\":";
            msg += String(photo.height);
            msg += ",\"mime\":\"image/jpeg\",\"data\":\"";
            msg += reinterpret_cast<const char*>(b64Buf);
            msg += "\"}";

            if (!_ws.sendTXT(msg)) {
                sendOk = false;
                break;
            }
            _ws.loop();
            delay(10);
        }

        free(b64Buf);
        photo.release();

        if (!sendOk) {
            sendAck(cmdId, "error", "photo_upload_failed");
            return;
        }
        sendAck(cmdId, "executed", "ok");
        return;
    }

    sendAck(cmdId, "error", "unknown_action");
}

void TentacleWsClient::update() {
    uint32_t now = millis();
    maintainWifi(now);

    if (WiFi.status() == WL_CONNECTED) {
        if (!_wsStarted) {
            startWebSocket();
        }
        _ws.loop();

        if (_wsConnected) {
            if (now - _lastPingMs >= _heartbeatMs) {
                _lastPingMs = now;
                String ping = "{\"type\":\"ping\",\"ts\":" + String(now) + "}";
                _ws.sendTXT(ping);
            }
            if (_hw->consumeMotionSettled()) {
                _lastTelemetryMs = now;
                sendTelemetryNow();
            } else if (now - _lastTelemetryMs >= _idle->recommendedTelemetryMs()) {
                _lastTelemetryMs = now;
                sendTelemetryNow();
            }
        }
    }
}
