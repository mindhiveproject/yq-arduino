# Reference

## YQBoard

| | |
|---|---|
| `YQBoard(stream, id)` | `id` becomes the device ID in the app's stream IDs. Colons are replaced with `_`. |
| `.name()` `.firmware()` `.timeUnit()` | Optional board details. |
| `.sensor(name, format)` | Declares a stream the board sends to the app. See [Sensors](sensors.md). |
| `.actuator(name, format)` | Declares a stream the board receives from the app. See [Actuators](actuators.md). |
| `.begin()` | Call after `Serial.begin()`. Returns `false` if the board or a stream cannot fit in `YQ_MAX_FRAME`. |
| `.poll()` | Call every `loop()`. Cheap when idle. |
| `.streaming()` | `true` once the app has asked for data. |
| `.flush()` | Sends whatever is waiting in the buffers right now. |
| `.idle()` | Resets to waiting for the app. Call it when a link can tell you it dropped, such as `YQBleStream::connected()`. |
| `.dropped()` | Frames discarded for a bad CRC or framing, a useful wiring check. |

Strings are kept by pointer, not copied: pass literals, or `F("...")` on AVR to keep them in flash. Arrays for `labels()` and `categories()` must stay alive too, so make them global or `const`.

## Number types

| Type | Range |
|---|---|
| `YQ_UINT8` | 0 to 255 |
| `YQ_INT8` | −128 to 127 |
| `YQ_UINT16` | 0 to 65535 |
| `YQ_INT16` | −32768 to 32767 |

## Memory and speed

Define these with `-D` build flags, or in PlatformIO's `build_flags`, to trade RAM for throughput:

| Macro | Uno / AVR | Others | |
|---|---|---|---|
| `YQ_MAX_FRAME` | 64 | 254 | Largest frame sent or accepted. 64–254. |
| `YQ_MAX_STREAMS` | 4 | 8 | Sensors plus actuators. |
| `YQ_STREAM_BUFFER` | 32 | 240 | Bytes per stream, so the biggest chunk or actuator queue. |

On an Uno with the defaults the library uses about 500 bytes of RAM (plus any strings you pass as plain literals) and 5–6 KB of flash. At 115200 baud an Uno carries roughly 11 kB/s; eight channels at 250 Hz is 4 kB/s.

On an ESP32, `YQBleStream` also takes `YQ_BLE_MTU` (the largest ATT MTU to accept, 247 by default) and `YQ_BLE_RX_BUFFER` (bytes buffered from the app, 512 by default).
