// Drives YQBleStream from stdin, as the Esp32Ble example would, on the mock radio
// in test/mock. One line per command, one line of output each.
//
// Built once per BLE API the ESP32 core has had: test/mock/ble3 is arduino-esp32
// 3.x, test/mock/ble4 is 4.x, which also needs -DESP_ARDUINO_VERSION_MAJOR=4.
//
//   build: g++ -std=c++11 -DESP32 -Itest/mock -Itest/mock/ble3 -Isrc test/ble_harness.cpp src/YQ.cpp
//   usage: ble_harness

#include <Arduino.h>

#include <iostream>
#include <sstream>
#include <string>

#include "YQ.h"
#include "YQBle.h"
#include "radio.h"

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

int main() {
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a;
    in >> cmd;
    if (cmd == "begin") {  // setup()
      if (!ble.begin("YQ ESP32")) {
        std::cout << "error begin failed\n";
      } else {
        std::cout << "begin " << yq.begin() << "\n";
      }
    } else if (cmd == "loop") {  // loop(), as in the example
      if (!ble.connected()) yq.idle();
      else yq.poll();
      std::cout << "ok\n";
    } else if (cmd == "connect") {
      radio::app_connects();
      std::cout << "ok\n";
    } else if (cmd == "disconnect") {
      radio::app_disconnects();
      std::cout << "ok\n";
    } else if (cmd == "mtu") {
      uint16_t n;
      in >> n;
      radio::set_peer_mtu(n);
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
      radio::characteristic(YQ_BLE_RX_UUID).write(unhex(a));
      std::cout << "ok\n";
    } else if (cmd == "poll") {
      yq.poll();
      std::cout << "ok\n";
    } else if (cmd == "push") {  // one sample; the clock then moves on a period
      in >> a;
      YQSensor& sensor = a == "wave" ? wave : pot;
      bool ok = true;
      long v;
      while (in >> v) ok = sensor.push((int32_t)v) && ok;
      delay(10);  // both sensors run at 100 Hz
      std::cout << "push " << ok << "\n";
    } else if (cmd == "flush") {
      yq.flush();
      std::cout << "ok\n";
    } else if (cmd == "read") {
      in >> a;
      std::cout << "read " << led.read() << "\n";
    } else if (cmd == "notes") {
      radio::Characteristic tx = radio::characteristic(YQ_BLE_TX_UUID);
      std::cout << "notes";
      for (const std::vector<uint8_t>& note : *tx.notes) std::cout << " " << hex(note);
      std::cout << "\n";
      tx.notes->clear();
    } else if (cmd == "truncated") {
      std::cout << "truncated " << *radio::characteristic(YQ_BLE_TX_UUID).truncated << "\n";
    } else if (cmd == "state") {
      std::cout << "state " << yq.streaming() << " " << yq.dropped() << "\n";
    } else if (cmd == "info") {
      std::cout << "info service=" << radio::advertised_service()
                << " advertising=" << radio::advertising()
                << " localmtu=" << radio::local_mtu()
                << " rxprops=" << radio::characteristic(YQ_BLE_RX_UUID).properties
                << " txprops=" << radio::characteristic(YQ_BLE_TX_UUID).properties << "\n";
    } else {
      std::cout << "error unknown command\n";
    }
    std::cout.flush();
  }
  return 0;
}
