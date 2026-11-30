// The Sensor example over a classic Bluetooth serial module (HC-05, HC-06).
//
// To the library a Bluetooth module is just another serial port. Pair the
// module with your computer first; the app then opens it with SerialTransport,
// like a USB port. Don't pass USB filters, which hide it. The app's baudRate does
// not set the link's speed: bluetooth.begin() below has to match the module.
//
// Wiring: module TXD -> pin 10, module RXD -> pin 11 through a voltage divider
// (the module's pins are 3.3 V), VCC -> 5V, GND -> GND.
//
// Most modules ship at 9600 baud, which carries about 900 bytes per second, so
// the stream here is slower than the USB one. Raise the module's rate with its
// AT commands if you need more; SoftwareSerial is unreliable above about 38400, so
// go faster only on a hardware port such as a Mega's Serial1.
#include <SoftwareSerial.h>
#include <YQ.h>

SoftwareSerial bluetooth(10, 11);  // RX, TX

YQBoard yq(bluetooth, "uno-bt");
YQSensor pot = yq.sensor("pot", YQ_UINT16).rate(10).scale(5.0f / 1023).unit("V");

uint32_t lastSample = 0;

void setup() {
  bluetooth.begin(9600);
  yq.begin();
}

void loop() {
  yq.poll();

  if (millis() - lastSample >= 100) {  // 10 Hz
    lastSample += 100;
    pot.push(analogRead(A0));
  }
}
