#pragma once

#include <Arduino.h>
#include <functional>

struct HardwareTelemetry {
    int battery_pct  = -1;
    bool charging    = false;
    float pan_deg    = 0.0f;
    float tilt_deg   = 0.0f;
    int ambient_lux  = -1;
    int proximity    = -1;
};

using SensorEventCallback = std::function<void(const char* kind, const String& jsonData)>;

class HardwareController {
public:
    void begin(float panOffsetDeg, float pitchZeroDeg);
    void update();

    void setCalibration(float panOffsetDeg, float pitchZeroDeg);
    void calibrateCurrentAsHome();

    bool moveHead(bool hasPan, float panDeg, bool hasTilt, float tiltDeg, float speed01, bool releaseAfter);
    bool playPreset(const String& preset, float speed01, bool releaseAfter);
    bool isPresetRunning() const { return _presetActive; }
    float targetPanDeg() const { return _lastPanDeg; }
    float targetTiltDeg() const { return _lastTiltDeg; }
    bool consumeMotionSettled();

    HardwareTelemetry readTelemetry();
    void onEvent(SensorEventCallback cb) { _eventCb = std::move(cb); }
    void reinitAfterCamera();

    bool isBootPortalHoldDetected();

private:
    struct MotionStep {
        float pan;
        float tilt;
        float speed;
        uint32_t holdMs;
    };

    static constexpr int kMaxPresetSteps = 8;

    float _panOffsetDeg  = 0.0f;
    float _pitchZeroDeg  = 15.0f;
    float _lastPanDeg    = 0.0f;
    float _lastTiltDeg   = 0.0f;

    bool _motionTracking     = false;
    bool _motionSettled      = false;
    uint32_t _motionStartMs  = 0;

    MotionStep _presetSteps[kMaxPresetSteps];
    int _presetCount         = 0;
    int _presetIndex         = 0;
    bool _presetActive       = false;
    bool _presetReleaseAfter = true;
    uint32_t _presetNextMs   = 0;

    // Real-time low-latency touch state machine
    bool _touchActive          = false;
    bool _touchGestureEmitted  = false;
    uint8_t _touchPressStreak  = 0;
    uint32_t _touchStartMs     = 0;
    uint32_t _touchLastSeenMs  = 0;
    uint32_t _lastClickUpMs    = 0;
    uint8_t _touchPeakZones[3] = {0, 0, 0};
    int _touchFirstZone        = -1;
    int _touchLastZone         = -1;
    int _touchZoneChanges      = 0;

    bool _ltrAvailable       = false;
    int _lastLux             = -1;
    int _lastProx            = -1;
    bool _proxNear           = false;
    uint32_t _lastEnvPollMs  = 0;
    uint32_t _lastLightEvtMs = 0;

    uint32_t _lastImuPollMs  = 0;
    uint32_t _lastShakeMs    = 0;
    uint32_t _lastPickupMs   = 0;
    bool _wasPickedUp        = false;
    float _prevAx = 0, _prevAy = 0, _prevAz = 1.0f;
    bool _imuPrimed          = false;

    SensorEventCallback _eventCb;

    void initLtr553();
    void pollTouch(uint32_t now);
    void pollImu(uint32_t now);
    void pollEnv(uint32_t now);
    void updatePreset(uint32_t now);
    void updateMotionTracking(uint32_t now);
    void applyAngles(float panDeg, float tiltDeg, float speed01, bool releaseAfter);
    void emit(const char* kind, const String& jsonData);
};
