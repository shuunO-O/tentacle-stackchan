#pragma once

#include "ble_transport.h"
#include "config_store.h"
#include "hardware.h"
#include "ws_client.h"

#include <Arduino.h>
#include <M5GFX.h>

enum class MenuAction : uint8_t {
    None,
    Closed,
    CycleNetMode,
    StartPairing,
    CancelPairing,
    Reboot,
};

class TouchMenu {
public:
    void begin();
    void openMain(bool waitFingerRelease = true);
    void openPairing(bool waitFingerRelease = false);
    void close();

    bool isOpen() const { return _open; }
    bool isPairingView() const { return _open && _view == View::Pairing; }

    MenuAction update(
        const DeviceConfig& cfg,
        const HardwareTelemetry& t,
        const TentacleWsClient& ws,
        const BleTransport& ble);

private:
    enum class View : uint8_t {
        Main,
        Pairing,
    };

    enum class PressedTarget : uint8_t {
        None,
        HeaderClose,
        Card,
        PairingCancel,
    };

    static constexpr int kPageCount = 4;

    M5Canvas _canvas;
    bool _canvasReady            = false;
    bool _open                   = false;
    View _view                   = View::Main;
    int _page                    = 0;
    bool _waitRelease            = false;
    bool _wasTouching            = false;
    bool _dragging               = false;
    int _downX                   = 0;
    int _downY                   = 0;
    int _lastTouchX              = 0;
    int _lastTouchY              = 0;
    int _dragOffsetX             = 0;
    int _dragOffsetY             = 0;
    PressedTarget _pressedTarget = PressedTarget::None;
    bool _confirmReboot          = false;
    uint32_t _lastInteractMs     = 0;
    uint32_t _lastDrawMs         = 0;
    bool _dirty                  = true;

    void drawMain(const DeviceConfig& cfg, const HardwareTelemetry& t, const TentacleWsClient& ws, const BleTransport& ble);
    void drawPairing(const BleTransport& ble);
    void drawPageDots();

    bool isPageActionable(int page) const { return page != 2; }
    static const char* netModeLabel(const String& mode);
};
