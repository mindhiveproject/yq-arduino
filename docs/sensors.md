# Sensors

A **sensor** is a stream of values going from your board to the app. It doesn't have to be a physical sensor: a reading, a button, a battery level or a value your sketch computes are all sensors. A board can have several. Declare them all before calling `yq.begin()`.

## The basics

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

## Steady streams and events

How you set `.rate()` decides how the stream behaves:

- **With `.rate(hz)`**, the stream is steady, like a potentiometer or an accelerometer. You promise to push `hz` samples per second, and the library groups them into frames of about 50 ms to save bandwidth. The app places the samples evenly in time from the first one, so your loop really has to sample at that rate. The [Sensor](../examples/Sensor/Sensor.ino) example uses a timer for this rather than `delay()`.
- **Without `.rate()`**, the stream is a series of events. Every `push` is sent immediately with its own timestamp. Use it for buttons, or for slow readings you take whenever you like, such as a temperature once per second.

## A button, or anything with named states

A **categorical** stream has a few named values instead of numbers. The app shows the names:

```cpp
const char* const STATES[] = {"released", "pressed"};
YQSensor button = yq.sensor("button", YQ_UINT8).categories(STATES, 2);

// in loop(), only when it changes:
button.push(pressed);                  // 0 = released, 1 = pressed
```

A categorical stream is always one event channel, whatever `rate()` or `channels()` say.

## More settings

| Setting | What it does |
|---|---|
| `.chunk(n)` | Samples per frame on a steady stream. Larger saves the 14 bytes of overhead each frame costs; smaller lowers latency. |
| `.modality("accelerometer")` | Tells the app what kind of signal this is. Optional, and mostly useful for physiological sensors: `"eeg"`, `"ecg"`, `"emg"`, `"ppg"`, `"eda"`, `"respiration"`, `"gaze"`. Also `"accelerometer"`, `"gyroscope"`, `"magnetometer"`, `"temperature"` and `"event_marker"`. Anything else is treated as unknown. |
| `pushValue(float)` | Pushes a value in real units (volts, g) and applies the inverse of `scale`/`offset` for you. Handy, but it does floating-point math on the board. |
| `yq.flush()` | Sends whatever is waiting in the buffers right now. |
| `yq.streaming()` | `true` once the app has asked for data. `push()` returns `false` and discards the value before then. |
| `yq.timeUnit(YQ_US)` | Timestamp in microseconds instead of milliseconds. They come from the board's own clock, and the app handles rollover. |

To receive data instead, see [Actuators](actuators.md).
