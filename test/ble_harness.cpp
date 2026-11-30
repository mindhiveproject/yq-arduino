// Drives YQBleStream from stdin, as the Esp32Ble example would, on the mock radio
// in test/mock. One line per command, one line of output each.
//
//   build: g++ -std=c++11 -DESP32 -Itest/mock -Isrc test/ble_harness.cpp src/YQ.cpp
//   usage: ble_harness

#include <Arduino.h>

#include <iostream>
#include <sstream>
#include <string>

#include "YQ.h"
#include "YQBle.h"

uint32_t mock_millis = 0;

static YQBleStream ble;
static YQBoard yq(ble, "esp32-1");
static YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(100).chunk(1);
// Thirty samples of three int16 channels: one frame of 180 bytes of samples.
static YQSensor wave = yq.sensor("wave", YQ_INT16).channels(3).rate(100).chunk(30);
static YQActuator led = yq.actuator("led", YQ_UINT8);

static std::string hex(const std::vector<uint8_t>& v) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (uint8_t b : v) {
    s += d[b >> 4];
    s += d[b & 15];
  }
  return s;
}

static std::vector<uint8_t> unhex(const std::string& s) {
  std::vector<uint8_t> v;
  for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back((uint8_t)std::stoi(s.substr(i, 2), nullptr, 16));
  return v;
}

static BLECharacteristic* characteristic(const char* uuid) {
  for (BLECharacteristic* c : BLEDevice::server()->service->characteristics) {
    if (c->uuid == uuid) return c;
  }
  std::cerr << "no characteristic " << uuid << "\n";
  exit(2);
}

static std::string properties(const BLECharacteristic* c) {
  std::string s;
  if (c->properties & BLECharacteristic::PROPERTY_WRITE) s += "write,";
  if (c->properties & BLECharacteristic::PROPERTY_WRITE_NR) s += "nr,";
  if (c->properties & BLECharacteristic::PROPERTY_NOTIFY) s += "notify,";
  if (!s.empty()) s.pop_back();
  return s;
}

int main() {
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a;
    in >> cmd;
    if (cmd == "begin") {  // setup()
      ble.begin("YQ ESP32");
      std::cout << "begin " << yq.begin() << "\n";
    } else if (cmd == "loop") {  // loop(), as in the example
      if (!ble.connected()) yq.idle();
      else yq.poll();
      std::cout << "ok\n";
    } else if (cmd == "connect") {
      BLEDevice::server()->appConnects();
      std::cout << "ok\n";
    } else if (cmd == "disconnect") {
      BLEDevice::server()->appDisconnects();
      std::cout << "ok\n";
    } else if (cmd == "mtu") {
      in >> BLEDevice::server()->mtu;
      std::cout << "ok\n";
    } else if (cmd == "chunk") {
      uint16_t n;
      in >> n;
      ble.setChunkSize(n);
      std::cout << "ok\n";
    } else if (cmd == "gap") {
      uint16_t n;
      in >> n;
      ble.setNotifyGap(n);
      std::cout << "ok\n";
    } else if (cmd == "now") {
      std::cout << "now " << millis() << "\n";
    } else if (cmd == "write") {
      in >> a;
      characteristic(YQ_BLE_RX_UUID)->writeFromApp(unhex(a));
      std::cout << "ok\n";
    } else if (cmd == "poll") {
      yq.poll();
      std::cout << "ok\n";
    } else if (cmd == "push") {
      in >> a;
      YQSensor& sensor = a == "wave" ? wave : pot;
      bool ok = true;
      long v;
      while (in >> v) ok = sensor.push((int32_t)v) && ok;
      std::cout << "push " << ok << "\n";
    } else if (cmd == "flush") {
      yq.flush();
      std::cout << "ok\n";
    } else if (cmd == "read") {
      in >> a;
      std::cout << "read " << led.read() << "\n";
    } else if (cmd == "notes") {
      BLECharacteristic* tx = characteristic(YQ_BLE_TX_UUID);
      std::cout << "notes";
      for (const std::vector<uint8_t>& note : tx->notes) std::cout << " " << hex(note);
      std::cout << "\n";
      tx->notes.clear();
    } else if (cmd == "truncated") {
      std::cout << "truncated " << characteristic(YQ_BLE_TX_UUID)->truncated << "\n";
    } else if (cmd == "state") {
      std::cout << "state " << yq.streaming() << " " << yq.dropped() << "\n";
    } else if (cmd == "info") {
      std::cout << "info service=" << BLEDevice::getAdvertising()->serviceUUID
                << " advertising=" << BLEDevice::server()->advertising
                << " localmtu=" << BLEDevice::localMTU()
                << " rxprops=" << properties(characteristic(YQ_BLE_RX_UUID))
                << " txprops=" << properties(characteristic(YQ_BLE_TX_UUID)) << "\n";
    } else {
      std::cout << "error unknown command\n";
    }
    std::cout.flush();
  }
  return 0;
}
