#include "ble_transport.h"
#include "config_store.h"
#include "face.h"
#include "hardware.h"
#include "idle_behavior.h"
#include "led_player.h"
#include "menu.h"
#include "ws_client.h"

#include <Arduino.h>
#include <M5StackChan.h>
#include <esp_task_wdt.h>

namespace {
constexpr uint32_t kWatchdogTimeoutS      = 30;
constexpr uint32_t kUnplugDebounceMs      = 3000;
constexpr uint32_t kWifiFallbackTimeoutMs = 15000;
constexpr uint32_t kMenuHintMs            = 800;
constexpr uint32_t kMenuTriggerMs         = 2500;

enum class ActiveRadio : uint8_t {
    None,
    Wifi,
    Ble,
};

ConfigStore g_config;
HardwareController g_hw;
FaceRenderer g_face;
LedPlayer g_led;
IdleBehavior g_idle;
TentacleWsClient g_ws;
BleTransport g_ble;
TouchMenu g_menu;

ActiveRadio g_activeRadio       = ActiveRadio::None;
bool g_wasCharging              = false;
bool g_chargingInitialized      = false;
bool g_wifiFallbackToBle        = false;
uint32_t g_unplugSinceMs        = 0;
uint32_t g_policyDeferUntilMs   = 0;

uint32_t g_screenHoldStart      = 0;
int g_screenHoldLastSec         = -1;
bool g_ignoreTouchUntilRelease  = false;

void setupWatchdog() {
#if defined(ESP_ARDUINO_VERSION) && ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = kWatchdogTimeoutS * 1000,
        .idle_core_mask = 0,
        .trigger_panic  = true,
    };
    if (esp_task_wdt_reconfigure(&wdt_cfg) != ESP_OK) {
        esp_task_wdt_init(&wdt_cfg);
    }
#else
    esp_task_wdt_init(kWatchdogTimeoutS, true);
#endif
    esp_task_wdt_add(nullptr);
}

void switchToWifi() {
    if (g_activeRadio == ActiveRadio::Wifi) return;
    g_ble.end();
    setCpuFrequencyMhz(160);
    g_ws.startWifi(g_config.get());
    g_activeRadio = ActiveRadio::Wifi;
    Serial.printf("[radio] Active: Wi-Fi (CPU %luMHz)\n", static_cast<unsigned long>(getCpuFrequencyMhz()));
}

void switchToBle() {
    if (g_activeRadio == ActiveRadio::Ble) return;
    g_ws.enterBleMode([](const String& json) { return g_ble.sendRelayJson(json); });
    setCpuFrequencyMhz(80);
    g_ble.begin(g_config);
    g_activeRadio = ActiveRadio::Ble;
    Serial.printf("[radio] Active: BLE (CPU %luMHz)\n", static_cast<unsigned long>(getCpuFrequencyMhz()));
}

void openPairingMode() {
    switchToBle();
    g_ble.startPairingWindow(60000);
    g_face.setNetIndicator(NetIndicator::Pairing);
    g_face.setScreenOff(false);
    g_face.setPaused(true);
    g_menu.openPairing(false);
}

void closeMenuToFace() {
    g_menu.close();
    g_face.setPaused(false);
}

