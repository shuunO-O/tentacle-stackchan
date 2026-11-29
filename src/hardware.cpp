#include "hardware.h"

#include <M5StackChan.h>
#include <cmath>

namespace {
// Hardware safety limits in 0.1-degree units (per M5StackChan BSP)
constexpr int kMinYawTenths   = -1280;  // -128.0 deg
constexpr int kMaxYawTenths   = 1280;   // +128.0 deg
constexpr int kMinPitchTenths = 50;     // 5.0 deg hard floor (avoid stall at 0)
constexpr int kMaxPitchTenths = 850;    // 85.0 deg hard ceiling (avoid stall at 90)

// CoreS3 onboard LTR-553ALS-WA proximity & ambient light sensor (internal I2C)
constexpr uint8_t kLtr553Addr        = 0x23;
constexpr uint8_t kLtrRegAlsContr    = 0x80;
constexpr uint8_t kLtrRegPsContr     = 0x81;
constexpr uint8_t kLtrRegAlsMeasRate = 0x85;
constexpr uint8_t kLtrRegAlsDataCh1  = 0x88;
constexpr uint8_t kLtrRegAlsPsStatus = 0x8C;
constexpr uint8_t kLtrRegPsData0     = 0x8D;
}  // namespace

void HardwareController::begin(float panOffsetDeg, float pitchZeroDeg) {
    _panOffsetDeg = panOffsetDeg;
    _pitchZeroDeg = constrain(pitchZeroDeg, 15.0f, 65.0f);

    M5StackChan.begin();
    M5StackChan.Motion.setAutoTorqueReleaseEnabled(true);
    M5StackChan.Motion.setAutoAngleSyncEnabled(false);

    initLtr553();

    // Gently settle near neutral pose on boot
    applyAngles(0.0f, 0.0f, 0.35f, true);
}

void HardwareController::setCalibration(float panOffsetDeg, float pitchZeroDeg) {
    _panOffsetDeg = panOffsetDeg;
    _pitchZeroDeg = constrain(pitchZeroDeg, 15.0f, 65.0f);
}

void HardwareController::calibrateCurrentAsHome() {
    M5StackChan.Motion.setCurrentPostionAsHome();
    _lastPanDeg  = 0.0f;
    _lastTiltDeg = 0.0f;
}

bool HardwareController::isBootPortalHoldDetected() {
    // Hold top touch sensor for ~1.2s right after boot to force AP setup portal
    uint32_t start = millis();
    int hits       = 0;
    while (millis() - start < 1200) {
        M5StackChan.update();
        const auto& intens = M5StackChan.TouchSensor.getIntensities();
        if (intens[0] > 0 || intens[1] > 0 || intens[2] > 0) {
            hits++;
        } else if (millis() - start > 300 && hits < 3) {
            return false;
        }
        delay(40);
    }
    return hits >= 15;
}

void HardwareController::applyAngles(float panDeg, float tiltDeg, float speed01, bool releaseAfter) {
    float clampedPan  = constrain(panDeg, -180.0f, 180.0f);
    float clampedTilt = constrain(tiltDeg, -10.0f, 70.0f);

    // BSP convention: +X = left, -X = right; Protocol convention: -pan = left, +pan = right.
    int yawTenths   = static_cast<int>(roundf(-(clampedPan + _panOffsetDeg) * 10.0f));
    yawTenths       = constrain(yawTenths, kMinYawTenths, kMaxYawTenths);

    // BSP Y range is 0..900 (0=horizontal, 900=up). Safe hard clamp: 50..850 (5..85 deg).
    int pitchTenths = static_cast<int>(roundf((_pitchZeroDeg + clampedTilt) * 10.0f));
    pitchTenths     = constrain(pitchTenths, kMinPitchTenths, kMaxPitchTenths);

    int bspSpeed    = constrain(static_cast<int>(roundf(220.0f + constrain(speed01, 0.1f, 1.0f) * 730.0f)), 220, 950);

    M5StackChan.setServoPowerEnabled(true);
    M5StackChan.Motion.setAutoTorqueReleaseEnabled(releaseAfter);
    M5StackChan.Motion.move(yawTenths, pitchTenths, bspSpeed);

    _lastPanDeg     = -static_cast<float>(yawTenths) / 10.0f - _panOffsetDeg;
    _lastTiltDeg    = static_cast<float>(pitchTenths) / 10.0f - _pitchZeroDeg;
    _motionTracking = true;
    _motionSettled  = false;
    _motionStartMs  = millis();
}

bool HardwareController::consumeMotionSettled() {
    if (!_motionSettled) return false;
    _motionSettled = false;
    return true;
}

