#include "portal.h"

#include <WiFi.h>

namespace {
constexpr uint16_t kDnsPort = 53;
}

String ConfigPortal::htmlEscape(const String& s) {
    String out;
    out.reserve(s.length() + 16);
    for (size_t i = 0; i < s.length(); ++i) {
        char c = s[i];
        if (c == '&') out += F("&amp;");
        else if (c == '<') out += F("&lt;");
        else if (c == '>') out += F("&gt;");
        else if (c == '"') out += F("&quot;");
        else out += c;
    }
    return out;
}

String ConfigPortal::apIp() const {
    return WiFi.softAPIP().toString();
}

String ConfigPortal::buildHtml() const {
    const DeviceConfig& cfg = _store->get();
    String h;
    h.reserve(4096);
    h += F("<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
           "<meta name='viewport' content='width=device-width,initial-scale=1'>"
           "<title>StackChan 配网</title>"
           "<style>"
           "body{font-family:system-ui,sans-serif;background:#10141c;color:#e6e8ec;margin:0;padding:18px;}"
           ".card{max-width:520px;margin:0 auto;background:#181e29;border:1px solid #2b3446;border-radius:14px;padding:18px;}"
           "h1{font-size:18px;margin:0 0 6px;}p{font-size:12px;color:#9aa3b2;margin:0 0 14px;}"
           "label{display:block;font-size:12px;color:#aeb7c6;margin:10px 0 4px;}"
           "input{width:100%;box-sizing:border-box;padding:9px 10px;border-radius:9px;border:1px solid #334057;background:#0e1219;color:#fff;font-size:13px;}"
           ".row{display:grid;grid-template-columns:1fr 1fr;gap:8px;}"
           ".chk{display:flex;align-items:center;gap:8px;margin-top:12px;font-size:12px;}"
           ".chk input{width:auto;}"
           "button{width:100%;margin-top:16px;padding:11px;border:none;border-radius:10px;background:#3b82f6;color:#fff;font-size:14px;font-weight:600;}"
           "</style></head><body><div class='card'>"
           "<h1>Tentacle StackChan 配网</h1>"
           "<p>仅支持 2.4GHz Wi-Fi；留空密码/密钥项将保留已保存的值。</p>"
           "<form method='POST' action='/save'>");

    for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
        h += F("<div class='row'><div><label>Wi-Fi ");
        h += String(i + 1);
        h += F(" 名称 (SSID)</label><input name='ssid");
        h += String(i);
        h += F("' value='");
        h += htmlEscape(cfg.wifi[i].ssid);
        h += F("'></div><div><label>Wi-Fi ");
        h += String(i + 1);
        h += F(" 密码</label><input type='password' name='pass");
        h += String(i);
        h += F("' placeholder='");
        h += cfg.wifi[i].password.isEmpty() ? F("无密码或未填写") : F("已保存（留空不变）");
        h += F("'></div></div>");
    }

    h += F("<label>Tentacle WebSocket 地址</label><input name='server_url' placeholder='wss://your-domain/api/plugins/ext/stackchan/ws' value='");
    h += htmlEscape(cfg.server_url);
    h += F("'><label>Device ID (sc_...)</label><input name='device_id' value='");
    h += htmlEscape(cfg.device_id);
    h += F("'><label>Device Secret（留空保留旧值）</label><input type='password' name='device_secret' placeholder='");
    h += cfg.device_secret.isEmpty() ? F("从 Tentacle StackChan 面板签发") : F("已保存（留空不变）");
    h += F("'><label>Device Cookie（开启设备门禁时填 tentacle_device 值）</label><input type='password' name='device_cookie' placeholder='");
    h += cfg.device_cookie.isEmpty() ? F("可选") : F("已保存（留空不变）");
    h += F("'><div class='row'><div><label>俯仰零点 pitch_zero (15~65°)</label><input name='pitch_zero' value='");
    h += String(cfg.pitch_zero, 1);
    h += F("'></div><div><label>水平零点偏移 pan_offset</label><input name='pan_offset' value='");
    h += String(cfg.pan_offset, 1);
    h += F("'></div></div>");

    h += F("<label class='chk'><input type='checkbox' name='night_dim' value='1'");
    if (cfg.night_dim) h += F(" checked");
    h += F("> 暗光自动降亮度与打盹</label>");

    h += F("<label class='chk'><input type='checkbox' name='tls_insecure' value='1'");
    if (cfg.tls_insecure) h += F(" checked");
    h += F("> 允许自签名 TLS 证书（仅内网调试开启）</label>");

    h += F("<button type='submit'>保存并重启连接</button></form></div></body></html>");
    return h;
}

