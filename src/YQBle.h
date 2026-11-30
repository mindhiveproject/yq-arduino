// ESP32 Bluetooth Low Energy as an Arduino Stream, over the Nordic UART Service.
//
// This is all the BLE code the library has. yq-arduino treats BLE as a byte
// pipe, so frames may be split across notifications or share one; the app's
// BluetoothTransport reassembles them.
//
//   #include <YQ.h>
//   #include <YQBle.h>
//
//   YQBleStream ble;
//   YQBoard yq(ble, "esp32-1");
//   ...
//   void setup() { if (!ble.begin("YQ ESP32")) while (true) delay(1000); yq.begin(); }
//   void loop()  { if (!ble.connected()) { yq.idle(); return; } yq.poll(); ... }
//
// Uses the BLE library that ships with the arduino-esp32 core, whichever stack
// (Bluedroid or NimBLE) it is built on. arduino-esp32 4.0 replaced that library's
// API, so both are supported: BLEDevice.h (3.x) and BLE.h (4.x) are told apart by the
// core's version at compile time, and the class below behaves the same on either.
#pragma once

#if !defined(ESP32)
#error "YQBle.h is for ESP32 boards. On other boards pass a serial Stream to YQBoard."
#endif

#include <Arduino.h>

// The core's version picks the API. Probing with __has_include does not work:
// the BLE library is not on the include path until a #include asks for it.
#if !defined(ESP_ARDUINO_VERSION_MAJOR)
#error "Could not tell which arduino-esp32 version this is. Update the ESP32 core."
#elif ESP_ARDUINO_VERSION_MAJOR >= 4
#define YQ_BLE_LEGACY 0  // arduino-esp32 4.x
#include <BLE.h>
#else
#define YQ_BLE_LEGACY 1  // arduino-esp32 3.x
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#if !defined(CONFIG_NIMBLE_ENABLED)
#include <BLE2902.h>  // Bluedroid needs the notify descriptor added by hand
#endif
#endif

// Nordic UART Service. Override before including to use other UUIDs; give the
// same ones to the app's BluetoothTransport.
#ifndef YQ_BLE_SERVICE_UUID
#define YQ_BLE_SERVICE_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#endif
#ifndef YQ_BLE_RX_UUID  // app -> board (the app writes here)
#define YQ_BLE_RX_UUID "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#endif
#ifndef YQ_BLE_TX_UUID  // board -> app (notifications)
#define YQ_BLE_TX_UUID "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
#endif

#ifndef YQ_BLE_RX_BUFFER
#define YQ_BLE_RX_BUFFER 512
#endif

// The largest ATT MTU to accept. The app's computer proposes one and the link uses
// the smaller of the two, so a bigger one means fewer notifications per frame.
#ifndef YQ_BLE_MTU
#define YQ_BLE_MTU 247
#endif

