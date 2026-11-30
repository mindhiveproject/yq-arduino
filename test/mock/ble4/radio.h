// What ble_harness.cpp needs from the mock radio, the same on both BLE APIs. This
// is the one for arduino-esp32 4.x; ../ble3/radio.h is the one for 3.x.
#pragma once

#include "BLE.h"

namespace radio {

struct Characteristic {
  std::vector<std::vector<uint8_t> >* notes;  // what the board notified
  int* truncated;                             // notifications cut off at the MTU
  std::string properties;
  std::function<void(const std::vector<uint8_t>&)> write;  // the app writes
};

inline mock::Server& server() { return *mock::radio().server; }

inline Characteristic characteristic(const char* uuid) {
  for (const std::shared_ptr<mock::Characteristic>& c : server().services.at(0)->characteristics) {
    if (c->uuid != uuid) continue;
    std::string p;
    if (c->properties & (uint32_t)BLEProperty::Write) p += "write,";
    if (c->properties & (uint32_t)BLEProperty::WriteNR) p += "nr,";
    if (c->properties & (uint32_t)BLEProperty::Notify) p += "notify,";
    if (!p.empty()) p.pop_back();
    std::shared_ptr<mock::Characteristic> chr = c;
    return Characteristic{&chr->notes, &chr->truncated, p, [chr](const std::vector<uint8_t>& bytes) {
                            chr->value = bytes;
                            if (chr->onWrite) {
                              BLECharacteristic handle(chr);
                              chr->onWrite(handle, BLEConnInfo(server().connHandle));
                            }
                          }};
  }
  std::cerr << "no characteristic " << uuid << "\n";
  exit(2);
}

inline void app_connects() {
  mock::Server& s = server();
  if (!s.started) {
    std::cerr << "an app connected before server.start(); on 4.x the services are not served until then\n";
    exit(2);
  }
  s.connected = true;
  mock::radio().advertising.running = false;
  if (s.onConnect) {
    BLEServer handle(mock::radio().server);
    s.onConnect(handle, BLEConnInfo(s.connHandle));
  }
}

inline void app_disconnects() {
  mock::Server& s = server();
  s.connected = false;
  if (s.advertiseOnDisconnect) mock::radio().advertising.running = true;
  if (s.onDisconnect) {
    BLEServer handle(mock::radio().server);
    s.onDisconnect(handle, BLEConnInfo(s.connHandle), 0x13);
  }
}

inline void set_peer_mtu(uint16_t mtu) { server().mtu = mtu; }
inline uint16_t local_mtu() { return mock::radio().localMtu; }
inline bool advertising() { return mock::radio().advertising.running; }
inline std::string advertised_service() { return mock::radio().advertising.service; }

}  // namespace radio
