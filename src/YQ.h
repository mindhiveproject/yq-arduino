// yq-arduino: stream sensor data to YouQuantified over any Arduino Stream.
//
// Speaks the yq-arduino protocol (MessagePack in COBS frames with a CRC-16).
// The only thing this library needs from the board is a `Stream&`: Serial,
// SoftwareSerial, a HardwareSerial wired to an HC-05 or HM-10, USB CDC, or the
// BLE adapter in YQBle.h. All buffers are static; nothing is allocated.
//
//   YQBoard yq(Serial, "uno-1");
//   YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(50);
//
//   void setup() { Serial.begin(115200); yq.begin(); }
//   void loop()  { yq.poll(); if (pot.ready()) pot.push(analogRead(A0)); }
#pragma once

#include <Arduino.h>

#include "YQFraming.h"
#include "YQMsgPack.h"

// Sizing. Override with -D flags or build_flags if you need to trade RAM for
// throughput. The defaults suit a 2 KB AVR board and everything larger.
#ifndef YQ_MAX_FRAME
// Largest frame (message body + CRC) the board accepts and sends. Advertised
// to the app as `mf`. Between 64 and 254.
#if defined(__AVR__)
#define YQ_MAX_FRAME 64
#else
#define YQ_MAX_FRAME 254
#endif
#endif

#ifndef YQ_MAX_STREAMS
// Sensors plus actuators per board.
#if defined(__AVR__)
#define YQ_MAX_STREAMS 4
#else
#define YQ_MAX_STREAMS 8
#endif
#endif

#ifndef YQ_STREAM_BUFFER
// Bytes of sample buffer per stream: the chunk a sensor accumulates, or the
// queue an actuator holds. At most 240.
#if defined(__AVR__)
#define YQ_STREAM_BUFFER 32
#else
#define YQ_STREAM_BUFFER 240
#endif
#endif

static_assert(YQ_MAX_FRAME >= 64 && YQ_MAX_FRAME <= 254, "YQ_MAX_FRAME must be 64..254");
static_assert(YQ_MAX_STREAMS >= 1 && YQ_MAX_STREAMS <= 128, "YQ_MAX_STREAMS must be 1..128");
static_assert(YQ_STREAM_BUFFER >= 4 && YQ_STREAM_BUFFER <= 240, "YQ_STREAM_BUFFER must be 4..240");

// Sample formats on the wire. Always little-endian.
enum YQFormat : uint8_t { YQ_INT16 = 0, YQ_UINT16 = 1, YQ_INT8 = 2, YQ_UINT8 = 3 };

// Unit of every timestamp this board sends.
enum YQTimeUnit : uint8_t { YQ_MS = 0, YQ_US = 1 };

class YQBoard;

namespace yqi {

enum Direction : uint8_t { SENSOR = 0, ACTUATOR = 1 };

struct StreamState {
  YQBoard* board;
  Str name, modality, unit;
  const char* const* labels;
  const char* const* categories;
  float k, o;
  uint32_t t0;      // sensors: time of the first buffered sample
  uint32_t due;     // sensors with a rate: micros() of the next sample's slot
  uint32_t period;  // sensors with a rate: microseconds between samples
  uint16_t rate;
  uint8_t index, direction, format, channels;
  uint8_t nLabels, nCategories;
  uint8_t chunk;       // samples per frame; 0 = derive from the rate
  uint8_t maxSamples;  // sensors: most samples one frame can carry
  uint8_t fill;        // bytes buffered
  uint8_t head;        // actuators: read position in buf
  uint8_t skip;        // sensors: values left of a sample that came too early
  bool scheduled;      // sensors: `due` is set
  uint8_t buf[YQ_STREAM_BUFFER];
};

}  // namespace yqi

// Settings shared by sensors and actuators. Each returns the handle so calls chain.
// Strings are kept by pointer, not copied: pass literals, or F("...") on AVR to
// keep them in flash.
template <class Derived>
class YQStreamConfig {
 public:
  // A yq-data Modality: "eeg", "ppg", "ecg", "emg", "eda", "accelerometer",
  // "gyroscope", "magnetometer", "temperature", "respiration", "gaze",
  // "event_marker". Anything else is read as "unknown".
  Derived& modality(const char* m) { return set(&yqi::StreamState::modality, yqi::Str(m)); }
  Derived& modality(const __FlashStringHelper* m) { return set(&yqi::StreamState::modality, yqi::Str(m)); }

