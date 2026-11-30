// Lets YouQuantified drive an LED. The app sends brightness values 0..255 to
// the "led" stream, from a slider or from the output of a processing pipeline.
//
// On an Uno, put an LED and a resistor between pin 9 and GND (pin 9 does PWM). On
// an ESP32 it drives the built-in LED on GPIO2, so there is nothing to wire.
//
// From the app:  board.write("led", 128);
#include <YQ.h>

#if defined(ESP32)
const uint8_t LED_PIN = 2;  // not 9: on most ESP32 modules that pin is the flash chip's
#else
const uint8_t LED_PIN = 9;
#endif

YQBoard yq(Serial, "led-1");
YQActuator led = yq.actuator("led", YQ_UINT8);

void setup() {
  pinMode(LED_PIN, OUTPUT);
  Serial.begin(115200);
  yq.begin();
}

void loop() {
  yq.poll();

  // Several values may have arrived since the last loop; the last one wins.
  while (led.available()) {
    analogWrite(LED_PIN, led.read());
  }
}
