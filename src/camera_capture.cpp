#include "camera_capture.h"

#include <M5Unified.h>
#include <esp_camera.h>
#include <esp_task_wdt.h>
#include <img_converters.h>

namespace {
camera_config_t makeCoreS3CameraConfig(framesize_t frameSize) {
    camera_config_t cfg = {};
    cfg.pin_pwdn        = -1;
    cfg.pin_reset       = -1;
    cfg.pin_xclk        = -1;
    cfg.pin_sccb_sda    = 12;
    cfg.pin_sccb_scl    = 11;
    cfg.pin_d7          = 47;
    cfg.pin_d6          = 48;
    cfg.pin_d5          = 16;
    cfg.pin_d4          = 15;
    cfg.pin_d3          = 42;
    cfg.pin_d2          = 41;
    cfg.pin_d1          = 40;
    cfg.pin_d0          = 39;
    cfg.pin_vsync       = 46;
    cfg.pin_href        = 38;
    cfg.pin_pclk        = 45;
    cfg.xclk_freq_hz    = 20000000;
    cfg.ledc_timer      = LEDC_TIMER_0;
    cfg.ledc_channel    = LEDC_CHANNEL_0;
    cfg.pixel_format    = PIXFORMAT_RGB565;
    cfg.frame_size      = frameSize;
    cfg.jpeg_quality    = 12;
    cfg.fb_count        = 2;
    cfg.fb_location     = CAMERA_FB_IN_PSRAM;
    cfg.grab_mode       = CAMERA_GRAB_LATEST;
    cfg.sccb_i2c_port   = -1;
    return cfg;
}
}  // namespace

bool captureCameraJpeg(const String& resolution, int quality, PhotoResult& out) {
    out.release();
    out.ok     = false;
    out.width  = 0;
    out.height = 0;
    out.error  = "";

    uint32_t t0   = millis();
    int clampedQ  = constrain(quality, 15, 95);
    framesize_t fs = (resolution == "qvga") ? FRAMESIZE_QVGA : FRAMESIZE_VGA;

    esp_task_wdt_reset();

    // Release M5Unified internal I2C so esp_camera can configure GC0308 over SCCB (GPIO12/11)
    M5.In_I2C.release();
    delay(20);

    camera_config_t cfg = makeCoreS3CameraConfig(fs);
    esp_err_t err       = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        char buf[64];
        snprintf(buf, sizeof(buf), "camera_init_failed:0x%x", static_cast<unsigned>(err));
        out.error = buf;
        Serial.printf("[cam] %s\n", buf);
        return false;
    }

    sensor_t* s = esp_camera_sensor_get();
    if (s) {
        s->set_framesize(s, fs);
        s->set_exposure_ctrl(s, 1);
        s->set_gain_ctrl(s, 1);
        s->set_whitebal(s, 1);
        s->set_awb_gain(s, 1);
    }

    // Warm up AEC/AWB by discarding initial frames so image isn't dark or green-tinted
    for (int i = 0; i < 4; ++i) {
        esp_task_wdt_reset();
        camera_fb_t* warmup = esp_camera_fb_get();
        if (warmup) {
            esp_camera_fb_return(warmup);
        }
        delay(60);
    }

    esp_task_wdt_reset();
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
        esp_camera_deinit();
        out.error = "camera_capture_timeout";
        Serial.println(F("[cam] Failed to grab frame."));
        return false;
    }

    out.width  = static_cast<int>(fb->width);
    out.height = static_cast<int>(fb->height);

    bool encOk = frame2jpg(fb, static_cast<uint8_t>(clampedQ), &out.jpgBuf, &out.jpgLen);
    esp_camera_fb_return(fb);
    esp_camera_deinit();

    if (!encOk || !out.jpgBuf || out.jpgLen == 0) {
        out.release();
        out.error = "jpeg_encode_failed";
        Serial.println(F("[cam] JPEG encode failed."));
        return false;
    }

    out.ok = true;
    Serial.printf("[cam] Captured %dx%d JPEG (%lu bytes, q=%d) in %lums\n",
                  out.width,
                  out.height,
                  static_cast<unsigned long>(out.jpgLen),
                  clampedQ,
                  static_cast<unsigned long>(millis() - t0));
    return true;
}
