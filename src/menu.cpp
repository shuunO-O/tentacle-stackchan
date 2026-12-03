#include "menu.h"

#include <M5StackChan.h>
#include <cstdlib>

namespace {
constexpr int kW                = 320;
constexpr int kH                = 240;
constexpr int kHeaderH          = 38;
constexpr int kCardX            = 18;
constexpr int kCardY            = 46;
constexpr int kCardW            = 284;
constexpr int kCardH            = 158;
constexpr int kDragStartPx      = 18;
constexpr int kSwipeHorizPx     = 34;
constexpr int kSwipeDownPx      = 42;
constexpr uint32_t kAutoCloseMs = 15000;
}  // namespace

void TouchMenu::begin() {
    _canvas.setColorDepth(16);
    _canvas.setPsram(true);
    _canvasReady = _canvas.createSprite(kW, kH);
}

void TouchMenu::openMain(bool waitFingerRelease) {
    _open           = true;
    _view           = View::Main;
    _page           = 0;
    _waitRelease    = waitFingerRelease;
    _wasTouching    = false;
    _dragging       = false;
    _dragOffsetX    = 0;
    _dragOffsetY    = 0;
    _pressedTarget  = PressedTarget::None;
    _confirmReboot  = false;
    _lastInteractMs = millis();
    _dirty          = true;
}

void TouchMenu::openPairing(bool waitFingerRelease) {
    _open           = true;
    _view           = View::Pairing;
    _waitRelease    = waitFingerRelease;
    _wasTouching    = false;
    _dragging       = false;
    _dragOffsetX    = 0;
    _dragOffsetY    = 0;
    _pressedTarget  = PressedTarget::None;
    _confirmReboot  = false;
    _lastInteractMs = millis();
    _dirty          = true;
}

void TouchMenu::close() {
    _open          = false;
    _confirmReboot = false;
    _waitRelease   = false;
    _wasTouching   = false;
    _dragging      = false;
    _dragOffsetX   = 0;
    _dragOffsetY   = 0;
    _pressedTarget = PressedTarget::None;
}

const char* TouchMenu::netModeLabel(const String& mode) {
    if (mode == "wifi") return "仅 Wi-Fi";
    if (mode == "ble") return "仅 BLE 蓝牙";
    return "自动 (插电Wi-Fi)";
}

