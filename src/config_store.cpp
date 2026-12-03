#include "config_store.h"

#include <ArduinoJson.h>
#include <Preferences.h>

namespace {
constexpr const char* kNvsNamespace = "tentacle";

String maskSecret(const String& value) {
    if (value.isEmpty()) {
        return "<empty>";
    }
    if (value.length() <= 6) {
        return "***";
    }
    return value.substring(0, 3) + "***" + value.substring(value.length() - 3);
}

String normalizeNetMode(const String& raw) {
    String m = raw;
    m.trim();
    m.toLowerCase();
    if (m == "wifi" || m == "ble" || m == "auto") {
        return m;
    }
    return "auto";
}
}  // namespace

bool DeviceConfig::hasAnyWifi() const {
    for (const auto& slot : wifi) {
        if (!slot.ssid.isEmpty()) {
            return true;
        }
    }
    return false;
}

bool DeviceConfig::hasServer() const {
    return !server_url.isEmpty() && !device_id.isEmpty() && !device_secret.isEmpty();
}

bool DeviceConfig::isComplete() const {
    return hasAnyWifi() && hasServer();
}

void ConfigStore::begin() {
    Preferences prefs;
    prefs.begin(kNvsNamespace, true);
    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        char sk[16], pk[16];
        snprintf(sk, sizeof(sk), "wifi_s_%d", i);
        snprintf(pk, sizeof(pk), "wifi_p_%d", i);
        _cfg.wifi[i].ssid     = prefs.getString(sk, "");
        _cfg.wifi[i].password = prefs.getString(pk, "");
    }
    _cfg.server_url    = prefs.getString("server_url", "");
    _cfg.device_id     = prefs.getString("dev_id", "");
    _cfg.device_secret = prefs.getString("dev_secret", "");
    _cfg.device_cookie = prefs.getString("dev_cookie", "");
    _cfg.ble_pair_key  = prefs.getString("ble_key", "");
    _cfg.net_mode      = normalizeNetMode(prefs.getString("net_mode", "auto"));
    _cfg.pan_offset    = prefs.getFloat("pan_off", 0.0f);
    _cfg.pitch_zero    = prefs.getFloat("pitch_zero", 15.0f);
    _cfg.night_dim     = prefs.getBool("night_dim", true);
    _cfg.tls_insecure  = prefs.getBool("tls_insec", false);
    prefs.end();
}

void ConfigStore::save() {
    Preferences prefs;
    prefs.begin(kNvsNamespace, false);
    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        char sk[16], pk[16];
        snprintf(sk, sizeof(sk), "wifi_s_%d", i);
        snprintf(pk, sizeof(pk), "wifi_p_%d", i);
        prefs.putString(sk, _cfg.wifi[i].ssid);
        prefs.putString(pk, _cfg.wifi[i].password);
    }
    prefs.putString("server_url", _cfg.server_url);
    prefs.putString("dev_id", _cfg.device_id);
    prefs.putString("dev_secret", _cfg.device_secret);
    prefs.putString("dev_cookie", _cfg.device_cookie);
    prefs.putString("ble_key", _cfg.ble_pair_key);
    prefs.putString("net_mode", _cfg.net_mode);
    prefs.putFloat("pan_off", _cfg.pan_offset);
    prefs.putFloat("pitch_zero", _cfg.pitch_zero);
    prefs.putBool("night_dim", _cfg.night_dim);
    prefs.putBool("tls_insec", _cfg.tls_insecure);
    prefs.end();
}

void ConfigStore::factoryReset() {
    Preferences prefs;
    prefs.begin(kNvsNamespace, false);
    prefs.clear();
    prefs.end();
    _cfg = DeviceConfig{};
}

void ConfigStore::upsertWifi(const String& ssid, const String& password) {
    String cleanSsid = ssid;
    cleanSsid.trim();
    if (cleanSsid.isEmpty()) return;

    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        if (_cfg.wifi[i].ssid == cleanSsid) {
            _cfg.wifi[i].password = password;
            save();
            return;
        }
    }
    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        if (_cfg.wifi[i].ssid.isEmpty()) {
            _cfg.wifi[i].ssid     = cleanSsid;
            _cfg.wifi[i].password = password;
            save();
            return;
        }
    }
    // Shift slots down so newest Wi-Fi takes slot 0
    for (int i = DeviceConfig::kMaxWifiSlots - 1; i > 0; --i) {
        _cfg.wifi[i] = _cfg.wifi[i - 1];
    }
    _cfg.wifi[0].ssid     = cleanSsid;
    _cfg.wifi[0].password = password;
    save();
}

