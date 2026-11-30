// Streams a potentiometer and a push button to YouQuantified over USB serial.
//
// On an Uno or Nano, wire the pot's middle pin to A0 (ends to 5V and GND) and a
// button between pin 2 and GND. On an ESP32, use GPIO34 (ends to 3V3 and GND) and
// GPIO4. Upload, then connect from the app with an ArduinoReceiver at 115200
// baud. Close the Serial Monitor first: only one program can hold the port.
//
// Don't Serial.print() in a sketch that talks to the app over Serial. The text
// lands in the middle of the protocol's frames and they get dropped.
#include <YQ.h>

#if defined(ESP32)
const uint8_t POT_PIN = 34;     // an ADC1 pin, input only
const uint8_t BUTTON_PIN = 4;   // GPIO2 is the built-in LED, so it can't read a button
const float VOLTS_PER_COUNT = 3.3f / 4095;  // 12-bit ADC
#else
const uint8_t POT_PIN = A0;
const uint8_t BUTTON_PIN = 2;
const float VOLTS_PER_COUNT = 5.0f / 1023;  // 10-bit ADC
#endif

const char* const BUTTON_STATES[] = {"released", "pressed"};

YQBoard yq(Serial, "sensor-1");

// 50 readings a second. Raw readings are ADC counts; the app multiplies by the
// scale, so it sees volts.
YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(50).scale(VOLTS_PER_COUNT).unit("V");

// A button is a categorical stream: every change is sent once, with its time.
YQSensor button = yq.sensor("button", YQ_UINT8).modality("event_marker").categories(BUTTON_STATES, 2);

bool wasPressed = false;

void setup() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  Serial.begin(115200);
  yq.begin();
}

void loop() {
  yq.poll();  // answers the app; nothing is sent until it asks

  // True when the next of the 50 readings a second is due.
  if (pot.ready()) pot.push(analogRead(POT_PIN));

  const bool pressed = digitalRead(BUTTON_PIN) == LOW;
  if (pressed != wasPressed) {
    wasPressed = pressed;
    button.push(pressed);
  }
}
