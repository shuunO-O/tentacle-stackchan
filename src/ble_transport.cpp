#include "ble_transport.h"

#include <ArduinoJson.h>
#include <esp_random.h>
#include <esp_task_wdt.h>
#include <mbedtls/md.h>

namespace {
constexpr size_t kFrameHeaderSize  = 6;
constexpr uint16_t kMaxFrameChunks = 128;
constexpr size_t kMaxRxJsonBytes   = 16384;
constexpr int kMaxWrongPinAttempts = 3;
}  // namespace

BleTransport::BleTransport()
    : _serverCb(*this), _rxCb(*this), _txCb(*this) {
    _mutex = xSemaphoreCreateMutex();
}

String BleTransport::computeDeviceName() {
    uint64_t mac = ESP.getEfuseMac();
    char buf[24];
    snprintf(buf, sizeof(buf), "StackChan-%04X", static_cast<unsigned int>((mac >> 32) & 0xFFFF));
    return String(buf);
}

String BleTransport::randomHex(size_t numBytes) {
    static const char kHex[] = "0123456789abcdef";
    std::vector<uint8_t> raw(numBytes);
    esp_fill_random(raw.data(), raw.size());
    String out;
    out.reserve(numBytes * 2);
    for (uint8_t b : raw) {
        out += kHex[(b >> 4) & 0x0F];
        out += kHex[b & 0x0F];
    }
    return out;
}

String BleTransport::computeHmacSha256Hex(const String& key, const String& msg) {
    uint8_t mac[32] = {};
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md) return "";
    mbedtls_md_hmac(
        md,
        reinterpret_cast<const unsigned char*>(key.c_str()),
        key.length(),
        reinterpret_cast<const unsigned char*>(msg.c_str()),
        msg.length(),
        mac);
    static const char kHex[] = "0123456789abcdef";
    String out;
    out.reserve(64);
    for (uint8_t b : mac) {
        out += kHex[(b >> 4) & 0x0F];
        out += kHex[b & 0x0F];
    }
    return out;
}

bool BleTransport::constantTimeEquals(const String& a, const String& b) {
    if (a.length() != b.length() || a.isEmpty()) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < a.length(); ++i) {
        diff |= static_cast<uint8_t>(a[i]) ^ static_cast<uint8_t>(b[i]);
    }
    return diff == 0;
}