void ConfigStore::setNetMode(const String& mode) {
    _cfg.net_mode = normalizeNetMode(mode);
    save();
}

void ConfigStore::setBlePairKey(const String& hexKey) {
    _cfg.ble_pair_key = hexKey;
    save();
}

void ConfigStore::clearBlePairKey() {
    _cfg.ble_pair_key = "";
    save();
}

void ConfigStore::printStatus() const {
    Serial.println(F("=== Tentacle StackChan Config ==="));
    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        Serial.printf("  wifi[%d]: %s\n", i,
                      _cfg.wifi[i].ssid.isEmpty() ? "<empty>" : _cfg.wifi[i].ssid.c_str());
    }
    Serial.printf("  server_url   : %s\n", _cfg.server_url.c_str());
    Serial.printf("  device_id    : %s\n", _cfg.device_id.c_str());
    Serial.printf("  device_secret: %s\n", maskSecret(_cfg.device_secret).c_str());
    Serial.printf("  device_cookie: %s\n", maskSecret(_cfg.device_cookie).c_str());
    Serial.printf("  net_mode     : %s\n", _cfg.net_mode.c_str());
    Serial.printf("  ble_paired   : %s\n", _cfg.isBlePaired() ? "true" : "false");
    Serial.printf("  pan_offset   : %.1f, pitch_zero: %.1f\n", _cfg.pan_offset, _cfg.pitch_zero);
    Serial.printf("  night_dim    : %s, tls_insecure: %s\n",
                  _cfg.night_dim ? "true" : "false",
                  _cfg.tls_insecure ? "true" : "false");
    Serial.println(F("================================="));
}

bool ConfigStore::pollSerial(bool& requestPairMode, bool& requestCalibrateHome, bool& requestReboot) {
    bool changed = false;
    while (Serial.available() > 0) {
        char c = static_cast<char>(Serial.read());
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            String cmd = _lineBuf;
            _lineBuf = "";
            cmd.trim();
            if (!cmd.isEmpty()) {
                handleLine(cmd, requestPairMode, requestCalibrateHome, requestReboot);
                changed = true;
            }
        } else if (_lineBuf.length() < 1024) {
            _lineBuf += c;
        }
    }
    return changed;
}

