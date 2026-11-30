// Drives the real library from stdin so the Python tests can check it against
// the reference encoder. One line per command, one line of output each.
//
//   build: g++ -std=c++11 -Itest/mock -Isrc test/harness.cpp src/YQ.cpp
//   usage: harness <scenario>

#include <Arduino.h>

#include <algorithm>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "YQ.h"

uint32_t mock_millis = 0;

static Stream io;
static std::map<std::string, YQSensor> sensors;
static std::map<std::string, YQActuator> actuators;
static const char* const kXYZ[] = {"x", "y", "z"};
static const char* const kButton[] = {"released", "pressed"};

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

// Scenarios: board definitions the tests rely on.
static YQBoard* make(const std::string& name) {
  if (name == "spec") {  // the board in the spec's worked example
    YQBoard* d = new YQBoard(io, "uno-1");
    sensors["pot"] = d->sensor("pot", YQ_UINT16).rate(50).scale(5.0f / 1024);
    return d;
  }
  if (name == "two") {  // data index 1, as in the spec's data example
    YQBoard* d = new YQBoard(io, "uno-1");
    sensors["a"] = d->sensor("a", YQ_UINT16).rate(50);
    sensors["b"] = d->sensor("b", YQ_INT16).rate(250).chunk(3);
    return d;
  }
  if (name == "io") {  // a bit of everything
    YQBoard* d = new YQBoard(io, F("esp32:1"));
    d->name("Lab ESP32").firmware("0.1.0").timeUnit(YQ_US);
    sensors["acc"] = d->sensor(F("acc"), YQ_INT16)
                         .modality("accelerometer").channels(3).rate(100).scale(0.5f).offset(-1.0f)
                         .unit("g").labels(kXYZ, 3);
    actuators["led"] = d->actuator("led", YQ_UINT8);
    sensors["btn"] = d->sensor("btn", YQ_UINT8).modality("event_marker").categories(kButton, 2);
    actuators["servo"] = d->actuator("servo", YQ_INT16).scale(0.1f).offset(90);
    sensors["tmp"] = d->sensor("tmp", YQ_INT8).rate(1).chunk(1);
    return d;
  }
  if (name == "tight") {  // descriptors that only fit once labels are dropped
    YQBoard* d = new YQBoard(io, "a-rather-long-device-identifier");
    static const char* const L[] = {"first-long-label", "second-long-label", "third-long-label"};
    sensors["s"] = d->sensor("a-stream-with-a-long-name", YQ_INT16)
                       .channels(3).rate(10).unit("a-long-unit-name").labels(L, 3);
    return d;
  }
  if (name == "fast") {  // a chunk bigger than any frame
    YQBoard* d = new YQBoard(io, "f");
    sensors["s"] = d->sensor("s", YQ_INT16).rate(5000);
    return d;
  }
  if (name == "wide") {  // one sample is bigger than any frame
    YQBoard* d = new YQBoard(io, "w");
    sensors["s"] = d->sensor("s", YQ_INT16).channels(200);
    return d;
  }
  if (name == "vectors") {  // one stream per descriptor in protocol/vectors.json
    YQBoard* d = new YQBoard(io, "uno-1");
    sensors["pot"] = d->sensor("pot", YQ_UINT16).rate(50).scale(0.0048828125f);
    sensors["imu"] = d->sensor("imu", YQ_INT16)
                         .modality("accelerometer").channels(3).rate(100).scale(0.00048828125f)
                         .labels(kXYZ, 3).unit("g");
    sensors["button"] = d->sensor("button", YQ_UINT8).modality("event_marker").categories(kButton, 2);
    actuators["led"] = d->actuator("led", YQ_UINT8);
    sensors["temp"] = d->sensor("temp", YQ_INT16).modality("temperature").rate(1).scale(0.01f).offset(20)
                          .unit("\xC2\xB0" "C");
    return d;
  }
  if (name == "named") {  // the vectors' "board with name and firmware"
    YQBoard* d = new YQBoard(io, "esp-1");
    d->name("ESP32 rig").firmware("0.1.0").timeUnit(YQ_US);
    for (int i = 0; i < 3; i++) d->actuator("s", YQ_UINT8);
    return d;
  }
  if (name == "cat") {  // a categorical stream declared as if it were regular
    YQBoard* d = new YQBoard(io, "c");
    sensors["btn"] = d->sensor("btn", YQ_UINT8).channels(3).rate(50).chunk(4).categories(kButton, 2);
    return d;
  }
  if (name == "rgb") {  // a multi-channel actuator, whose queue overflows by whole samples
    YQBoard* d = new YQBoard(io, "r");
    actuators["rgb"] = d->actuator("rgb", YQ_UINT8).channels(3);
    return d;
  }
  if (name == "wideactuator") {  // one sample is bigger than the queue
    YQBoard* d = new YQBoard(io, "w");
    actuators["w"] = d->actuator("w", YQ_INT16).channels(100);
    return d;
  }
  if (name == "longname") {  // a board message that only fits without its optional parts
    YQBoard* d = new YQBoard(io, "a-board-id");
    d->name("a human-readable name that is much too long").firmware("1.2.3-a-long-version");
    sensors["s"] = d->sensor("s", YQ_UINT8);
    return d;
  }
  if (name == "longid") {  // a board message that cannot fit at all
    YQBoard* d = new YQBoard(io, "an-identifier-so-long-that-no-small-frame-can-ever-carry-it");
    sensors["s"] = d->sensor("s", YQ_UINT8);
    return d;
  }
  std::cerr << "unknown scenario " << name << "\n";
  exit(2);
}

