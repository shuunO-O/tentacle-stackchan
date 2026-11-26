#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <array>

struct LedKeyframe {
    uint8_t colors[12][3];
    bool fade   = true;
    uint32_t ms = 500;
};

class LedPlayer {
public:
    static constexpr int kLedCount = 12;
    static constexpr int kMaxSteps = 32;

    void begin();
    void update();

    bool playFromJson(const JsonObjectConst& params, String& outName);
    void playOff();
    void setHostThinking(bool thinking);
    void setPortalMode(bool active);
    void setDimmed(bool dimmed);

    const String& currentScriptName() const { return _scriptName; }

private:
    LedKeyframe _steps[kMaxSteps];
    int _stepCount           = 0;
    int _currentStep         = 0;
    int _remainingLoops      = 0;  // 0 = infinite
    uint8_t _brightness      = 40;
    uint32_t _stepStartMs    = 0;
    uint32_t _scriptExpireMs = 0;
    uint32_t _lastRefreshMs  = 0;
    bool _playingScript      = false;
    bool _hostThinking       = false;
    bool _portalMode         = false;
    bool _dimmed             = false;

    String _scriptName = "idle";
    uint8_t _startColors[kLedCount][3]   = {};
    uint8_t _currentColors[kLedCount][3] = {};

    static bool parseHexColor(const char* hex, uint8_t& r, uint8_t& g, uint8_t& b);
    void pushToHardware(const uint8_t rgb[kLedCount][3], uint8_t brightness);
    void renderAmbient(uint32_t now);
};
