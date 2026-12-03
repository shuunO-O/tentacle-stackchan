#include "idle_behavior.h"

#include <M5StackChan.h>

void IdleBehavior::begin(bool nightDimEnabled) {
    _nightDimEnabled = nightDimEnabled;
    uint32_t now     = millis();
    _mode            = PowerMode::Active;
    _lastActivityMs  = now;
    _nextGlanceMs    = now + 4500;
    _nextMicroHeadMs = now + 18000;
}

const char* IdleBehavior::modeName() const {
    switch (_mode) {
        case PowerMode::Active:     return "active";
        case PowerMode::Idle:       return "idle";
        case PowerMode::Sleep:      return "sleep";
        case PowerMode::LowBattery: return "low_battery";
    }
    return "active";
}

uint32_t IdleBehavior::recommendedTelemetryMs() const {
    return (_mode == PowerMode::Active) ? 30000 : 120000;
}

uint32_t IdleBehavior::recommendedLoopDelayMs() const {
    if (_screenOff) return 50;
    switch (_mode) {
        case PowerMode::Active:     return 5;
        case PowerMode::Idle:       return 15;
        case PowerMode::Sleep:      return 25;
        case PowerMode::LowBattery: return 40;
    }
    return 10;
}

void IdleBehavior::emit(const char* kind, const String& jsonData) {
    if (_eventCb) {
        _eventCb(kind, jsonData);
    }
}

bool IdleBehavior::notifyCloudCommand(uint32_t quietMs) {
    uint32_t now = millis();
    if (_mode == PowerMode::LowBattery) {
        // Locked in LowBattery: never wake back to Active until plugged in / recharged
        return false;
    }
    _lastActivityMs = now;
    _darkSinceMs    = 0;
    uint32_t until  = now + quietMs;
    if (static_cast<int32_t>(until - _yieldUntilMs) > 0) {
        _yieldUntilMs = until;
    }
    return true;
}

bool IdleBehavior::notifyLocalInteraction() {
    return notifyCloudCommand(6000);
}

void IdleBehavior::applyPowerProfile(PowerMode mode, bool charging, FaceRenderer& face, LedPlayer& led) {
    switch (mode) {
        case PowerMode::Active:
            face.setBrightness(charging ? 180 : 130);
            face.setFrameIntervalMs(33);  // 30 fps
            face.setLowBatteryIndicator(false);
            led.setDimmed(!charging);
            break;

        case PowerMode::Idle:
            face.setBrightness(charging ? 110 : 75);
            face.setFrameIntervalMs(100);  // 10 fps
            face.setLowBatteryIndicator(false);
            led.setDimmed(true);
            break;

        case PowerMode::Sleep:
            face.setBrightness(charging ? 45 : 25);
            face.setFrameIntervalMs(250);  // 4 fps
            face.setLowBatteryIndicator(false);
            face.setMood("sleepy", 0.0f, -0.2f, 0);
            led.setDimmed(true);
            break;

        case PowerMode::LowBattery:
            face.setBrightness(20);
            face.setFrameIntervalMs(500);  // 2 fps
            face.setLowBatteryIndicator(true);
            face.setMood("sleepy", 0.0f, -0.3f, 0);
            led.setDimmed(true);
            led.playOff();
            break;
    }
}

void IdleBehavior::transitionTo(
    PowerMode next,
    bool charging,
    int batteryPct,
    HardwareController& hw,
    FaceRenderer& face,
    LedPlayer& led) {
    if (next == _mode) return;
    PowerMode prev = _mode;
    _mode          = next;

    applyPowerProfile(next, charging, face, led);

    if (next == PowerMode::LowBattery) {
        _sleepEnteredMs = millis();
        M5StackChan.Motion.stop();
        M5StackChan.Motion.setTorqueEnabled(false);
        M5StackChan.setServoPowerEnabled(false);
        char buf[80];
        snprintf(buf, sizeof(buf), "{\"battery_pct\":%d,\"charging\":false}", batteryPct);
        emit("battery_low", String(buf));
    } else if (next == PowerMode::Sleep) {
        _sleepEnteredMs = millis();
        if (charging) {
            hw.moveHead(true, 0.0f, true, -8.0f, 0.25f, true);
        } else {
            M5StackChan.Motion.stop();
            M5StackChan.Motion.setTorqueEnabled(false);
            M5StackChan.setServoPowerEnabled(false);
        }
    } else if (next == PowerMode::Active && (prev == PowerMode::Sleep || prev == PowerMode::LowBattery)) {
        _sleepEnteredMs = 0;
        if (_screenOff) {
            _screenOff = false;
            face.setScreenOff(false);
        }
        M5StackChan.setServoPowerEnabled(true);
        if (face.currentMood() == "sleepy") {
            face.setMood("neutral", 0.0f, 0.0f, 0);
        }
        if (prev == PowerMode::LowBattery) {
            char buf[80];
            snprintf(buf, sizeof(buf), "{\"battery_pct\":%d,\"charging\":%s}",
                     batteryPct, charging ? "true" : "false");
            emit("battery_recovered", String(buf));
        }
    }

    char mbuf[96];
    snprintf(mbuf, sizeof(mbuf), "{\"mode\":\"%s\",\"battery_pct\":%d,\"charging\":%s}",
             modeName(), batteryPct, charging ? "true" : "false");
    emit("power_mode", String(mbuf));
}

