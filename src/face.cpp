#include "face.h"

#include <M5StackChan.h>
#include <cmath>

namespace {
constexpr int kW = 320;
constexpr int kH = 240;
}  // namespace

void FaceRenderer::begin() {
    auto& disp = M5StackChan.Display();
    disp.setRotation(0);
    disp.setBrightness(180);
    disp.fillScreen(TFT_BLACK);

    _canvas.setColorDepth(16);
    _canvas.setPsram(true);
    _canvasReady = _canvas.createSprite(kW, kH);
    _nextBlinkMs = millis() + 2500;
}

void FaceRenderer::setMood(const String& mood, float gazeX, float gazeY, uint32_t durationMs) {
    _mood        = mood;
    _targetGazeX = constrain(gazeX, -1.0f, 1.0f);
    _targetGazeY = constrain(gazeY, -1.0f, 1.0f);
    _moodExpire  = durationMs > 0 ? (millis() + durationMs) : 0;
}

void FaceRenderer::setGaze(float gazeX, float gazeY) {
    _targetGazeX = constrain(gazeX, -1.0f, 1.0f);
    _targetGazeY = constrain(gazeY, -1.0f, 1.0f);
}

void FaceRenderer::setText(const String& text, uint32_t durationMs) {
    _text       = text;
    _textExpire = durationMs > 0 ? (millis() + durationMs) : 0;
}

void FaceRenderer::clearText() {
    _text       = "";
    _textExpire = 0;
}

void FaceRenderer::setThinking(bool thinking) {
    _thinking = thinking;
}

void FaceRenderer::setNetIndicator(NetIndicator status) {
    _net = status;
}

void FaceRenderer::setBrightness(uint8_t brightness) {
    _brightness = brightness;
    if (!_screenOff) {
        M5StackChan.Display().setBrightness(_brightness);
    }
}

void FaceRenderer::setFrameIntervalMs(uint32_t intervalMs) {
    _frameMs = constrain(intervalMs, 33u, 1000u);
}

void FaceRenderer::setLowBatteryIndicator(bool lowBattery) {
    _lowBattery = lowBattery;
}

void FaceRenderer::setPaused(bool paused) {
    _paused = paused;
    if (!paused && !_screenOff) {
        M5StackChan.Display().setBrightness(_brightness);
        _lastDrawMs = 0;
    }
}

void FaceRenderer::setScreenOff(bool off) {
    if (_screenOff == off) return;
    _screenOff = off;
    auto& disp = M5StackChan.Display();
    if (_screenOff) {
        disp.setBrightness(0);
        disp.fillScreen(TFT_BLACK);
    } else {
        disp.setBrightness(_brightness);
        _lastDrawMs = 0;
    }
}

void FaceRenderer::update() {
    if (_paused || _screenOff) {
        return;
    }
    uint32_t now = millis();
    if (now - _lastDrawMs < _frameMs) {
        return;
    }
    _lastDrawMs = now;

    if (_moodExpire > 0 && static_cast<int32_t>(now - _moodExpire) >= 0) {
        _mood       = _baseMood;
        _moodExpire = 0;
    }
    if (_textExpire > 0 && static_cast<int32_t>(now - _textExpire) >= 0) {
        _text       = "";
        _textExpire = 0;
    }

    // Smooth gaze interpolation
    _gazeX += (_targetGazeX - _gazeX) * 0.22f;
    _gazeY += (_targetGazeY - _gazeY) * 0.22f;

    // Periodic blinking
    if (!_blinking && static_cast<int32_t>(now - _nextBlinkMs) >= 0) {
        _blinking   = true;
        _blinkEndMs = now + 130;
    } else if (_blinking && static_cast<int32_t>(now - _blinkEndMs) >= 0) {
        _blinking    = false;
        _nextBlinkMs = now + 2400 + (esp_random() % 3600);
    }

    drawFace(now);
}

