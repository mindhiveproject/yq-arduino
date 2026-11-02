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
static std::map<std::string, YQSource> sources;
static std::map<std::string, YQSink> sinks;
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
    sources["pot"] = d->source("pot", YQ_UINT16).rate(50).scale(5.0f / 1024);
    return d;
  }
  if (name == "two") {  // data index 1, as in the spec's data example
    YQBoard* d = new YQBoard(io, "uno-1");
    sources["a"] = d->source("a", YQ_UINT16).rate(50);
    sources["b"] = d->source("b", YQ_INT16).rate(250).chunk(3);
    return d;
  }
  if (name == "io") {  // a bit of everything
    YQBoard* d = new YQBoard(io, F("esp32:1"));
    d->name("Lab ESP32").firmware("0.1.0").timeUnit(YQ_US);
    sources["acc"] = d->source(F("acc"), YQ_INT16)
                         .modality("accelerometer").channels(3).rate(100).scale(0.5f).offset(-1.0f)
                         .unit("g").labels(kXYZ, 3);
    sinks["led"] = d->sink("led", YQ_UINT8);
    sources["btn"] = d->source("btn", YQ_UINT8).modality("event_marker").categories(kButton, 2);
    sinks["servo"] = d->sink("servo", YQ_INT16).scale(0.1f).offset(90);
    sources["tmp"] = d->source("tmp", YQ_INT8).rate(1).chunk(1);
    return d;
  }
  if (name == "tight") {  // descriptors that only fit once labels are dropped
    YQBoard* d = new YQBoard(io, "a-rather-long-device-identifier");
    static const char* const L[] = {"first-long-label", "second-long-label", "third-long-label"};
    sources["s"] = d->source("a-stream-with-a-long-name", YQ_INT16)
                       .channels(3).rate(10).unit("a-long-unit-name").labels(L, 3);
    return d;
  }
  if (name == "fast") {  // a chunk bigger than any frame
    YQBoard* d = new YQBoard(io, "f");
    sources["s"] = d->source("s", YQ_INT16).rate(5000);
    return d;
  }
  if (name == "wide") {  // one sample is bigger than any frame
    YQBoard* d = new YQBoard(io, "w");
    sources["s"] = d->source("s", YQ_INT16).channels(200);
    return d;
  }
  if (name == "vectors") {  // one stream per descriptor in protocol/vectors.json
    YQBoard* d = new YQBoard(io, "uno-1");
    sources["pot"] = d->source("pot", YQ_UINT16).rate(50).scale(0.0048828125f);
    sources["imu"] = d->source("imu", YQ_INT16)
                         .modality("accelerometer").channels(3).rate(100).scale(0.00048828125f)
                         .labels(kXYZ, 3).unit("g");
    sources["button"] = d->source("button", YQ_UINT8).modality("event_marker").categories(kButton, 2);
    sinks["led"] = d->sink("led", YQ_UINT8);
    sources["temp"] = d->source("temp", YQ_INT16).modality("temperature").rate(1).scale(0.01f).offset(20)
                          .unit("\xC2\xB0" "C");
    return d;
  }
  if (name == "named") {  // the vectors' "board with name and firmware"
    YQBoard* d = new YQBoard(io, "esp-1");
    d->name("ESP32 rig").firmware("0.1.0").timeUnit(YQ_US);
    for (int i = 0; i < 3; i++) d->sink("s", YQ_UINT8);
    return d;
  }
  if (name == "cat") {  // a categorical stream declared as if it were regular
    YQBoard* d = new YQBoard(io, "c");
    sources["btn"] = d->source("btn", YQ_UINT8).channels(3).rate(50).chunk(4).categories(kButton, 2);
    return d;
  }
  if (name == "rgb") {  // a multi-channel sink, whose queue overflows by whole samples
    YQBoard* d = new YQBoard(io, "r");
    sinks["rgb"] = d->sink("rgb", YQ_UINT8).channels(3);
    return d;
  }
  if (name == "widesink") {  // one sample is bigger than the queue
    YQBoard* d = new YQBoard(io, "w");
    sinks["w"] = d->sink("w", YQ_INT16).channels(100);
    return d;
  }
  if (name == "longname") {  // a board message that only fits without its optional parts
    YQBoard* d = new YQBoard(io, "a-board-id");
    d->name("a human-readable name that is much too long").firmware("1.2.3-a-long-version");
    sources["s"] = d->source("s", YQ_UINT8);
    return d;
  }
  if (name == "longid") {  // a board message that cannot fit at all
    YQBoard* d = new YQBoard(io, "an-identifier-so-long-that-no-small-frame-can-ever-carry-it");
    sources["s"] = d->source("s", YQ_UINT8);
    return d;
  }
  std::cerr << "unknown scenario " << name << "\n";
  exit(2);
}

int main(int argc, char** argv) {
  YQBoard* board = make(argc > 1 ? argv[1] : "spec");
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
      std::cout << "ok\n";
    } else if (cmd == "push" || cmd == "pushv") {
      in >> a;
      bool ok = true;
      if (cmd == "push") {
        long v;
        while (in >> v) ok = sources.at(a).push((int32_t)v) && ok;
      } else {
        float v;
        while (in >> v) ok = sources.at(a).pushValue(v) && ok;
      }
      std::cout << "push " << ok << "\n";
    } else if (cmd == "flush") {
      if (in >> a) sources.at(a).flush();
      else board->flush();
      std::cout << "ok\n";
    } else if (cmd == "idle") {
      board->idle();
      std::cout << "ok\n";
    } else if (cmd == "avail") {
      in >> a;
      std::cout << "avail " << sinks.at(a).available() << "\n";
    } else if (cmd == "read") {
      in >> a;
      std::cout << "read " << sinks.at(a).read() << "\n";
    } else if (cmd == "readv") {
      in >> a;
      std::cout << "readv " << sinks.at(a).readValue() << "\n";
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
