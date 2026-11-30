# yq-arduino

Stream sensor data from an Arduino, an ESP32, or any board with an Arduino `Stream` into [YouQuantified](https://github.com/mindhiveproject/yq-data), and send data back to drive LEDs, motors and the like.

`yq-arduino` is the board's half of a link to `yq-data`: you declare what your board measures, push readings, and the app discovers the streams on its own, with names, units and rates. Nothing to configure on the app side. It allocates no memory, so it fits an Uno.

Install from **Sketch → Include Library → Add .ZIP Library** with a ZIP of this repository (or clone it into your Arduino `libraries` folder). PlatformIO: `lib_deps = https://github.com/mindhiveproject/yq-arduino`.

## Quick start

On the board, this streams a potentiometer:

```cpp
#include <YQ.h>

YQBoard yq(Serial, "uno-1");
YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(50);

void setup() {
  Serial.begin(115200);
  yq.begin();
}

void loop() {
  yq.poll();                                    // answers the app
  if (pot.ready()) pot.push(analogRead(A0));    // 50 times a second, once the app asks
}
```

In the app, in a Chromium browser on HTTPS or localhost, from a click handler:

```ts
import { ArduinoReceiver, SerialTransport } from "@mindhive_science/yq-data";

const transport = await SerialTransport.request({ baudRate: 115200 }); // shows the port picker
const board = new ArduinoReceiver(transport);
await board.connect(); // the board announces its streams
board.startStream();
board.data.subscribe((packet) => console.log(packet.streamID, packet.data));
```

What the sketch does:

1. `YQBoard` wraps a serial port and names your board (`"uno-1"`), which the app shows.
2. `yq.sensor(...)` declares a stream of numbers the board reports to the app: its name, number type and rate.
3. `yq.begin()` goes in `setup()`, after `Serial.begin()`. `yq.poll()` goes in `loop()` and must run often, so keep long `delay()` calls out of it.
4. `pot.ready()` is `true` when the next reading is due: the app has asked for data, and it is time for the next of the 50 readings a second. `pot.push(...)` hands the library that reading. The library keeps the timing, so the loop needs no `delay()`.

A **sensor** reports values from the board to the app: a reading, a button, a battery level. An **actuator** takes values the app sends to the board: an LED, a motor, a buzzer. Both are declared before `yq.begin()`.

## Sensors

Start with the least you need and add settings as you want them:

```cpp
// Just numbers. The app sees the raw ADC counts.
YQSensor light = yq.sensor("light", YQ_UINT16);

// A steady 50 readings per second, shown in volts.
YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(50).scale(5.0f / 1023).unit("V");

// Three values at a time (x, y, z), shown in g with axis names.
const char* const AXES[] = {"x", "y", "z"};
YQSensor accel = yq.sensor("accel", YQ_INT16).rate(100).channels(3)
                   .scale(0.001f).unit("g").labels(AXES, 3);

// A button: a few named values instead of numbers.
const char* const STATES[] = {"released", "pressed"};
YQSensor button = yq.sensor("button", YQ_UINT8).categories(STATES, 2);
```

A stream **with** `.rate(hz)` is steady, like a potentiometer or an accelerometer, and the library keeps it at that rate. A stream **without** one is a series of events, like a button. See [Sensors](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/sensors.md) for number types, scale and offset, channels, modalities and the rest of the settings.

## Actuators

An actuator is how the app drives your board: an LED, a motor, a buzzer.

```cpp
YQActuator led = yq.actuator("led", YQ_UINT8);

void loop() {
  yq.poll();
  while (led.available()) analogWrite(9, led.read());
}
```

From the app, `board.write("led", 128)` makes `led.read()` return `128`. See [Actuators](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/actuators.md).

## Connecting

The library only needs a `Stream&`, so the link is whatever you hand it:

| Link | Boards | You pass | In the app |
|---|---|---|---|
| USB serial | all | `Serial` | `SerialTransport` |
| Classic Bluetooth module (HC-05, HC-06) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `SerialTransport`, once the module is paired with the computer |
| Bluetooth Low Energy | ESP32 | `YQBleStream` from `<YQBle.h>` | `BluetoothTransport` |
| BLE serial module (HM-10, Bluefruit) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `BluetoothTransport` |

On an ESP32, use USB or BLE. See [Connecting](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/connecting.md) for pairing, the options each link needs, and Bluetooth Low Energy on the ESP32.

## Examples

In **File → Examples → YouQuantified**:

| Example | What it shows |
|---|---|
| [Sensor](examples/Sensor/Sensor.ino) | A potentiometer (steady stream) and a push button (categorical stream) over USB. |
| [Actuator](examples/Actuator/Actuator.ino) | The app dimming an LED through an actuator. |
| [ClassicBluetooth](examples/ClassicBluetooth/ClassicBluetooth.ino) | The same potentiometer over an HC-05 module. |
| [Esp32Ble](examples/Esp32Ble/Esp32Ble.ino) | A sensor and an LED over Bluetooth Low Energy on an ESP32. |

## More documentation

- [Sensors](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/sensors.md): sending data to the app
- [Actuators](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/actuators.md): receiving data from the app
- [Connecting](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/connecting.md): USB, Bluetooth and Bluetooth Low Energy
- [Reference](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/reference.md): every call, plus memory and speed
- [Troubleshooting](https://github.com/mindhiveproject/yq-arduino/blob/main/docs/troubleshooting.md)
- [yq-data's microcontrollers guide](https://github.com/mindhiveproject/yq-data/blob/main/docs/microcontrollers.md): the app's side

## Requirements

- **Boards:** an Uno or any other AVR board, or an ESP32. Anything else with an Arduino core should work, since the library depends only on `Stream`.
- **Browser:** Chrome, Edge or Opera, on HTTPS or `localhost`. Web Serial and Web Bluetooth are not in Safari or Firefox.
- **App:** [`@mindhive_science/yq-data`](https://github.com/mindhiveproject/yq-data), which also needs `@msgpack/msgpack` for `ArduinoReceiver`.

## Status

This is an early release (0.1.0). It has been checked in desktop simulation against YouQuantified's receiver, and every example compiles for an Uno and for an ESP32, but it has not yet been run on physical boards. Bug reports are welcome.

## Development

[test/README.md](test/README.md) covers the tests, which need no board.

## License

UNLICENSED. Copyright (c) 2026 MindHive; all rights reserved. See [LICENSE](LICENSE).