void ConfigStore::handleLine(const String& line, bool& requestPairMode, bool& requestCalibrateHome, bool& requestReboot) {
    if (line == "help") {
        Serial.println(F("Commands:"));
        Serial.println(F("  status"));
        Serial.println(F("  net-mode <auto|wifi|ble>"));
        Serial.println(F("  pair"));
        Serial.println(F("  pair-clear"));
        Serial.println(F("  set-wifi <0-3> <ssid> <password>"));
        Serial.println(F("  set-server <wss://host/api/plugins/ext/stackchan/ws>"));
        Serial.println(F("  set-cred <device_id> <device_secret> [device_cookie]"));
        Serial.println(F("  set-json <json-object>"));
        Serial.println(F("  set-pitch-zero <deg 15-65>"));
        Serial.println(F("  set-tls-insecure <0|1>"));
        Serial.println(F("  calibrate-home"));
        Serial.println(F("  reboot"));
        Serial.println(F("  factory-reset"));
        return;
    }

    if (line == "status") {
        printStatus();
        return;
    }

    if (line == "pair") {
        requestPairMode = true;
        Serial.println(F("[cfg] Opening 60s BLE pairing window..."));
        return;
    }

    if (line == "pair-clear") {
        clearBlePairKey();
        Serial.println(F("[cfg] Cleared BLE pairing key."));
        return;
    }

    if (line.startsWith("net-mode ")) {
        setNetMode(line.substring(9));
        Serial.printf("[cfg] Saved net_mode: %s\n", _cfg.net_mode.c_str());
        return;
    }

    if (line == "calibrate-home") {
        requestCalibrateHome = true;
        Serial.println(F("[cfg] Calibrating current servo position as home..."));
        return;
    }

    if (line == "reboot") {
        requestReboot = true;
        Serial.println(F("[cfg] Rebooting..."));
        return;
    }

    if (line == "factory-reset") {
        factoryReset();
        Serial.println(F("[cfg] Factory reset complete. Rebooting..."));
        requestReboot = true;
        return;
    }

    if (line.startsWith("set-wifi ")) {
        String rest = line.substring(9);
        int sp1     = rest.indexOf(' ');
        if (sp1 <= 0) {
            Serial.println(F("[cfg] Usage: set-wifi <0-3> <ssid> <password>"));
            return;
        }
        int idx = rest.substring(0, sp1).toInt();
        if (idx < 0 || idx >= DeviceConfig::kMaxWifiSlots) {
            Serial.println(F("[cfg] Slot index must be 0..3"));
            return;
        }
        String tail = rest.substring(sp1 + 1);
        int sp2     = tail.indexOf(' ');
        if (sp2 < 0) {
            _cfg.wifi[idx].ssid     = tail;
            _cfg.wifi[idx].password = "";
        } else {
            _cfg.wifi[idx].ssid     = tail.substring(0, sp2);
            _cfg.wifi[idx].password = tail.substring(sp2 + 1);
        }
        save();
        Serial.printf("[cfg] Saved Wi-Fi slot %d: %s\n", idx, _cfg.wifi[idx].ssid.c_str());
        return;
    }

    if (line.startsWith("set-server ")) {
        _cfg.server_url = line.substring(11);
        _cfg.server_url.trim();
        save();
        Serial.printf("[cfg] Saved server_url: %s\n", _cfg.server_url.c_str());
        return;
    }

    if (line.startsWith("set-cred ")) {
        String rest = line.substring(9);
        rest.trim();
        int sp1 = rest.indexOf(' ');
        if (sp1 <= 0) {
            Serial.println(F("[cfg] Usage: set-cred <device_id> <device_secret> [device_cookie]"));
            return;
        }
        _cfg.device_id = rest.substring(0, sp1);
        String tail    = rest.substring(sp1 + 1);
        tail.trim();
        int sp2 = tail.indexOf(' ');
        if (sp2 < 0) {
            _cfg.device_secret = tail;
        } else {
            _cfg.device_secret = tail.substring(0, sp2);
            _cfg.device_cookie = tail.substring(sp2 + 1);
            _cfg.device_cookie.trim();
        }
        save();
        Serial.println(F("[cfg] Saved device credentials."));
        return;
    }

    if (line.startsWith("set-pitch-zero ")) {
        float val = line.substring(15).toFloat();
        if (val < 15.0f || val > 65.0f) {
            Serial.println(F("[cfg] pitch_zero must be 15..65"));
            return;
        }
        _cfg.pitch_zero = val;
        save();
        Serial.printf("[cfg] Saved pitch_zero: %.1f\n", _cfg.pitch_zero);
        return;
    }

    if (line.startsWith("set-tls-insecure ")) {
        _cfg.tls_insecure = line.substring(17).toInt() != 0;
        save();
        Serial.printf("[cfg] Saved tls_insecure: %s\n", _cfg.tls_insecure ? "true" : "false");
        return;
    }

    if (line.startsWith("set-json ")) {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, line.substring(9));
        if (err) {
            Serial.printf("[cfg] JSON parse error: %s\n", err.c_str());
            return;
        }
        if (doc["server_url"].is<const char*>()) _cfg.server_url = doc["server_url"].as<const char*>();
        if (doc["device_id"].is<const char*>()) _cfg.device_id = doc["device_id"].as<const char*>();
        if (doc["device_secret"].is<const char*>()) _cfg.device_secret = doc["device_secret"].as<const char*>();
        if (doc["secret"].is<const char*>()) _cfg.device_secret = doc["secret"].as<const char*>();
        if (doc["device_cookie"].is<const char*>()) _cfg.device_cookie = doc["device_cookie"].as<const char*>();
        if (doc["net_mode"].is<const char*>()) _cfg.net_mode = normalizeNetMode(doc["net_mode"].as<const char*>());
        if (doc["ssid"].is<const char*>()) {
            _cfg.wifi[0].ssid     = doc["ssid"].as<const char*>();
            _cfg.wifi[0].password = doc["password"] | "";
        }
        if (doc["tls_insecure"].is<bool>()) _cfg.tls_insecure = doc["tls_insecure"].as<bool>();
        save();
        Serial.println(F("[cfg] Applied JSON config. Type 'reboot' to reconnect."));
        return;
    }

    Serial.println(F("[cfg] Unknown command. Type 'help' for usage."));
}
