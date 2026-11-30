"""Tests the C++ library against protocol/vectors.json, which yq-data owns.

The library is compiled for the desktop with a mock Arduino core (test/mock) and
driven through test/harness.cpp, so no board is needed. test/reference.py, an
independent encoder, reads the messages the vectors do not cover:

    pip install msgpack
    python3 -m unittest discover -s test -v

It is built twice: once with the defaults for ESP32-class boards (254-byte
frames) and once with the sizes an Uno gets (64-byte frames, 32-byte buffers).
"""

import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "test"))
import reference as ref  # noqa: E402

with open(os.path.join(ROOT, "protocol", "vectors.json")) as f:
    VECTORS = json.load(f)

FRAMES = {f["name"]: f for f in VECTORS["frames"]}
YQ_DATA = os.environ.get("YQ_DATA", os.path.join(os.path.dirname(ROOT), "yq-data"))

BUILD = tempfile.mkdtemp(prefix="yq-test-")
BINARIES = {}

AVR_FLAGS = ["-DYQ_MAX_FRAME=64", "-DYQ_MAX_STREAMS=4", "-DYQ_STREAM_BUFFER=32"]


def setUpModule():
    cxx = os.environ.get("CXX", "g++")
    for name, flags in (("full", []), ("avr", AVR_FLAGS)):
        out = os.path.join(BUILD, "harness-" + name)
        cmd = [cxx, "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I" + os.path.join(ROOT, "test", "mock"),
               "-I" + os.path.join(ROOT, "src"), *flags, os.path.join(ROOT, "test", "harness.cpp"),
               os.path.join(ROOT, "src", "YQ.cpp"), "-o", out]
        subprocess.run(cmd, check=True)
        BINARIES[name] = out

    # YQBleStream is built once for each BLE API the ESP32 core has had, each against
    # its own mock: arduino-esp32 3.x (BLEDevice.h) and 4.x (BLE.h).
    for name, major in (("ble3", 3), ("ble4", 4)):
        out = os.path.join(BUILD, "harness-" + name)
        subprocess.run([cxx, "-std=c++11", "-Wall", "-Wextra", "-Werror", "-DESP32",
                        "-DESP_ARDUINO_VERSION_MAJOR=%d" % major, "-I" + os.path.join(ROOT, "test", "mock"),
                        "-I" + os.path.join(ROOT, "test", "mock", name), "-I" + os.path.join(ROOT, "src"),
                        os.path.join(ROOT, "test", "ble_harness.cpp"), os.path.join(ROOT, "src", "YQ.cpp"),
                        "-o", out], check=True)
        BINARIES[name] = out


def tearDownModule():
    shutil.rmtree(BUILD, ignore_errors=True)


class Board:
    """One running harness process."""

    def __init__(self, test, build, scenario):
        self.p = subprocess.Popen([BINARIES[build], scenario], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True, bufsize=1)
        test.addCleanup(self.close)

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        self.p.stdout.close()

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()

    def feed(self, wire):
        self.cmd("rx " + wire.hex())
        self.cmd("poll")

    def send(self, msg):
        self.feed(ref.frame(msg))

    def raw_out(self):
        return bytes.fromhex(self.cmd("tx")[2:])

    def out(self):
        """Everything the board has written, as decoded messages."""
        wire = self.raw_out()
        frames = [p for p in wire.split(b"\x00") if p]
        return [ref.unframe(p + b"\x00") for p in frames]

    def state(self):
        _, streaming, dropped = self.cmd("state").split()
        return bool(int(streaming)), int(dropped)

    def start(self):
        """hello + start, with the descriptors read and discarded."""
        self.send([4, 1])
        self.out()
        self.send([5])


def vector(name):
    """The wire bytes of a frame in vectors.json."""
    return bytes.fromhex(FRAMES[name]["frame"])


def float32(v):
    return struct.unpack("<f", struct.pack("<f", v))[0]


def normalised_stream(body):
    """A `stream` body with its defaults filled in and floats as float32. The
    vectors omit `c` where it is 1 and the library always sends it; both are valid."""
    out = dict(body)
    out.setdefault("c", 1)
    for k in ("k", "o"):
        if k in out:
            out[k] = float32(out[k])
    return out


