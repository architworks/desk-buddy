# Firmware

The program on the buddy: an ESP32-S3 with a microphone, a speaker and a
480 x 320 touch screen.

- It listens for "Hey Buddy", sends your question to the server, and plays the
  answer. The face shows what it is doing.
- No sound leaves the board until you say "Hey Buddy" or press BOOT. After an
  answer it may listen for a follow-up for up to 10 seconds, without the wake word.
- Timers and alarms run on the board, so they ring even when the server is off.
- "Hey Buddy" or BOOT stops the ringing. Either also interrupts an answer: BOOT
  only stops it, and "Hey Buddy" listens for a new question.

The messages to and from the server are described in `../protocol/README.md`.

| File in `main/` | What it does |
|---|---|
| `buddy.c` | Starts everything, reads the button and keeps the screen moving |
| `state.c` | Decides what to do next: wait, listen, think, speak or ring |
| `ears.c` | The microphone, the wake word, and noticing when you stop talking |
| `speaker.c` | Plays the answers and the ringing |
| `link.c` | The connection to the server |
| `wifi.c` | Joins the Wi-Fi, and joins again if it drops |
| `timers.c` | Timers, alarms and the stopwatch |
| `weather.c` | Gets the weather from the server every 15 minutes |
| `ui.c`, `icons.c` | The screens: what goes where, and how one turns into the next |
| `sky.c` | The sky at sunrise, at sunset, at night and in the rain |
| `acts.c` | What he does on his own: reading, music, a cookie, chai, a ball, a nap |
| `settings.c` | What the board remembers when it is off |
| `setup_page.c`, `setup.html` | The page for entering your Wi-Fi with a phone |
| `text.c`, `font.c` | Words on the screen. `tools/make_font.py` makes `font.c` |
| `face.c`, `moods.c`, `shapes.c`, `props.c` | The face, its moods and its extras |
| `draw.c`, `screen.c` | Lines and shapes at any size, and sending what changed to the screen |
| `touch.c`, `controls.c` | Taps, holds and swipes, and the page with volume, brightness and the microphone |

## Build and flash

With ESP-IDF v6.1.1 activated, in this folder:

```
idf.py build
idf.py -b 230400 flash monitor
```

If you have a `sdkconfig` from an older version, delete it first. Otherwise the
new settings in `sdkconfig.defaults` are ignored. The start-up text includes
`App version:`, which comes from `version.txt`.

## First-time setup

1. A board without Wi-Fi details makes its own network, `Buddy-Setup`. The
   password is on its screen. Join it with your phone.
2. Open `http://192.168.4.1`, and enter your Wi-Fi, the server's address and the
   token (`BUDDY_TOKEN` in `server/.env`).

The board then restarts and joins your Wi-Fi. It needs a 2.4 GHz network. To
change the details later, hold BOOT for five seconds and the setup network
comes back.

Or do it over USB, which is also the only way to change the volume for now. Put
`name=...` and `password=...` on two lines in a file outside this repo, then:

```
python tools/settings_over_usb.py --wifi ~/buddy-wifi.txt --port /dev/cu.usbserial-XXXX --volume 60
```

This replaces everything saved on the board, including alarms.

The Wi-Fi password and the token are stored on the board unencrypted, so anyone
holding it could read them.

## What fingers do

| On | Do | What happens |
|---|---|---|
| Home | Tap his face | He listens. Tap again to stop him |
| Home | Rub his face | He likes it |
| Home | Swipe left, or tap the weather | The weather page |
| Home | Swipe right, or tap the alarm or timer | Timers, alarms and the stopwatch |
| Home | Swipe down | Volume, brightness, microphone and words only. Swipe up to close |
| A page | Tap his small face | Back home |
| Ringing | Tap | Stop, or ring again in five minutes |

Without the touch wires, everything else still works.

## Looking at every screen

A build with `CONFIG_BUDDY_TOUR=y` shows every screen for 12 seconds in turn, such
as sunset and rain, and logs how fast each one is drawn.

## Testing without talking

A build with `CONFIG_BUDDY_TEST_MIC=y` ignores the microphone and plays a
recording to itself, over and over. Turn it on in `idf.py menuconfig`, under
Buddy, then put a recording on the board:

```
python tools/test_recording.py --port /dev/cu.usbserial-XXXX 12 hey.wav 0.4 question.wav 30
```

The numbers are seconds of silence. Start with 12, so that the Wi-Fi has time to
connect. Each question costs a little, because the server really answers it, so
turn the option off and flash again when you have finished.
