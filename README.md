# yq-arduino

Stream sensor data from an Arduino Uno, an ESP32, or any board with an Arduino `Stream` into [YouQuantified](https://github.com/mindhiveproject/yq-data), and send data back to drive LEDs, motors and the like.

The library is named for Arduino because that is how most people in classrooms and labs find it. It depends on nothing Arduino-specific beyond `Stream`, so it works wherever that does.

## Quick start

On the board, this streams a potentiometer:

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
import { ArduinoReceiver, SerialTransport } from "@mindhive_science/yq-data";

const transport = await SerialTransport.request({ baudRate: 115200 });  // shows the port picker
const board = new ArduinoReceiver(transport);
await board.connect();                   // the board announces its streams
board.startStream();
board.data.subscribe((packet) => console.log(packet.streamID, packet.data));

board.write("led", 128);                 // to a sink on the board (see "Receiving data from the app")
```

What the sketch does:

1. `YQBoard` wraps a serial port (`Serial` here) and gives your board a name, `"uno-1"`, which the app shows.
2. `yq.source(...)` declares a stream of numbers the board sends to the app. This is where you say what the numbers are: a name, a number type, how often you send, and how to turn raw readings into real units.
3. `yq.begin()` goes in `setup()`, after `Serial.begin()`. `yq.poll()` goes in `loop()`, and it must run often, so keep long `delay()` calls out of the loop.
4. `pot.push(...)` hands the library a reading. Nothing leaves the board until the app connects and asks for data, so it is safe to push all the time.

## Install

Until it is in the Library Manager, download this repository as a ZIP and use **Sketch → Include Library → Add .ZIP Library**, or clone it into your Arduino `libraries` folder. PlatformIO: `lib_deps = https://github.com/mindhiveproject/yq-arduino`.

## Sending data to the app

A **source** is a stream of values going from your board to the app: a sensor reading, a button, a battery level. A board can have several. Declare them all before calling `yq.begin()`.

### The basics

Start with the least you need and add settings as you want them:

```cpp
// Just numbers. The app sees the raw ADC counts.
YQSource light = yq.source("light", YQ_UINT16);

// A steady 50 readings per second, shown in volts.
YQSource pot = yq.source("pot", YQ_UINT16).rate(50).scale(5.0f / 1023).unit("V");

// Three values at a time (x, y, z), shown in g with axis names.
const char* const AXES[] = {"x", "y", "z"};
YQSource accel = yq.source("accel", YQ_INT16).rate(100).channels(3)
                   .scale(0.001f).unit("g").labels(AXES, 3);
```

Then in `loop()`:

```cpp
light.push(analogRead(A0));            // one value

accel.push(ax);                        // three values = one sample
accel.push(ay);
accel.push(az);
```

The pieces:

- **Name** (`"pot"`). Shown in the app, and part of the stream's ID, so keep it unique on the board.
- **Number type** (`YQ_UINT16`). The kind of integer you push. `YQ_UINT16` fits an `analogRead()`. Use `YQ_INT16` for values that can go negative, such as an accelerometer, and `YQ_UINT8` or `YQ_INT8` for small values. Values outside the type's range are clamped. Samples are 16 bits at most.
- **`.scale()` and `.unit()`**. Push the raw reading and let the app do the conversion: it shows `raw * scale + offset`. For a 10-bit ADC on a 5 V board, `.scale(5.0f / 1023).unit("V")` turns counts into volts. The board does no floating-point work, and the calibration lives in one place. `.offset()` adds a constant.
- **`.channels(n)`**. Values per sample, for sensors that measure several things at once. Push them one after another, or all at once with `push(values, n)`. `.labels()` names them.

### Steady streams and events

How you set `.rate()` decides how the stream behaves:

- **With `.rate(hz)`**, the stream is steady, like a potentiometer or an accelerometer. You promise to push `hz` samples per second, and the library groups them into frames of about 50 ms to save bandwidth. The app places the samples evenly in time from the first one, so your loop really has to sample at that rate. The Sensor example uses a timer for this rather than `delay()`.
- **Without `.rate()`**, the stream is a series of events. Every `push` is sent immediately with its own timestamp. Use it for buttons, or for slow readings you take whenever you like, such as a temperature once per second.

### A button, or anything with named states

A **categorical** stream has a few named values instead of numbers. The app shows the names:

```cpp
const char* const STATES[] = {"released", "pressed"};
YQSource button = yq.source("button", YQ_UINT8).categories(STATES, 2);

// in loop(), only when it changes:
button.push(pressed);                  // 0 = released, 1 = pressed
```

A categorical stream is always one event channel, whatever `rate()` or `channels()` say.

### More settings

| Setting | What it does |
|---|---|
| `.chunk(n)` | Samples per frame on a steady stream. Larger saves the 14 bytes of overhead each frame costs; smaller lowers latency. |
| `.modality("accelerometer")` | Tells the app what kind of signal this is. Optional, and mostly useful for physiological sensors: `"eeg"`, `"ecg"`, `"emg"`, `"ppg"`, `"eda"`, `"respiration"`, `"gaze"`. Also `"accelerometer"`, `"gyroscope"`, `"magnetometer"`, `"temperature"` and `"event_marker"`. Anything else is treated as unknown. |
| `pushValue(float)` | Pushes a value in real units (volts, g) and applies the inverse of `scale`/`offset` for you. Handy, but it does floating-point math on the board. |
| `yq.flush()` | Sends whatever is waiting in the buffers right now. |
| `yq.streaming()` | `true` once the app has asked for data. `push()` returns `false` and discards the value before then. |
| `yq.timeUnit(YQ_US)` | Timestamp in microseconds instead of milliseconds. They come from the board's own clock, and the app handles rollover. |

## Receiving data from the app

A **sink** is the other direction: values the app sends to your board. Use one to control an LED, a motor, a buzzer, or anything else the app should drive.

```cpp
YQSink led = yq.sink("led", YQ_UINT8);

void loop() {
  yq.poll();
  while (led.available()) {
    analogWrite(9, led.read());
  }
}
```

From the app, `board.write("led", 128)` makes `led.read()` return `128`.

- `available()` says whether a value is waiting, and `read()` returns the next one. Several values can pile up between loops, so a `while` loop reads them all. For an LED, the last one wins.
- `read()` gives the raw number the app sent. If the sink has `.scale()` and `.offset()` set, `readValue()` returns the same value in real units (`raw * scale + offset`) as a float.
- If values arrive faster than you read them, the oldest are dropped. For several channels the values are interleaved, so read `channels` at a time.
- Sinks work whether or not the app has started the stream.

## Connecting

The library only needs a `Stream&`, so the link is whatever you hand it:

| Link | Boards | You pass | In the app |
|---|---|---|---|
| USB serial | all | `Serial` | `SerialTransport`. Opening the port resets an Uno and most ESP32 boards; the app retries for 5 s to cover the reboot. |
| Classic Bluetooth module (HC-05, HC-06) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `SerialTransport`, once the module is paired with the computer (Chrome 117 or later, on desktop). Don't pass USB `filters`, which hide it. See [ClassicBluetooth](examples/ClassicBluetooth/ClassicBluetooth.ino). Not tested on hardware. |
| Bluetooth Low Energy | ESP32 | `YQBleStream` from `<YQBle.h>` | `BluetoothTransport`, in Chrome or Edge. See [Esp32Ble](examples/Esp32Ble/Esp32Ble.ino). Not tested on hardware. |
| BLE serial module (HM-10, Bluefruit) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `BluetoothTransport`. A Bluefruit needs no options. An HM-10 needs `{ service: 0xffe0, rx: 0xffe1, tx: 0xffe1 }`. Not tested on hardware. |

On an ESP32, use USB or BLE. Its built-in classic Bluetooth is deprecated in the ESP32 Arduino core, and the S3 and C3 don't have it at all. The protocol would also run over Wi-Fi, but the app has no transport for that yet.

### Bluetooth Low Energy (ESP32)

`YQBleStream` uses the BLE library that ships with the ESP32 core. Each notification fills whatever MTU the link negotiated, which is up to the computer and starts at 20 bytes. A web page can't set the MTU, so there is nothing to configure. Frames may be split across notifications, and the app's transport reassembles them.

The chooser in the app lists every device on the Nordic UART Service, which other products use too, so the name you give `ble.begin()` is how you find your board. If notifications go missing when sending a lot of data, `ble.setNotifyGap(ms)` slows them down.

## Examples

In **File → Examples → YouQuantified**:

| Example | What it shows |
|---|---|
| [Sensor](examples/Sensor/Sensor.ino) | A potentiometer (steady stream) and a push button (categorical stream) over USB. |
| [Actuator](examples/Actuator/Actuator.ino) | The app dimming an LED through a sink. |
| [ClassicBluetooth](examples/ClassicBluetooth/ClassicBluetooth.ino) | The same potentiometer over an HC-05 module. |
| [Esp32Ble](examples/Esp32Ble/Esp32Ble.ino) | A sensor and an LED over Bluetooth Low Energy on an ESP32. |

## Reference

| | |
|---|---|
| `YQBoard(stream, id)` | `id` becomes the device ID in the app's stream IDs. Colons are replaced with `_`. |
| `.name()` `.firmware()` `.timeUnit()` | Optional board details. |
| `.begin()` | Call after `Serial.begin()`. Returns `false` if the board or a stream cannot fit in `YQ_MAX_FRAME`. |
| `.poll()` | Call every `loop()`. Cheap when idle. |
| `.streaming()` `.flush()` | See "More settings" above. |
| `.idle()` | Resets to waiting for the app. Call it when a link can tell you it dropped, such as `YQBleStream::connected()`. |
| `.dropped()` | Frames discarded for a bad CRC or framing, a useful wiring check. |

Strings are kept by pointer, not copied: pass literals, or `F("...")` on AVR to keep them in flash. Arrays for `labels()` and `categories()` must stay alive too, so make them global or `const`.

### Memory and speed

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
| `transport.stats.dropped` keeps climbing | Something else is writing to the port. Don't `Serial.print()` on a port the library is using; the text lands in the frames. One or two drops right after connecting are normal: that is the boot message. |
| Sink values go missing | Check `yq.dropped()`. An Uno's serial buffer holds 64 bytes, about 5 ms at 115200 baud, so a `delay()` in `loop()` loses incoming frames. |
| An example crashes on an ESP32 | Some pins are taken. GPIO6–11 are usually the flash chip, and GPIO34–39 are input only. |

## Status

This is an early release (0.1.0). It has been checked in desktop simulation against YouQuantified's receiver, and every example compiles for an Uno and for an ESP32, but it has not yet been run on physical boards. Bug reports are welcome.

## Under the hood

The library implements version 1 of the `yq-arduino` protocol: MessagePack messages, CRC-16 and COBS framing over a byte stream. The app's side is described in [yq-data's microcontrollers guide](https://github.com/mindhiveproject/yq-data/blob/main/docs/microcontrollers.md), and [`protocol/vectors.json`](protocol/vectors.json) pins the exact bytes. If you work on the library itself, see [test/README.md](test/README.md) for the tests.

## License

UNLICENSED. Copyright (c) 2026 MindHive; all rights reserved. See [LICENSE](LICENSE).
