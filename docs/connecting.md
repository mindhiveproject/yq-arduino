# Connecting

The library only needs a `Stream&`, so the link is whatever you hand it:

| Link | Boards | You pass | In the app |
|---|---|---|---|
| USB serial | all | `Serial` | `SerialTransport`. Opening the port resets an Uno and most ESP32 boards; the app retries for 5 s to cover the reboot. |
| Classic Bluetooth module (HC-05, HC-06) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `SerialTransport`, once the module is paired with the computer (Chrome 117 or later, on desktop). Don't pass USB `filters`, which hide it. See [ClassicBluetooth](../examples/ClassicBluetooth/ClassicBluetooth.ino). Not tested on hardware. |
| Bluetooth Low Energy | ESP32 | `YQBleStream` from `<YQBle.h>` | `BluetoothTransport`, in Chrome or Edge. See [Esp32Ble](../examples/Esp32Ble/Esp32Ble.ino). Not tested on hardware. |
| BLE serial module (HM-10, Bluefruit) | Uno, Nano, Mega, … | `SoftwareSerial` or `Serial1` | `BluetoothTransport`. A Bluefruit needs no options. An HM-10 needs `{ service: 0xffe0, rx: 0xffe1, tx: 0xffe1 }`. Not tested on hardware. |

On an ESP32, use USB or BLE. Its built-in classic Bluetooth is deprecated in the ESP32 Arduino core, and the S3 and C3 don't have it at all. The protocol would also run over Wi-Fi, but the app has no transport for that yet.

## USB serial

```cpp
YQBoard yq(Serial, "uno-1");

void setup() {
  Serial.begin(115200);   // the app's `baudRate` must match
  yq.begin();
}
```

```ts
const transport = await SerialTransport.request({ baudRate: 115200 });
```

Don't `Serial.print()` on a port the library is using, and close the Serial Monitor first: only one program can hold the port.

## Classic Bluetooth modules

Pair the module with your computer first, then use it as a serial port. Hand the library the module's serial port instead of `Serial`:

```cpp
#include <SoftwareSerial.h>

SoftwareSerial bluetooth(10, 11);  // RX, TX
YQBoard yq(bluetooth, "uno-bt");

void setup() {
  bluetooth.begin(9600);  // has to match the module's speed
  yq.begin();
}
```

In the app it is the same `SerialTransport.request()` as USB, and the module shows up in the port picker. The app's `baudRate` doesn't set the link's speed. Most modules ship at 9600 baud, about 900 bytes per second, so streams are slower than over USB. `SoftwareSerial` is unreliable above about 38400; go faster only on a hardware port such as a Mega's `Serial1`. The full wiring is in the [ClassicBluetooth](../examples/ClassicBluetooth/ClassicBluetooth.ino) example.

## Bluetooth Low Energy (ESP32)

```cpp
#include <YQ.h>
#include <YQBle.h>

YQBleStream ble;
YQBoard yq(ble, "esp32-1");

void setup() {
  ble.begin("YQ ESP32");   // the name the app's chooser shows
  yq.begin();
}

void loop() {
  if (!ble.connected()) { yq.idle(); return; }
  yq.poll();
}
```

```ts
const transport = await BluetoothTransport.request(); // from a click handler
```

`YQBleStream` uses the BLE library that ships with the ESP32 core, version 3.x or 4.x. (4.0 replaced that library's API; the class works the same on both.) Each notification fills whatever MTU the link negotiated, which is up to the computer and starts at 20 bytes. A web page can't set the MTU, so there is nothing to configure. Frames may be split across notifications, and the app's transport reassembles them.

The chooser in the app lists every device on the Nordic UART Service, which other products use too, so the name you give `ble.begin()` is how you find your board. To narrow the list, pass `{ filters: [{ namePrefix: "YQ" }] }` to `request()`.

If notifications go missing when sending a lot of data, `ble.setNotifyGap(ms)` slows them down. Unlike USB, connecting over Bluetooth Low Energy does not reset the board, so call `yq.idle()` when `ble.connected()` is false. The app starts over with its `hello`.

## BLE serial modules

An HM-10 or Bluefruit is wired like a classic module (`SoftwareSerial` or `Serial1`), but reached from the app with `BluetoothTransport`. A Bluefruit uses the Nordic UART Service and needs no options. An HM-10 needs its own UUIDs:

```ts
const transport = await BluetoothTransport.request({ service: 0xffe0, rx: 0xffe1, tx: 0xffe1 });
```
