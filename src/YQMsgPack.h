// The subset of MessagePack that yq-arduino needs (layer 4).
//
// Writing: fixarray, fixmap, positive fixint/uint8/16/32, float32, fixstr/str8,
// bin8. Reading: fixarray/array16, uint, bin8/16. That is all a board ever
// sends or has to understand, so there is no dependency on a MessagePack
// library and no heap.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <Arduino.h>

namespace yqi {

// A string that may live in RAM or, on AVR, in flash (the F() macro).
struct Str {
  const char* p;
  bool flash;
  Str() : p(nullptr), flash(false) {}
  Str(const char* s) : p(s), flash(false) {}
  Str(const __FlashStringHelper* s) : p(reinterpret_cast<const char*>(s)), flash(true) {}
  bool empty() const { return p == nullptr; }
};

class Writer {
 public:
  Writer(uint8_t* buf, size_t cap) : _b(buf), _cap(cap), _n(0), _over(false) {}

  bool ok() const { return !_over; }
  size_t size() const { return _n; }

  void raw(uint8_t v) {
    if (_n < _cap) _b[_n++] = v;
    else _over = true;
  }
  void array(uint8_t n) { raw(0x90 | n); }  // n <= 15
  void map(uint8_t n) { raw(0x80 | n); }    // n <= 15

  // Smallest encoding, the way an off-the-shelf encoder picks it.
  void uint(uint32_t v) {
    if (v < 0x80) {
      raw((uint8_t)v);
    } else if (v <= 0xFF) {
      raw(0xCC);
      raw((uint8_t)v);
    } else if (v <= 0xFFFF) {
      raw(0xCD);
      raw((uint8_t)(v >> 8));
      raw((uint8_t)v);
    } else {
      u32(v);
    }
  }

  // Always 5 bytes. Used for timestamps so a frame's size does not depend on
  // the clock.
  void u32(uint32_t v) {
    raw(0xCE);
    raw((uint8_t)(v >> 24));
    raw((uint8_t)(v >> 16));
    raw((uint8_t)(v >> 8));
    raw((uint8_t)v);
  }

  void f32(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    raw(0xCA);
    raw((uint8_t)(u >> 24));
    raw((uint8_t)(u >> 16));
    raw((uint8_t)(u >> 8));
    raw((uint8_t)u);
  }

  // Strings longer than 255 bytes are truncated. With `sanitize`, ':' becomes
  // '_' because it separates the parts of a yq-data stream ID.
  void str(Str s, bool sanitize = false) {
    size_t n = s.flash ? strlen_P(s.p) : strlen(s.p);
    if (n > 255) n = 255;
    if (n < 32) {
      raw(0xA0 | (uint8_t)n);
    } else {
      raw(0xD9);
      raw((uint8_t)n);
    }
    for (size_t i = 0; i < n; i++) {
      char c = s.flash ? (char)pgm_read_byte(s.p + i) : s.p[i];
      if (sanitize && c == ':') c = '_';
      raw((uint8_t)c);
    }
  }

  void bin(const uint8_t* p, size_t n) {
    raw(0xC4);
    raw((uint8_t)n);
    for (size_t i = 0; i < n; i++) raw(p[i]);
  }

 private:
  uint8_t* _b;
  size_t _cap, _n;
  bool _over;
};

class Reader {
 public:
  Reader(const uint8_t* p, size_t n) : _p(p), _n(n), _i(0) {}

  bool array(uint8_t& count) {
    uint8_t b;
    if (!next(b)) return false;
    if ((b & 0xF0) == 0x90) {
      count = b & 0x0F;
      return true;
    }
    if (b == 0xDC) {  // array16
      uint32_t v;
      if (!be(2, v) || v > 255) return false;
      count = (uint8_t)v;
      return true;
    }
    return false;
  }

  bool uint(uint32_t& v) {
    uint8_t b;
    if (!next(b)) return false;
    if (b < 0x80) {
      v = b;
      return true;
    }
    if (b == 0xCC) return be(1, v);
    if (b == 0xCD) return be(2, v);
    if (b == 0xCE) return be(4, v);
    return false;
  }

  // Points into the original buffer; no copy.
  bool bin(const uint8_t*& p, size_t& n) {
    uint8_t b;
    uint32_t len;
    if (!next(b)) return false;
    if (b == 0xC4) {
      if (!be(1, len)) return false;
    } else if (b == 0xC5) {
      if (!be(2, len)) return false;
    } else {
      return false;
    }
    if (len > _n - _i) return false;
    p = _p + _i;
    n = len;
    _i += len;
    return true;
  }

 private:
  bool next(uint8_t& b) {
    if (_i >= _n) return false;
    b = _p[_i++];
    return true;
  }
  bool be(uint8_t bytes, uint32_t& v) {
    if (bytes > _n - _i) return false;
    v = 0;
    while (bytes--) v = (v << 8) | _p[_i++];
    return true;
  }

  const uint8_t* _p;
  size_t _n, _i;
};

}  // namespace yqi