void HardwareController::updateMotionTracking(uint32_t now) {
    if (!_motionTracking || _presetActive) return;
    uint32_t elapsed = now - _motionStartMs;
    if (elapsed < 220) return;
    if (!M5StackChan.Motion.isMoving() || elapsed >= 2200) {
        _motionTracking = false;
        _motionSettled  = true;
    }
}

bool HardwareController::moveHead(bool hasPan, float panDeg, bool hasTilt, float tiltDeg, float speed01, bool releaseAfter) {
    _presetActive = false;
    float targetPan  = hasPan ? panDeg : _lastPanDeg;
    float targetTilt = hasTilt ? tiltDeg : _lastTiltDeg;
    applyAngles(targetPan, targetTilt, speed01, releaseAfter);
    return true;
}

bool HardwareController::playPreset(const String& preset, float speed01, bool releaseAfter) {
    float spd           = constrain(speed01, 0.1f, 1.0f);
    _presetCount        = 0;
    _presetIndex        = 0;
    _presetReleaseAfter = releaseAfter;

    auto add = [&](float p, float t, float s, uint32_t ms) {
        if (_presetCount < kMaxPresetSteps) {
            _presetSteps[_presetCount++] = {p, t, s, ms};
        }
    };

    if (preset == "center") {
        add(0.0f, 0.0f, spd, 400);
    } else if (preset == "nod") {
        float p = _lastPanDeg;
        float s = max(spd, 0.65f);
        add(p, 22.0f, s, 260);
        add(p, -6.0f, s, 260);
        add(p, 18.0f, s, 260);
        add(p, 0.0f, spd, 320);
    } else if (preset == "shake") {
        float t = _lastTiltDeg;
        float s = max(spd, 0.65f);
        add(-24.0f, t, s, 250);
        add(24.0f, t, s, 260);
        add(-20.0f, t, s, 250);
        add(0.0f, t, spd, 320);
    } else if (preset == "tilt_head") {
        add(-18.0f, 14.0f, spd, 600);
    } else if (preset == "look_around") {
        add(-38.0f, 8.0f, spd, 650);
        add(38.0f, 12.0f, spd, 700);
        add(0.0f, 0.0f, spd, 450);
    } else {
        return false;
    }

    _presetActive = (_presetCount > 0);
    _presetNextMs = millis();
    updatePreset(millis());
    return true;
}

void HardwareController::updatePreset(uint32_t now) {
    if (!_presetActive) return;
    if (static_cast<int32_t>(now - _presetNextMs) < 0) return;

    if (_presetIndex >= _presetCount) {
        _presetActive = false;
        M5StackChan.Motion.setAutoTorqueReleaseEnabled(_presetReleaseAfter);
        return;
    }

    const MotionStep& step = _presetSteps[_presetIndex++];
    bool isLast            = (_presetIndex >= _presetCount);
    applyAngles(step.pan, step.tilt, step.speed, isLast ? _presetReleaseAfter : false);
    _presetNextMs = now + step.holdMs;
}

void HardwareController::initLtr553() {
    // Enable ALS (active mode, 8x gain for reading through CoreS3 dark glass) + 100ms integration
    bool ok1 = M5.In_I2C.writeRegister8(kLtr553Addr, kLtrRegAlsContr, 0x0D, 400000);
    bool ok2 = M5.In_I2C.writeRegister8(kLtr553Addr, kLtrRegAlsMeasRate, 0x03, 400000);
    bool ok3 = M5.In_I2C.writeRegister8(kLtr553Addr, kLtrRegPsContr, 0x03, 400000);
    _ltrAvailable = (ok1 && ok2 && ok3);
}

void HardwareController::reinitAfterCamera() {
    // Re-acquire internal I2C after esp_camera_deinit() and restore onboard sensors
    M5.In_I2C.begin();
    delay(15);
    initLtr553();
    M5StackChan.TouchSensor.recalibrate();
}

void HardwareController::emit(const char* kind, const String& jsonData) {
    if (_eventCb) {
        _eventCb(kind, jsonData);
    }
}

