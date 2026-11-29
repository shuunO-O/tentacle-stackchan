#pragma once

#include "config_store.h"
#include "face.h"
#include "hardware.h"
#include "idle_behavior.h"
#include "led_player.h"

#include <Arduino.h>
#include <WebSocketsClient.h>

class TentacleWsClient {
public:
    static constexpr const char* kFirmwareVersion = "0.1.0";
    static constexpr const char* kBoardName       = "m5stack-cores3-stackchan";

    void begin(
        const DeviceConfig& cfg,
        HardwareController& hw,
        FaceRenderer& face,
        LedPlayer& led,
        IdleBehavior& idle);

    void update();
    void sendSensorEvent(const char* kind, const String& jsonData);
    void sendTelemetryNow();

    bool isWifiConnected() const;
    bool isWsConnected() const { return _wsConnected; }
    bool wifiExhaustedNeedsPortal() const { return _wifiFailedCycles >= 2; }

private:
    struct ParsedUrl {
        bool valid  = false;
        bool secure = true;
        String host;
        uint16_t port = 443;
        String path   = "/api/plugins/ext/stackchan/ws";
    };

    const DeviceConfig* _cfg = nullptr;
    HardwareController* _hw  = nullptr;
    FaceRenderer* _face      = nullptr;
    LedPlayer* _led          = nullptr;
    IdleBehavior* _idle      = nullptr;

    WebSocketsClient _ws;
    ParsedUrl _url;
    String _extraHeaders;

    bool _wsStarted          = false;
    bool _wsConnected        = false;
    int _wifiSlotCursor      = 0;
    int _wifiFailedCycles    = 0;
    uint32_t _wifiAttemptMs  = 0;
    bool _wifiConnecting     = false;

    uint32_t _lastPingMs      = 0;
    uint32_t _lastTelemetryMs = 0;
    uint32_t _heartbeatMs     = 25000;
    uint32_t _reconnectDelayMs = 3000;

    static ParsedUrl parseWsUrl(const String& raw);
    void maintainWifi(uint32_t now);
    void startWebSocket();
    void handleWsEvent(WStype_t type, uint8_t* payload, size_t length);
    void handleTextMessage(const char* text, size_t length);
    void sendHello();
    void sendAck(const String& cmdId, const char* status, const char* detail, bool useTargetPose = false);
};