#if YQ_BLE_LEGACY
class YQBleStream : public Stream, private BLEServerCallbacks, private BLECharacteristicCallbacks {
#else
class YQBleStream : public Stream {
#endif
 public:
  // Starts advertising the service under `deviceName`. Call once, from setup().
  // False if the BLE stack would not start; nothing is advertised then.
  bool begin(const char* deviceName) {
#if YQ_BLE_LEGACY
    BLEDevice::init(deviceName);
    BLEDevice::setMTU(YQ_BLE_MTU);
    _server = BLEDevice::createServer();
    _server->setCallbacks(this);

    BLEService* service = _server->createService(YQ_BLE_SERVICE_UUID);
    _tx = service->createCharacteristic(YQ_BLE_TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
#if !defined(CONFIG_NIMBLE_ENABLED)
    _tx->addDescriptor(new BLE2902());
#endif
    BLECharacteristic* rx = service->createCharacteristic(
        YQ_BLE_RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rx->setCallbacks(this);
    service->start();

    BLEAdvertising* advertising = BLEDevice::getAdvertising();
    advertising->addServiceUUID(YQ_BLE_SERVICE_UUID);
    advertising->setScanResponse(true);
    _server->startAdvertising();
    return true;
#else
    if (!BLE.begin(deviceName)) return false;
    BLE.setMTU(YQ_BLE_MTU);
    _server = BLE.createServer();
    if (!_server) return false;

    // These run on the BLE stack's task; see the note on _head and _tail below.
    _server.onConnect([this](BLEServer&, const BLEConnInfo& conn) {
      _conn = conn.getHandle();
      _connected = true;
    });
    _server.onDisconnect([this](BLEServer&, const BLEConnInfo&, uint8_t) { _connected = false; });
    _server.advertiseOnDisconnect(true);  // so the app can reconnect

    const BLEUUID serviceUuid(YQ_BLE_SERVICE_UUID);
    BLEService service = _server.createService(serviceUuid);
    if (!service) return false;
    _tx = service.createCharacteristic(BLEUUID(YQ_BLE_TX_UUID), BLEProperty::Notify, BLEPermission::ReadOpen);
    BLECharacteristic rx = service.createCharacteristic(
        BLEUUID(YQ_BLE_RX_UUID), BLEProperty::Write | BLEProperty::WriteNR, BLEPermission::WriteOpen);
    if (!_tx || !rx) return false;
    rx.onWrite([this](BLECharacteristic& chr, const BLEConnInfo&) {
      size_t n = 0;
      const uint8_t* p = chr.getValue(&n);
      if (p) receive(p, n);
    });
    if (!_server.start()) return false;  // commits the services; 4.x needs this

    BLEAdvertising advertising = BLE.getAdvertising();
    advertising.reset();
    advertising.setName(deviceName);
    advertising.addServiceUUID(serviceUuid);
    return (bool)advertising.start();
#endif
  }

  // True while an app is connected.
  bool connected() const { return _connected; }

  // Limits the bytes per notification, 20 at the least. Each one already fits
  // the MTU the link negotiated, so this is rarely needed.
  void setChunkSize(uint16_t bytes) { _chunk = bytes < 20 ? 20 : bytes; }

  // Milliseconds to wait between notifications. Raise it if frames go missing
  // when sending a lot of data.
  void setNotifyGap(uint16_t ms) { _gap = ms; }

  // Stream
  int available() override {
    int n = (int)_head - (int)_tail;
    return n < 0 ? n + (int)sizeof _buf : n;
  }
  int read() override {
    if (_head == _tail) return -1;
    const uint8_t b = _buf[_tail];
    _tail = (_tail + 1) % sizeof _buf;
    return b;
  }
  int peek() override { return _head == _tail ? -1 : _buf[_tail]; }
  void flush() override {}

  // Print
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    if (!_connected) return size;  // nobody listening; drop
    // The MTU can change just after connecting, so it is read for every write.
    const uint16_t mtu = peerMtu();
    const uint16_t room = mtu > 23 ? mtu - 3 : 20;  // 0 from the stack means no answer yet
    const size_t chunk = room < _chunk ? room : _chunk;
    for (size_t sent = 0; sent < size;) {
      const size_t n = (size - sent) < chunk ? (size - sent) : chunk;
      notify(data + sent, n);
      sent += n;
      if (_gap) delay(_gap);
    }
    return size;
  }

 private:
  // The BLE stack calls the callbacks from its own task; _head is written only
  // there and _tail only by read(), so each side owns one index.
  void receive(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
      const uint16_t next = (_head + 1) % sizeof _buf;
      if (next == _tail) break;  // full: the CRC will reject the torn frame
      _buf[_head] = p[i];
      _head = next;
    }
  }

#if YQ_BLE_LEGACY
  uint16_t peerMtu() const { return _server->getPeerMTU(_server->getConnId()); }
  void notify(const uint8_t* data, size_t n) {
    _tx->setValue(const_cast<uint8_t*>(data), n);
    _tx->notify();
  }
  void onConnect(BLEServer*) override { _connected = true; }
  void onDisconnect(BLEServer*) override {
    _connected = false;
    _server->startAdvertising();  // so the app can reconnect
  }
  void onWrite(BLECharacteristic* c) override { receive(c->getData(), c->getLength()); }

  BLEServer* _server = nullptr;
  BLECharacteristic* _tx = nullptr;
#else
  uint16_t peerMtu() const { return _server.getPeerMTU(_conn); }
  void notify(const uint8_t* data, size_t n) { _tx.notify(data, n); }

  BLEServer _server;
  BLECharacteristic _tx;
  volatile uint16_t _conn = 0;
#endif
  volatile bool _connected = false;
  uint16_t _chunk = 512, _gap = 0;
  uint8_t _buf[YQ_BLE_RX_BUFFER];
  volatile uint16_t _head = 0, _tail = 0;
};
