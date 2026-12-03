#pragma once

#include "config_store.h"
#include "face.h"
#include "hardware.h"
#include "idle_behavior.h"
#include "led_player.h"

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <functional>

class TentacleWsClient {
public:
    static constexpr const char* kFirmwareVersion = "0.2.0";
    static constexpr const char* kBoardName       = "m5stack-cores3-stackchan";

    using BleSendFn = std::function<bool(const String&)>;

    void bind(
        const DeviceConfig& cfg,
        HardwareController& hw,
        FaceRenderer& face,
        LedPlayer& led,
        IdleBehavior& idle);

    // Mutually exclusive transport lifecycle
    void startWifi(const DeviceConfig& cfg);
    void stopWifi();

    void enterBleMode(BleSendFn sendFn);
    void setBleRelayOnline(bool online);
    void onBleRelayMessage(const char* text, size_t length);

    void update();
    void sendSensorEvent(const char* kind, const String& jsonData);
    void sendTelemetryNow();

    bool isWifiActive() const { return _wifiActive; }
    bool isWifiConnected() const;
    bool isWsConnected() const { return _wsConnected; }
    bool isBleMode() const { return _bleMode; }
    bool isBleOnline() const { return _bleMode && _bleOnline; }
    bool isAnyTransportOnline() const { return _wsConnected || (_bleMode && _bleOnline); }
    bool wifiAttemptTimedOut(uint32_t timeoutMs) const;
    String wifiIpString() const;
    String wifiSsidString() const;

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

    bool _wifiActive         = false;
    bool _wsStarted          = false;
    bool _wsConnected        = false;
    int _wifiSlotCursor      = 0;
    uint32_t _wifiStartMs    = 0;
    uint32_t _wifiAttemptMs  = 0;
    bool _wifiConnecting     = false;

    bool _bleMode            = false;
    bool _bleOnline          = false;
    BleSendFn _bleSendFn;

    uint32_t _lastPingMs       = 0;
    uint32_t _lastTelemetryMs  = 0;
    uint32_t _heartbeatMs      = 25000;
    uint32_t _reconnectDelayMs = 3000;

    static ParsedUrl parseWsUrl(const String& raw);
    void maintainWifi(uint32_t now);
    void startWebSocket();
    void handleWsEvent(WStype_t type, uint8_t* payload, size_t length);
    void handleTextMessage(const char* text, size_t length);
    bool sendRawText(const String& text);
    void sendHello();
    void sendAck(const String& cmdId, const char* status, const char* detail, bool useTargetPose = false);
};