void HardwareController::pollTouch(uint32_t now) {
    auto& ts           = M5StackChan.TouchSensor;
    const auto& intens = ts.getIntensities();
    bool anyNow        = (intens[0] > 0 || intens[1] > 0 || intens[2] > 0);

    auto pickPrimaryZone = [&]() -> int {
        int best = -1;
        uint8_t bestVal = 0;
        for (int i = 0; i < 3; ++i) {
            if (intens[i] > bestVal) {
                bestVal = intens[i];
                best    = i;
            }
        }
        return best;
    };

    if (anyNow) {
        _touchLastSeenMs = now;
        if (!_touchActive) {
            if (_touchPressStreak < 255) _touchPressStreak++;
            if (_touchPressStreak >= 2) {
                _touchActive         = true;
                _touchGestureEmitted = false;
                _touchStartMs        = now;
                _touchZoneChanges    = 0;
                for (int i = 0; i < 3; ++i) {
                    _touchPeakZones[i] = intens[i];
                }
                int z           = pickPrimaryZone();
                _touchFirstZone = z;
                _touchLastZone  = z;
                emit("touch_start", F("{}"));
            }
            return;
        }

        // Ongoing touch: accumulate peaks and track stroke trajectory
        for (int i = 0; i < 3; ++i) {
            if (intens[i] > _touchPeakZones[i]) {
                _touchPeakZones[i] = intens[i];
            }
        }
        int z = pickPrimaryZone();
        if (z >= 0 && z != _touchLastZone) {
            _touchLastZone = z;
            _touchZoneChanges++;
        }

        uint32_t heldMs = now - _touchStartMs;
        if (!_touchGestureEmitted) {
            bool bspFwd  = ts.wasSwipedForward();
            bool bspBack = ts.wasSwipedBackward();
            bool spanned = (_touchFirstZone == 0 && _touchLastZone == 2 && _touchPeakZones[1] > 0 && heldMs >= 60);
            bool revSpan = (_touchFirstZone == 2 && _touchLastZone == 0 && _touchPeakZones[1] > 0 && heldMs >= 60);

            if (bspFwd || spanned) {
                _touchGestureEmitted = true;
                char buf[96];
                snprintf(buf, sizeof(buf), "{\"gesture\":\"swipe_forward\",\"zones\":[%u,%u,%u]}",
                         _touchPeakZones[0], _touchPeakZones[1], _touchPeakZones[2]);
                emit("swipe_forward", String(buf));
            } else if (bspBack || revSpan) {
                _touchGestureEmitted = true;
                char buf[96];
                snprintf(buf, sizeof(buf), "{\"gesture\":\"swipe_backward\",\"zones\":[%u,%u,%u]}",
                         _touchPeakZones[0], _touchPeakZones[1], _touchPeakZones[2]);
                emit("swipe_backward", String(buf));
            } else if (_touchZoneChanges >= 2 && heldMs >= 180) {
                _touchGestureEmitted = true;
                char buf[96];
                snprintf(buf, sizeof(buf), "{\"gesture\":\"pet\",\"zones\":[%u,%u,%u]}",
                         _touchPeakZones[0], _touchPeakZones[1], _touchPeakZones[2]);
                emit("touch_head", String(buf));
            } else if (heldMs >= 750) {
                _touchGestureEmitted = true;
                char buf[96];
                snprintf(buf, sizeof(buf), "{\"gesture\":\"hold\",\"zones\":[%u,%u,%u]}",
                         _touchPeakZones[0], _touchPeakZones[1], _touchPeakZones[2]);
                emit("touch_head", String(buf));
            }
        }
        return;
    }

    // No touch sampled right now
    _touchPressStreak = 0;
    if (!_touchActive) return;

    // 70ms release debounce so light strokes don't split into multiple clicks
    if (now - _touchLastSeenMs < 70) return;

    _touchActive = false;
    emit("touch_end", F("{}"));

    if (!_touchGestureEmitted) {
        bool isDouble = (_lastClickUpMs > 0 && (now - _lastClickUpMs) <= 450);
        _lastClickUpMs = isDouble ? 0 : now;
        char buf[96];
        snprintf(buf, sizeof(buf), "{\"gesture\":\"%s\",\"zones\":[%u,%u,%u]}",
                 isDouble ? "double_click" : "click",
                 _touchPeakZones[0], _touchPeakZones[1], _touchPeakZones[2]);
        emit("touch_head", String(buf));
    }
}