MenuAction TouchMenu::update(
    const DeviceConfig& cfg,
    const HardwareTelemetry& t,
    const TentacleWsClient& ws,
    const BleTransport& ble) {
    if (!_open) return MenuAction::None;

    uint32_t now = millis();

    // Auto-close main carousel after 15s inactivity (pairing view follows 60s window)
    if (_view != View::Pairing && (now - _lastInteractMs >= kAutoCloseMs)) {
        close();
        return MenuAction::Closed;
    }

    // Pairing view auto-closes when window expires
    if (_view == View::Pairing && !ble.isPairingWindowActive()) {
        close();
        return MenuAction::Closed;
    }

    bool touching     = (M5.Touch.getCount() > 0);
    MenuAction action = MenuAction::None;

    if (_waitRelease) {
        if (!touching) {
            _waitRelease = false;
        }
    } else if (touching) {
        auto detail     = M5.Touch.getDetail();
        int tx          = detail.x;
        int ty          = detail.y;
        _lastInteractMs = now;

        if (!_wasTouching) {
            // Finger just touched down -> record origin & immediately render press highlight
            _wasTouching = true;
            _dragging    = false;
            _downX       = tx;
            _downY       = ty;
            _lastTouchX  = tx;
            _lastTouchY  = ty;
            _dragOffsetX = 0;
            _dragOffsetY = 0;

            PressedTarget target = PressedTarget::None;
            if (_view == View::Main) {
                if (ty <= kHeaderH + 4) {
                    target = PressedTarget::HeaderClose;
                } else if (ty >= kCardY - 4 && ty <= kCardY + kCardH + 8 && isPageActionable(_page)) {
                    target = PressedTarget::Card;
                }
            } else if (_view == View::Pairing) {
                if (ty >= 176) {
                    target = PressedTarget::PairingCancel;
                } else if (ty <= kHeaderH + 4) {
                    target = PressedTarget::HeaderClose;
                }
            }
            if (target != _pressedTarget) {
                _pressedTarget = target;
                _dirty         = true;
            }
        } else {
            _lastTouchX = tx;
            _lastTouchY = ty;
            int dx      = tx - _downX;
            int dy      = ty - _downY;

            if (!_dragging && (abs(dx) >= kDragStartPx || abs(dy) >= kDragStartPx)) {
                _dragging = true;
                if (_pressedTarget != PressedTarget::None) {
                    _pressedTarget = PressedTarget::None;
                    _dirty         = true;
                }
            }

            if (_dragging) {
                int newOffX = 0;
                int newOffY = 0;
                if (_view == View::Main && abs(dx) >= abs(dy)) {
                    newOffX = constrain(dx / 3, -24, 24);
                } else if (dy > 0) {
                    newOffY = constrain(dy / 3, 0, 22);
                }
                if (newOffX != _dragOffsetX || newOffY != _dragOffsetY) {
                    _dragOffsetX = newOffX;
                    _dragOffsetY = newOffY;
                    _dirty       = true;
                }
            }
        }
    } else if (_wasTouching) {
        // Finger released -> resolve swipe or tap
        _wasTouching    = false;
        _lastInteractMs = now;

        int dx               = _lastTouchX - _downX;
        int dy               = _lastTouchY - _downY;
        PressedTarget target = _pressedTarget;
        bool wasDragging     = _dragging;

        _pressedTarget = PressedTarget::None;
        _dragging      = false;
        _dragOffsetX   = 0;
        _dragOffsetY   = 0;
        _dirty         = true;

        if (_view == View::Main) {
            if (abs(dx) >= kSwipeHorizPx && abs(dx) > abs(dy)) {
                // Horizontal swipe -> switch card
                _confirmReboot = false;
                if (dx < 0) {
                    _page = (_page + 1) % kPageCount;
                } else {
                    _page = (_page + kPageCount - 1) % kPageCount;
                }
            } else if (dy >= kSwipeDownPx && dy > abs(dx)) {
                // Downward swipe -> close menu
                close();
                return MenuAction::Closed;
            } else if (!wasDragging) {
                // Clean tap
                if (target == PressedTarget::HeaderClose && _lastTouchY <= kHeaderH + 14) {
                    close();
                    return MenuAction::Closed;
                }
                if (target == PressedTarget::Card &&
                    _lastTouchY >= kCardY - 8 && _lastTouchY <= kCardY + kCardH + 14) {
                    if (_page == 0) {
                        _confirmReboot = false;
                        action         = MenuAction::CycleNetMode;
                    } else if (_page == 1) {
                        _confirmReboot = false;
                        _view          = View::Pairing;
                        action         = MenuAction::StartPairing;
                    } else if (_page == 3) {
                        if (_confirmReboot) {
                            return MenuAction::Reboot;
                        }
                        _confirmReboot = true;
                    }
                } else if (_confirmReboot) {
                    _confirmReboot = false;
                }
            }
        } else if (_view == View::Pairing) {
            if (dy >= kSwipeDownPx && dy > abs(dx)) {
                close();
                return MenuAction::CancelPairing;
            }
            if (!wasDragging &&
                ((target == PressedTarget::PairingCancel && _lastTouchY >= 168) ||
                 (target == PressedTarget::HeaderClose && _lastTouchY <= kHeaderH + 14))) {
                close();
                return MenuAction::CancelPairing;
            }
        }
    }

    // Immediate redraw on interaction or 2 Hz periodic refresh for live status / countdown.
    // Skip clearing _dirty on CycleNetMode so the next loop frame immediately renders the updated config.
    if (action == MenuAction::CycleNetMode) {
        _dirty = true;
        return action;
    }

    if (_dirty || (now - _lastDrawMs >= 500)) {
        _dirty      = false;
        _lastDrawMs = now;
        if (_view == View::Main) {
            drawMain(cfg, t, ws, ble);
        } else {
            drawPairing(ble);
        }
    }

    return action;
}

