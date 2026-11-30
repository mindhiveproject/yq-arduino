// What ble_harness.cpp needs from the mock radio, the same on both BLE APIs. This
// is the one for arduino-esp32 3.x; ../ble4/radio.h is the one for 4.x.
#pragma once

#include <stdlib.h>

#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "BLEDevice.h"

namespace radio {

struct Characteristic {
  std::vector<std::vector<uint8_t> >* notes;  // what the board notified
  int* truncated;                             // notifications cut off at the MTU
  std::string properties;
  std::function<void(const std::vector<uint8_t>&)> write;  // the app writes
};

inline Characteristic characteristic(const char* uuid) {
  for (BLECharacteristic* c : BLEDevice::server()->service->characteristics) {
    if (c->uuid != uuid) continue;
    std::string p;
    if (c->properties & BLECharacteristic::PROPERTY_WRITE) p += "write,";
    if (c->properties & BLECharacteristic::PROPERTY_WRITE_NR) p += "nr,";
    if (c->properties & BLECharacteristic::PROPERTY_NOTIFY) p += "notify,";
    if (!p.empty()) p.pop_back();
    return Characteristic{&c->notes, &c->truncated, p,
                          [c](const std::vector<uint8_t>& bytes) { c->writeFromApp(bytes); }};
  }
  std::cerr << "no characteristic " << uuid << "\n";
  exit(2);
}

inline void app_connects() { BLEDevice::server()->appConnects(); }
inline void app_disconnects() { BLEDevice::server()->appDisconnects(); }
inline void set_peer_mtu(uint16_t mtu) { BLEDevice::server()->mtu = mtu; }
inline uint16_t local_mtu() { return BLEDevice::localMTU(); }
inline bool advertising() { return BLEDevice::server()->advertising; }
inline std::string advertised_service() { return BLEDevice::getAdvertising()->serviceUUID; }

}  // namespace radio
