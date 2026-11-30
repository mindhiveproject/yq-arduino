// Just enough of the Arduino core to build the library on a desktop.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <deque>
#include <vector>

#define ARDUINO 10607

// The ESP32 core defines its own version. The BLE tests build once for 3.x and
// once for 4.x by passing -DESP_ARDUINO_VERSION_MAJOR.
#ifndef ESP_ARDUINO_VERSION_MAJOR
#define ESP_ARDUINO_VERSION_MAJOR 3
#endif
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t*)(p))
#define strlen_P strlen

class __FlashStringHelper;
#define F(s) (reinterpret_cast<const __FlashStringHelper*>(s))

// The test sets the clock: milliseconds in mock_millis, and the microseconds
// past the last millisecond in mock_micros_part(), 0..999.
extern uint32_t mock_millis;
inline uint32_t& mock_micros_part() {
  static uint32_t us = 0;
  return us;
}
inline uint32_t millis() { return mock_millis; }
inline uint32_t micros() { return mock_millis * 1000u + mock_micros_part(); }
inline void delay(uint32_t ms) { mock_millis += ms; }
inline void mock_advance_us(uint32_t us) {
  const uint32_t total = mock_micros_part() + us;
  mock_millis += total / 1000;
  mock_micros_part() = total % 1000;
}

class Stream {
 public:
  std::deque<uint8_t> rx;     // bytes the "app" has sent
  std::vector<uint8_t> tx;    // bytes the device has written

  virtual ~Stream() {}
  virtual int available() { return (int)rx.size(); }
  virtual int read() {
    if (rx.empty()) return -1;
    int b = rx.front();
    rx.pop_front();
    return b;
  }
  virtual int peek() { return rx.empty() ? -1 : rx.front(); }
  virtual void flush() {}
  virtual size_t write(uint8_t b) {
    tx.push_back(b);
    return 1;
  }
  virtual size_t write(const uint8_t* p, size_t n) {
    tx.insert(tx.end(), p, p + n);
    return n;
  }
};