void FaceRenderer::drawEyes(int cxL, int cxR, int cy, int dx, int dy, const String& mood, bool blinking) {
    uint16_t fg = TFT_WHITE;
    int lx      = cxL + dx;
    int rx      = cxR + dx;
    int ey      = cy + dy;

    if (blinking || mood == "sleepy") {
        _canvas.fillRoundRect(lx - 14, ey - 2, 28, 5, 2, fg);
        _canvas.fillRoundRect(rx - 14, ey - 2, 28, 5, 2, fg);
        return;
    }

    if (mood == "happy") {
        // Joyful upward arcs ^_^
        for (int t = 0; t < 4; ++t) {
            _canvas.drawArc(lx, ey + 6, 14 - t, 12 - t, 200, 340, fg);
            _canvas.drawArc(rx, ey + 6, 14 - t, 12 - t, 200, 340, fg);
        }
        return;
    }

    if (mood == "surprised") {
        _canvas.fillCircle(lx, ey, 12, fg);
        _canvas.fillCircle(rx, ey, 12, fg);
        _canvas.fillCircle(lx + dx / 3, ey + dy / 3, 4, TFT_BLACK);
        _canvas.fillCircle(rx + dx / 3, ey + dy / 3, 4, TFT_BLACK);
        return;
    }

    // Default circular Stack-chan eyes
    _canvas.fillCircle(lx, ey, 9, fg);
    _canvas.fillCircle(rx, ey, 9, fg);

    if (mood == "angry") {
        _canvas.fillTriangle(lx - 13, ey - 14, lx + 13, ey - 4, lx + 13, ey - 14, TFT_BLACK);
        _canvas.fillTriangle(rx + 13, ey - 14, rx - 13, ey - 4, rx - 13, ey - 14, TFT_BLACK);
    } else if (mood == "sad") {
        _canvas.fillTriangle(lx - 13, ey - 14, lx - 13, ey - 3, lx + 12, ey - 14, TFT_BLACK);
        _canvas.fillTriangle(rx + 13, ey - 14, rx + 13, ey - 3, rx - 12, ey - 14, TFT_BLACK);
    } else if (mood == "doubt") {
        _canvas.fillRect(lx - 12, ey - 12, 24, 7, TFT_BLACK);
        _canvas.fillRect(rx - 12, ey - 10, 24, 5, TFT_BLACK);
    } else if (mood == "thinking") {
        _canvas.fillCircle(lx + 3, ey - 4, 3, 0x56BF);
        _canvas.fillCircle(rx + 3, ey - 4, 3, 0x56BF);
    }
}

void FaceRenderer::drawMouth(int cx, int cy, const String& mood, uint32_t now) {
    uint16_t fg = TFT_WHITE;
    if (mood == "happy") {
        _canvas.fillArc(cx, cy - 2, 18, 0, 10, 170, fg);
    } else if (mood == "sad") {
        for (int t = 0; t < 3; ++t) {
            _canvas.drawArc(cx, cy + 12, 16 - t, 14 - t, 210, 330, fg);
        }
    } else if (mood == "angry") {
        _canvas.fillRoundRect(cx - 18, cy, 36, 5, 2, fg);
        _canvas.fillTriangle(cx - 10, cy, cx + 10, cy, cx, cy - 6, fg);
    } else if (mood == "surprised") {
        _canvas.fillEllipse(cx, cy + 2, 10, 13, fg);
        _canvas.fillEllipse(cx, cy + 2, 5, 8, TFT_BLACK);
    } else if (mood == "sleepy") {
        float breath = (sinf(static_cast<float>(now) * 0.0025f) + 1.0f) * 0.5f;
        int r        = 4 + static_cast<int>(breath * 4);
        _canvas.fillCircle(cx, cy + 2, r, fg);
    } else if (mood == "doubt") {
        _canvas.fillRoundRect(cx - 16, cy, 32, 4, 2, fg);
        _canvas.fillCircle(cx + 15, cy - 2, 3, fg);
    } else if (mood == "shy") {
        _canvas.drawArc(cx - 6, cy - 1, 7, 5, 20, 160, fg);
        _canvas.drawArc(cx + 6, cy - 1, 7, 5, 20, 160, fg);
    } else if (mood == "thinking") {
        int phase = static_cast<int>((now / 260) % 4);
        for (int i = 0; i < 3; ++i) {
            uint16_t c = (i < phase) ? 0x56BF : 0x4208;
            _canvas.fillCircle(cx - 14 + i * 14, cy + 2, 4, c);
        }
    } else {
        // Classic Stack-chan straight bar mouth
        _canvas.fillRoundRect(cx - 26, cy, 52, 6, 3, fg);
    }
}