void evaluateRadioPolicy(const HardwareTelemetry& t) {
    uint32_t now = millis();
    if (g_policyDeferUntilMs > 0 && static_cast<int32_t>(now - g_policyDeferUntilMs) < 0) {
        return;
    }
    g_policyDeferUntilMs = 0;

    // Never disrupt an active BLE pairing window
    if (g_ble.isPairingWindowActive()) {
        if (g_activeRadio != ActiveRadio::Ble) {
            switchToBle();
        }
        return;
    }

    const DeviceConfig& cfg = g_config.get();
    if (cfg.net_mode == "wifi") {
        g_unplugSinceMs = 0;
        switchToWifi();
        return;
    }
    if (cfg.net_mode == "ble") {
        g_unplugSinceMs = 0;
        switchToBle();
        return;
    }

    // Auto policy: plugged-in tries Wi-Fi (15s fallback to BLE); battery uses BLE (3s unplug debounce)
    if (!g_chargingInitialized) {
        g_chargingInitialized = true;
        g_wasCharging         = t.charging;
    }

    if (t.charging) {
        g_unplugSinceMs = 0;
        if (!g_wasCharging) {
            g_wasCharging       = true;
            g_wifiFallbackToBle = false;
            Serial.println(F("[radio] Charger connected -> attempting Wi-Fi."));
        }

        if (g_wifiFallbackToBle) {
            switchToBle();
        } else {
            if (g_activeRadio != ActiveRadio::Wifi) {
                if (cfg.hasAnyWifi() && cfg.hasServer()) {
                    switchToWifi();
                } else {
                    g_wifiFallbackToBle = true;
                    Serial.println(F("[radio] Wi-Fi/server unconfigured -> starting BLE."));
                    switchToBle();
                }
            } else if (g_ws.wifiAttemptTimedOut(kWifiFallbackTimeoutMs)) {
                g_wifiFallbackToBle = true;
                Serial.println(F("[radio] Wi-Fi not connected within 15s -> fallback to BLE."));
                switchToBle();
            }
        }
        return;
    }

    // Battery powered
    g_wasCharging = false;
    if (g_activeRadio == ActiveRadio::Ble) {
        g_unplugSinceMs = 0;
        return;
    }
    if (g_activeRadio == ActiveRadio::None) {
        // Cold boot on battery: go straight to low-power BLE
        switchToBle();
        return;
    }
    if (g_unplugSinceMs == 0) {
        g_unplugSinceMs = now;
        Serial.println(F("[radio] Unplugged -> 3s debounce before switching to BLE."));
        return;
    }
    if (now - g_unplugSinceMs >= kUnplugDebounceMs) {
        g_unplugSinceMs = 0;
        switchToBle();
    }
}

void pollScreenTouch() {
    bool touching = (M5.Touch.getCount() > 0);

    if (g_ignoreTouchUntilRelease) {
        if (!touching) {
            g_ignoreTouchUntilRelease = false;
        }
        return;
    }

    // Single touch wakes deep ScreenOff immediately without opening menu
    if (g_face.isScreenOff()) {
        if (touching) {
            g_idle.notifyLocalInteraction();
            g_face.setScreenOff(false);
            g_ignoreTouchUntilRelease = true;
            g_screenHoldStart         = 0;
            g_screenHoldLastSec       = -1;
        }
        return;
    }

    if (touching) {
        uint32_t now = millis();
        if (g_screenHoldStart == 0) {
            g_screenHoldStart   = now;
            g_screenHoldLastSec = -1;
            return;
        }
        uint32_t held = now - g_screenHoldStart;
        if (held >= kMenuTriggerMs) {
            g_screenHoldStart   = 0;
            g_screenHoldLastSec = -1;
            g_face.clearText();
            g_idle.notifyLocalInteraction();
            g_face.setPaused(true);
            g_menu.openMain(true);
            return;
        }
        if (held >= kMenuHintMs) {
            int remain = static_cast<int>((kMenuTriggerMs - held + 999) / 1000);
            if (remain != g_screenHoldLastSec) {
                g_screenHoldLastSec = remain;
                char msg[64];
                snprintf(msg, sizeof(msg), "继续按住打开菜单 (%ds)", remain);
                g_face.setText(String(msg), 1500);
            }
        }
    } else if (g_screenHoldStart != 0) {
        if (g_screenHoldLastSec >= 0) {
            g_face.clearText();
        }
        g_screenHoldStart   = 0;
        g_screenHoldLastSec = -1;
    }
}
}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println(F("\n[boot] Tentacle StackChan v0.2.0 starting..."));

    g_config.begin();
    const DeviceConfig& cfg = g_config.get();

    g_hw.begin(cfg.pan_offset, cfg.pitch_zero);
    g_face.begin();
    g_menu.begin();
    g_led.begin();
    g_idle.begin(cfg.night_dim);
    g_ws.bind(cfg, g_hw, g_face, g_led, g_idle);

    // Wire BLE transport callbacks
    g_ble.onRelayMessage([](const char* text, size_t len) {
        g_ws.onBleRelayMessage(text, len);
    });
    g_ble.onAuthStateChanged([](bool authenticated) {
        g_ws.setBleRelayOnline(authenticated);
        if (authenticated) {
            g_idle.notifyCloudCommand(10000);
        }
    });
    g_ble.onPairingCompleted([](bool paired) {
        if (g_menu.isPairingView()) {
            closeMenuToFace();
        }
        g_face.setNetIndicator(g_ble.isAuthenticated() ? NetIndicator::OnlineBle : NetIndicator::BleStandby);
        g_face.setText(paired ? "蓝牙配对成功！" : "配对窗口已关闭", 3000);
        // Defer policy evaluation briefly so pair_ok reaches the phone cleanly
        g_policyDeferUntilMs = millis() + 2500;
    });
    g_ble.onConfigUpdated([]() {
        g_wifiFallbackToBle  = false;
        g_policyDeferUntilMs = millis() + 2500;
        g_face.setText("配置已更新", 2500);
    });

    // Forward power/battery events to active transport
    g_idle.onEvent([](const char* kind, const String& data) {
        Serial.printf("[power] %s %s\n", kind, data.c_str());
        g_ws.sendSensorEvent(kind, data);
        g_ws.sendTelemetryNow();
    });

    // Local tactile micro-reaction + event forwarding
    g_hw.onEvent([](const char* kind, const String& data) {
        if (strcmp(kind, "touch_start") == 0) {
            if (g_idle.notifyLocalInteraction()) {
                g_face.setScreenOff(false);
                if (!g_menu.isOpen()) {
                    g_face.setMood("happy", 0.0f, 0.2f, 4500);
                }
            }
            return;
        }
        if (strcmp(kind, "touch_end") == 0) {
            if (!g_idle.isLowBattery() && g_face.currentMood() == "happy") {
                g_face.setMood("happy", 0.0f, 0.15f, 1600);
            }
            return;
        }

        Serial.printf("[event] %s %s\n", kind, data.c_str());

        bool shouldWake = (strcmp(kind, "light_change") != 0 && strcmp(kind, "proximity_away") != 0);
        bool woke       = shouldWake ? g_idle.notifyLocalInteraction() : false;

        if (woke) {
            g_face.setScreenOff(false);
            if (!g_menu.isOpen()) {
                if (strcmp(kind, "touch_head") == 0 || strcmp(kind, "swipe_forward") == 0 ||
                    strcmp(kind, "swipe_backward") == 0) {
                    g_face.setMood("happy", 0.0f, 0.2f, 2200);
                } else if (strcmp(kind, "shake") == 0) {
                    g_face.setMood("surprised", 0.0f, 0.0f, 2000);
                }
            }
        }

        g_ws.sendSensorEvent(kind, data);
    });

    setupWatchdog();
    g_config.printStatus();

    // Initial radio selection from live battery/charging telemetry
    g_hw.update();
    HardwareTelemetry bootT = g_hw.readTelemetry();
    evaluateRadioPolicy(bootT);
}

