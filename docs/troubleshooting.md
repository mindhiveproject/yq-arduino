# Troubleshooting

| What you see | What to check |
|---|---|
| `connect()` rejects: "did not describe itself" | The baud rate matches `Serial.begin()`. The sketch calls `yq.poll()`, with no long `delay()`. The Serial Monitor is closed, since only one program can hold the port. `yq.begin()` returned `true`. |
| `transport.stats.dropped` keeps climbing | Something else is writing to the port. Don't `Serial.print()` on a port the library is using; the text lands in the frames. One or two drops right after connecting are normal: that is the boot message. |
| Actuator values go missing | Check `yq.dropped()`. An Uno's serial buffer holds 64 bytes, about 5 ms at 115200 baud, so a `delay()` in `loop()` loses incoming frames. |
| A Bluetooth module doesn't show in the port picker | Pair it with the computer first. Don't pass USB `filters` to `SerialTransport.request()`, which hide Bluetooth ports. |
| Your ESP32 isn't in the Bluetooth chooser | The chooser lists every Nordic UART device, so look for the name you gave `ble.begin()`. |
| Notifications go missing over Bluetooth Low Energy | Raise `ble.setNotifyGap(ms)`. |
| An example crashes on an ESP32 | Some pins are taken. GPIO6–11 are usually the flash chip, and GPIO34–39 are input only. |
