#include "config_store.h"
#include "face.h"
#include "hardware.h"
#include "idle_behavior.h"
#include "led_player.h"
#include "portal.h"
#include "ws_client.h"

#include <Arduino.h>
#include <M5StackChan.h>
#include <esp_task_wdt.h>

namespace {
constexpr uint32_t kWatchdogTimeoutS = 30;

ConfigStore g_config;
HardwareController g_hw;
FaceRenderer g_face;
LedPlayer g_led;
IdleBehavior g_idle;
ConfigPortal g_portal;
TentacleWsClient g_ws;

uint32_t g_portalRebootAt   = 0;
uint32_t g_screenHoldStart  = 0;
int g_screenHoldLastSec     = -1;

void enterPortalMode();

void pollScreenPortalHold() {
    constexpr uint32_t kShowHintMs = 1500;
    constexpr uint32_t kTriggerMs  = 5000;

    if (M5.Touch.getCount() > 0) {
        uint32_t now = millis();
        if (g_screenHoldStart == 0) {
            g_screenHoldStart   = now;
            g_screenHoldLastSec = -1;
            return;
        }
        uint32_t held = now - g_screenHoldStart;
        if (held >= kTriggerMs) {
            g_screenHoldStart   = 0;
            g_screenHoldLastSec = -1;
            g_face.clearText();
            Serial.println(F("[portal] Triggered by 5s screen hold."));
            enterPortalMode();
            return;
        }
        if (held >= kShowHintMs) {
            int remain = static_cast<int>((kTriggerMs - held + 999) / 1000);
            if (remain != g_screenHoldLastSec) {
                g_screenHoldLastSec = remain;
                char msg[64];
                snprintf(msg, sizeof(msg), "继续按住屏幕进入配网 (%ds)", remain);
                g_face.setText(String(msg), 2000);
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

void enterPortalMode() {
    if (g_portal.isActive()) return;
    g_portal.start(g_config);
    g_led.setPortalMode(true);
    g_face.showPortalScreen(g_portal.apSsid(), g_portal.apIp());
}
}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println(F("\n[boot] Tentacle StackChan starting..."));

    g_config.begin();
    const DeviceConfig& cfg = g_config.get();

    g_hw.begin(cfg.pan_offset, cfg.pitch_zero);
    g_face.begin();
    g_led.begin();
    g_idle.begin(cfg.night_dim);

    // Forward power/battery events to cloud Tentacle
    g_idle.onEvent([](const char* kind, const String& data) {
        Serial.printf("[power] %s %s\n", kind, data.c_str());
        g_ws.sendSensorEvent(kind, data);
        g_ws.sendTelemetryNow();
    });

    // Local tactile micro-reaction + event forwarding to cloud Tentacle
    g_hw.onEvent([](const char* kind, const String& data) {
        if (strcmp(kind, "touch_start") == 0) {
            if (g_idle.notifyLocalInteraction()) {
                g_face.setMood("happy", 0.0f, 0.2f, 4500);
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
            if (strcmp(kind, "touch_head") == 0 || strcmp(kind, "swipe_forward") == 0 ||
                strcmp(kind, "swipe_backward") == 0) {
                g_face.setMood("happy", 0.0f, 0.2f, 2200);
            } else if (strcmp(kind, "shake") == 0) {
                g_face.setMood("surprised", 0.0f, 0.0f, 2000);
            }
        }

        g_ws.sendSensorEvent(kind, data);
    });

    setupWatchdog();

    bool forcePortal = g_hw.isBootPortalHoldDetected();
    if (forcePortal || !cfg.isComplete()) {
        Serial.println(F("[boot] Entering setup portal (unconfigured or boot-hold)."));
        enterPortalMode();
    } else {
        g_config.printStatus();
        g_ws.begin(cfg, g_hw, g_face, g_led, g_idle);
    }
}

void loop() {
    esp_task_wdt_reset();

    bool reqPortal    = false;
    bool reqCalibrate = false;
    bool reqReboot    = false;
    if (g_config.pollSerial(reqPortal, reqCalibrate, reqReboot)) {
        const DeviceConfig& cfg = g_config.get();
        g_hw.setCalibration(cfg.pan_offset, cfg.pitch_zero);
        g_idle.setNightDimEnabled(cfg.night_dim);
    }

    if (reqCalibrate) {
        g_hw.calibrateCurrentAsHome();
    }
    if (reqPortal) {
        enterPortalMode();
    }
    if (reqReboot) {
        delay(200);
        ESP.restart();
    }

    if (g_portal.isActive()) {
        g_portal.update();
        g_led.update();
        g_face.update();
        if (g_portal.shouldReboot()) {
            if (g_portalRebootAt == 0) {
                g_portalRebootAt = millis() + 900;
            } else if (static_cast<int32_t>(millis() - g_portalRebootAt) >= 0) {
                ESP.restart();
            }
        }
        delay(5);
        return;
    }

    g_hw.update();
    pollScreenPortalHold();
    if (g_portal.isActive()) {
        return;
    }

    g_ws.update();

    HardwareTelemetry t = g_hw.readTelemetry();
    g_idle.update(g_hw, g_face, g_led, t);
    g_led.update();
    g_face.update();
    delay(g_idle.recommendedLoopDelayMs());
}