int main(int argc, char** argv) {
  YQBoard* board = make(argc > 1 ? argv[1] : "spec");
  // Set by `step`: push and pushv move the clock on by stepUs after every
  // stepValues values, as a sketch sampling at a steady rate would.
  uint32_t stepUs = 0;
  unsigned stepValues = 1, stepped = 0;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a;
    in >> cmd;
    if (cmd == "begin") {
      std::cout << "begin " << board->begin() << "\n";
    } else if (cmd == "rx") {
      in >> a;
      for (uint8_t b : unhex(a)) io.rx.push_back(b);
      std::cout << "ok\n";
    } else if (cmd == "poll") {
      board->poll();
      std::cout << "ok\n";
    } else if (cmd == "time") {
      in >> mock_millis;
      mock_micros_part() = 0;
      std::cout << "ok\n";
    } else if (cmd == "tick") {  // move the clock on, in microseconds
      uint32_t us;
      in >> us;
      mock_advance_us(us);
      std::cout << "ok\n";
    } else if (cmd == "step") {  // step <us> [values per step]
      stepValues = 1;
      stepped = 0;
      in >> stepUs >> stepValues;
      if (stepValues == 0) stepValues = 1;
      std::cout << "ok\n";
    } else if (cmd == "ready") {
      in >> a;
      std::cout << "ready " << sensors.at(a).ready() << "\n";
    } else if (cmd == "push" || cmd == "pushv") {
      in >> a;
      bool ok = true;
      while (true) {
        if (cmd == "push") {
          long v;
          if (!(in >> v)) break;
          ok = sensors.at(a).push((int32_t)v) && ok;
        } else {
          float v;
          if (!(in >> v)) break;
          ok = sensors.at(a).pushValue(v) && ok;
        }
        if (stepUs && ++stepped % stepValues == 0) mock_advance_us(stepUs);
      }
      std::cout << "push " << ok << "\n";
    } else if (cmd == "flush") {
      if (in >> a) sensors.at(a).flush();
      else board->flush();
      std::cout << "ok\n";
    } else if (cmd == "idle") {
      board->idle();
      std::cout << "ok\n";
    } else if (cmd == "avail") {
      in >> a;
      std::cout << "avail " << actuators.at(a).available() << "\n";
    } else if (cmd == "read") {
      in >> a;
      std::cout << "read " << actuators.at(a).read() << "\n";
    } else if (cmd == "readv") {
      in >> a;
      std::cout << "readv " << actuators.at(a).readValue() << "\n";
    } else if (cmd == "tx") {
      std::cout << "tx " << hex(io.tx) << "\n";
      io.tx.clear();
    } else if (cmd == "state") {
      std::cout << "state " << board->streaming() << " " << board->dropped() << "\n";
    } else if (cmd == "crc") {
      in >> a;
      auto v = unhex(a);
      std::cout << "crc " << yqi::crc16(v.data(), v.size()) << "\n";
    } else if (cmd == "frame") {
      in >> a;
      auto body = unhex(a);  // the library's framer, on a body it did not build
      std::vector<uint8_t> buf(body.size() + 4);
      std::copy(body.begin(), body.end(), buf.begin() + 1);
      buf.resize(yqi::frameInPlace(buf.data(), body.size()));
      std::cout << "frame " << hex(buf) << "\n";
    } else if (cmd == "cobs") {
      in >> a;
      auto v = unhex(a);  // an encoded frame without its delimiter
      int n = yqi::cobsDecode(v.data(), v.size());
      if (n < 0) std::cout << "cobs error\n";
      else std::cout << "cobs " << hex(std::vector<uint8_t>(v.begin(), v.begin() + n)) << "\n";
    } else if (cmd == "quit") {
      break;
    } else {
      std::cout << "error unknown command\n";
    }
    std::cout.flush();
  }
  return 0;
}
