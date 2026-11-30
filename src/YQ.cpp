#include "YQ.h"

namespace {

const uint8_t kData = 3, kHello = 4, kStart = 5, kStop = 6, kPing = 7;
const uint8_t kBoard = 1, kStream = 2, kPong = 8;

uint8_t valueSize(uint8_t format) { return format <= YQ_UINT16 ? 2 : 1; }

// Wide: 255 channels of int16 is 510 bytes.
uint16_t sampleSize(const yqi::StreamState& s) { return valueSize(s.format) * s.channels; }

// An actuator's queue holds whole samples, so dropping one keeps the channels in
// step and no value ever wraps around the end. 0 if not even one sample fits.
uint8_t actuatorCapacity(const yqi::StreamState& s) {
  const uint16_t sample = sampleSize(s);
  return (uint8_t)((YQ_STREAM_BUFFER / sample) * sample);
}

void clampRange(uint8_t format, float& lo, float& hi) {
  switch (format) {
    case YQ_INT16: lo = -32768.0f; hi = 32767.0f; break;
    case YQ_UINT16: lo = 0.0f; hi = 65535.0f; break;
    case YQ_INT8: lo = -128.0f; hi = 127.0f; break;
    default: lo = 0.0f; hi = 255.0f; break;
  }
}

int32_t clampRaw(uint8_t format, int32_t v) {
  float lo, hi;
  clampRange(format, lo, hi);
  if (v < (int32_t)lo) return (int32_t)lo;
  if (v > (int32_t)hi) return (int32_t)hi;
  return v;
}

void key(yqi::Writer& w, const char* k) { w.str(yqi::Str(k)); }

// Where a sample pushed at `t` (micros) falls in a rate stream's schedule,
// counting it on time up to `slack` microseconds early.
enum Slot : uint8_t { EARLY, ON_TIME, LATE };

Slot slotAt(const yqi::StreamState& s, uint32_t t, int32_t slack) {
  if (!s.scheduled) return LATE;  // the first sample sets the schedule
  const int32_t late = (int32_t)(t - s.due);
  const int32_t p = (int32_t)s.period;
  // A push is at most 1.25 periods early, so anything earlier is a pause long
  // enough for micros() to wrap (about 36 minutes).
  if (late < -2 * p) return LATE;
  if (late < -slack) return EARLY;
  return late >= p ? LATE : ON_TIME;
}

// push() takes a sample up to a quarter period early, so a sketch that keeps
// the rate itself with millis(), which ticks unevenly on AVR, loses nothing.
// ready() waits for the slot itself, so a loop that asks it reads on time.
int32_t pushSlack(const yqi::StreamState& s) { return (int32_t)(s.period / 4); }

void resetSchedule(yqi::StreamState& s) {
  s.skip = 0;
  s.scheduled = false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Device

YQBoard::YQBoard(Stream& io, yqi::Str id)
    : _io(io), _id(id), _unit(YQ_MS), _ready(false), _streaming(false), _rxOver(false),
      _n(0), _rxLen(0), _dropped(0) {}

yqi::StreamState* YQBoard::add(yqi::Str name, YQFormat format, yqi::Direction dir) {
  if (_n >= YQ_MAX_STREAMS) return nullptr;
  yqi::StreamState& s = _streams[_n];
  memset((void*)&s, 0, sizeof s);  // all-zero is a valid empty StreamState
  s.board = this;
  s.name = name;
  s.index = _n++;
  s.direction = dir;
  s.format = format;
  s.channels = 1;
  s.k = 1.0f;
  _ready = false;
  return &s;
}

bool YQBoard::begin() {
  const bool ok = prepare();
  _io.write((uint8_t)0);  // flush whatever half-frame the other side holds
  return ok;
}

bool YQBoard::prepare() {
  if (_ready) return true;
  // The app ignores every stream if it has no `board` message to go with them.
  bool ok = buildBoard(2) != 0;
  for (uint8_t i = 0; i < _n; i++) {
    yqi::StreamState& s = _streams[i];
    // The app reads a categorical stream as one channel with no rate, and
    // expects one sample per message.
    if (s.categories && s.nCategories) {
      s.channels = 1;
      s.rate = 0;
    }
    s.period = s.rate ? 1000000UL / s.rate : 0;
    // [array, type, idx, t (5), bin8 header (2)] around the payload
    uint16_t cap = YQ_MAX_FRAME - 2 - 10;
    if (cap > YQ_STREAM_BUFFER) cap = YQ_STREAM_BUFFER;
    s.maxSamples = cap / sampleSize(s);
    if (s.maxSamples == 0 || buildStream(s, 2) == 0) {
      s.maxSamples = 0;
      ok = false;
    }
  }
  _ready = ok;
  return ok;
}

void YQBoard::idle() {
  _streaming = false;
  for (uint8_t i = 0; i < _n; i++) {
    _streams[i].fill = 0;
    _streams[i].head = 0;
    resetSchedule(_streams[i]);
  }
}

void YQBoard::clearSensors() {
  for (uint8_t i = 0; i < _n; i++) {
    if (_streams[i].direction != yqi::SENSOR) continue;
    _streams[i].fill = 0;
    resetSchedule(_streams[i]);
  }
}

void YQBoard::flush() {
  for (uint8_t i = 0; i < _n; i++) {
    yqi::StreamState& s = _streams[i];
    if (s.direction != yqi::SENSOR || !_streaming) continue;
    const uint8_t whole = s.fill / sampleSize(s);
    if (whole) emit(s, whole);
  }
}

// ---------------------------------------------------------------------------
// Receiving

void YQBoard::poll() {
  while (_io.available() > 0) {
    const int c = _io.read();
    if (c < 0) break;
    if (c == 0) {
      frame();
      _rxLen = 0;
      _rxOver = false;
    } else if (_rxLen < sizeof _rx) {
      _rx[_rxLen++] = (uint8_t)c;
    } else {
      _rxOver = true;  // too long for us; discard up to the next delimiter
    }
  }
}

void YQBoard::frame() {
  if (_rxOver) {
    _dropped++;
    return;
  }
  if (_rxLen == 0) return;  // a lone 0x00 is just a flush
  const int n = yqi::cobsDecode(_rx, _rxLen);
  // Smallest valid body is two bytes, e.g. [5], plus the CRC.
  if (n < 4) {
    _dropped++;
    return;
  }
  if (n > YQ_MAX_FRAME) {
    _dropped++;
    return;
  }
  const size_t len = (size_t)n - 2;
  const uint16_t crc = (uint16_t)_rx[len] | ((uint16_t)_rx[len + 1] << 8);
  if (yqi::crc16(_rx, len) != crc) {
    _dropped++;
    return;
  }
  dispatch(_rx, len);
}

void YQBoard::dispatch(const uint8_t* body, size_t len) {
  yqi::Reader r(body, len);
  uint8_t count;
  uint32_t type;
  if (!r.array(count) || count < 1 || !r.uint(type)) {
    _dropped++;
    return;
  }
  switch (type) {
    case kHello:
      idle();
      if (prepare()) sendDescriptors();
      break;
    case kStart:
      // Start from empty buffers so the first frame's timestamp is fresh.
      clearSensors();
      _streaming = true;
      break;
    case kStop:
      _streaming = false;
      clearSensors();
      break;
    case kPing: {
      uint32_t seq;
      if (count < 2 || !r.uint(seq)) {
        _dropped++;
        break;
      }
      yqi::Writer w(_tx + 1, YQ_MAX_FRAME - 2);
      w.array(3);
      w.raw(kPong);
      w.uint(seq);
      w.u32(now());
      send(w.size());
      break;
    }
    case kData:
      onData(r, count);
      break;
    default:
      break;  // unknown types are ignored
  }
}

void YQBoard::onData(yqi::Reader& r, uint8_t count) {
  uint32_t idx, t;
  const uint8_t* p;
  size_t n;
  if (count < 4 || !r.uint(idx) || !r.uint(t) || !r.bin(p, n)) {
    _dropped++;
    return;
  }
  if (idx >= _n || _streams[idx].direction != yqi::ACTUATOR) return;
  yqi::StreamState& s = _streams[idx];

  const uint8_t cap = actuatorCapacity(s);
  if (cap == 0) return;  // begin() reported this stream as not fitting

  const uint8_t vs = valueSize(s.format);
  const uint16_t sample = sampleSize(s);
  for (size_t i = 0; i + sample <= n; i += sample) {
    if (s.fill + sample > cap) {  // full: drop the oldest sample
      s.head = (s.head + sample) % cap;
      s.fill -= sample;
    }
    for (uint16_t v = 0; v < sample; v += vs) {
      const uint8_t pos = (s.head + s.fill) % cap;
      for (uint8_t b = 0; b < vs; b++) s.buf[pos + b] = p[i + v + b];
      s.fill += vs;
    }
  }
}

// ---------------------------------------------------------------------------
// Sending

void YQBoard::send(size_t bodyLen) {
  const size_t total = yqi::frameInPlace(_tx, bodyLen);
  _io.write(_tx, total);
}

void YQBoard::sendDescriptors() {
  // The name and firmware version are the optional parts; drop them first.
  for (uint8_t level = 0; level <= 2; level++) {
    const size_t n = buildBoard(level);
    if (n) {
      send(n);
      break;
    }
  }

  for (uint8_t i = 0; i < _n; i++) {
    // Labels and the unit are the optional parts; drop them before giving up.
    for (uint8_t level = 0; level <= 2; level++) {
      const size_t n = buildStream(_streams[i], level);
      if (n) {
        send(n);
        break;
      }
    }
  }
}

// Writes the `board` message at _tx + 1 and returns its length, or 0 if it does
// not fit. level 0 = everything, 1 = no firmware, 2 = no firmware or name.
size_t YQBoard::buildBoard(uint8_t level) {
  const bool hasName = level <= 1 && !_name.empty();
  const bool hasFw = level == 0 && !_fw.empty();

  yqi::Writer w(_tx + 1, YQ_MAX_FRAME - 2);
  w.array(2);
  w.raw(kBoard);
  w.map(5 + hasName + hasFw);
  key(w, "v");
  w.uint(1);
  key(w, "id");
  w.str(_id, true);
  key(w, "tu");
  w.str(yqi::Str(_unit == YQ_US ? "us" : "ms"));
  key(w, "mf");
  w.uint(YQ_MAX_FRAME);
  key(w, "ns");
  w.uint(_n);
  if (hasName) {
    key(w, "name");
    w.str(_name);
  }
  if (hasFw) {
    key(w, "fw");
    w.str(_fw);
  }
  return w.ok() ? w.size() : 0;
}

// Writes one `stream` message at _tx + 1 and returns its length, or 0 if it
// does not fit. level 0 = everything, 1 = no labels, 2 = no labels or unit.
size_t YQBoard::buildStream(const yqi::StreamState& s, uint8_t level) {
  const bool actuator = s.direction == yqi::ACTUATOR;
  const bool hasLabels = level == 0 && s.labels && s.nLabels;
  const bool hasUnit = level <= 1 && !s.unit.empty();
  const bool hasCats = s.categories && s.nCategories;
  const bool hasRate = s.rate > 0;

  yqi::Writer w(_tx + 1, YQ_MAX_FRAME - 2);
  w.array(2);
  w.raw(kStream);
  w.map(3 + actuator + 1 + hasRate + 1 + (s.k != 1.0f) + (s.o != 0.0f) + hasLabels + hasUnit + hasCats);
  key(w, "i");
  w.uint(s.index);
  key(w, "n");
  w.str(s.name, true);
  key(w, "m");
  w.str(s.modality.empty() ? yqi::Str("unknown") : s.modality);
  if (actuator) {
    key(w, "d");
    w.uint(1);
  }
  key(w, "c");
  w.uint(s.channels);
  if (hasRate) {
    key(w, "r");
    w.uint(s.rate);
  }
  key(w, "f");
  w.uint(s.format);
  if (s.k != 1.0f) {
    key(w, "k");
    w.f32(s.k);
  }
  if (s.o != 0.0f) {
    key(w, "o");
    w.f32(s.o);
  }
  if (hasLabels) {
    key(w, "l");
    w.array(s.nLabels);
    for (uint8_t i = 0; i < s.nLabels; i++) w.str(yqi::Str(s.labels[i]));
  }
  if (hasUnit) {
    key(w, "u");
    w.str(s.unit);
  }
  if (hasCats) {
    key(w, "q");
    w.array(s.nCategories);
    for (uint8_t i = 0; i < s.nCategories; i++) w.str(yqi::Str(s.categories[i]));
  }
  return w.ok() ? w.size() : 0;
}

uint8_t YQBoard::chunkSamples(const yqi::StreamState& s) const {
  if (s.rate == 0) return 1;  // irregular: one sample per frame
  uint16_t n = s.chunk ? s.chunk : s.rate / 20;  // about 50 ms
  if (n < 1) n = 1;
  return n > s.maxSamples ? s.maxSamples : (uint8_t)n;
}

// The board time, in its time unit, of a slot on the micros() schedule. A
// rate stream is stamped with its slots, not with when the pushes came, so the
// app sees an even series however much the loop jitters.
uint32_t YQBoard::stamp(uint32_t slot) const {
  const int32_t since = (int32_t)(micros() - slot);
  return now() - (uint32_t)(_unit == YQ_US ? since : since / 1000);
}

bool YQBoard::pushRaw(yqi::StreamState& s, int32_t v) {
  if (!_streaming || s.direction != yqi::SENSOR || s.maxSamples == 0) return false;
  if (s.skip) {  // the rest of a sample that came too early
    s.skip--;
    return false;
  }

  const uint16_t sb = sampleSize(s);
  if (s.fill % sb == 0) {  // the first value of a sample
    uint32_t t0 = now();
    if (s.period) {
      const uint32_t t = micros();
      const Slot slot = slotAt(s, t, pushSlack(s));
      if (slot == EARLY) {
        s.skip = s.channels - 1;
        return false;
      }
      if (slot == LATE) {
        // A missed slot: what is buffered goes out as it is, and a new frame
        // starts here, so the app sees the gap.
        if (s.fill) emit(s, s.fill / sb);
        s.due = t;
        s.scheduled = true;
      }
      t0 = stamp(s.due);
      s.due += s.period;
    }
    if (s.fill == 0) s.t0 = t0;
  }

  v = clampRaw(s.format, v);
  s.buf[s.fill++] = (uint8_t)(v & 0xFF);
  if (valueSize(s.format) == 2) s.buf[s.fill++] = (uint8_t)((v >> 8) & 0xFF);

  if (s.fill % sb == 0 && s.fill / sb >= chunkSamples(s)) emit(s, s.fill / sb);
  return true;
}

// Sends the first `samples` buffered samples as one `data` frame.
void YQBoard::emit(yqi::StreamState& s, uint8_t samples) {
  const uint8_t bytes = samples * sampleSize(s);
  yqi::Writer w(_tx + 1, YQ_MAX_FRAME - 2);
  w.array(4);
  w.raw(kData);
  w.uint(s.index);
  w.u32(s.t0);
  w.bin(s.buf, bytes);
  send(w.size());

  // A partly pushed sample (multi-channel) stays for the next frame.
  const uint8_t rest = s.fill - bytes;
  if (rest) {
    memmove(s.buf, s.buf + bytes, rest);
    s.t0 = s.period ? stamp(s.due - s.period) : now();  // that sample's own slot
  }
  s.fill = rest;
}

// ---------------------------------------------------------------------------
// Handles

bool YQSensor::ready() const {
  if (!_s || !_s->board->_streaming || _s->maxSamples == 0 || _s->skip) return false;
  if (!_s->period || _s->fill % sampleSize(*_s)) return true;  // irregular, or mid-sample
  return slotAt(*_s, micros(), 0) != EARLY;
}

bool YQSensor::push(int32_t raw) { return _s && _s->board->pushRaw(*_s, raw); }

bool YQSensor::push(const int32_t* values, uint8_t n) {
  bool ok = true;
  for (uint8_t i = 0; i < n; i++) ok = push(values[i]) && ok;
  return ok;
}

bool YQSensor::pushValue(float v) {
  if (!_s) return false;
  float lo, hi;
  clampRange(_s->format, lo, hi);
  float r = (v - _s->o) / _s->k;
  if (r != r) r = 0;  // NaN
  if (r < lo) r = lo;
  if (r > hi) r = hi;
  return push((int32_t)(r + (r >= 0 ? 0.5f : -0.5f)));
}

void YQSensor::flush() {
  if (!_s || !_s->board->_streaming) return;
  const uint8_t whole = _s->fill / sampleSize(*_s);
  if (whole) _s->board->emit(*_s, whole);
}

uint16_t YQActuator::available() const { return _s ? _s->fill / valueSize(_s->format) : 0; }

int32_t YQActuator::read() {
  if (!_s || _s->fill == 0) return 0;
  const uint8_t vs = valueSize(_s->format);
  const uint8_t* p = _s->buf + _s->head;
  int32_t v;
  switch (_s->format) {
    case YQ_INT16: v = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); break;
    case YQ_UINT16: v = (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); break;
    case YQ_INT8: v = (int8_t)p[0]; break;
    default: v = p[0]; break;
  }
  _s->head = (_s->head + vs) % actuatorCapacity(*_s);
  _s->fill -= vs;
  return v;
}

float YQActuator::readValue() {
  if (!_s) return 0;
  return read() * _s->k + _s->o;
}