void TouchMenu::drawPageDots() {
    constexpr int dotY   = 222;
    constexpr int gap    = 10;
    constexpr int pillW  = 22;
    constexpr int dotD   = 6;
    int totalW           = pillW + (kPageCount - 1) * (dotD + gap);
    int startX           = (kW - totalW) / 2;

    uint16_t activeColor = 0x67FF;
    if (_page == 1) activeColor = 0x57F2;
    else if (_page == 2) activeColor = 0xFFE0;
    else if (_page == 3) activeColor = 0xFB20;

    int curX = startX;
    for (int i = 0; i < kPageCount; ++i) {
        if (i == _page) {
            _canvas.fillRoundRect(curX, dotY - 3, pillW, dotD, 3, activeColor);
            curX += pillW + gap;
        } else {
            _canvas.fillCircle(curX + dotD / 2, dotY, dotD / 2, 0x4A69);
            curX += dotD + gap;
        }
    }
}

void TouchMenu::drawMain(
    const DeviceConfig& cfg,
    const HardwareTelemetry& t,
    const TentacleWsClient& ws,
    const BleTransport& ble) {
    if (!_canvasReady) return;
    _canvas.fillScreen(0x0841);

    // Header bar
    bool closePressed = (_pressedTarget == PressedTarget::HeaderClose);
    _canvas.fillRect(0, 0, kW, kHeaderH, 0x10A3);
    _canvas.fillRoundRect(8, 5, 76, 28, 8, closePressed ? 0x3A92 : 0x1A68);
    _canvas.drawRoundRect(8, 5, 76, 28, 8, closePressed ? TFT_WHITE : 0x3D12);

    _canvas.setFont(&fonts::efontCN_16);
    _canvas.setTextSize(1.0f);
    _canvas.setTextDatum(middle_center);
    _canvas.setTextColor(TFT_WHITE);
    _canvas.drawString("退出", 46, 19);

    char hdrRight[40];
    const char* linkTag = ws.isWsConnected()
                              ? "Wi-Fi"
                              : (ble.isAuthenticated() ? "BLE" : (ble.isRunning() ? "BLE待机" : "离线"));
    if (t.battery_pct >= 0) {
        snprintf(hdrRight, sizeof(hdrRight), "%s %d%%%s", linkTag, t.battery_pct, t.charging ? "+" : "");
    } else {
        snprintf(hdrRight, sizeof(hdrRight), "%s", linkTag);
    }
    _canvas.setTextDatum(middle_right);
    _canvas.setTextColor(0x9EFD);
    _canvas.drawString(hdrRight, kW - 12, 19);

    // Subtle side chevrons indicating horizontal swipe
    _canvas.setTextDatum(middle_center);
    _canvas.setTextColor(_dragOffsetX > 6 ? TFT_WHITE : 0x52AA);
    _canvas.drawString("<", 8, kCardY + kCardH / 2);
    _canvas.setTextColor(_dragOffsetX < -6 ? TFT_WHITE : 0x52AA);
    _canvas.drawString(">", kW - 8, kCardY + kCardH / 2);

    // Big centered card with press & drag feedback
    bool cardPressed = (_pressedTarget == PressedTarget::Card);
    int inset        = cardPressed ? 3 : 0;
    int cx           = kCardX + _dragOffsetX + inset;
    int cy           = kCardY + _dragOffsetY + inset;
    int cw           = kCardW - inset * 2;
    int ch           = kCardH - inset * 2;
    int midX         = cx + cw / 2;

    uint16_t accent = 0x67FF;
    uint16_t bg     = cardPressed ? 0x29A9 : 0x18E5;
    uint16_t border = cardPressed ? TFT_WHITE : 0x3A52;

    if (_page == 1) {
        accent = 0x57F2;
        if (!cardPressed) border = 0x2D4B;
    } else if (_page == 2) {
        accent = 0xFFE0;
        bg     = 0x10A3;
        border = 0x4A69;
    } else if (_page == 3) {
        accent = _confirmReboot ? TFT_WHITE : 0xFB20;
        bg     = _confirmReboot ? (cardPressed ? 0xC800 : 0x8800) : (cardPressed ? 0x5104 : 0x2882);
        border = _confirmReboot ? 0xF800 : (cardPressed ? TFT_WHITE : 0x7186);
    }

    _canvas.fillRoundRect(cx, cy, cw, ch, 14, bg);
    _canvas.drawRoundRect(cx, cy, cw, ch, 14, border);
    if (cardPressed) {
        _canvas.drawRoundRect(cx + 1, cy + 1, cw - 2, ch - 2, 13, accent);
    }

    if (_page == 0) {
        // Page 0: Network Mode
        _canvas.setTextDatum(middle_center);
        _canvas.setTextSize(2.0f);
        _canvas.setTextColor(accent);
        _canvas.drawString("网络模式", midX, cy + 38);

        _canvas.setTextSize(1.0f);
        _canvas.fillRoundRect(midX - 110, cy + 68, 220, 42, 10, cardPressed ? 0x18E5 : 0x10A3);
        _canvas.drawRoundRect(midX - 110, cy + 68, 220, 42, 10, accent);
        _canvas.setTextColor(TFT_WHITE);
        _canvas.drawString(netModeLabel(cfg.net_mode), midX, cy + 89);

        _canvas.setTextColor(0x9CF3);
        _canvas.drawString("点击切换 · 左右滑动翻页", midX, cy + 134);
    } else if (_page == 1) {
        // Page 1: Pair Phone
        _canvas.setTextDatum(middle_center);
        _canvas.setTextSize(2.0f);
        _canvas.setTextColor(accent);
        _canvas.drawString("配对手机", midX, cy + 38);

        _canvas.setTextSize(1.0f);
        _canvas.fillRoundRect(midX - 110, cy + 68, 220, 42, 10, cardPressed ? 0x18E5 : 0x10A3);
        _canvas.drawRoundRect(midX - 110, cy + 68, 220, 42, 10, accent);
        _canvas.setTextColor(TFT_WHITE);
        _canvas.drawString(cfg.isBlePaired() ? "已绑定 · 点击重新配对" : "未绑定 · 显示6位配对码", midX, cy + 89);

        _canvas.setTextColor(0x9CF3);
        _canvas.drawString("点击开启 60 秒配对窗口", midX, cy + 134);
    } else if (_page == 2) {
        // Page 2: Device Status (direct live card, no subpage)
        _canvas.setTextSize(1.0f);
        _canvas.setTextDatum(middle_left);
        _canvas.setTextColor(accent);
        _canvas.drawString("设备状态", cx + 14, cy + 20);
        _canvas.setTextDatum(middle_right);
        _canvas.setTextColor(0x9CF3);
        _canvas.drawString(String("v") + TentacleWsClient::kFirmwareVersion, cx + cw - 14, cy + 20);
        _canvas.drawFastHLine(cx + 12, cy + 34, cw - 24, 0x31A6);

        _canvas.setTextDatum(top_left);
        char line[80];
        snprintf(line, sizeof(line), "电量: %d%% (%s)  %luMHz",
                 t.battery_pct,
                 t.charging ? "充电" : "电池",
                 static_cast<unsigned long>(getCpuFrequencyMhz()));
        _canvas.setTextColor(TFT_WHITE);
        _canvas.drawString(line, cx + 14, cy + 44);

        snprintf(line, sizeof(line), "策略: %s", netModeLabel(cfg.net_mode));
        _canvas.setTextColor(0xCE79);
        _canvas.drawString(line, cx + 14, cy + 70);

        if (ws.isWifiActive()) {
            String ssid = ws.wifiSsidString();
            String ip   = ws.wifiIpString();
            snprintf(line, sizeof(line), "链路: Wi-Fi (%s)", ws.isWsConnected() ? "在线" : "连接中");
            _canvas.setTextColor(ws.isWsConnected() ? 0x266B : 0xFD20);
            _canvas.drawString(line, cx + 14, cy + 96);
            _canvas.setTextColor(0x9EFD);
            _canvas.drawString("IP: " + (ip.isEmpty() ? (ssid.isEmpty() ? String("-") : ssid) : ip), cx + 14, cy + 122);
        } else {
            snprintf(line, sizeof(line), "链路: BLE (%s)",
                     ble.isAuthenticated() ? "中转在线" : (ble.isConnected() ? "握手中" : "广播待机"));
            _canvas.setTextColor(ble.isAuthenticated() ? 0x2D7F : 0x9EFD);
            _canvas.drawString(line, cx + 14, cy + 96);
            snprintf(line, sizeof(line), "%s · %s",
                     ble.deviceName().c_str(),
                     cfg.isBlePaired() ? "已绑定" : "未绑定");
            _canvas.setTextColor(0xCE79);
            _canvas.drawString(line, cx + 14, cy + 122);
        }
    } else {
        // Page 3: Reboot (two-tap confirmation)
        _canvas.setTextDatum(middle_center);
        _canvas.setTextSize(2.0f);
        _canvas.setTextColor(accent);
        _canvas.drawString(_confirmReboot ? "确认重启?" : "重启设备", midX, cy + 38);

        _canvas.setTextSize(1.0f);
        _canvas.fillRoundRect(midX - 104, cy + 68, 208, 42, 10, _confirmReboot ? 0xC800 : 0x38A3);
        _canvas.drawRoundRect(midX - 104, cy + 68, 208, 42, 10, _confirmReboot ? TFT_WHITE : 0xFB20);
        _canvas.setTextColor(TFT_WHITE);
        _canvas.drawString(_confirmReboot ? "再次点击立即重启" : "点击进入确认", midX, cy + 89);

        _canvas.setTextColor(_confirmReboot ? 0xFDE0 : 0x9CF3);
        _canvas.drawString(_confirmReboot ? "滑动翻页或下滑取消" : "需二次点击防止误触", midX, cy + 134);
    }

    drawPageDots();
    _canvas.pushSprite(&M5StackChan.Display(), 0, 0);
}

