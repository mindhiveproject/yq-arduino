// Layers 2 and 3 of yq-arduino: CRC-16 and COBS framing.
// No Arduino dependency, so the host tests can compile it directly.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace yqi {

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final XOR.
// crc16("123456789") == 0x29B1.
inline uint16_t crc16(const uint8_t* p, size_t n) {
  uint16_t crc = 0xFFFF;
  while (n--) {
    crc ^= (uint16_t)(*p++) << 8;
    for (uint8_t i = 0; i < 8; i++) {
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

// Turns a message body into a complete wire frame, in place.
//
// The caller writes the body at buf[1 .. n] and leaves buf[0] free for the
// first COBS code byte. This appends the CRC (low byte first), COBS-encodes
// everything, and terminates with 0x00. Returns the number of bytes to send
// from buf[0]: n + 4.
//
// body + CRC must be at most 254 bytes, which keeps COBS to a single block.
// buf needs n + 4 bytes.
inline size_t frameInPlace(uint8_t* buf, size_t n) {
  const uint16_t crc = crc16(buf + 1, n);
  buf[n + 1] = (uint8_t)(crc & 0xFF);
  buf[n + 2] = (uint8_t)(crc >> 8);
  const size_t len = n + 2;
  size_t code = 0;
  for (size_t i = 1; i <= len; i++) {
    if (buf[i] == 0) {
      buf[code] = (uint8_t)(i - code);
      code = i;
    }
  }
  buf[code] = (uint8_t)(len + 1 - code);
  buf[len + 1] = 0;
  return len + 2;
}

// COBS-decodes buf[0 .. n) in place (n excludes the 0x00 delimiter). Returns
// the decoded length, or -1 if the input is malformed.
inline int cobsDecode(uint8_t* buf, size_t n) {
  size_t in = 0, out = 0;
  while (in < n) {
    const uint8_t code = buf[in++];
    if (code == 0) return -1;
    for (uint8_t i = 1; i < code; i++) {
      if (in >= n) return -1;
      buf[out++] = buf[in++];
    }
    if (code < 0xFF && in < n) buf[out++] = 0;
  }
  return (int)out;
}

}  // namespace yqi