void BleTransport::ServerCb::onConnect(BLEServer* /*pServer*/) {
    if (xSemaphoreTake(_owner._mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        _owner._evConnected    = true;
        _owner._evDisconnected = false;
        _owner._evNewMtu       = 23;
        xSemaphoreGive(_owner._mutex);
    }
}

void BleTransport::ServerCb::onDisconnect(BLEServer* /*pServer*/) {
    if (xSemaphoreTake(_owner._mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        _owner._evDisconnected = true;
        _owner._evConnected    = false;
        _owner._evSubscribed   = false;
        xSemaphoreGive(_owner._mutex);
    }
}

#if defined(CONFIG_NIMBLE_ENABLED)
void BleTransport::ServerCb::onMtuChanged(BLEServer* /*pServer*/, ble_gap_conn_desc* /*desc*/, uint16_t mtu) {
    if (xSemaphoreTake(_owner._mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        _owner._evNewMtu = mtu;
        xSemaphoreGive(_owner._mutex);
    }
}
#endif

void BleTransport::RxCharCb::onWrite(BLECharacteristic* pCharacteristic) {
    const uint8_t* data = pCharacteristic->getData();
    size_t len          = pCharacteristic->getLength();
    if (!data || len < kFrameHeaderSize) return;

    if (xSemaphoreTake(_owner._mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (_owner._rxQueue.size() < 96) {
            RawPacket pkt;
            pkt.bytes.assign(data, data + len);
            _owner._rxQueue.push_back(std::move(pkt));
        }
        xSemaphoreGive(_owner._mutex);
    }
}

#if defined(CONFIG_NIMBLE_ENABLED)
void BleTransport::TxCharCb::onSubscribe(BLECharacteristic* /*pCharacteristic*/, ble_gap_conn_desc* /*desc*/, uint16_t subValue) {
    if (subValue > 0 && xSemaphoreTake(_owner._mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        _owner._evSubscribed = true;
        xSemaphoreGive(_owner._mutex);
    }
}
#endif

void BleTransport::begin(ConfigStore& cfgStore) {
    if (_running) return;
    _cfgStore = &cfgStore;
    if (_advName.isEmpty()) {
        _advName = computeDeviceName();
    }

    _connected      = false;
    _authenticated  = false;
    _subscribed     = false;
    _mtu            = 23;
    _challengeDueMs = 0;
    _nonce          = "";
    resetReassembly();

    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        _evConnected    = false;
        _evDisconnected = false;
        _evSubscribed   = false;
        _evNewMtu       = 0;
        _rxQueue.clear();
        xSemaphoreGive(_mutex);
    }

    BLEDevice::init(_advName);
    BLEDevice::setMTU(247);

    _server = BLEDevice::createServer();
    _server->setCallbacks(&_serverCb);

    _service = _server->createService(kServiceUuid);
    _rxChar  = _service->createCharacteristic(
        kRxCharUuid,
        BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    _rxChar->setCallbacks(&_rxCb);

    _txChar = _service->createCharacteristic(
        kTxCharUuid,
        BLECharacteristic::PROPERTY_NOTIFY);
    _txChar->setCallbacks(&_txCb);

    _service->start();

    BLEAdvertising* adv = BLEDevice::getAdvertising();
    adv->addServiceUUID(kServiceUuid);
    adv->setScanResponse(true);
    adv->setMinPreferred(0x06);
    adv->setMaxPreferred(0x12);
    adv->start();

    _running = true;
    Serial.printf("[ble] Advertising as %s (service %s)\n", _advName.c_str(), kServiceUuid);
}

void BleTransport::end() {
    if (!_running) return;
    bool wasAuth = _authenticated;

    BLEAdvertising* adv = BLEDevice::getAdvertising();
    if (adv) {
        adv->stop();
    }
    BLEDevice::deinit(false);  // Keep BT memory reusable for subsequent BLE mode switches

    _server        = nullptr;
    _service       = nullptr;
    _rxChar        = nullptr;
    _txChar        = nullptr;
    _running       = false;
    _connected     = false;
    _authenticated = false;
    _subscribed    = false;
    _pairingActive = false;
    _pairingPin    = "";
    _challengeDueMs = 0;
    resetReassembly();

    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        _rxQueue.clear();
        _evConnected    = false;
        _evDisconnected = false;
        _evSubscribed   = false;
        _evNewMtu       = 0;
        xSemaphoreGive(_mutex);
    }

    if (wasAuth && _onAuthChanged) {
        _onAuthChanged(false);
    }
    Serial.println(F("[ble] Stopped BLE transport."));
}

void BleTransport::startPairingWindow(uint32_t durationMs) {
    uint32_t code = esp_random() % 1000000;
    char buf[8];
    snprintf(buf, sizeof(buf), "%06lu", static_cast<unsigned long>(code));
    _pairingPin        = String(buf);
    _pairingActive     = true;
    _pairingExpireMs   = millis() + durationMs;
    _pairWrongAttempts = 0;
    Serial.printf("[ble] Pairing window open (%lus). PIN on screen.\n", static_cast<unsigned long>(durationMs / 1000));
    if (_connected && _subscribed) {
        sendChallenge();
    }
}

void BleTransport::cancelPairingWindow() {
    _pairingActive     = false;
    _pairingPin        = "";
    _pairingExpireMs   = 0;
    _pairWrongAttempts = 0;
}

uint32_t BleTransport::pairingRemainingSec() const {
    if (!_pairingActive) return 0;
    int32_t rem = static_cast<int32_t>(_pairingExpireMs - millis());
    if (rem <= 0) return 0;
    return static_cast<uint32_t>((rem + 999) / 1000);
}

void BleTransport::resetReassembly() {
    _rxActive      = false;
    _rxIsCtrl      = false;
    _rxMsgId       = 0;
    _rxExpectedSeq = 0;
    _rxTotal       = 0;
    _rxAccum       = "";
}

bool BleTransport::sendFramed(const String& json, bool isCtrl) {
    if (!_running || !_connected || !_txChar) return false;
    const size_t totalLen = json.length();
    const uint16_t effMtu = (_mtu >= 23) ? _mtu : 23;
    const size_t maxChunk = max<size_t>(14, static_cast<size_t>(effMtu) - 3 - kFrameHeaderSize);
    const size_t total    = (totalLen == 0) ? 1 : ((totalLen + maxChunk - 1) / maxChunk);
    if (total > kMaxFrameChunks) {
        Serial.printf("[ble] Frame too large (%u chunks, %u bytes)\n",
                      static_cast<unsigned int>(total),
                      static_cast<unsigned int>(totalLen));
        return false;
    }

    uint8_t msgId = _txMsgId++;
    std::vector<uint8_t> pkt(kFrameHeaderSize + maxChunk);

    for (size_t seq = 0; seq < total; ++seq) {
        if (!_connected || !_running) return false;
        size_t offset = seq * maxChunk;
        size_t n      = (offset < totalLen) ? min(maxChunk, totalLen - offset) : 0;

        uint8_t flags = isCtrl ? kFlagCtrl : 0;
        if (seq == 0) flags |= kFlagStart;
        if (seq + 1 == total) flags |= kFlagEnd;

        pkt[0] = flags;
        pkt[1] = msgId;
        pkt[2] = static_cast<uint8_t>(seq & 0xFF);
        pkt[3] = static_cast<uint8_t>((seq >> 8) & 0xFF);
        pkt[4] = static_cast<uint8_t>(total & 0xFF);
        pkt[5] = static_cast<uint8_t>((total >> 8) & 0xFF);
        if (n > 0) {
            memcpy(pkt.data() + kFrameHeaderSize, json.c_str() + offset, n);
        }

        _txChar->setValue(pkt.data(), kFrameHeaderSize + n);
        _txChar->notify(true);

        if (total > 1) {
            delay(8);
            if ((seq & 0x07) == 0) {
                esp_task_wdt_reset();
            }
        }
    }
    return true;
}

bool BleTransport::sendRelayJson(const String& json) {
    if (!_authenticated) return false;
    return sendFramed(json, false);
}

bool BleTransport::sendCtrlJson(const String& json) {
    return sendFramed(json, true);
}

void BleTransport::sendChallenge() {
    if (!_connected) return;
    if (_nonce.isEmpty()) {
        _nonce = randomHex(16);
    }
    JsonDocument doc;
    doc["ctrl"]      = "challenge";
    doc["nonce"]     = _nonce;
    doc["pairing"]   = _pairingActive;
    doc["paired"]    = _cfgStore ? _cfgStore->get().isBlePaired() : false;
    doc["name"]      = _advName;
    doc["device_id"] = _cfgStore ? _cfgStore->get().device_id : "";
    String out;
    serializeJson(doc, out);
    sendCtrlJson(out);
}

void BleTransport::update() {
    if (!_running) return;

    uint32_t now = millis();
    if (_pairingActive && static_cast<int32_t>(now - _pairingExpireMs) >= 0) {
        Serial.println(F("[ble] Pairing window expired."));
        cancelPairingWindow();
        if (_onPairingCompleted) {
            _onPairingCompleted(false);
        }
    }

    bool evConn    = false;
    bool evDisc    = false;
    bool evSub     = false;
    uint16_t evMtu = 0;
    std::vector<RawPacket> packets;

    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        evConn          = _evConnected;
        evDisc          = _evDisconnected;
        evSub           = _evSubscribed;
        evMtu           = _evNewMtu;
        _evConnected    = false;
        _evDisconnected = false;
        _evSubscribed   = false;
        _evNewMtu       = 0;
        if (!_rxQueue.empty()) {
            packets.swap(_rxQueue);
        }
        xSemaphoreGive(_mutex);
    }

    if (evMtu >= 23) {
        _mtu = evMtu;
        Serial.printf("[ble] MTU updated: %u\n", _mtu);
    }

    if (evConn) {
        _connected      = true;
        _authenticated  = false;
        _subscribed     = false;
        _challengeDueMs = 0;
        resetReassembly();
        Serial.println(F("[ble] Client connected."));
    }

    if (evSub && _connected) {
        _subscribed     = true;
        _challengeDueMs = now + 150;
        Serial.println(F("[ble] Client subscribed to TX notifications."));
    }

    if (evDisc) {
        bool wasAuth    = _authenticated;
        _connected      = false;
        _authenticated  = false;
        _subscribed     = false;
        _challengeDueMs = 0;
        _nonce          = "";
        resetReassembly();
        Serial.println(F("[ble] Client disconnected; restarting advertising."));
        if (wasAuth && _onAuthChanged) {
            _onAuthChanged(false);
        }
        BLEAdvertising* adv = BLEDevice::getAdvertising();
        if (adv) {
            adv->start();
        }
    }

    if (_connected && _challengeDueMs > 0 && static_cast<int32_t>(now - _challengeDueMs) >= 0) {
        _challengeDueMs = 0;
        sendChallenge();
    }

    for (const auto& pkt : packets) {
        processPacket(pkt.bytes);
    }
}

void BleTransport::processPacket(const std::vector<uint8_t>& pkt) {
    if (pkt.size() < kFrameHeaderSize) return;
    uint8_t flags  = pkt[0];
    uint8_t msgId  = pkt[1];
    uint16_t seq   = static_cast<uint16_t>(pkt[2]) | (static_cast<uint16_t>(pkt[3]) << 8);
    uint16_t total = static_cast<uint16_t>(pkt[4]) | (static_cast<uint16_t>(pkt[5]) << 8);
    bool isStart   = (flags & kFlagStart) != 0;
    bool isEnd     = (flags & kFlagEnd) != 0;
    bool isCtrl    = (flags & kFlagCtrl) != 0;

    if (total == 0 || total > kMaxFrameChunks || seq >= total) {
        resetReassembly();
        return;
    }

    if (isStart) {
        if (seq != 0) {
            resetReassembly();
            return;
        }
        _rxActive      = true;
        _rxIsCtrl      = isCtrl;
        _rxMsgId       = msgId;
        _rxExpectedSeq = 0;
        _rxTotal       = total;
        _rxAccum       = "";
    }

    if (!_rxActive || msgId != _rxMsgId || seq != _rxExpectedSeq || total != _rxTotal || isCtrl != _rxIsCtrl) {
        resetReassembly();
        return;
    }

    size_t payloadLen = pkt.size() - kFrameHeaderSize;
    if (_rxAccum.length() + payloadLen > kMaxRxJsonBytes) {
        resetReassembly();
        return;
    }
    if (payloadLen > 0) {
        _rxAccum.concat(reinterpret_cast<const char*>(pkt.data() + kFrameHeaderSize), payloadLen);
    }
    _rxExpectedSeq++;

    if (isEnd || _rxExpectedSeq >= _rxTotal) {
        String complete = _rxAccum;
        bool ctrlMsg    = _rxIsCtrl;
        resetReassembly();
        if (ctrlMsg) {
            handleCtrlMessage(complete);
        } else if (_authenticated && _onRelayMessage) {
            _onRelayMessage(complete.c_str(), complete.length());
        }
    }
}

void BleTransport::handleCtrlMessage(const String& json) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) {
        return;
    }
    const char* ctrl = doc["ctrl"] | "";

    if (strcmp(ctrl, "hello_ble") == 0) {
        _subscribed     = true;
        _challengeDueMs = 0;
        if (_authenticated && _cfgStore) {
            const DeviceConfig& cfg = _cfgStore->get();
            JsonDocument resp;
            resp["ctrl"]          = "auth_ok";
            resp["name"]          = _advName;
            resp["device_id"]     = cfg.device_id;
            resp["device_secret"] = cfg.device_secret;
            resp["server_url"]    = cfg.server_url;
            String out;
            serializeJson(resp, out);
            sendCtrlJson(out);
            return;
        }
        sendChallenge();
        return;
    }

    if (strcmp(ctrl, "pair_req") == 0) {
        if (!_pairingActive || !_cfgStore) {
            sendCtrlJson("{\"ctrl\":\"pair_err\",\"reason\":\"pairing_not_open\"}");
            return;
        }
        String pin = doc["pin"] | "";
        pin.trim();
        if (!constantTimeEquals(pin, _pairingPin)) {
            _pairWrongAttempts++;
            if (_pairWrongAttempts >= kMaxWrongPinAttempts) {
                cancelPairingWindow();
                sendCtrlJson("{\"ctrl\":\"pair_err\",\"reason\":\"too_many_attempts\"}");
                if (_onPairingCompleted) _onPairingCompleted(false);
            } else {
                sendCtrlJson("{\"ctrl\":\"pair_err\",\"reason\":\"bad_pin\"}");
            }
            return;
        }

        String newKey = randomHex(32);
        _cfgStore->setBlePairKey(newKey);
        cancelPairingWindow();
        _authenticated = true;

        const DeviceConfig& cfg = _cfgStore->get();
        JsonDocument resp;
        resp["ctrl"]          = "pair_ok";
        resp["pair_key"]      = newKey;
        resp["name"]          = _advName;
        resp["device_id"]     = cfg.device_id;
        resp["device_secret"] = cfg.device_secret;
        resp["server_url"]    = cfg.server_url;
        String out;
        serializeJson(resp, out);
        sendCtrlJson(out);

        Serial.println(F("[ble] Pairing succeeded!"));
        if (_onPairingCompleted) _onPairingCompleted(true);
        if (_onAuthChanged) _onAuthChanged(true);
        return;
    }

    if (strcmp(ctrl, "auth") == 0) {
        if (_authenticated && _cfgStore) {
            const DeviceConfig& cfg = _cfgStore->get();
            JsonDocument resp;
            resp["ctrl"]          = "auth_ok";
            resp["name"]          = _advName;
            resp["device_id"]     = cfg.device_id;
            resp["device_secret"] = cfg.device_secret;
            resp["server_url"]    = cfg.server_url;
            String out;
            serializeJson(resp, out);
            sendCtrlJson(out);
            return;
        }
        if (!_cfgStore || !_cfgStore->get().isBlePaired() || _nonce.isEmpty()) {
            sendCtrlJson("{\"ctrl\":\"auth_err\",\"reason\":\"not_paired\"}");
            return;
        }
        String clientHmac = doc["hmac"] | "";
        clientHmac.toLowerCase();
        String expected = computeHmacSha256Hex(_cfgStore->get().ble_pair_key, _nonce);
        if (!constantTimeEquals(clientHmac, expected)) {
            Serial.println(F("[ble] Auth failed: bad HMAC."));
            sendCtrlJson("{\"ctrl\":\"auth_err\",\"reason\":\"bad_hmac\"}");
            return;
        }
        _authenticated = true;
        _nonce         = "";

        const DeviceConfig& cfg = _cfgStore->get();
        JsonDocument resp;
        resp["ctrl"]          = "auth_ok";
        resp["name"]          = _advName;
        resp["device_id"]     = cfg.device_id;
        resp["device_secret"] = cfg.device_secret;
        resp["server_url"]    = cfg.server_url;
        String out;
        serializeJson(resp, out);
        sendCtrlJson(out);

        Serial.println(F("[ble] Client authenticated for relay."));
        if (_onAuthChanged) _onAuthChanged(true);
        return;
    }

    if (!_authenticated || !_cfgStore) {
        sendCtrlJson("{\"ctrl\":\"err\",\"reason\":\"unauthorized\"}");
        return;
    }

    if (strcmp(ctrl, "prov_set") == 0) {
        DeviceConfig& cfg = _cfgStore->mutableConfig();
        if (doc["wifi_ssid"].is<const char*>()) {
            String ssid = doc["wifi_ssid"].as<const char*>();
            String pass = doc["wifi_pass"] | "";
            _cfgStore->upsertWifi(ssid, pass);
        }
        if (doc["server_url"].is<const char*>()) {
            cfg.server_url = doc["server_url"].as<const char*>();
            cfg.server_url.trim();
        }
        if (doc["device_id"].is<const char*>()) {
            cfg.device_id = doc["device_id"].as<const char*>();
            cfg.device_id.trim();
        }
        if (doc["device_secret"].is<const char*>()) {
            cfg.device_secret = doc["device_secret"].as<const char*>();
            cfg.device_secret.trim();
        }
        if (doc["device_cookie"].is<const char*>()) {
            cfg.device_cookie = doc["device_cookie"].as<const char*>();
            cfg.device_cookie.trim();
        }
        if (doc["tls_insecure"].is<bool>()) {
            cfg.tls_insecure = doc["tls_insecure"].as<bool>();
        }
        _cfgStore->save();
        sendCtrlJson("{\"ctrl\":\"prov_ok\"}");
        Serial.println(F("[ble] Applied BLE provisioning config."));
        if (_onConfigUpdated) _onConfigUpdated();
        return;
    }

    if (strcmp(ctrl, "set_net_mode") == 0) {
        String mode = doc["mode"] | "auto";
        _cfgStore->setNetMode(mode);
        JsonDocument resp;
        resp["ctrl"] = "net_mode_ok";
        resp["mode"] = _cfgStore->get().net_mode;
        String out;
        serializeJson(resp, out);
        sendCtrlJson(out);
        if (_onConfigUpdated) _onConfigUpdated();
        return;
    }

    if (strcmp(ctrl, "get_net_info") == 0) {
        const DeviceConfig& cfg = _cfgStore->get();
        JsonDocument resp;
        resp["ctrl"]       = "net_info";
        resp["name"]       = _advName;
        resp["net_mode"]   = cfg.net_mode;
        resp["server_url"] = cfg.server_url;
        resp["device_id"]  = cfg.device_id;
        resp["has_cookie"] = !cfg.device_cookie.isEmpty();
        JsonArray ssids    = resp["wifi_ssids"].to<JsonArray>();
        for (const auto& slot : cfg.wifi) {
            if (!slot.ssid.isEmpty()) ssids.add(slot.ssid);
        }
        String out;
        serializeJson(resp, out);
        sendCtrlJson(out);
        return;
    }
}
