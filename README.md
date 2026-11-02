# yq-arduino

Stream sensor data from an Arduino Uno, an ESP32, or any board with an Arduino `Stream` into [YouQuantified](https://github.com/mindhiveproject/yq-data), and send data back to drive LEDs, motors and the like.

The library is named for Arduino because that is how most people in classrooms and labs find it. It depends on nothing Arduino-specific beyond `Stream`, so it works wherever that does.

```cpp
#include <YQ.h>

YQBoard yq(Serial, "uno-1");
YQSource pot = yq.source("pot", YQ_UINT16).rate(50).scale(5.0f / 1023).unit("V");

void setup() {
  Serial.begin(115200);
  yq.begin();
}

void loop() {
  yq.poll();                      // answers the app
  pot.push(analogRead(A0));       // ignored until the app starts the stream
  delay(20);
}
```

On the other end, in a Chromium browser on HTTPS or localhost, from a click handler:

```ts
import { ArduinoReceiver, SerialTransport } from "yq-data";

const transport = await SerialTransport.request({ baudRate: 115200 });  // shows the port picker
const board = new ArduinoReceiver(transport);
await board.connect();                   // the board announces its streams
board.startStream();
board.data.subscribe((packet) => console.log(packet.streamID, packet.data));

board.write("led", 128);                 // to a sink, in physical units
```

## Connecting

The library only needs a `Stream&`, so the link is whatever you hand it. What the app can reach today is a separate question:

| Link | Boards | You pass | In the app |
|---|---|---|---|
| USB serial | all | `Serial` | `SerialTransport`. Opening the port resets an Uno and most ESP32 boards; the app retries `hello` for 5 s to cover the reboot. |
| Classic Bluetooth module (HC-05, HC-06) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `SerialTransport`, once the module is paired with the computer (Chrome 117 or later, on desktop). Don't pass USB `filters`, which hide it. Opening the port does not reset the board. Not tested. See [ClassicBluetooth](examples/ClassicBluetooth/ClassicBluetooth.ino). |
| Bluetooth Low Energy | ESP32 | `YQBleStream` from `<YQBle.h>` | **Not yet**: yq-data's `BluetoothTransport` is phase 5 of the spec. See [Esp32Ble](examples/Esp32Ble/Esp32Ble.ino). |
| BLE serial module (HM-10, Bluefruit) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | **Not yet**, for the same reason. |

An ESP32's own classic Bluetooth (`BluetoothSerial`) is a `Stream` too and the app could open it the same way, but it is not a target: arduino-esp32 has deprecated it, and the S3 and C3 don't have classic Bluetooth at all. On an ESP32, use USB or BLE. The protocol would also run over Wi-Fi, but no yq-data transport speaks it there yet.

## Install

Until it is in the Library Manager, download `YouQuantified-<version>.zip` from the [Releases page](https://github.com/mindhiveproject/yq-arduino/releases) and use **Sketch → Include Library → Add .ZIP Library**, or clone this repository into your Arduino `libraries` folder. PlatformIO: `lib_deps = https://github.com/mindhiveproject/yq-arduino`.

## Concepts

A **board** has up to `YQ_MAX_STREAMS` **streams**. A **source** sends samples to the app; a **sink** receives them. Declare every stream before `yq.begin()`.

Nothing is sent until the app asks. It sends `hello`, the library answers with the board and its streams, and then the app sends `start`. `yq.streaming()` tells you when that has happened, and `push()` returns `false` and discards the value before then.

Samples are 16-bit or smaller. Send the raw reading and put the calibration in `scale()` and `offset()`; the app computes `raw * scale + offset`. Values outside the format's range are clamped.

### Sources

```cpp
YQSource s = yq.source("name", YQ_UINT16);   // YQ_INT16, YQ_UINT16, YQ_INT8, YQ_UINT8
s.rate(100)                       // Hz. Leave it out for an irregular stream.
 .channels(3)                     // values per sample
 .scale(0.001f).offset(0)         // physical = raw * scale + offset
 .unit("g").labels(names, 3)      // names: const char* const[]
 .modality("accelerometer")       // "eeg", "ppg", "ecg", "emg", "eda", "accelerometer", "gyroscope",
                                  // "magnetometer", "temperature", "respiration", "gaze", "event_marker"
 .chunk(10);                      // samples per frame
```

- `push(raw)` adds one value. A multi-channel sample is `channels` consecutive pushes, or `push(values, n)`. `pushValue(float)` applies the inverse of `scale`/`offset` for you.
- A regular stream (`rate` set) is buffered and sent in chunks, by default about 50 ms of data. A larger `chunk` saves the 14 bytes of overhead each frame costs; a smaller one lowers latency. `yq.flush()` sends whatever is waiting.
- An irregular stream (no `rate`) sends every `push` immediately with its own timestamp. Use it for events.
- A **categorical** stream, such as a button, names its values: declare `const char* const states[] = {"released", "pressed"}`, add `.categories(states, 2)`, and push `0` or `1`. The app shows the names instead of numbers. It is always one irregular channel, whatever `rate()` or `channels()` say.
- Timestamps come from `millis()`, or `micros()` with `yq.timeUnit(YQ_US)`. They are the board's own clock; the app handles rollover.

### Sinks

```cpp
YQSink led = yq.sink("led", YQ_UINT8);
while (led.available()) analogWrite(9, led.read());
```

`read()` returns the next raw value and `readValue()` applies `scale`/`offset`. If values arrive faster than you read them, the oldest samples are dropped. For several channels the values are interleaved, so read `channels` at a time. Sinks work whether or not the app has sent `start`.

### Reference

| | |
|---|---|
| `YQBoard(stream, id)` | `id` becomes the device ID in the app's stream IDs. Colons are replaced with `_`. |
| `.name()` `.firmware()` `.timeUnit()` | Optional board details. |
| `.begin()` | After `Serial.begin()`. Returns `false` if the board or a stream cannot fit in `YQ_MAX_FRAME`. |
| `.poll()` | Every `loop()`. Cheap when idle. |
| `.streaming()` `.flush()` `.idle()` | `idle()` for links that can tell you they dropped, such as `YQBleStream::connected()`. |
| `.dropped()` | Frames discarded for a bad CRC or framing, a useful wiring check. |

Strings are kept by pointer, not copied: pass literals, or `F("...")` on AVR to keep them in flash.

### Tuning

Define these with `-D` build flags, or in PlatformIO's `build_flags`, to trade RAM for throughput:

| Macro | Uno / AVR | Others | |
|---|---|---|---|
| `YQ_MAX_FRAME` | 64 | 254 | Largest frame sent or accepted. 64–254. |
| `YQ_MAX_STREAMS` | 4 | 8 | Sources plus sinks. |
| `YQ_STREAM_BUFFER` | 32 | 240 | Bytes per stream, so the biggest chunk or sink queue. |

On an Uno with the defaults the library uses about 500 bytes of RAM (plus any strings you pass as plain literals) and 5–6 KB of flash. At 115200 baud an Uno carries roughly 11 kB/s; eight channels at 250 Hz is 4 kB/s.

## Troubleshooting

| What you see | What to check |
|---|---|
| `connect()` rejects: "did not describe itself" | The baud rate matches `Serial.begin()`. The sketch calls `yq.poll()`, with no long `delay()`. The Serial Monitor is closed, since only one program can hold the port. `yq.begin()` returned `true`. |
| `transport.stats.dropped` keeps climbing | Something else is writing to the port. Don't `Serial.print()` on a port the protocol is using; the text lands in the frames. One or two drops right after connecting are normal: that is the boot message. |
| Sink values go missing | `yq.dropped()`. An Uno's serial buffer holds 64 bytes, about 5 ms at 115200 baud, so a `delay()` in `loop()` loses incoming frames. |
| An example crashes on an ESP32 | Some pins are taken. GPIO6–11 are usually the flash chip, and GPIO34–39 are input only. |

## BLE

`YQBleStream` uses the BLE library that ships with the ESP32 core. It sends 20 bytes per notification, which works everywhere but is slow; once the app has negotiated a larger MTU, `ble.setChunkSize(mtu - 3)` speeds it up. Whether to do that automatically is still to be measured on hardware. Frames may be split across notifications, and the app's transport is expected to reassemble them.

## Protocol

This library implements version 1 of `yq-arduino`, specified in [yq-data's `docs/arduino-protocol.md`](https://github.com/mindhiveproject/yq-data/blob/main/docs/arduino-protocol.md): MessagePack messages, CRC-16, COBS framing, over a byte stream.

[`protocol/vectors.json`](protocol/vectors.json) is a copy of yq-data's test vectors, which both implementations are held to. yq-data owns them; to update, copy the file over and run the tests. Do not edit it here.

## Testing

```
pip install msgpack
python3 -m unittest discover -s test -v
```

This compiles the library for the desktop against a mock Arduino core and drives it with commands, once with ESP32-sized buffers and once with the Uno's. No board is needed. It checks:

- every byte against `protocol/vectors.json`, and that the copy matches yq-data's;
- everything else against [an independent encoder](test/reference.py) that uses the `msgpack` package;
- the library against yq-data's real `ArduinoReceiver` and `SerialTransport`, in [`test/app_e2e.ts`](test/app_e2e.ts), with only the serial port replaced.

The yq-data checks look for a checkout next to this repository, or at `$YQ_DATA`, with `npm install` run. Without one they are skipped.

## Status

- Tested on the desktop against yq-data's real receiver (above). Every example compiles for an Uno, and for an ESP32 with arduino-esp32 3.3.12, including `YQBle.h`.
- **Not yet run on hardware**, or against a real browser's Web Serial.
- `YQBle.h` has never run at all: the app's `BluetoothTransport` does not exist yet.