  // Unit shown for every channel: "g", "°C", "V".
  Derived& unit(const char* u) { return set(&yqi::StreamState::unit, yqi::Str(u)); }
  Derived& unit(const __FlashStringHelper* u) { return set(&yqi::StreamState::unit, yqi::Str(u)); }

  // Values per sample. A multi-channel sample is pushed (or read) as `n`
  // consecutive values, interleaved. Default 1.
  Derived& channels(uint8_t n) {
    if (_s && n > 0) _s->channels = n;
    return self();
  }

  // The app computes `raw * k + o`. Default 1 and 0. Put the calibration here,
  // for example 5.0f / 1024 for a 10-bit ADC on a 5 V board.
  Derived& scale(float k) {
    if (_s) _s->k = k;
    return self();
  }
  Derived& offset(float o) {
    if (_s) _s->o = o;
    return self();
  }

  // One name per channel, up to 15. The array must outlive the board. Dropped
  // from the descriptor if it would not fit in YQ_MAX_FRAME.
  Derived& labels(const char* const* names, uint8_t n) {
    if (_s) {
      _s->labels = names;
      _s->nLabels = n > 15 ? 15 : n;
    }
    return self();
  }

  // False if the board already has YQ_MAX_STREAMS streams. Every call on an
  // invalid handle does nothing.
  bool valid() const { return _s != nullptr; }

 protected:
  explicit YQStreamConfig(yqi::StreamState* s) : _s(s) {}
  Derived& self() { return *static_cast<Derived*>(this); }
  Derived& set(yqi::Str yqi::StreamState::*field, yqi::Str v) {
    if (_s) _s->*field = v;
    return self();
  }
  yqi::StreamState* _s;
};

// A stream the board reports to the app: a sensor reading, a button, a battery level.
class YQSensor : public YQStreamConfig<YQSensor> {
 public:
  explicit YQSensor(yqi::StreamState* s = nullptr) : YQStreamConfig<YQSensor>(s) {}

  // Samples per second, and the library keeps to it: a sample pushed before its
  // turn is dropped (see ready()), and one pushed a whole period late starts a
  // new frame, so the app sees the gap instead of squeezed samples. Leave it at
  // 0 (the default) for an irregular stream, such as a button, where every push
  // is sent at once with its own timestamp.
  YQSensor& rate(uint16_t hz) {
    if (_s) _s->rate = hz;
    return *this;
  }

  // Samples sent per frame. The default is about 50 ms of data. A bigger chunk
  // lowers the 14-byte-per-frame overhead; a smaller one lowers latency.
  YQSensor& chunk(uint8_t samples) {
    if (_s) _s->chunk = samples;
    return *this;
  }

  // Makes this a categorical stream: raw values are indexes into `names` (up to
  // 15). A button is {"released", "pressed"}, pushed as 0 or 1. A categorical
  // stream is always one irregular channel, whatever rate() or channels() say.
  YQSensor& categories(const char* const* names, uint8_t n) {
    if (_s) {
      _s->categories = names;
      _s->nCategories = n > 15 ? 15 : n;
    }
    return *this;
  }

  // True when a push now would be sent: the app has sent `start` and, for a
  // stream with a rate, the next sample is due. Read the sensor only then:
  //   if (pot.ready()) pot.push(analogRead(A0));
  bool ready() const;

  // Adds one value (one channel of the current sample) and sends a frame when
  // the chunk is full. The value is clamped to the format's range. Returns
  // false, and drops the value, if the app has not sent `start`, or if the
  // stream has a rate and this sample came before its turn.
  bool push(int32_t raw);
  // Pushes n consecutive values.
  bool push(const int32_t* values, uint8_t n);
  // Pushes a physical value, quantised as round((v - offset) / scale).
  bool pushValue(float v);

  // Sends whatever complete samples are buffered.
  void flush();
};

// A stream the app sends to the board, to drive an LED, a motor, a buzzer.
class YQActuator : public YQStreamConfig<YQActuator> {
 public:
  explicit YQActuator(yqi::StreamState* s = nullptr) : YQStreamConfig<YQActuator>(s) {}

  // Raw values waiting to be read. For several channels they arrive interleaved,
  // so read `channels` values per sample. When the queue is full the oldest
  // sample is dropped, which is what you want for an LED or a motor.
  uint16_t available() const;
  // Next raw value, or 0 if none is waiting.
  int32_t read();
  // Same, as raw * scale + offset.
  float readValue();
};

