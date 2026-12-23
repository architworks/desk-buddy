# big_screen_test

Tests the 3.5" Waveshare screen (ST7796S) and its touch sensor (FT6336U).

| Screen | Board | What it does |
|---|---|---|
| VCC | 3V3 | Power |
| GND | GND | The shared zero that every signal is measured against |
| SCLK | 21 | SPI clock: one tick for each bit |
| MOSI | 47 | SPI data: the pixels |
| LCD_CS | 41 | "This is for the screen" |
| LCD_DC | 40 | Command or pixels? |
| LCD_RST | 39 | Restarts the screen |
| LCD_BL | 42 | Backlight |
| TP_SDA | 17 | I2C data: where the finger is |
| TP_SCL | 18 | I2C clock |
| TP_INT | 8 | "A finger just landed" |
| TP_RST | 9 | Restarts the touch chip |
| 3V3, MISO, SD_CS | not connected | 3V3 is a second power pin; the other two are for the memory card slot |

If VCC and GND go to a breadboard rail, check that the rail itself is fed: one
jumper from a 3V3 pin to its + side, and one from a GND pin to its - side. With no
GND the screen stays dark, even when all of its own wires are right.

Reset moves from 45 to 39. As it powers up, the ESP32-S3 can use pin 45 to choose
the voltage for its flash memory. Some boards have that choice fixed at the
factory, and we haven't checked ours. If it isn't fixed, a screen that holds the
wire high at the wrong moment could stop the board from starting. Pin 39 has no
such job.

## Flashing

This test temporarily replaces Buddy's program. It uses the same flash layout as
Buddy (`partitions.csv`), so the saved Wi-Fi details, alarms and wake word model
stay where they are. Never run `erase-flash`, which would wipe them. To bring
Buddy back, flash `desk-buddy/firmware` again.
