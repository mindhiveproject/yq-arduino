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
//   void setup() { ble.begin("YQ ESP32"); yq.begin(); }
//   void loop()  { if (!ble.connected()) { yq.idle(); return; } yq.poll(); ... }
//
// Uses the BLE library that ships with the arduino-esp32 core (Bluedroid or
// NimBLE).
#pragma once

#if !defined(ESP32)
#error "YQBle.h is for ESP32 boards. On other boards pass a serial Stream to YQBoard."
#endif

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#if !defined(CONFIG_NIMBLE_ENABLED)
#include <BLE2902.h>  // Bluedroid needs the notify descriptor added by hand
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

class YQBleStream : public Stream, private BLEServerCallbacks, private BLECharacteristicCallbacks {
 public:
  // Starts advertising the service under `deviceName`. Call once, from setup().
  void begin(const char* deviceName) {
    BLEDevice::init(deviceName);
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
  }

  // True while an app is connected.
  bool connected() const { return _connected; }

  // Bytes per notification. 20 is safe on every link. After the app has
  // negotiated a larger ATT MTU, set this to (MTU - 3) for more throughput.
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
    if (!_connected || !_tx) return size;  // nobody listening; drop
    for (size_t sent = 0; sent < size;) {
      const size_t n = (size - sent) < _chunk ? (size - sent) : _chunk;
      _tx->setValue(const_cast<uint8_t*>(data) + sent, n);
      _tx->notify();
      sent += n;
      if (_gap) delay(_gap);
    }
    return size;
  }

 private:
  // The BLE stack calls these from its own task; _head is written only there
  // and _tail only by read(), so each side owns one index.
  void onConnect(BLEServer*) override { _connected = true; }
  void onDisconnect(BLEServer*) override {
    _connected = false;
    _server->startAdvertising();  // so the app can reconnect
  }
  void onWrite(BLECharacteristic* c) override {
    const uint8_t* p = c->getData();
    const size_t n = c->getLength();
    for (size_t i = 0; i < n; i++) {
      const uint16_t next = (_head + 1) % sizeof _buf;
      if (next == _tail) break;  // full: the CRC will reject the torn frame
      _buf[_head] = p[i];
      _head = next;
    }
  }

  BLEServer* _server = nullptr;
  BLECharacteristic* _tx = nullptr;
  volatile bool _connected = false;
  uint16_t _chunk = 20, _gap = 0;
  uint8_t _buf[YQ_BLE_RX_BUFFER];
  volatile uint16_t _head = 0, _tail = 0;
};