void IdleBehavior::update(HardwareController& hw, FaceRenderer& face, LedPlayer& led, const HardwareTelemetry& t) {
    uint32_t now = millis();

    // Emit charging plug/unplug transitions and refresh brightness profile
    if (!_chargingKnown) {
        _chargingKnown = true;
        _lastCharging  = t.charging;
        applyPowerProfile(_mode, t.charging, face, led);
    } else if (t.charging != _lastCharging) {
        _lastCharging = t.charging;
        if (t.charging && _screenOff) {
            _screenOff      = false;
            _lastActivityMs = now;
            face.setScreenOff(false);
        }
        if (!t.charging && _mode == PowerMode::Sleep) {
            _sleepEnteredMs = now;
            M5StackChan.Motion.stop();
            M5StackChan.Motion.setTorqueEnabled(false);
            M5StackChan.setServoPowerEnabled(false);
        }
        applyPowerProfile(_mode, t.charging, face, led);
        char buf[80];
        snprintf(buf, sizeof(buf), "{\"charging\":%s,\"battery_pct\":%d}",
                 t.charging ? "true" : "false", t.battery_pct);
        emit("charging_change", String(buf));
    }

    // 1. Low-battery guard (highest priority; locked until charging or recovered >= 22%)
    bool validBat = (t.battery_pct >= 0 && t.battery_pct <= 100);
    if (_mode == PowerMode::LowBattery) {
        if (t.charging || (validBat && t.battery_pct >= kLowBatteryExitPct)) {
            _lastActivityMs = now;
            transitionTo(PowerMode::Active, t.charging, t.battery_pct, hw, face, led);
        } else if (!t.charging && !_screenOff && _sleepEnteredMs > 0 &&
                   (now - _sleepEnteredMs >= kBatteryScreenOffAfterSleep)) {
            _screenOff = true;
            led.playOff();
            face.setScreenOff(true);
        }
        return;  // Stay locked in LowBattery — never run ambient motion or wake up
    }
    if (!t.charging && validBat && t.battery_pct <= kLowBatteryEnterPct) {
        transitionTo(PowerMode::LowBattery, t.charging, t.battery_pct, hw, face, led);
        return;
    }

    // 2. Ambient darkness tracking (8x ALS gain: <= 2 indicates genuinely dark room)
    uint32_t quietFor   = now - _lastActivityMs;
    bool darkSleepReady = false;
    if (_nightDimEnabled && t.ambient_lux >= 0) {
        if (t.ambient_lux <= 2) {
            if (_darkSinceMs == 0) _darkSinceMs = now;
            if ((now - _darkSinceMs >= kDarkSleepAfterMs) && (quietFor >= kDarkSleepAfterMs)) {
                darkSleepReady = true;
            }
        } else if (t.ambient_lux >= 12) {
            _darkSinceMs = 0;
        }
    }

    // 3. Decide target power tier (Active / Idle / Sleep)
    PowerMode target = PowerMode::Active;
    if (darkSleepReady && static_cast<int32_t>(now - _yieldUntilMs) >= 0) {
        target = PowerMode::Sleep;
    } else if (!t.charging && quietFor >= kBatterySleepAfterMs) {
        target = PowerMode::Sleep;
    } else if (quietFor >= kIdleAfterMs) {
        target = PowerMode::Idle;
    }

    if (target != _mode) {
        transitionTo(target, t.charging, t.battery_pct, hw, face, led);
    }

    // Battery Sleep -> deep ScreenOff after 2 min of continuous sleep
    if (_mode == PowerMode::Sleep) {
        if (!t.charging && !_screenOff && _sleepEnteredMs > 0 &&
            (now - _sleepEnteredMs >= kBatteryScreenOffAfterSleep)) {
            _screenOff = true;
            led.playOff();
            face.setScreenOff(true);
            Serial.println(F("[power] Battery sleep -> screen off."));
        } else if (t.charging && _screenOff) {
            _screenOff = false;
            face.setScreenOff(false);
        }
        return;
    }

    if (_screenOff) {
        _screenOff = false;
        face.setScreenOff(false);
    }

    if (hw.isPresetRunning()) {
        return;
    }
    if (static_cast<int32_t>(now - _yieldUntilMs) < 0) {
        return;
    }

    // Subtle natural eye gaze shifts (both Active and Idle)
    if (static_cast<int32_t>(now - _nextGlanceMs) >= 0) {
        float gx      = (static_cast<int>(esp_random() % 121) - 60) / 100.0f;
        float gy      = (static_cast<int>(esp_random() % 81) - 40) / 100.0f;
        face.setGaze(gx, gy);
        uint32_t base = (_mode == PowerMode::Idle) ? 6000 : 3500;
        _nextGlanceMs = now + base + (esp_random() % 5500);
    }

    // Occasional gentle head micro-glances: only when plugged in (save battery when unplugged)
    if (t.charging && static_cast<int32_t>(now - _nextMicroHeadMs) >= 0) {
        float pan        = static_cast<float>(static_cast<int>(esp_random() % 29) - 14);
        float tilt       = static_cast<float>(static_cast<int>(esp_random() % 13) - 4);
        hw.moveHead(true, pan, true, tilt, 0.22f, true);
        uint32_t base    = (_mode == PowerMode::Idle) ? 35000 : 16000;
        _nextMicroHeadMs = now + base + (esp_random() % 20000);
    }
}