def data_samples(msg, fmt="<h"):
    assert msg[0] == 3, msg
    payload = msg[3]
    size = struct.calcsize(fmt)
    return list(struct.unpack("<%d%s" % (len(payload) // size, fmt[1]), payload))


class Vectors(unittest.TestCase):
    """protocol/vectors.json: the bytes both sides of the protocol are held to."""

    @unittest.skipUnless(os.path.exists(os.path.join(YQ_DATA, "protocol", "vectors.json")), "yq-data not found")
    def test_copy_matches_yq_data(self):
        with open(os.path.join(YQ_DATA, "protocol", "vectors.json")) as f:
            self.assertEqual(VECTORS, json.load(f), "copy yq-data's protocol/vectors.json here")

    def test_reference_encoder_agrees(self):
        for f in VECTORS["frames"]:
            with self.subTest(f["name"]):
                self.assertEqual(ref.frame(ref.materialise(f["message"])).hex(" "), f["frame"])

    def test_crc16(self):
        d = Board(self, "full", "spec")
        for c in VECTORS["crc16"]["cases"]:
            with self.subTest(c["text"]):
                self.assertEqual(d.cmd("crc " + bytes.fromhex(c["input"]).hex()), "crc %d" % int(c["crc"], 16))

    def test_cobs_decode(self):
        d = Board(self, "full", "spec")
        for v in VECTORS["cobs"]:
            with self.subTest(v["name"]):
                decoded = d.cmd("cobs " + bytes.fromhex(v["encoded"]).hex())
                self.assertEqual(decoded, ("cobs " + bytes.fromhex(v["decoded"]).hex()).strip())

    def test_cobs_rejects_malformed_input(self):
        d = Board(self, "full", "spec")
        self.assertEqual(d.cmd("cobs 7f9204"), "cobs error")  # block longer than the data
        self.assertEqual(d.cmd("cobs 0100"), "cobs error")  # a zero code byte

    def test_framer_produces_every_frame(self):
        d = Board(self, "full", "spec")
        for f in VECTORS["frames"]:
            with self.subTest(f["name"]):
                self.assertEqual(d.cmd("frame " + bytes.fromhex(f["body"]).hex()),
                                 "frame " + bytes.fromhex(f["frame"]).hex())

    def test_every_frame_is_accepted(self):
        for f in VECTORS["frames"]:
            with self.subTest(f["name"]):
                d = Board(self, "full", "io")
                d.feed(bytes.fromhex(f["frame"]))
                self.assertEqual(d.state()[1], 0, "valid frame was dropped")

    def test_invalid_frames_are_dropped_and_counted(self):
        for f in VECTORS["invalidFrames"]:
            with self.subTest(f["name"]):
                d = Board(self, "full", "io")
                d.feed(bytes.fromhex(f["frame"]))
                self.assertEqual(d.state(), (False, 1))
                self.assertEqual(d.out(), [])
                d.send([4, 1])  # and the next good frame still works
                self.assertEqual(len(d.out()), 6)

    def test_byte_streams_in_any_chunking(self):
        effects = {"hello": 1, "start": 0, "stop": 0}
        for v in VECTORS["byteStreams"]:
            wire = bytes.fromhex(v["bytes"])
            for chunk in (1, 2, 3, 7, len(wire)):
                with self.subTest(v["name"], chunk=chunk):
                    d = Board(self, "full", "spec")
                    for i in range(0, len(wire), chunk):
                        d.feed(wire[i : i + chunk])
                    self.assertEqual(d.state(), (v["messages"][-1] == "start", v["dropped"]))
                    # hello is answered with `board` plus the board's one stream.
                    self.assertEqual(len(d.out()), 2 * sum(effects[m] for m in v["messages"]))


class WorkedExample(unittest.TestCase):
    """The bytes printed in §4 of the spec, from a 64-byte-frame (Uno) build."""

    def test_hello_gets_board_then_stream_descriptors(self):
        d = Board(self, "avr", "spec")
        self.assertEqual(d.cmd("begin"), "begin 1")
        self.assertEqual(d.raw_out(), b"\x00")  # the flush on open
        d.feed(vector("hello"))
        self.assertEqual(d.raw_out(), vector("board") + vector("stream: 10-bit pin"))

    def test_start_and_stop(self):
        d = Board(self, "avr", "spec")
        d.cmd("begin")
        d.feed(vector("start"))
        self.assertEqual(d.state(), (True, 0))
        d.feed(vector("stop"))
        self.assertEqual(d.state(), (False, 0))

    def test_ping_gets_pong_with_board_time(self):
        d = Board(self, "avr", "spec")
        d.cmd("begin")
        d.cmd("time 123456")
        d.feed(vector("ping"))
        self.assertEqual(d.raw_out()[1:], vector("pong"))  # [0] is the flush byte

    def test_data_frame(self):
        d = Board(self, "avr", "two")
        d.start()
        d.cmd("time 123456")
        d.cmd("step 4000")  # b runs at 250 Hz
        d.cmd("push b 100 -2 3000")
        self.assertEqual(d.raw_out(), vector("data: three int16 samples"))


class Session(unittest.TestCase):
    def test_no_data_before_start(self):
        d = Board(self, "full", "io")
        d.send([4, 1])
        d.out()
        self.assertEqual(d.cmd("push btn 1"), "push 0")
        self.assertEqual(d.out(), [])

    def test_start_stop_gate_data(self):
        d = Board(self, "full", "io")
        d.start()
        self.assertEqual(d.cmd("push btn 1"), "push 1")
        self.assertEqual(len(d.out()), 1)
        d.send([6])
        self.assertEqual(d.cmd("push btn 1"), "push 0")
        self.assertEqual(d.out(), [])

    def test_hello_always_returns_to_idle(self):
        d = Board(self, "full", "io")
        d.start()
        self.assertTrue(d.state()[0])
        d.send([4, 1])
        self.assertFalse(d.state()[0])
        self.assertEqual(len(d.out()), 1 + 5)  # board + 5 streams

    def test_hello_clears_buffers(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("push acc 1 2 3")  # a partial chunk
        d.send([4, 1])
        d.out()
        d.send([5])
        d.cmd("step 10000 3")  # acc: three channels at 100 Hz
        d.cmd("push acc " + " ".join(["7"] * 15))  # exactly one chunk of 5 samples
        samples = data_samples(d.out()[0])
        self.assertEqual(samples, [7] * 15)

    def test_ping_answers_in_any_state(self):
        d = Board(self, "full", "io")  # "io" counts microseconds
        d.cmd("time 5")
        d.send([7, 70000])
        self.assertEqual(d.out(), [[8, 70000, 5000]])

    def test_unknown_message_types_are_ignored_not_counted(self):
        d = Board(self, "full", "io")
        d.send([99, "ignored", {"x": 1}])
        self.assertEqual((d.out(), d.state()), ([], (False, 0)))

    def test_lone_zero_bytes_are_ignored(self):
        d = Board(self, "full", "io")
        d.feed(b"\x00\x00\x00")
        self.assertEqual(d.state(), (False, 0))

    def test_repeated_hello_describes_the_board_each_time(self):
        d = Board(self, "avr", "spec")
        d.cmd("begin")
        d.raw_out()
        for _ in range(3):
            d.feed(vector("hello"))
        self.assertEqual(d.raw_out(), (vector("board") + vector("stream: 10-bit pin")) * 3)

    def test_resyncs_after_garbage(self):
        d = Board(self, "full", "io")
        d.feed(bytes([0x11, 0x22, 0x33, 0x44]) + b"\x00")
        d.feed(ref.frame([5]))
        self.assertEqual(d.state(), (True, 1))

    def test_oversize_frame_is_discarded_through_its_delimiter(self):
        d = Board(self, "avr", "io")  # 64-byte frames; the 252-byte one is too long
        d.feed(vector("data: maximum payload"))
        self.assertEqual(d.state(), (False, 1))
        d.send([5])
        self.assertTrue(d.state()[0])

    def test_maximum_size_frame_is_accepted_when_it_fits(self):
        d = Board(self, "full", "io")
        d.feed(vector("data: maximum payload"))
        self.assertEqual(d.state()[1], 0)  # queued on the led actuator
        self.assertEqual(d.cmd("avail led"), "avail 240")

    def test_frame_of_exactly_mf_bytes_is_accepted_and_one_more_is_not(self):
        # [3, 1, 0, bin(n)] is 6 bytes around the payload, plus the 2-byte CRC.
        d = Board(self, "avr", "io")
        d.send([3, 1, 0, bytes([7]) * (64 - 8)])
        self.assertEqual(d.state(), (False, 0))
        self.assertEqual(d.cmd("avail led"), "avail 32")
        d.send([3, 1, 0, bytes([7]) * (64 - 8 + 1)])
        self.assertEqual(d.state(), (False, 1))

    def test_a_naive_encoders_trailing_block_is_accepted_at_the_limit(self):
        # §2.1: body + CRC of exactly 254 nonzero bytes is `ff ... 00`. A naive
        # encoder writes `ff ... 01 00`, and a decoder must accept both.
        wire = next(w for w in (ref.frame([3, 1, 0x01010101, bytes([n]) * 242]) for n in range(1, 256))
                    if w[0] == 0xFF)
        self.assertEqual(len(wire), 256)
        d = Board(self, "full", "io")
        d.feed(wire[:-1] + b"\x01\x00")
        self.assertEqual(d.state(), (False, 0))
        self.assertEqual(d.cmd("avail led"), "avail 240")


class Descriptors(unittest.TestCase):
    def setUp(self):
        self.d = Board(self, "full", "io")
        self.d.send([4, 1])
        self.msgs = self.d.out()

    def test_board(self):
        self.assertEqual(self.msgs[0], [1, {"v": 1, "id": "esp32_1", "tu": "us", "mf": 254, "ns": 5,
                                            "name": "Lab ESP32", "fw": "0.1.0"}])

    def test_streams_arrive_in_index_order(self):
        self.assertEqual([m[1]["i"] for m in self.msgs[1:]], [0, 1, 2, 3, 4])

    def test_multichannel_sensor(self):
        self.assertEqual(self.msgs[1], [2, {"i": 0, "n": "acc", "m": "accelerometer", "c": 3, "r": 100, "f": 0,
                                            "k": 0.5, "o": -1.0, "l": ["x", "y", "z"], "u": "g"}])

    def test_actuator(self):
        self.assertEqual(self.msgs[2], [2, {"i": 1, "n": "led", "m": "unknown", "d": 1, "c": 1, "f": 3}])

    def test_categorical_sensor_is_irregular(self):
        self.assertEqual(self.msgs[3], [2, {"i": 2, "n": "btn", "m": "event_marker", "c": 1, "f": 3,
                                            "q": ["released", "pressed"]}])

    def test_actuator_with_calibration(self):
        s = self.msgs[4][1]
        self.assertEqual((s["d"], s["f"], s["o"]), (1, 0, 90.0))
        self.assertAlmostEqual(s["k"], 0.1, places=7)

    def test_match_the_vectors(self):
        d = Board(self, "full", "vectors")
        d.send([4, 1])
        streams = [m[1] for m in d.out()[1:]]
        for name in ("stream: 10-bit pin", "stream: labelled accelerometer", "stream: categorical button",
                     "stream: sink", "stream: offset and signed"):
            with self.subTest(name):
                expected = FRAMES[name]["message"][1]
                self.assertEqual(normalised_stream(streams[expected["i"]]), normalised_stream(expected))

    def test_board_with_name_and_firmware_matches_the_vector(self):
        d = Board(self, "full", "named")
        d.send([4, 1])
        self.assertTrue(d.raw_out().startswith(vector("board with name and firmware")))

    def test_categorical_stream_is_one_irregular_channel_however_it_was_declared(self):
        # What the app assumes: it forces c to 1, ignores r, and expects one
        # sample per message, so anything else would be misread.
        d = Board(self, "full", "cat")
        d.start()
        d.send([4, 1])
        stream = d.out()[1][1]
        self.assertEqual(stream["c"], 1)
        self.assertNotIn("r", stream)
        d.send([5])
        d.cmd("time 4")
        d.cmd("push btn 1")
        self.assertEqual(d.out(), [[3, 0, 4, b"\x01"]])

    def test_board_message_drops_its_optional_parts_to_fit(self):
        d = Board(self, "avr", "longname")
        self.assertEqual(d.cmd("begin"), "begin 1")
        d.out()
        d.send([4, 1])
        board = d.out()[0]
        self.assertEqual(board[0], 1)
        self.assertEqual(board[1]["id"], "a-board-id")
        self.assertNotIn("name", board[1])

    def test_board_id_that_cannot_fit_fails_begin(self):
        d = Board(self, "avr", "longid")
        self.assertEqual(d.cmd("begin"), "begin 0")
        d.out()
        d.send([4, 1])
        self.assertEqual(d.out(), [])  # the app would ignore streams with no board

    def test_matches_reference_encoding_of_the_same_messages(self):
        self.assertEqual(self.d.raw_out(), b"")  # nothing left over
        d = Board(self, "full", "io")
        d.send([4, 1])
        wire = d.raw_out()
        expected = b"".join(ref.frame(m) for m in self.msgs)
        self.assertEqual(wire, expected)

    def test_optional_parts_are_dropped_to_fit_small_frames(self):
        d = Board(self, "avr", "tight")
        self.assertEqual(d.cmd("begin"), "begin 1")
        d.out()
        d.send([4, 1])
        msgs = d.out()
        self.assertEqual(len(msgs), 2)
        stream = msgs[1][1]
        self.assertNotIn("l", stream)
        self.assertEqual((stream["i"], stream["c"], stream["r"], stream["f"]), (0, 3, 10, 0))

    def test_stream_that_cannot_fit_one_sample_fails_begin(self):
        d = Board(self, "avr", "wide")
        self.assertEqual(d.cmd("begin"), "begin 0")
        d.out()
        d.send([4, 1])
        self.assertEqual(d.out(), [])  # stays silent rather than send a broken descriptor


class Sensors(unittest.TestCase):
    def test_default_chunk_is_about_50ms(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("time 10")
        d.cmd("step 10000 3")  # acc: three channels at 100 Hz
        for i in range(14):
            d.cmd("push acc %d" % i)
        self.assertEqual(d.out(), [])  # 14 values: four whole samples and a half
        d.cmd("push acc 14")  # the 15th value completes the fifth sample (100 Hz / 20)
        [msg] = d.out()
        self.assertEqual(msg[:3], [3, 0, 10000])  # stamped with the first sample's slot, in us
        self.assertEqual(data_samples(msg), list(range(15)))

    def test_flush_sends_whole_samples_and_keeps_the_rest(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("time 1")
        d.cmd("push acc 1 2 3")
        d.cmd("time 11")
        d.cmd("push acc 4")
        d.cmd("flush")
        [msg] = d.out()
        self.assertEqual(data_samples(msg), [1, 2, 3])
        d.cmd("time 12")
        d.cmd("push acc 5 6")
        d.cmd("flush acc")
        [msg] = d.out()
        self.assertEqual((msg[2], data_samples(msg)), (11000, [4, 5, 6]))  # value 4's slot

    def test_flush_with_nothing_buffered_sends_nothing(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("flush")
        self.assertEqual(d.out(), [])

    def test_irregular_stream_sends_every_push_with_its_own_time(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("time 3")
        d.cmd("push btn 1")
        d.cmd("time 9")
        d.cmd("push btn 0")
        self.assertEqual(d.out(), [[3, 2, 3000, b"\x01"], [3, 2, 9000, b"\x00"]])

    def test_values_are_clamped_to_the_format(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("push btn 300 -5 128")
        self.assertEqual([m[3] for m in d.out()], [b"\xff", b"\x00", b"\x80"])
        d.cmd("step 1000000")  # tmp runs at 1 Hz
        d.cmd("push tmp 300 -300")
        self.assertEqual([data_samples(m, "<b") for m in d.out()], [[127], [-128]])

    def test_push_value_applies_scale_and_offset(self):
        d = Board(self, "full", "io")
        d.start()
        d.cmd("step 1000000")  # tmp runs at 1 Hz
        d.cmd("pushv tmp 22.6 -3.5 1e9")  # int8, scale 1: rounds half away from zero, then clamps
        self.assertEqual([data_samples(m, "<b") for m in d.out()], [[23], [-4], [127]])
        d.cmd("step 10000 3")  # acc: three channels at 100 Hz
        d.cmd("pushv acc " + " ".join(["1.5"] * 15))  # scale 0.5, offset -1: (1.5 + 1) / 0.5
        self.assertEqual(data_samples(d.out()[0]), [5] * 15)

    def test_frames_never_exceed_the_advertised_maximum(self):
        for build, mf, per_frame in (("full", 254, 120), ("avr", 64, 16)):
            with self.subTest(build):
                d = Board(self, build, "fast")
                d.start()
                d.cmd("step 200")  # 5000 Hz
                d.cmd("push s " + " ".join(["1"] * (per_frame * 2)))
                wire = d.raw_out()
                frames = [p for p in wire.split(b"\x00") if p]
                self.assertEqual(len(frames), 2)
                for p in frames:
                    self.assertLessEqual(len(p), mf + 1)
                    self.assertEqual(len(data_samples(ref.unframe(p + b"\x00"))), per_frame)


class Rate(unittest.TestCase):
    """A sensor with a rate keeps to it, whatever the sketch's loop does. "spec" is
    a 50 Hz stream (20 ms slots, two samples a frame) stamped in milliseconds."""

    def at(self, d, us):
        d.cmd("time %d" % (us // 1000))
        d.cmd("tick %d" % (us % 1000))

    def frames(self, d):
        return [(m[2], data_samples(m, "<H")) for m in d.out()]

    def test_an_early_push_is_dropped_and_an_on_time_one_is_sent(self):
        d = Board(self, "full", "spec")
        d.start()
        self.at(d, 1000000)
        self.assertEqual(d.cmd("ready pot"), "ready 1")
        self.assertEqual(d.cmd("push pot 1"), "push 1")
        self.at(d, 1010000)
        self.assertEqual(d.cmd("ready pot"), "ready 0")
        self.assertEqual(d.cmd("push pot 2"), "push 0")
        self.at(d, 1020000)
        self.assertEqual(d.cmd("ready pot"), "ready 1")
        self.assertEqual(d.cmd("push pot 3"), "push 1")
        self.assertEqual(self.frames(d), [(1000, [1, 3])])

    def test_push_allows_a_quarter_period_early_and_ready_does_not(self):
        d = Board(self, "full", "spec")
        d.start()
        self.at(d, 0)
        d.cmd("push pot 1")
        self.at(d, 14999)  # 5001 us early
        self.assertEqual(d.cmd("push pot 2"), "push 0")
        self.at(d, 15000)  # 5000 us early: a quarter of the period
        self.assertEqual(d.cmd("ready pot"), "ready 0")
        self.assertEqual(d.cmd("push pot 3"), "push 1")
        self.assertEqual(self.frames(d), [(0, [1, 3])])  # stamped with the slots

    def test_a_loop_that_asks_ready_samples_at_exactly_the_rate(self):
        d = Board(self, "full", "spec")
        d.start()
        for ms in range(0, 100):  # a loop that comes round every millisecond
            self.at(d, ms * 1000)
            if d.cmd("ready pot") == "ready 1":
                self.assertEqual(d.cmd("push pot %d" % ms), "push 1")
        self.assertEqual(self.frames(d), [(0, [0, 20]), (40, [40, 60])])
        d.cmd("flush")
        self.assertEqual(self.frames(d), [(80, [80])])

    def test_a_jittery_loop_is_stamped_on_an_even_grid(self):
        d = Board(self, "full", "spec")
        d.start()
        for ms in (0, 23, 38, 64, 79):  # slots 0, 20, 40, 60, 80, give or take
            self.at(d, ms * 1000)
            self.assertEqual(d.cmd("push pot %d" % ms), "push 1")
        d.cmd("flush")
        self.assertEqual(self.frames(d), [(0, [0, 23]), (40, [38, 64]), (80, [79])])

    def test_a_missed_slot_starts_a_new_frame(self):
        d = Board(self, "full", "spec")
        d.start()
        for ms in (0, 20, 40, 85, 105):  # 60 and 80 never come
            self.at(d, ms * 1000)
            self.assertEqual(d.cmd("push pot %d" % ms), "push 1")
        self.assertEqual(self.frames(d), [(0, [0, 20]), (40, [40]), (85, [85, 105])])

    def test_an_early_sample_is_dropped_whole(self):
        d = Board(self, "full", "io")  # acc: three channels at 100 Hz, stamped in us
        d.start()
        self.at(d, 0)
        self.assertEqual(d.cmd("push acc 1 2 3"), "push 1")
        self.at(d, 1000)
        self.assertEqual(d.cmd("push acc 4"), "push 0")
        self.assertEqual(d.cmd("ready acc"), "ready 0")  # mid-way through a dropped sample
        self.assertEqual(d.cmd("push acc 5 6"), "push 0")
        self.at(d, 10000)
        self.assertEqual(d.cmd("push acc 7 8 9"), "push 1")
        d.cmd("flush")
        [msg] = d.out()
        self.assertEqual((msg[2], data_samples(msg)), (0, [1, 2, 3, 7, 8, 9]))

    def test_start_begins_a_new_schedule(self):
        d = Board(self, "full", "spec")
        d.start()
        self.at(d, 1000)
        d.cmd("push pot 1")
        d.send([6])
        d.send([5])
        self.at(d, 2000)
        self.assertEqual(d.cmd("push pot 2"), "push 1")
        d.cmd("flush")
        self.assertEqual(self.frames(d), [(2, [2])])

    def test_ready_needs_the_app_and_an_irregular_stream_is_always_ready(self):
        d = Board(self, "full", "io")
        d.send([4, 1])
        d.out()
        self.assertEqual(d.cmd("ready acc"), "ready 0")
        self.assertEqual(d.cmd("ready btn"), "ready 0")
        d.send([5])
        self.assertEqual(d.cmd("ready acc"), "ready 1")
        self.assertEqual(d.cmd("ready btn"), "ready 1")
        d.cmd("push btn 1")
        self.assertEqual(d.cmd("ready btn"), "ready 1")


class Actuators(unittest.TestCase):
    def test_values_arrive_in_order_and_empty_reads_zero(self):
        d = Board(self, "full", "io")
        d.send([3, 1, 0, bytes([10, 20, 30])])
        self.assertEqual(d.cmd("avail led"), "avail 3")
        self.assertEqual([d.cmd("read led") for _ in range(4)], ["read 10", "read 20", "read 30", "read 0"])

    def test_signed_16_bit_values_and_scaling(self):
        d = Board(self, "full", "io")
        d.send([3, 3, 0, struct.pack("<hh", -2, 300)])
        self.assertEqual(d.cmd("avail servo"), "avail 2")
        self.assertEqual(d.cmd("read servo"), "read -2")
        self.assertAlmostEqual(float(d.cmd("readv servo").split()[1]), 300 * 0.1 + 90, places=4)

    def test_full_queue_drops_the_oldest(self):
        d = Board(self, "avr", "io")  # 32-byte queues
        d.send([3, 1, 0, bytes(range(40))])
        self.assertEqual(d.cmd("avail led"), "avail 32")
        self.assertEqual(d.cmd("read led"), "read 8")

    def test_full_multichannel_queue_drops_whole_samples(self):
        d = Board(self, "avr", "rgb")  # 32-byte queue: ten 3-byte samples
        samples = [(i * 10, i * 10 + 1, i * 10 + 2) for i in range(1, 12)]
        d.send([3, 0, 0, bytes(v for s in samples for v in s)])
        self.assertEqual(d.cmd("avail rgb"), "avail 30")
        self.assertEqual([d.cmd("read rgb") for _ in range(3)], ["read 20", "read 21", "read 22"])

    def test_partial_trailing_sample_is_ignored(self):
        d = Board(self, "avr", "rgb")
        d.send([3, 0, 0, bytes([1, 2, 3, 4])])
        self.assertEqual(d.cmd("avail rgb"), "avail 3")

    def test_actuator_too_wide_for_its_queue_ignores_data(self):
        d = Board(self, "avr", "wideactuator")
        self.assertEqual(d.cmd("begin"), "begin 0")
        d.send([3, 0, 0, bytes(40)])
        self.assertEqual(d.cmd("avail w"), "avail 0")

    def test_odd_trailing_byte_of_a_16_bit_actuator_is_ignored(self):
        d = Board(self, "full", "io")
        d.send([3, 3, 0, bytes([1, 0, 9])])
        self.assertEqual(d.cmd("avail servo"), "avail 1")

    def test_data_for_sensors_and_unknown_streams_is_ignored(self):
        d = Board(self, "full", "io")
        d.send([3, 0, 0, bytes(6)])
        d.send([3, 2, 0, bytes([1])])
        d.send([3, 77, 0, bytes([1])])
        d.feed(vector("data: high index"))
        self.assertEqual(d.state(), (False, 0))
        self.assertEqual(d.out(), [])
        self.assertEqual(d.cmd("avail led"), "avail 0")

    def test_actuators_work_before_start_and_survive_start_and_stop(self):
        d = Board(self, "full", "io")
        d.send([3, 1, 0, bytes([5])])
        d.send([5])
        d.send([6])
        self.assertEqual(d.cmd("avail led"), "avail 1")
        d.send([4, 1])  # hello resets everything
        self.assertEqual(d.cmd("avail led"), "avail 0")

    def test_malformed_data_message_is_counted(self):
        d = Board(self, "full", "io")
        d.send([3, 1])
        self.assertEqual(d.state(), (False, 1))


class BleBoard:
    """A running BLE harness: the Esp32Ble sketch on a mock radio."""

    def __init__(self, test, api):
        self.p = subprocess.Popen([BINARIES[api]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                  bufsize=1)
        test.addCleanup(self.close)
        self.cmd("begin")

    close = Board.close
    cmd = Board.cmd

    def connect(self, mtu=23):
        self.cmd("connect")
        self.cmd("mtu %d" % mtu)
        self.loop()

    def loop(self):
        self.cmd("loop")

    def write(self, wire):
        self.cmd("write " + wire.hex())
        self.loop()

    def send(self, msg):
        self.write(ref.frame(msg))

    def notes(self):
        """The notifications sent since the last call, one bytes object each."""
        return [bytes.fromhex(h) for h in self.cmd("notes").split()[1:]]

    def state_dropped(self):
        return int(self.cmd("state").split()[2])

    def start(self):
        self.send([4, 1])
        self.notes()
        self.send([5])


def decoded(wire):
    return [ref.unframe(p + b"\x00") for p in wire.split(b"\x00") if p]


class BleStreamTests:
    """YQBleStream on a mock of the ESP32 core's BLE library. The subclasses below run
    every test on each API the core has had; API names the harness build."""

    def wave(self, board):
        """A 188-byte frame on the wire, as the notifications that carried it."""
        for i in range(30):
            self.assertEqual(board.cmd("push wave %d %d %d" % (i, i, i)), "push 1")
        return board.notes()

    def test_advertises_the_nordic_uart_service_and_accepts_a_large_mtu(self):
        board = BleBoard(self, self.API)
        info = dict(kv.split("=") for kv in board.cmd("info").split()[1:])
        self.assertEqual(info["service"], "6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
        self.assertEqual(info["advertising"], "1")
        self.assertEqual(info["localmtu"], "247")
        self.assertEqual(info["rxprops"], "write,nr")
        self.assertEqual(info["txprops"], "notify")

    def test_nothing_is_sent_with_nobody_connected(self):
        board = BleBoard(self, self.API)
        board.cmd("write " + ref.frame([4, 1]).hex())
        board.cmd("poll")
        self.assertEqual(board.notes(), [])

    def test_a_frame_written_in_pieces_is_heard(self):
        board = BleBoard(self, self.API)
        board.connect()
        for byte in ref.frame([4, 1]):
            board.write(bytes([byte]))
        messages = decoded(b"".join(board.notes()))
        self.assertEqual(messages[0][0], 1)
        self.assertEqual([m[0] for m in messages[1:]], [2, 2, 2])

    def test_notifications_stay_at_20_bytes_on_the_smallest_mtu(self):
        board = BleBoard(self, self.API)
        board.connect(mtu=23)
        board.start()
        notes = self.wave(board)
        self.assertEqual(max(map(len, notes)), 20)
        self.assertEqual(len(decoded(b"".join(notes))), 1)
        self.assertEqual(board.cmd("truncated"), "truncated 0")

    def test_notifications_follow_a_negotiated_mtu(self):
        for mtu, expected in ((185, 2), (247, 1)):
            with self.subTest(mtu=mtu):
                board = BleBoard(self, self.API)
                board.connect(mtu=mtu)
                board.start()
                notes = self.wave(board)
                self.assertEqual(len(notes), expected)
                self.assertLessEqual(max(map(len, notes)), mtu - 3)
                self.assertEqual(len(decoded(b"".join(notes))), 1)
                self.assertEqual(board.cmd("truncated"), "truncated 0")

    def test_an_mtu_that_changes_after_connecting_is_picked_up(self):
        board = BleBoard(self, self.API)
        board.connect(mtu=23)
        board.start()
        self.assertEqual(max(map(len, self.wave(board))), 20)
        board.cmd("mtu 100")
        self.assertEqual(max(map(len, self.wave(board))), 97)

    def test_an_mtu_the_stack_does_not_know_falls_back_to_20(self):
        board = BleBoard(self, self.API)
        board.connect(mtu=0)  # NimBLE's answer for a connection it has no record of
        board.start()
        notes = self.wave(board)
        self.assertEqual(max(map(len, notes)), 20)
        self.assertEqual(len(notes), 10)  # a value cut off at 20 would be just the one
        self.assertEqual(board.cmd("truncated"), "truncated 0")

    def test_set_chunk_size_limits_but_cannot_overflow_the_mtu(self):
        board = BleBoard(self, self.API)
        board.connect(mtu=185)
        board.start()
        board.cmd("chunk 50")
        self.assertEqual(max(map(len, self.wave(board))), 50)
        board.cmd("chunk 500")
        self.assertEqual(max(map(len, self.wave(board))), 182)
        board.cmd("chunk 1")
        self.assertEqual(max(map(len, self.wave(board))), 20)

    def test_set_notify_gap_waits_between_notifications(self):
        board = BleBoard(self, self.API)
        board.connect()
        board.start()
        board.cmd("gap 5")
        before = int(board.cmd("now").split()[1])
        notes = self.wave(board)
        # 30 samples at 100 Hz, plus the gaps
        self.assertEqual(int(board.cmd("now").split()[1]) - before, 30 * 10 + 5 * len(notes))

    def test_losing_the_app_returns_to_idle_and_advertises_again(self):
        board = BleBoard(self, self.API)
        board.connect()
        board.start()
        self.assertEqual(board.cmd("state").split()[1], "1")
        board.cmd("disconnect")
        board.loop()
        self.assertEqual(board.cmd("state").split()[1], "0")
        self.assertIn("advertising=1", board.cmd("info"))

    def test_a_full_receive_buffer_costs_a_frame_and_then_recovers(self):
        board = BleBoard(self, self.API)
        board.connect()
        board.cmd("write " + (b"\x55" * 600 + b"\x00").hex())  # more than YQ_BLE_RX_BUFFER, unread
        board.loop()
        self.assertEqual(board.notes(), [])

        # The delimiter did not fit, so the next frame is lost with the torn one and
        # counted. That is why the app repeats hello. The one after that is heard.
        board.send([4, 1])
        self.assertEqual(board.notes(), [])
        self.assertEqual(board.state_dropped(), 1)
        board.send([4, 1])
        self.assertEqual(decoded(b"".join(board.notes()))[0][0], 1)


class BleStream3(BleStreamTests, unittest.TestCase):
    """arduino-esp32 3.x: BLEDevice.h, raw pointers, callback classes."""
    API = "ble3"


class BleStream4(BleStreamTests, unittest.TestCase):
    """arduino-esp32 4.x: BLE.h, handles, lambdas, and a server that must be started."""
    API = "ble4"


@unittest.skipUnless(os.path.exists(os.path.join(YQ_DATA, "node_modules", ".bin", "esbuild")),
                     "needs a yq-data checkout with npm install run; set YQ_DATA if it is not next to this repo")
class AgainstTheApp(unittest.TestCase):
    """yq-data's real receiver and transports, driving the compiled library."""

    def test_app(self):
        bundle = os.path.join(BUILD, "app_e2e.js")
        subprocess.run([os.path.join(YQ_DATA, "node_modules", ".bin", "esbuild"), os.path.join(ROOT, "test", "app_e2e.ts"),
                        "--bundle", "--platform=node", "--format=cjs", "--log-level=warning",
                        "--alias:yq-data=" + os.path.abspath(YQ_DATA), "--outfile=" + bundle], check=True)
        run = subprocess.run(["node", bundle, BINARIES["full"], BINARIES["avr"], BINARIES["ble4"]], capture_output=True, text=True,
                             timeout=120)
        # Results print as they finish, so a run that died would otherwise look clean.
        self.assertEqual(run.returncode, 0, run.stderr)
        results = [json.loads(line) for line in run.stdout.splitlines() if line.startswith("{")]
        self.assertTrue(results, run.stdout + run.stderr)
        for r in results:
            with self.subTest(r["name"]):
                self.assertIsNone(r["error"], r["error"])


if __name__ == "__main__":
    unittest.main()
