# Firmware

The program on the buddy: an animated face on a 240 x 240 ST7789 screen, with 17
moods and three special states (charging, busy and error). It plays a demo of
every mood until you press BOOT, and then each press moves to the next one.

| File in `main/` | What it does |
|---|---|
| `buddy.c` | The main loop: read the button, move the face, draw it |
| `face.c` | Springs, blinking, glancing and breathing |
| `moods.c` | The table of moods: shapes, colours and props |
| `shapes.c` | Outlines for the eyes and mouths |
| `props.c` | Hands, tears, glasses and the other extras |
| `draw.c` | Lines, circles and filled shapes |
| `screen.c` | The pins, and sending the picture to the screen |

## Build and flash

With ESP-IDF v6.1.1 activated, in this folder:

```
idf.py build
idf.py flash monitor
```

The start-up text includes `App version:`, which comes from `version.txt`.
Board settings are in `sdkconfig.defaults`. The 8 MB of PSRAM is not switched on
yet, because nothing needs it.
