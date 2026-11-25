// Just enough of the Arduino core to build the library on a desktop.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <deque>
#include <vector>

#define ARDUINO 10607
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t*)(p))
#define strlen_P strlen

class __FlashStringHelper;
#define F(s) (reinterpret_cast<const __FlashStringHelper*>(s))

// The test sets the clock; micros() is millis() * 1000.
extern uint32_t mock_millis;
inline uint32_t millis() { return mock_millis; }
inline uint32_t micros() { return mock_millis * 1000u; }
inline void delay(uint32_t ms) { mock_millis += ms; }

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
