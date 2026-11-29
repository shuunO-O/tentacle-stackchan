#pragma once

#include <Arduino.h>
#include <cstddef>
#include <cstdint>

struct PhotoResult {
    bool ok          = false;
    uint8_t* jpgBuf  = nullptr;
    size_t jpgLen    = 0;
    int width        = 0;
    int height       = 0;
    String error;

    void release() {
        if (jpgBuf) {
            free(jpgBuf);
            jpgBuf = nullptr;
        }
        jpgLen = 0;
    }
};

// On-demand CoreS3 GC0308 JPEG capture.
// Temporarily takes over internal I2C for SCCB, captures a warmed-up frame,
// encodes to JPEG in PSRAM/heap, then deinitializes camera cleanly.
// Caller MUST call HardwareController::reinitAfterCamera() immediately after.
bool captureCameraJpeg(const String& resolution, int quality, PhotoResult& out);
