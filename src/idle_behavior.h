#pragma once

#include "face.h"
#include "hardware.h"
#include "led_player.h"

#include <Arduino.h>
#include <functional>

enum class PowerMode : uint8_t {
    Active,
    Idle,
    Sleep,
    LowBattery,
};

using PowerEventCallback = std::function<void(const char* kind, const String& jsonData)>;

class IdleBehavior {
public:
    void begin(bool nightDimEnabled);
    void setNightDimEnabled(bool enabled) { _nightDimEnabled = enabled; }
    void onEvent(PowerEventCallback cb) { _eventCb = std::move(cb); }

    // Attempt to wake into Active mode; ignored while locked in LowBattery mode.
    bool notifyCloudCommand(uint32_t quietMs = 15000);
    bool notifyLocalInteraction();

    void update(HardwareController& hw, FaceRenderer& face, LedPlayer& led, const HardwareTelemetry& t);

    PowerMode mode() const { return _mode; }
    const char* modeName() const;
    bool isLowBattery() const { return _mode == PowerMode::LowBattery; }
    bool isScreenOff() const { return _screenOff; }
    uint32_t recommendedTelemetryMs() const;
    uint32_t recommendedLoopDelayMs() const;

private:
    static constexpr uint32_t kIdleAfterMs               = 120000;  // 2 min without activity -> Idle
    static constexpr uint32_t kBatterySleepAfterMs       = 300000;  // 5 min on battery -> Sleep
    static constexpr uint32_t kBatteryScreenOffAfterSleep = 120000; // +2 min in battery Sleep -> ScreenOff
    static constexpr uint32_t kDarkSleepAfterMs          = 60000;   // 60s dark -> Sleep
    static constexpr int kLowBatteryEnterPct             = 15;
    static constexpr int kLowBatteryExitPct              = 22;

    bool _nightDimEnabled     = true;
    PowerMode _mode           = PowerMode::Active;
    bool _lastCharging        = false;
    bool _chargingKnown       = false;
    bool _screenOff           = false;

    uint32_t _lastActivityMs  = 0;
    uint32_t _sleepEnteredMs  = 0;
    uint32_t _darkSinceMs     = 0;
    uint32_t _yieldUntilMs    = 0;
    uint32_t _nextGlanceMs    = 0;
    uint32_t _nextMicroHeadMs = 0;

    PowerEventCallback _eventCb;

    void transitionTo(
        PowerMode next,
        bool charging,
        int batteryPct,
        HardwareController& hw,
        FaceRenderer& face,
        LedPlayer& led);
    void applyPowerProfile(PowerMode mode, bool charging, FaceRenderer& face, LedPlayer& led);
    void emit(const char* kind, const String& jsonData);
};