void HardwareController::pollImu(uint32_t now) {
    if (now - _lastImuPollMs < 80) return;
    _lastImuPollMs = now;

    if (!M5.Imu.isEnabled()) return;
    float ax = 0, ay = 0, az = 0;
    if (!M5.Imu.getAccelData(&ax, &ay, &az)) return;

    if (!_imuPrimed) {
        _prevAx = ax;
        _prevAy = ay;
        _prevAz = az;
        _imuPrimed = true;
        return;
    }

    float delta = fabsf(ax - _prevAx) + fabsf(ay - _prevAy) + fabsf(az - _prevAz);
    _prevAx = ax;
    _prevAy = ay;
    _prevAz = az;

    if (delta > 1.85f && (now - _lastShakeMs > 2500)) {
        _lastShakeMs = now;
        char buf[64];
        snprintf(buf, sizeof(buf), "{\"intensity\":%.2f}", delta);
        emit("shake", String(buf));
        return;
    }

    // Detect significant tilt/pickup when device is no longer resting upright
    float norm = sqrtf(ax * ax + ay * ay + az * az);
    bool tilted = (norm > 0.5f) && (fabsf(ay) < 0.55f && fabsf(az) < 0.55f);
    if (tilted && !_wasPickedUp && (now - _lastPickupMs > 3000)) {
        _wasPickedUp  = true;
        _lastPickupMs = now;
        char buf[96];
        snprintf(buf, sizeof(buf), "{\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f}", ax, ay, az);
        emit("pickup", String(buf));
    } else if (!tilted) {
        _wasPickedUp = false;
    }
}

void HardwareController::pollEnv(uint32_t now) {
    if (!_ltrAvailable || (now - _lastEnvPollMs < 500)) return;
    _lastEnvPollMs = now;

    uint8_t status = 0;
    if (!M5.In_I2C.readRegister(kLtr553Addr, kLtrRegAlsPsStatus, &status, 1, 400000)) {
        return;
    }

    // Bit 7 = ALS Data Invalid (1 = invalid), Bit 2 = ALS New Data
    if ((status & 0x80) == 0 && (status & 0x04) != 0) {
        uint8_t alsBuf[4] = {};
        if (M5.In_I2C.readRegister(kLtr553Addr, kLtrRegAlsDataCh1, alsBuf, 4, 400000)) {
            uint16_t ch1 = static_cast<uint16_t>(alsBuf[0] | (alsBuf[1] << 8));
            uint16_t ch0 = static_cast<uint16_t>(alsBuf[2] | (alsBuf[3] << 8));
            if (ch0 < 60000 && ch1 < 60000) {
                int lux = static_cast<int>((static_cast<uint32_t>(ch0) + static_cast<uint32_t>(ch1)) / 2);
                if (_lastLux >= 0 && (now - _lastLightEvtMs > 15000)) {
                    int diff = abs(lux - _lastLux);
                    if ((_lastLux >= 40 && lux < 10) || (_lastLux < 10 && lux >= 40) || diff > 300) {
                        _lastLightEvtMs = now;
                        char buf[64];
                        snprintf(buf, sizeof(buf), "{\"lux\":%d,\"prev_lux\":%d}", lux, _lastLux);
                        emit("light_change", String(buf));
                    }
                }
                _lastLux = lux;
            }
        }
    }

    uint8_t psBuf[2] = {};
    if (M5.In_I2C.readRegister(kLtr553Addr, kLtrRegPsData0, psBuf, 2, 400000)) {
        int prox = static_cast<int>((psBuf[0] | ((psBuf[1] & 0x07) << 8)));
        _lastProx = prox;
        if (!_proxNear && prox > 220) {
            _proxNear = true;
            char buf[48];
            snprintf(buf, sizeof(buf), "{\"proximity\":%d}", prox);
            emit("proximity_near", String(buf));
        } else if (_proxNear && prox < 90) {
            _proxNear = false;
            char buf[48];
            snprintf(buf, sizeof(buf), "{\"proximity\":%d}", prox);
            emit("proximity_away", String(buf));
        }
    }
}

void HardwareController::update() {
    M5StackChan.update();
    uint32_t now = millis();
    updatePreset(now);
    updateMotionTracking(now);
    pollTouch(now);
    pollImu(now);
    pollEnv(now);
}

HardwareTelemetry HardwareController::readTelemetry() {
    HardwareTelemetry t;
    float v = M5StackChan.getBatteryVoltage();
    float i = M5StackChan.getBatteryCurrent();
    if (v > 2.5f && v < 5.0f) {
        int pct = static_cast<int>(roundf((v - 3.30f) / (4.18f - 3.30f) * 100.0f));
        t.battery_pct = constrain(pct, 0, 100);
    } else {
        t.battery_pct = M5.Power.getBatteryLevel();
    }
    t.charging    = (i < -0.02f) || M5.Power.isCharging();
    t.pan_deg     = -static_cast<float>(M5StackChan.Motion.getCurrentXAngle()) / 10.0f - _panOffsetDeg;
    t.tilt_deg    = static_cast<float>(M5StackChan.Motion.getCurrentYAngle()) / 10.0f - _pitchZeroDeg;
    t.ambient_lux = _lastLux;
    t.proximity   = _lastProx;
    return t;
}
