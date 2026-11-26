#pragma once

#include "config_store.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <WebServer.h>

class ConfigPortal {
public:
    void start(ConfigStore& store);
    void stop();
    void update();

    bool isActive() const { return _active; }
    bool shouldReboot() const { return _shouldReboot; }
    const String& apSsid() const { return _apSsid; }
    String apIp() const;

private:
    bool _active       = false;
    bool _shouldReboot = false;
    ConfigStore* _store = nullptr;
    String _apSsid;
    DNSServer _dns;
    WebServer _server{80};

    String buildHtml() const;
    static String htmlEscape(const String& s);
};