void ConfigPortal::start(ConfigStore& store) {
    _store        = &store;
    _shouldReboot = false;
    uint32_t chip = static_cast<uint32_t>(ESP.getEfuseMac() & 0xFFFF);
    char ssidBuf[32];
    snprintf(ssidBuf, sizeof(ssidBuf), "StackChan-Setup-%04lX", static_cast<unsigned long>(chip));
    _apSsid = ssidBuf;

    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(_apSsid.c_str());
    delay(150);

    _dns.start(kDnsPort, "*", WiFi.softAPIP());

    _server.on("/", HTTP_GET, [this]() {
        _server.send(200, "text/html; charset=utf-8", buildHtml());
    });

    _server.on("/save", HTTP_POST, [this]() {
        DeviceConfig& cfg = _store->mutableConfig();
        for (int i = 0; i < DeviceConfig::kMaxWifiSlots; ++i) {
            String sKey = "ssid" + String(i);
            String pKey = "pass" + String(i);
            String ssid = _server.arg(sKey);
            ssid.trim();
            cfg.wifi[i].ssid = ssid;
            String pass = _server.arg(pKey);
            if (!pass.isEmpty()) {
                cfg.wifi[i].password = pass;
            } else if (ssid.isEmpty()) {
                cfg.wifi[i].password = "";
            }
        }
        String srv = _server.arg("server_url");
        srv.trim();
        if (!srv.isEmpty()) cfg.server_url = srv;

        String did = _server.arg("device_id");
        did.trim();
        if (!did.isEmpty()) cfg.device_id = did;

        String sec = _server.arg("device_secret");
        sec.trim();
        if (!sec.isEmpty()) cfg.device_secret = sec;

        String ck = _server.arg("device_cookie");
        ck.trim();
        if (!ck.isEmpty()) cfg.device_cookie = ck;

        if (_server.hasArg("pitch_zero")) {
            float pz = _server.arg("pitch_zero").toFloat();
            if (pz >= 15.0f && pz <= 65.0f) cfg.pitch_zero = pz;
        }
        if (_server.hasArg("pan_offset")) {
            cfg.pan_offset = constrain(_server.arg("pan_offset").toFloat(), -45.0f, 45.0f);
        }
        cfg.night_dim    = _server.hasArg("night_dim");
        cfg.tls_insecure = _server.hasArg("tls_insecure");

        _store->save();
        _server.send(200, "text/html; charset=utf-8",
                     F("<!doctype html><html><meta charset='utf-8'><body style='background:#10141c;color:#fff;font-family:sans-serif;padding:24px;'>"
                       "<h2>配置已保存！</h2><p>StackChan 正在重启并连接云端 Tentacle…</p></body></html>"));
        _shouldReboot = true;
    });

    _server.onNotFound([this]() {
        _server.sendHeader("Location", String("http://") + apIp() + "/", true);
        _server.send(302, "text/plain", "");
    });

    _server.begin();
    _active = true;
    Serial.printf("[portal] AP started: %s (http://%s)\n", _apSsid.c_str(), apIp().c_str());
}

void ConfigPortal::stop() {
    if (!_active) return;
    _server.stop();
    _dns.stop();
    WiFi.softAPdisconnect(true);
    _active = false;
}

void ConfigPortal::update() {
    if (!_active) return;
    _dns.processNextRequest();
    _server.handleClient();
}
