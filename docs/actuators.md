# Actuators

An **actuator** is a stream of values the app sends to your board. Use one to control an LED, a motor, a buzzer, or anything else the app should drive. Declare actuators before calling `yq.begin()`, alongside any [sensors](sensors.md).

```cpp
YQActuator led = yq.actuator("led", YQ_UINT8);

void loop() {
  yq.poll();
  while (led.available()) {
    analogWrite(9, led.read());
  }
}
```

From the app, `board.write("led", 128)` makes `led.read()` return `128`. An actuator takes the same number types, `.scale()`, `.offset()` and `.channels()` as a sensor.

- `available()` says whether a value is waiting, and `read()` returns the next one. Several values can pile up between loops, so a `while` loop reads them all. For an LED, the last one wins.
- `read()` gives the raw number the app sent. If the actuator has `.scale()` and `.offset()` set, `readValue()` returns the same value in real units (`raw * scale + offset`) as a float.
- If values arrive faster than you read them, the oldest are dropped. For several channels the values are interleaved, so read `channels` at a time.
- Actuators work whether or not the app has started the stream.
- The app lists them as `board.sinks`, its own name for what a board receives, and clamps what it writes to the actuator's range.
