# Tests

For people working on the library. Users of the library don't need any of this.

```
pip install msgpack
python3 -m unittest discover -s test -v
```

This compiles the library for the desktop against a mock Arduino core and drives it with commands, once with ESP32-sized buffers and once with the Uno's. No board is needed. It checks:

- every byte against `protocol/vectors.json`, and that the copy matches yq-data's;
- everything else against [an independent encoder](reference.py) that uses the `msgpack` package;
- `YQBleStream`, compiled against mocks of both BLE APIs the ESP32 core has had, [3.x](mock/ble3/) and [4.x](mock/ble4/), and driven through [`ble_harness.cpp`](ble_harness.cpp), with every test run on each;
- the library against yq-data's real `ArduinoReceiver`, `SerialTransport` and `BluetoothTransport`, in [`app_e2e.ts`](app_e2e.ts), with only the serial port and the radio replaced.

The yq-data checks look for a checkout next to this repository, or at `$YQ_DATA`, with `npm install` run. Without one they are skipped. CI does the same on every push.

[`protocol/vectors.json`](../protocol/vectors.json) is a copy of yq-data's test vectors, which both implementations are held to. yq-data owns them; to update, copy the file over and run the tests. Do not edit it here.
