// Streams an analog pin over Bluetooth Low Energy and lets the app switch the
// built-in LED. ESP32 only.
//
// The board shows up as "YQ ESP32", on the Nordic UART Service. yq-data's
// BluetoothTransport does not exist yet (phase 5 of the spec), so ArduinoReceiver
// cannot reach this sketch until it does. Over USB, use the Sensor example.
#include <YQ.h>
#include <YQBle.h>

const uint8_t SENSOR_PIN = 34;  // an ADC1 pin, input only
const uint8_t LED_PIN = 2;      // the built-in LED on most dev boards
const uint16_t SAMPLE_PERIOD_MS = 10;  // 100 Hz

YQBleStream ble;
YQBoard yq(ble, "esp32-1");

// 12-bit ADC reading 0..3.3 V.
YQSource sensor = yq.source("sensor", YQ_UINT16).rate(100).scale(3.3f / 4095).unit("V");
YQSink led = yq.sink("led", YQ_UINT8);

uint32_t lastSample = 0;

void setup() {
  pinMode(LED_PIN, OUTPUT);
  ble.begin("YQ ESP32");
  yq.begin();
}

void loop() {
  if (!ble.connected()) {
    yq.idle();  // BLE tells us when the app goes away; the app starts over with hello
    return;
  }
  yq.poll();

  if (millis() - lastSample >= SAMPLE_PERIOD_MS) {
    lastSample += SAMPLE_PERIOD_MS;
    sensor.push(analogRead(SENSOR_PIN));
  }

  while (led.available()) {
    digitalWrite(LED_PIN, led.read() > 0);
  }
}