class YQBoard {
 public:
  // `id` becomes the deviceID in yq-data stream IDs. Colons are replaced with
  // underscores. Pass F("...") to keep it in flash.
  YQBoard(Stream& io, const char* id) : YQBoard(io, yqi::Str(id)) {}
  YQBoard(Stream& io, const __FlashStringHelper* id) : YQBoard(io, yqi::Str(id)) {}

  // Optional human-readable name and firmware version.
  YQBoard& name(const char* n) { _name = yqi::Str(n); return *this; }
  YQBoard& name(const __FlashStringHelper* n) { _name = yqi::Str(n); return *this; }
  YQBoard& firmware(const char* v) { _fw = yqi::Str(v); return *this; }
  YQBoard& firmware(const __FlashStringHelper* v) { _fw = yqi::Str(v); return *this; }
  // Timestamps from millis() (default) or micros().
  YQBoard& timeUnit(YQTimeUnit u) { _unit = u; return *this; }

  // `name` becomes the last part of the stream ID. Colons are replaced with
  // underscores. Declare every stream before begin().
  YQSensor sensor(const char* name, YQFormat format) { return YQSensor(add(yqi::Str(name), format, yqi::SENSOR)); }
  YQSensor sensor(const __FlashStringHelper* name, YQFormat format) { return YQSensor(add(yqi::Str(name), format, yqi::SENSOR)); }
  YQActuator actuator(const char* name, YQFormat format) { return YQActuator(add(yqi::Str(name), format, yqi::ACTUATOR)); }
  YQActuator actuator(const __FlashStringHelper* name, YQFormat format) { return YQActuator(add(yqi::Str(name), format, yqi::ACTUATOR)); }

  // Call after the Stream is open (after Serial.begin). Returns false if the
  // board or a stream does not fit in YQ_MAX_FRAME, for example a channel count
  // whose one sample is bigger than a frame. The board then stays silent, and
  // the app reports that it did not answer.
  bool begin();

  // Call every loop(). Reads pending bytes and answers the app. Quick when
  // nothing has arrived.
  void poll();

  // True between the app's `start` and `stop`. Sensors only send then.
  bool streaming() const { return _streaming; }

  // Sends every sensor's buffered samples now.
  void flush();

  // Back to idle: stops streaming and empties the buffers. The app does this
  // itself with `hello`; call it from your own code when a link drops and the
  // Stream cannot tell you (the BLE adapter has connected()).
  void idle();

  // Frames discarded for a bad CRC, bad framing, or an undecodable message.
  uint16_t dropped() const { return _dropped; }

 private:
  friend class YQSensor;

  YQBoard(Stream& io, yqi::Str id);
  YQBoard(const YQBoard&) = delete;
  YQBoard& operator=(const YQBoard&) = delete;

  yqi::StreamState* add(yqi::Str name, YQFormat format, yqi::Direction dir);
  bool prepare();
  void clearSensors();
  uint32_t now() const { return _unit == YQ_US ? micros() : millis(); }

  void frame();
  void dispatch(const uint8_t* body, size_t len);
  void onData(yqi::Reader& r, uint8_t count);
  void sendDescriptors();
  size_t buildBoard(uint8_t level);
  size_t buildStream(const yqi::StreamState& s, uint8_t level);
  void send(size_t bodyLen);

  bool pushRaw(yqi::StreamState& s, int32_t v);
  uint32_t stamp(uint32_t slot) const;
  void emit(yqi::StreamState& s, uint8_t samples);
  uint8_t chunkSamples(const yqi::StreamState& s) const;

  Stream& _io;
  yqi::Str _id, _name, _fw;
  YQTimeUnit _unit;
  bool _ready, _streaming, _rxOver;
  uint8_t _n;
  uint16_t _rxLen;
  uint16_t _dropped;
  yqi::StreamState _streams[YQ_MAX_STREAMS];
  uint8_t _tx[YQ_MAX_FRAME + 2];  // [cobs code] body crc [delimiter]
  // COBS-encoded frame, without the delimiter: the COBS byte, plus the empty
  // trailing block a naive encoder adds to a full 254-byte block.
  uint8_t _rx[YQ_MAX_FRAME + 2];
};