void FaceRenderer::drawExtras(int cxL, int cxR, int cy, const String& mood, uint32_t now) {
    if (mood == "shy" || mood == "happy") {
        uint16_t pink = 0xFB56;
        _canvas.fillEllipse(cxL - 26, cy + 22, 12, 6, pink);
        _canvas.fillEllipse(cxR + 26, cy + 22, 12, 6, pink);
    }
    if (mood == "doubt") {
        // Cute sweat drop on upper right
        _canvas.fillCircle(262, 56, 7, 0x56BF);
        _canvas.fillTriangle(255, 55, 269, 55, 262, 38, 0x56BF);
    }
    if (mood == "sleepy") {
        int dy = static_cast<int>(sinf(static_cast<float>(now) * 0.003f) * 5.0f);
        _canvas.setFont(&fonts::Font2);
        _canvas.setTextColor(0x9CD3);
        _canvas.setTextDatum(middle_center);
        _canvas.drawString("z", 252, 60 + dy);
        _canvas.drawString("Z", 268, 44 - dy);
    }
}

void FaceRenderer::drawFace(uint32_t now) {
    if (!_canvasReady) return;
    _canvas.fillScreen(TFT_BLACK);

    String activeMood = (_thinking && _mood == "neutral") ? String("thinking") : _mood;
    bool hasText      = !_text.isEmpty();

    int eyeY   = hasText ? 78 : 96;
    int mouthY = hasText ? 124 : 150;
    int dx     = static_cast<int>(roundf(_gazeX * 16.0f));
    int dy     = static_cast<int>(roundf(-_gazeY * 12.0f));

    drawEyes(96, 224, eyeY, dx, dy, activeMood, _blinking);
    drawMouth(kW / 2, mouthY, activeMood, now);
    drawExtras(96, 224, eyeY, activeMood, now);

    // Subtle status indicator dot at top-right
    uint16_t dotColor = 0x632C;
    if (_lowBattery) {
        dotColor = ((now / 700) % 2 == 0) ? 0xF800 : 0x4000;  // red low-battery pulse
    } else if (_net == NetIndicator::OnlineWifi) {
        dotColor = 0x266B;  // emerald green (Wi-Fi)
    } else if (_net == NetIndicator::OnlineBle) {
        dotColor = 0x2D7F;  // bright blue (BLE relay active)
    } else if (_net == NetIndicator::BleStandby) {
        dotColor = ((now / 900) % 2 == 0) ? 0x249F : 0x10A5;  // calm blue pulse (BLE standby)
    } else if (_net == NetIndicator::Connecting) {
        dotColor = ((now / 400) % 2 == 0) ? 0xFD20 : 0x4208;  // amber pulse
    } else if (_net == NetIndicator::Pairing) {
        dotColor = 0x56BF;  // cyan
    }
    _canvas.fillCircle(kW - 14, 14, 4, dotColor);

    if (_thinking) {
        int r = 4 + static_cast<int>((sinf(static_cast<float>(now) * 0.01f) + 1.0f) * 2.0f);
        _canvas.drawCircle(kW - 14, 14, r + 3, 0x56BF);
    }

    // Plain centered subtitle text directly on black screen (no box/border)
    if (hasText) {
        _canvas.setFont(&fonts::efontCN_16);
        _canvas.setTextColor(TFT_WHITE);
        _canvas.setTextDatum(middle_center);

        // Split UTF-8 text into up to 2 centered lines fitting within screen width
        constexpr int kMaxW = kW - 28;
        String lines[2];
        int lineIdx = 0;
        size_t pos  = 0;
        const size_t len = _text.length();
        while (pos < len && lineIdx < 2) {
            uint8_t c = static_cast<uint8_t>(_text[pos]);
            size_t charLen = 1;
            if ((c & 0xE0) == 0xC0) charLen = 2;
            else if ((c & 0xF0) == 0xE0) charLen = 3;
            else if ((c & 0xF8) == 0xF0) charLen = 4;
            if (pos + charLen > len) charLen = len - pos;

            String ch   = _text.substring(pos, pos + charLen);
            String test = lines[lineIdx] + ch;
            if (_canvas.textWidth(test) > kMaxW && !lines[lineIdx].isEmpty()) {
                lineIdx++;
                if (lineIdx >= 2) break;
                lines[lineIdx] = ch;
            } else {
                lines[lineIdx] = test;
            }
            pos += charLen;
        }

        int lineCount = (!lines[1].isEmpty()) ? 2 : 1;
        int baseY     = (lineCount == 2) ? 186 : 198;
        for (int i = 0; i < lineCount; ++i) {
            _canvas.drawString(lines[i], kW / 2, baseY + i * 24);
        }
    }

    _canvas.pushSprite(&M5StackChan.Display(), 0, 0);
}