void TouchMenu::drawPairing(const BleTransport& ble) {
    if (!_canvasReady) return;
    _canvas.fillScreen(0x0841);

    _canvas.fillRect(0, 0, kW, kHeaderH, 0x10A3);
    _canvas.setFont(&fonts::efontCN_16);
    _canvas.setTextSize(1.0f);
    _canvas.setTextDatum(middle_center);
    _canvas.setTextColor(0x56BF);
    _canvas.drawString("蓝牙配对模式", kW / 2, 19);

    int dy = _dragOffsetY;
    _canvas.setTextColor(0xCE79);
    _canvas.drawString("鸿蒙 App 选择: " + ble.deviceName(), kW / 2, 54 + dy);

    // Big 6-digit PIN box
    _canvas.fillRoundRect(28, 70 + dy, kW - 56, 66, 12, 0x10C4);
    _canvas.drawRoundRect(28, 70 + dy, kW - 56, 66, 12, 0x56BF);

    String pin    = ble.pairingPin();
    String spaced = (pin.length() == 6) ? (pin.substring(0, 3) + " " + pin.substring(3)) : pin;
    _canvas.setFont(&fonts::Font4);
    _canvas.setTextSize(1.4f);
    _canvas.setTextColor(0xFFE0);
    _canvas.drawString(spaced, kW / 2, 104 + dy);
    _canvas.setTextSize(1.0f);

    uint32_t rem = ble.pairingRemainingSec();
    char cd[32];
    snprintf(cd, sizeof(cd), "剩余 %lu 秒", static_cast<unsigned long>(rem));
    _canvas.setFont(&fonts::efontCN_16);
    _canvas.setTextColor(0x9EFD);
    _canvas.drawString(cd, kW / 2, 152 + dy);

    // Progress bar
    int barW = static_cast<int>((min<uint32_t>(rem, 60) * 220) / 60);
    _canvas.drawRoundRect(50, 166 + dy, 220, 6, 3, 0x39E7);
    if (barW > 0) {
        _canvas.fillRoundRect(50, 166 + dy, barW, 6, 3, 0x56BF);
    }

    // Large cancel button with press feedback
    bool cancelPressed = (_pressedTarget == PressedTarget::PairingCancel || _pressedTarget == PressedTarget::HeaderClose);
    int inset          = cancelPressed ? 2 : 0;
    _canvas.fillRoundRect(18 + inset, 182 + dy + inset, kW - 36 - inset * 2, 46 - inset * 2, 12,
                          cancelPressed ? 0x4A69 : 0x2945);
    _canvas.drawRoundRect(18 + inset, 182 + dy + inset, kW - 36 - inset * 2, 46 - inset * 2, 12,
                          cancelPressed ? TFT_WHITE : 0x5AEB);
    _canvas.setTextColor(TFT_WHITE);
    _canvas.drawString("取消配对 (或下滑)", kW / 2, 205 + dy);

    _canvas.pushSprite(&M5StackChan.Display(), 0, 0);
}
