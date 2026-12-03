#pragma once

#include <Arduino.h>
#include <array>

struct WifiSlot {
    String ssid;
    String password;
};

struct DeviceConfig {
    static constexpr int kMaxWifiSlots = 4;

    std::array<WifiSlot, kMaxWifiSlots> wifi;
    String server_url;     // e.g. wss://your-domain.com/api/plugins/ext/stackchan/ws
    String device_id;      // sc_...
    String device_secret;  // plugin-issued long-lived secret
    String device_cookie;  // optional tentacle_device cookie (when DeviceAccessGate enabled)
    String ble_pair_key;   // 64-hex random application-layer pairing key for BLE relay
    String net_mode   = "auto";  // "auto" | "wifi" | "ble"
    float pan_offset  = 0.0f;
    float pitch_zero  = 15.0f;  // maps protocol tilt (-10..+70) to safe hardware 5..85 deg
    bool night_dim    = true;
    bool tls_insecure = false;

    bool hasAnyWifi() const;
    bool hasServer() const;
    bool isComplete() const;
    bool isBlePaired() const { return ble_pair_key.length() == 64; }
};

class ConfigStore {
public:
    void begin();
    const DeviceConfig& get() const { return _cfg; }
    DeviceConfig& mutableConfig() { return _cfg; }
    void save();
    void factoryReset();

    // Update existing matching SSID slot or insert into first empty slot (fallback slot 0).
    void upsertWifi(const String& ssid, const String& password);
    void setNetMode(const String& mode);
    void setBlePairKey(const String& hexKey);
    void clearBlePairKey();

    // Non-blocking serial CLI handler; returns true if a config-changing action occurred.
    bool pollSerial(bool& requestPairMode, bool& requestCalibrateHome, bool& requestReboot);
    void printStatus() const;

private:
    DeviceConfig _cfg;
    String _lineBuf;

    void handleLine(const String& line, bool& requestPairMode, bool& requestCalibrateHome, bool& requestReboot);
};
