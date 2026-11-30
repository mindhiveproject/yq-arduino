// Just enough of arduino-esp32 4.x's BLE library to build YQBleStream on a desktop.
// The API is the real one: handles that are cheap to copy, lambdas for callbacks,
// BTStatus results, and a server that must be start()ed. What the stack does that
// matters here is kept: notify() cuts a value off at the MTU, getPeerMTU() is 0 for a
// connection the stack does not know, and connecting without server.start() is an
// error.
#pragma once

#include <Arduino.h>

#include <stdlib.h>

#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// The real one is the core's String; only what the library passes in is needed.
struct String {
  std::string s;
  String(const char* c) : s(c) {}
};

class BTStatus {
 public:
  BTStatus(bool ok = true) : ok_(ok) {}
  explicit operator bool() const { return ok_; }

 private:
  bool ok_;
};

struct BLEUUID {
  std::string s;
  BLEUUID(const char* c) : s(c) {}
};

enum class BLEProperty : uint32_t { Write = 1, WriteNR = 2, Notify = 4 };
inline BLEProperty operator|(BLEProperty a, BLEProperty b) {
  return (BLEProperty)((uint32_t)a | (uint32_t)b);
}

enum class BLEPermission : uint32_t { ReadOpen = 1, WriteOpen = 2 };

class BLEConnInfo {
 public:
  explicit BLEConnInfo(uint16_t handle = 0) : handle_(handle) {}
  uint16_t getHandle() const { return handle_; }

 private:
  uint16_t handle_;
};

class BLEServer;
class BLEService;
class BLECharacteristic;
class BLEAdvertising;

namespace mock {

struct Server;

struct Characteristic {
  std::string uuid;
  uint32_t properties;
  Server* server;
  std::function<void(BLECharacteristic&, const BLEConnInfo&)> onWrite;
  std::vector<uint8_t> value;
  std::vector<std::vector<uint8_t> > notes;
  int truncated = 0;
};

struct Service {
  std::string uuid;
  std::vector<std::shared_ptr<Characteristic> > characteristics;
};

struct Server {
  std::function<void(BLEServer&, const BLEConnInfo&)> onConnect;
  std::function<void(BLEServer&, const BLEConnInfo&, uint8_t)> onDisconnect;
  std::vector<std::shared_ptr<Service> > services;
  bool started = false;
  bool advertiseOnDisconnect = false;
  bool connected = false;
  uint16_t connHandle = 7;
  uint16_t mtu = 23;
};

struct Advertising {
  std::string service;
  std::string name;
  bool running = false;
};

struct Radio {
  bool began = false;
  uint16_t localMtu = 23;
  std::shared_ptr<Server> server;
  Advertising advertising;
};

inline Radio& radio() {
  static Radio r;
  return r;
}

}  // namespace mock

class BLECharacteristic {
 public:
  BLECharacteristic() {}
  explicit BLECharacteristic(std::shared_ptr<mock::Characteristic> p) : p_(std::move(p)) {}
  explicit operator bool() const { return (bool)p_; }

  void onWrite(std::function<void(BLECharacteristic&, const BLEConnInfo&)> handler) { p_->onWrite = handler; }
  const uint8_t* getValue(size_t* length = nullptr) const {
    if (length) *length = p_->value.size();
    return p_->value.data();
  }
  BTStatus notify(const uint8_t* data = nullptr, size_t length = 0) {
    std::vector<uint8_t> note(data, data + length);
    const size_t room = p_->server->mtu > 3 ? p_->server->mtu - 3u : 20u;
    if (note.size() > room) {
      note.resize(room);
      p_->truncated++;
    }
    p_->notes.push_back(note);
    return true;
  }

 private:
  std::shared_ptr<mock::Characteristic> p_;
};

class BLEService {
 public:
  BLEService() {}
  BLEService(std::shared_ptr<mock::Service> p, mock::Server* server) : p_(std::move(p)), server_(server) {}
  explicit operator bool() const { return (bool)p_; }

  BLECharacteristic createCharacteristic(const BLEUUID& uuid, BLEProperty properties, BLEPermission) {
    auto c = std::make_shared<mock::Characteristic>();
    c->uuid = uuid.s;
    c->properties = (uint32_t)properties;
    c->server = server_;
    p_->characteristics.push_back(c);
    return BLECharacteristic(c);
  }

 private:
  std::shared_ptr<mock::Service> p_;
  mock::Server* server_ = nullptr;
};

class BLEServer {
 public:
  BLEServer() {}
  explicit BLEServer(std::shared_ptr<mock::Server> p) : p_(std::move(p)) {}
  explicit operator bool() const { return (bool)p_; }

  void onConnect(std::function<void(BLEServer&, const BLEConnInfo&)> handler) { p_->onConnect = handler; }
  void onDisconnect(std::function<void(BLEServer&, const BLEConnInfo&, uint8_t)> handler) {
    p_->onDisconnect = handler;
  }
  void advertiseOnDisconnect(bool enable) { p_->advertiseOnDisconnect = enable; }
  BLEService createService(const BLEUUID& uuid) {
    auto s = std::make_shared<mock::Service>();
    s->uuid = uuid.s;
    p_->services.push_back(s);
    return BLEService(s, p_.get());
  }
  BTStatus start() {
    p_->started = true;
    return true;
  }
  uint16_t getPeerMTU(uint16_t connHandle) const {
    return p_->connected && connHandle == p_->connHandle ? p_->mtu : 0;
  }

 private:
  std::shared_ptr<mock::Server> p_;
};

class BLEAdvertising {
 public:
  void reset() { *a() = mock::Advertising(); }
  void setName(const String& name) { a()->name = name.s; }
  void addServiceUUID(const BLEUUID& uuid) { a()->service = uuid.s; }
  BTStatus start() {
    a()->running = true;
    return true;
  }

 private:
  static mock::Advertising* a() { return &mock::radio().advertising; }
};

class BLEClass {
 public:
  BTStatus begin(const String&) {
    mock::radio().began = true;
    return true;
  }
  BTStatus setMTU(uint16_t mtu) {
    mock::radio().localMtu = mtu;
    return true;
  }
  BLEServer createServer() {
    mock::radio().server = std::make_shared<mock::Server>();
    return BLEServer(mock::radio().server);
  }
  BLEAdvertising getAdvertising() { return BLEAdvertising(); }
};

static BLEClass BLE;
