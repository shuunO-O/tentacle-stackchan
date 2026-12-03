#pragma once

#include <Arduino.h>
#include <M5GFX.h>

enum class NetIndicator : uint8_t {
    Offline,
    Connecting,
    OnlineWifi,
    OnlineBle,
    BleStandby,
    Pairing,
};

class FaceRenderer {
public:
    void begin();
    void update();

    void setMood(const String& mood, float gazeX, float gazeY, uint32_t durationMs = 0);
    void setGaze(float gazeX, float gazeY);
    void setText(const String& text, uint32_t durationMs = 8000);
    void clearText();
    void setThinking(bool thinking);
    void setNetIndicator(NetIndicator status);
    void setBrightness(uint8_t brightness);
    void setFrameIntervalMs(uint32_t intervalMs);
    void setLowBatteryIndicator(bool lowBattery);

    void setPaused(bool paused);
    bool isPaused() const { return _paused; }

    void setScreenOff(bool off);
    bool isScreenOff() const { return _screenOff; }

    const String& currentMood() const { return _mood; }
    const String& currentText() const { return _text; }

private:
    M5Canvas _canvas;
    bool _canvasReady    = false;
    bool _paused         = false;
    bool _screenOff      = false;
    uint8_t _brightness  = 180;
    bool _thinking       = false;
    NetIndicator _net    = NetIndicator::Offline;

    String _mood         = "neutral";
    String _baseMood     = "neutral";
    uint32_t _moodExpire = 0;

    float _gazeX         = 0.0f;
    float _gazeY         = 0.0f;
    float _targetGazeX   = 0.0f;
    float _targetGazeY   = 0.0f;

    String _text;
    uint32_t _textExpire = 0;

    uint32_t _lastDrawMs  = 0;
    uint32_t _frameMs     = 33;
    bool _lowBattery      = false;
    uint32_t _nextBlinkMs = 0;
    uint32_t _blinkEndMs  = 0;
    bool _blinking        = false;

    void drawFace(uint32_t now);
    void drawEyes(int cxL, int cxR, int cy, int dx, int dy, const String& mood, bool blinking);
    void drawMouth(int cx, int cy, const String& mood, uint32_t now);
    void drawExtras(int cxL, int cxR, int cy, const String& mood, uint32_t now);
};
