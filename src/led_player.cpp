#include "led_player.h"

#include <M5StackChan.h>
#include <cmath>
#include <cstring>

namespace {
constexpr uint32_t kRefreshIntervalMs = 33;  // ~30 FPS, gentle on PY32 I2C bus

uint8_t hexNibble(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(10 + (c - 'a'));
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(10 + (c - 'A'));
    return 0;
}
}  // namespace

void LedPlayer::begin() {
    memset(_startColors, 0, sizeof(_startColors));
    memset(_currentColors, 0, sizeof(_currentColors));
    playOff();
}

bool LedPlayer::parseHexColor(const char* hex, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (!hex) return false;
    if (hex[0] == '#') hex++;
    if (strlen(hex) != 6) return false;
    r = static_cast<uint8_t>((hexNibble(hex[0]) << 4) | hexNibble(hex[1]));
    g = static_cast<uint8_t>((hexNibble(hex[2]) << 4) | hexNibble(hex[3]));
    b = static_cast<uint8_t>((hexNibble(hex[4]) << 4) | hexNibble(hex[5]));
    return true;
}

bool LedPlayer::playFromJson(const JsonObjectConst& params, String& outName) {
    const char* name = params["name"] | "custom";
    outName          = name;

    if (outName == "off") {
        playOff();
        return true;
    }

    JsonArrayConst steps = params["steps"].as<JsonArrayConst>();
    if (steps.isNull() || steps.size() == 0) {
        return false;
    }

    int count = 0;
    for (JsonObjectConst stepObj : steps) {
        if (count >= kMaxSteps) break;
        JsonArrayConst colors = stepObj["colors"].as<JsonArrayConst>();
        if (colors.isNull() || colors.size() != kLedCount) {
            return false;
        }
        LedKeyframe& kf = _steps[count];
        for (int i = 0; i < kLedCount; ++i) {
            const char* hex = colors[i] | "#000000";
            uint8_t r = 0, g = 0, b = 0;
            parseHexColor(hex, r, g, b);
            kf.colors[i][0] = r;
            kf.colors[i][1] = g;
            kf.colors[i][2] = b;
        }
        const char* trans = stepObj["transition"] | "fade";
        kf.fade           = (strcmp(trans, "step") != 0);
        uint32_t ms       = stepObj["ms"] | 500;
        if (ms < 50) ms   = 50;
        if (ms > 60000) ms = 60000;
        kf.ms = ms;
        count++;
    }

    if (count == 0) {
        return false;
    }

    _stepCount      = count;
    _currentStep    = 0;
    _brightness     = static_cast<uint8_t>(constrain(params["brightness"] | 40, 0, 100));
    _remainingLoops = max(0, params["loop"] | 0);
    uint32_t durMs  = params["duration_ms"] | 0;
    uint32_t now    = millis();
    _stepStartMs    = now;
    _scriptExpireMs = durMs > 0 ? (now + durMs) : 0;
    _playingScript  = true;
    _scriptName     = outName;
    memcpy(_startColors, _currentColors, sizeof(_currentColors));
    return true;
}

void LedPlayer::playOff() {
    _playingScript  = false;
    _stepCount      = 0;
    _scriptExpireMs = 0;
    _scriptName     = "off";
    memset(_currentColors, 0, sizeof(_currentColors));
    M5StackChan.showRgbColor(0, 0, 0);
}

void LedPlayer::setHostThinking(bool thinking) {
    _hostThinking = thinking;
}

void LedPlayer::setPortalMode(bool active) {
    _portalMode = active;
}

void LedPlayer::setDimmed(bool dimmed) {
    _dimmed = dimmed;
}

void LedPlayer::pushToHardware(const uint8_t rgb[kLedCount][3], uint8_t brightness) {
    float scale = (static_cast<float>(brightness) / 100.0f) * (_dimmed ? 0.35f : 1.0f);
    for (int i = 0; i < kLedCount; ++i) {
        uint8_t r = static_cast<uint8_t>(roundf(rgb[i][0] * scale));
        uint8_t g = static_cast<uint8_t>(roundf(rgb[i][1] * scale));
        uint8_t b = static_cast<uint8_t>(roundf(rgb[i][2] * scale));
        M5StackChan.setRgbColor(static_cast<uint8_t>(i), r, g, b);
    }
    M5StackChan.refreshRgb();
}

void LedPlayer::renderAmbient(uint32_t now) {
    uint8_t frame[kLedCount][3];
    memset(frame, 0, sizeof(frame));

    if (_portalMode) {
        float phase = (sinf(static_cast<float>(now) * 0.004f) + 1.0f) * 0.5f;
        uint8_t b   = static_cast<uint8_t>(25 + phase * 120);
        for (int i = 0; i < kLedCount; ++i) {
            frame[i][1] = b / 3;
            frame[i][2] = b;
        }
        memcpy(_currentColors, frame, sizeof(frame));
        pushToHardware(frame, 45);
        return;
    }

    if (_hostThinking) {
        // Gentle cyan chasing wave while Tentacle is reasoning
        float head = fmodf(static_cast<float>(now) * 0.008f, static_cast<float>(kLedCount));
        for (int i = 0; i < kLedCount; ++i) {
            float d = fabsf(static_cast<float>(i) - head);
            if (d > kLedCount * 0.5f) d = kLedCount - d;
            float glow = max(0.08f, 1.0f - d * 0.32f);
            frame[i][0] = static_cast<uint8_t>(20 * glow);
            frame[i][1] = static_cast<uint8_t>(185 * glow);
            frame[i][2] = static_cast<uint8_t>(240 * glow);
        }
        memcpy(_currentColors, frame, sizeof(frame));
        pushToHardware(frame, 45);
        return;
    }
}

void LedPlayer::update() {
    uint32_t now = millis();
    if (now - _lastRefreshMs < kRefreshIntervalMs) {
        return;
    }
    _lastRefreshMs = now;

    if (_portalMode) {
        renderAmbient(now);
        return;
    }

    if (_playingScript && _stepCount > 0) {
        if (_scriptExpireMs > 0 && static_cast<int32_t>(now - _scriptExpireMs) >= 0) {
            playOff();
            return;
        }

        const LedKeyframe& kf = _steps[_currentStep];
        uint32_t elapsed      = now - _stepStartMs;
        float t               = kf.ms > 0 ? min(1.0f, static_cast<float>(elapsed) / static_cast<float>(kf.ms)) : 1.0f;

        for (int i = 0; i < kLedCount; ++i) {
            if (!kf.fade) {
                _currentColors[i][0] = kf.colors[i][0];
                _currentColors[i][1] = kf.colors[i][1];
                _currentColors[i][2] = kf.colors[i][2];
            } else {
                for (int c = 0; c < 3; ++c) {
                    float a = static_cast<float>(_startColors[i][c]);
                    float b = static_cast<float>(kf.colors[i][c]);
                    _currentColors[i][c] = static_cast<uint8_t>(roundf(a + (b - a) * t));
                }
            }
        }
        pushToHardware(_currentColors, _brightness);

        if (elapsed >= kf.ms) {
            memcpy(_startColors, kf.colors, sizeof(_startColors));
            _currentStep++;
            _stepStartMs = now;
            if (_currentStep >= _stepCount) {
                if (_remainingLoops > 0) {
                    _remainingLoops--;
                    if (_remainingLoops == 0) {
                        _playingScript = false;
                        return;
                    }
                }
                _currentStep = 0;
            }
        }
        return;
    }

    if (_hostThinking) {
        renderAmbient(now);
    }
}
