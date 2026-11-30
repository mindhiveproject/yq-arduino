// Just enough of the ESP32 core's BLE library to build YQBleStream on a desktop,
// with what the core really does kept where it matters: notify() cuts a value off
// at the MTU, and getPeerMTU() is 23 until the link negotiates more.
#pragma once

#include <Arduino.h>

#include <string>
#include <vector>

class BLEServer;
class BLECharacteristic;

class BLEServerCallbacks {
 public:
  virtual ~BLEServerCallbacks() {}
  virtual void onConnect(BLEServer*) {}
  virtual void onDisconnect(BLEServer*) {}
};

class BLECharacteristicCallbacks {
 public:
  virtual ~BLECharacteristicCallbacks() {}
  virtual void onWrite(BLECharacteristic*) {}
};

class BLEDescriptor {
 public:
  virtual ~BLEDescriptor() {}
};

class BLE2902 : public BLEDescriptor {};

class BLECharacteristic {
 public:
  static const uint32_t PROPERTY_WRITE = 1, PROPERTY_WRITE_NR = 2, PROPERTY_NOTIFY = 4;

  BLECharacteristic(const char* uuid_, uint32_t properties_, BLEServer* server_)
      : uuid(uuid_), properties(properties_), server(server_) {}

  void addDescriptor(BLEDescriptor*) {}
  void setCallbacks(BLECharacteristicCallbacks* callbacks_) { callbacks = callbacks_; }
  void setValue(uint8_t* data, size_t size) { value.assign(data, data + size); }
  uint8_t* getData() { return value.data(); }
  size_t getLength() { return value.size(); }
  void notify();

  // What the app does: writes a value and fires the callback.
  void writeFromApp(const std::vector<uint8_t>& bytes) {
    value = bytes;
    if (callbacks) callbacks->onWrite(this);
  }

  std::string uuid;
  uint32_t properties;
  BLEServer* server;
  BLECharacteristicCallbacks* callbacks = nullptr;
  std::vector<uint8_t> value;
  std::vector<std::vector<uint8_t> > notes;
  int truncated = 0;
};

class BLEService {
 public:
  BLEService(const char* uuid_, BLEServer* server_) : uuid(uuid_), server(server_) {}
  BLECharacteristic* createCharacteristic(const char* id, uint32_t properties) {
    characteristics.push_back(new BLECharacteristic(id, properties, server));
    return characteristics.back();
  }
  void start() { started = true; }

  std::string uuid;
  BLEServer* server;
  bool started = false;
  std::vector<BLECharacteristic*> characteristics;
};

class BLEServer {
 public:
  void setCallbacks(BLEServerCallbacks* callbacks_) { callbacks = callbacks_; }
  BLEService* createService(const char* uuid) {
    service = new BLEService(uuid, this);
    return service;
  }
  void startAdvertising() { advertising = true; }
  uint16_t getConnId() { return 7; }
  uint16_t getPeerMTU(uint16_t connId) { return connId == 7 ? mtu : 0; }

  // What the radio does.
  void appConnects() {
    advertising = false;
    if (callbacks) callbacks->onConnect(this);
  }
  void appDisconnects() {
    if (callbacks) callbacks->onDisconnect(this);
  }

  BLEServerCallbacks* callbacks = nullptr;
  BLEService* service = nullptr;
  bool advertising = false;
  uint16_t mtu = 23;
};

inline void BLECharacteristic::notify() {
  std::vector<uint8_t> note = value;
  const size_t room = server->mtu > 3 ? server->mtu - 3u : 20u;
  if (note.size() > room) {
    note.resize(room);
    truncated++;
  }
  notes.push_back(note);
}

class BLEAdvertising {
 public:
  void addServiceUUID(const char* uuid) { serviceUUID = uuid; }
  void setScanResponse(bool) {}
  std::string serviceUUID;
};

class BLEDevice {
 public:
  static void init(const char* name) { deviceName() = name; }
  static int setMTU(uint16_t mtu) {
    localMTU() = mtu;
    return 0;
  }
  static BLEServer* createServer() {
    server() = new BLEServer();
    return server();
  }
  static BLEAdvertising* getAdvertising() {
    static BLEAdvertising advertising;
    return &advertising;
  }

  static std::string& deviceName() {
    static std::string name;
    return name;
  }
  static uint16_t& localMTU() {
    static uint16_t mtu = 23;
    return mtu;
  }
  static BLEServer*& server() {
    static BLEServer* s = nullptr;
    return s;
  }
};
