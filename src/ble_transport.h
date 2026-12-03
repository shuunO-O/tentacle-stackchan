#pragma once

#include "config_store.h"

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <functional>
#include <vector>

class BleTransport {
public:
    static constexpr const char* kServiceUuid = "7c540001-9a6e-4c2b-8f1d-000000000001";
    static constexpr const char* kRxCharUuid  = "7c540002-9a6e-4c2b-8f1d-000000000001";
    static constexpr const char* kTxCharUuid  = "7c540003-9a6e-4c2b-8f1d-000000000001";

    static constexpr uint8_t kFlagStart = 0x01;
    static constexpr uint8_t kFlagEnd   = 0x02;
    static constexpr uint8_t kFlagCtrl  = 0x04;

    using RelayMessageCb  = std::function<void(const char* text, size_t len)>;
    using AuthStateCb     = std::function<void(bool authenticated)>;
    using ConfigUpdatedCb = std::function<void()>;
    using PairingEventCb  = std::function<void(bool paired)>;

    BleTransport();

    void begin(ConfigStore& cfgStore);
    void end();
    void update();

    bool isRunning() const { return _running; }
    bool isConnected() const { return _connected; }
    bool isAuthenticated() const { return _connected && _authenticated; }
    const String& deviceName() const { return _advName; }
    uint16_t currentMtu() const { return _mtu; }

    // 60-second pairing window controlled by TouchMenu / serial CLI
    void startPairingWindow(uint32_t durationMs = 60000);
    void cancelPairingWindow();
    bool isPairingWindowActive() const { return _pairingActive; }
    const String& pairingPin() const { return _pairingPin; }
    uint32_t pairingRemainingSec() const;

    bool sendRelayJson(const String& json);
    bool sendCtrlJson(const String& json);

    void onRelayMessage(RelayMessageCb cb) { _onRelayMessage = std::move(cb); }
    void onAuthStateChanged(AuthStateCb cb) { _onAuthChanged = std::move(cb); }
    void onConfigUpdated(ConfigUpdatedCb cb) { _onConfigUpdated = std::move(cb); }
    void onPairingCompleted(PairingEventCb cb) { _onPairingCompleted = std::move(cb); }

private:
    struct RawPacket {
        std::vector<uint8_t> bytes;
    };

    class ServerCb : public BLEServerCallbacks {
    public:
        explicit ServerCb(BleTransport& owner) : _owner(owner) {}
        void onConnect(BLEServer* pServer) override;
        void onDisconnect(BLEServer* pServer) override;
#if defined(CONFIG_NIMBLE_ENABLED)
        void onMtuChanged(BLEServer* pServer, ble_gap_conn_desc* desc, uint16_t mtu) override;
#endif
    private:
        BleTransport& _owner;
    };

    class RxCharCb : public BLECharacteristicCallbacks {
    public:
        explicit RxCharCb(BleTransport& owner) : _owner(owner) {}
        void onWrite(BLECharacteristic* pCharacteristic) override;
    private:
        BleTransport& _owner;
    };

    class TxCharCb : public BLECharacteristicCallbacks {
    public:
        explicit TxCharCb(BleTransport& owner) : _owner(owner) {}
#if defined(CONFIG_NIMBLE_ENABLED)
        void onSubscribe(BLECharacteristic* pCharacteristic, ble_gap_conn_desc* desc, uint16_t subValue) override;
#endif
    private:
        BleTransport& _owner;
    };

    ConfigStore* _cfgStore      = nullptr;
    BLEServer* _server          = nullptr;
    BLEService* _service        = nullptr;
    BLECharacteristic* _rxChar  = nullptr;
    BLECharacteristic* _txChar  = nullptr;

    ServerCb _serverCb;
    RxCharCb _rxCb;
    TxCharCb _txCb;

    String _advName;
    bool _running        = false;
    bool _connected      = false;
    bool _authenticated  = false;
    bool _subscribed     = false;
    uint16_t _mtu        = 23;
    uint8_t _txMsgId     = 0;

    // Cross-task event flags (written from NimBLE task, consumed in loop())
    SemaphoreHandle_t _mutex = nullptr;
    bool _evConnected        = false;
    bool _evDisconnected     = false;
    bool _evSubscribed       = false;
    uint16_t _evNewMtu       = 0;
    std::vector<RawPacket> _rxQueue;

    // Incoming frame reassembly
    bool _rxActive         = false;
    bool _rxIsCtrl         = false;
    uint8_t _rxMsgId       = 0;
    uint16_t _rxExpectedSeq = 0;
    uint16_t _rxTotal      = 0;
    String _rxAccum;

    // Handshake & pairing
    String _nonce;
    uint32_t _challengeDueMs   = 0;
    bool _pairingActive        = false;
    String _pairingPin;
    uint32_t _pairingExpireMs  = 0;
    int _pairWrongAttempts     = 0;

    RelayMessageCb _onRelayMessage;
    AuthStateCb _onAuthChanged;
    ConfigUpdatedCb _onConfigUpdated;
    PairingEventCb _onPairingCompleted;

    static String computeDeviceName();
    static String randomHex(size_t numBytes);
    static String computeHmacSha256Hex(const String& key, const String& msg);
    static bool constantTimeEquals(const String& a, const String& b);

    bool sendFramed(const String& json, bool isCtrl);
    void sendChallenge();
    void processPacket(const std::vector<uint8_t>& pkt);
    void handleCtrlMessage(const String& json);
    void resetReassembly();
};