void loop() {
    esp_task_wdt_reset();

    bool reqPairMode  = false;
    bool reqCalibrate = false;
    bool reqReboot    = false;
    if (g_config.pollSerial(reqPairMode, reqCalibrate, reqReboot)) {
        const DeviceConfig& cfg = g_config.get();
        g_hw.setCalibration(cfg.pan_offset, cfg.pitch_zero);
        g_idle.setNightDimEnabled(cfg.night_dim);
        g_wifiFallbackToBle = false;
    }

    if (reqCalibrate) {
        g_hw.calibrateCurrentAsHome();
    }
    if (reqPairMode) {
        openPairingMode();
    }
    if (reqReboot) {
        delay(200);
        ESP.restart();
    }

    g_hw.update();
    HardwareTelemetry t = g_hw.readTelemetry();

    if (g_menu.isOpen()) {
        MenuAction act = g_menu.update(g_config.get(), t, g_ws, g_ble);
        switch (act) {
            case MenuAction::Closed:
                closeMenuToFace();
                break;
            case MenuAction::CycleNetMode: {
                const String& cur = g_config.get().net_mode;
                String next       = (cur == "auto") ? "wifi" : ((cur == "wifi") ? "ble" : "auto");
                g_config.setNetMode(next);
                g_wifiFallbackToBle = false;
                Serial.printf("[menu] Net mode -> %s\n", next.c_str());
                break;
            }
            case MenuAction::StartPairing:
                openPairingMode();
                break;
            case MenuAction::CancelPairing:
                g_ble.cancelPairingWindow();
                closeMenuToFace();
                break;
            case MenuAction::Reboot:
                delay(150);
                ESP.restart();
                break;
            case MenuAction::None:
                break;
        }
    } else {
        pollScreenTouch();
    }

    evaluateRadioPolicy(t);

    if (g_activeRadio == ActiveRadio::Ble) {
        g_ble.update();
    }
    g_ws.update();

    if (!g_menu.isOpen()) {
        g_idle.update(g_hw, g_face, g_led, t);
        g_face.update();
    }
    g_led.update();

    delay(g_menu.isOpen() ? 15 : g_idle.recommendedLoopDelayMs());
}
