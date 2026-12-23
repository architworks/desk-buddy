# Desk buddy: implementation plan

22 December 2026. This covers the server, the firmware, the messages between them, the Wi-Fi connection and hosting. What the buddy does, and why, is in [design.md](design.md).

## The plan in short

The board joins your Wi-Fi, and connects to your server each time you say "Hey Buddy". During the build the server runs on your Mac. Once the buddy works, the same server moves to free hosting on Vercel, or simply stays on your Mac. **Neither option costs anything to host.**

| Milestone | What you have at the end |
| --- | --- |
| 1. The whole server | You hold a spoken conversation with the buddy on your Mac, with every early ability working |
| 2. The whole firmware | The same conversation on the board, hands-free, plus timers, alarms and the stopwatch |
| 3. Hosting and updates | It works with your Mac off, and the firmware updates over Wi-Fi. This is version 1.0 |
| 4. Personal abilities | Memory, then calendar, then mail |

Milestones 1 to 3 are the complete package. Milestone 4 builds on it once you trust it.

**Two unknowns are tested first,** because either could change the plan:

1. **A real Gemini call** with a recording, tools and the fixed reply format together. So far this has run only against a stand-in.
2. **"Hey Buddy" on your board,** with your mic, voice and room, while the face is animating.

## How the parts connect

```mermaid
flowchart LR
  board["Buddy"] -- "home Wi-Fi" --> router["Your router"]
  router -- "while building: ws://" --> mac["Server on your Mac"]
  router -- "once hosted: wss:// (encrypted)" --> app["Server on Vercel"]
  mac --> file[("SQLite file")]
  app --> db[("Free Postgres")]
  mac --> apis["Gemini, voice, Tavily, Open-Meteo"]
  app --> apis
```

**The board always calls the server, never the other way round.** Your router blocks calls coming in from the internet but allows calls going out. So nothing on the router needs changing.

**The connection is open only during a conversation.** It opens at "Hey Buddy" and closes when the follow-up window ends. The board keeps your first words in memory while it connects, so nothing is lost. This is what makes free hosting possible, because free hosts limit how long a connection may stay open.

**Moving from the Mac to Vercel changes one setting on the board:** the server address.

## The messages between board and server

The full list is in [protocol/README.md](../protocol/README.md), because both sides are built against it. This is the outline. One WebSocket carries short JSON messages for control and binary messages for sound.

### Connecting

The board opens `/ws` with an `Authorization: Bearer <token>` header. A wrong token is refused before anything else happens. Both sides then send `hello`:

```json
{"type": "hello", "protocol": 1, "firmware": "0.2.0"}
```

The server's `hello` adds the current time and time zone. If the protocol numbers differ, the board shows an error and tries to update.

When a timer or alarm rings, the board connects by itself, sends the `event`, and gets back the spoken label. If it can't connect, it just rings.

### Board to server

| Message | Meaning |
| --- | --- |
| `listen.start` `{turn, reason}` | A question is starting. Reason is `wake` or `followup` |
| *(binary)* | Mic audio, 40 ms at a time |
| `listen.end` `{turn, reason}` | The question ended: `silence` or `too_long` |
| `cancel` `{turn}` | Drop this turn: you interrupted, or said nothing after the wake word |
| `command.result` `{id, ok, data}` | What happened when the board carried out a command |
| `event` `{kind, id}` | A timer or alarm rang, or was stopped |

### Server to board

| Message | Meaning |
| --- | --- |
| `status` `{turn, state}` | `thinking` or `using_tool`, for the face |
| `reply.start` `{turn, mood}` | Change the face now |
| `reply.text` `{turn, text}` | One sentence, for the screen |
| *(binary)* | Voice audio, 40 ms at a time |
| `reply.end` `{turn, listen}` | Finished. `listen` says whether to open the follow-up window |
| `command` `{id, name, args}` | For example `timer.set`, `alarm.set`, `stopwatch.start` |
| `confirm` `{turn, lines}` | Show a yes/no question (milestone 4) |
| `error` `{turn, code}` | `daily_limit`, `model_down`, `voice_down`, `not_understood` |

### Rules that prevent odd bugs

- **Every turn has a number.** Each binary message starts with four bytes: its kind, a spare byte and the turn number. If you interrupt, late audio from the old turn is recognised and thrown away.
- **The board numbers its own turns from 1 to 32767.** Turns the server starts, such as "your pasta is ready", use 32768 and up, so the two never clash.
- **The server confirms before it speaks.** For "set a ten minute timer", it waits up to two seconds for `command.result`. The buddy says "timer set" only if the board really set it.
- **The server stays at most ten seconds of audio ahead** of what has been played, so a long answer can't fill the board's memory.
- **During a conversation, each side checks the other every 15 seconds.** Three missed checks mean the connection is dead.
- **A long conversation reconnects between turns.** Vercel's free plan closes any connection after five minutes, so the board starts a fresh one after four. The recent chat is in the database, so the buddy doesn't lose the thread.

### Why uncompressed sound

Your voice takes 256 kbit/s and the reply 384 kbit/s, which home Wi-Fi and broadband handle easily. Compression (Opus) would cut that about tenfold, but adds work on the board and another thing to debug. It can be added as protocol version 2 if replies stutter.

## The server

```
server/
  app.py          web addresses: /ws, /chat (typing), /health
  config.py       reads .env and stops with a clear message if a setting is missing
  protocol.py     the messages above, as checked Python types
  session.py      one connected board: its turns, cancelling, follow-up
  brain.py        the agent (the only file that imports LangChain)
  voice.py        text to speech: Gemini or ElevenLabs
  memory.py       the last six turns and a summary of older ones, facts later
  storage.py      the database: SQLite on the Mac, Postgres when hosted
  spend.py        cost log and daily limit (exists; moves from a file to the database)
  tools/          clock.py, calculator.py, weather.py, search.py, timers.py
  scripts/fake_board.py   pretends to be the board, using your Mac's mic and speakers
  tests/
```

**What happens in one turn**

1. `session.py` collects the audio in memory. It is never written to disk by our code.
2. `spend.py` checks the daily limit. If it is used up, the board gets `daily_limit` and nothing is sent.
3. `brain.py` sends the recording, the running conversation, current time and tools to Gemini. It allows at most five calls.
4. The mood goes to the board as soon as it appears. Each finished sentence goes to `voice.py`.
5. Sentences are voiced one after another and sent in order.
6. `memory.py` saves the text of the turn, and drops the recording. LangChain folds older turns into a summary. Thirty quiet minutes clear it all.
7. `spend.py` logs the real token counts and cost.

**Cancelling must really cancel.** When you interrupt, the server stops the Gemini and voice calls still running. You may still pay for what they had already produced.

**The fake board matters most here.** It speaks the same messages as the real board, so the whole server can be finished and tested before any firmware exists. It can also replay saved recordings, which makes tests repeatable.

**Tests.** Everyday tests use stand-ins for Gemini, the voice and the web, so they are free. They cover every tool, every message, the daily limit, cancelling and wrong tokens. A small separate set makes real calls and runs only when asked.

**New settings in `.env`:** `TAVILY_API_KEY`, `ELEVENLABS_API_KEY` (optional), `BUDDY_TOKEN`, `HOME_LAT`, `HOME_LON`, `TIMEZONE`, `VOICE_PROVIDER`, and `DAILY_LIMIT_USD=0.25`.

## The firmware

The existing face code stays. New files sit beside it in `firmware/main/`:

| File | Job |
| --- | --- |
| `state.c` | Decides what the buddy is doing. The only file that changes state |
| `settings.c` | Wi-Fi details, server address, token and alarms, in permanent storage |
| `wifi.c`, `setup_page.c` | Joins Wi-Fi, reconnects, and runs first-time setup from your phone |
| `link.c` | The WebSocket: sends, receives and reconnects |
| `ears.c` | Mic, wake word and end of speech |
| `voice_out.c` | Queues and plays sound, including the clips stored on the board |
| `timers.c` | Timers, alarms, stopwatch and the clock |
| `text.c` | Draws words and numbers on the screen |
| `updater.c` | Updates over Wi-Fi (milestone 3) |

### One place decides the state

```mermaid
stateDiagram-v2
  [*] --> Setup: no Wi-Fi saved
  [*] --> Connecting
  Setup --> Connecting: details saved
  Connecting --> Waiting: connected
  Waiting --> Listening: "Hey Buddy"
  Listening --> Thinking: 1 s of silence
  Listening --> Waiting: nothing said for 5 s
  Thinking --> Speaking: first audio
  Speaking --> FollowUp: reply finished
  Speaking --> Listening: "Hey Buddy"
  FollowUp --> Listening: speech heard
  FollowUp --> Waiting: 10 s quiet
```

Two things can happen on top of any state. **Ringing** takes over the speaker until you say "Hey Buddy" or press BOOT. **Offline** shows on the face when the board can't reach the server, and timers and alarms keep running.

Other parts never change the state themselves. They put a note in one queue ("wake word heard", "connection lost"), and `state.c` handles the notes one at a time. This avoids two parts disagreeing about what the buddy is doing.

### Sharing the chip

The ESP32-S3 has two processor cores. The starting split is Wi-Fi, connection and sound playback on core 0, and the face and wake word on core 1. The face gives way when the wake word needs time, because a missed word is worse than a dropped frame.

Espressif's figures for its listening software with one mic are about 40% of one core, 21 KB of main memory and 558 KB of PSRAM.

**Main memory is the tight resource.** The picture buffer already takes 115 KB of it, and Wi-Fi needs a large share too. Audio queues, encryption and the wake word model therefore go in PSRAM. The firmware logs its lowest free memory so a slow leak shows up in testing.

### Sound details

- **After the wake word** the board keeps streaming without a gap, so "Hey Buddy what's the time" in one breath works.
- **In the follow-up window** nothing is sent until speech is detected. The board then includes the previous 0.3 seconds, so the first word isn't clipped.
- **Before playing,** about 0.3 seconds of audio is collected first, so a brief Wi-Fi hiccup isn't heard.
- **Clips stored on the board:** "I can't reach my server", "I've hit today's limit", "something went wrong", and the ring sound.

### Settings and storage

- Turn on PSRAM: `CONFIG_SPIRAM=y`, `CONFIG_SPIRAM_MODE_OCT=y`, `CONFIG_SPIRAM_SPEED_80M=y`, and let encryption use it with `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`.
- Turn on safe updates: `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`.
- Add libraries: `espressif/esp-sr` (wake word), `espressif/esp_websocket_client`, `espressif/mdns` (finds your Mac by name) and `espressif/cjson`. Pin exact versions once they build together on ESP-IDF 6.1.1.
- The "Hey Buddy" model is on `esp-sr`'s main branch. I haven't confirmed which published release includes it. If none does, the model files can be loaded separately.

The 16 MB of flash is divided once, now, because changing the layout later means reflashing over USB:

```
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x5000
otadata,  data, ota,     0xe000,   0x2000
phy_init, data, phy,     0x10000,  0x1000
ota_0,    app,  ota_0,   0x20000,  0x3f0000
ota_1,    app,  ota_1,   0x410000, 0x3f0000
model,    data, spiffs,  0x800000, 0x200000
assets,   data, spiffs,  0xa00000, 0x200000
```

There are two app slots so an update is written to the spare one. If the new version fails to start, the board goes back to the old one. `model` holds the wake word and `assets` holds the clips. About 4 MB stays free.

## Connecting the board to Wi-Fi and the server

**First-time setup, from your phone:**

1. With no Wi-Fi saved, the board creates its own network called `Buddy-Setup`. The screen shows a random password for it.
2. You join it on your phone and open the address on the screen.
3. The page asks for your home Wi-Fi, its password, the server address and the token.
4. The board saves them, restarts and connects. Nothing is typed into the code, so nothing can end up in the public repo.

Holding BOOT for five seconds opens this setup again, for a new router or server address.

**Things to know**

- **The board only sees 2.4 GHz Wi-Fi.** If your router has a separate 5 GHz name, use the other one.
- **While building,** the address is `ws://<your-mac-name>.local:8000/ws`. Using the Mac's name means it keeps working when its number on the network changes. macOS will ask once to allow incoming connections.
- **Once hosted,** it is `wss://<your-address>/ws`, which is encrypted. The firmware refuses unencrypted `ws://` for anything outside your home network, so the token can't leak by mistake.
- **If Wi-Fi drops,** the board retries after 1, 2, 4 and then up to 30 seconds.
- **The token and Wi-Fi password sit unencrypted on the board.** Someone who takes the board could read them. For a device at home I'd accept that. You can replace the token on the server at any time.

## Hosting

**There is no hosting bill.** Two free options run the same code:

| Option | Good | Not so good |
| --- | --- | --- |
| **Vercel, free plan** (recommended once the board works) | Works with your Mac off. Encryption and a web address are included, and there is no machine to look after | Five-minute limit per connection. Your chat text sits in an online database |
| **Your Mac** | Nothing to set up, and everything stays at home | The buddy can only talk while the Mac is awake and at home. Timers and alarms still ring |

**We build on the Mac either way,** so nothing is decided until milestone 3.

### Does the buddy fit in Vercel's free plan?

Vercel [supports WebSockets on every plan, including for FastAPI](https://vercel.com/docs/functions/websockets). These are the [free monthly limits](https://vercel.com/docs/plans/hobby) that matter:

| Limit | Free each month | What the buddy needs |
| --- | --- | --- |
| Memory time | 360 GB-hours | At 2 GB, that is 180 hours of open connection, or about 6 hours a day. Leaving it open all day would need 1,440 GB-hours, so it must close between conversations |
| Processor time | 4 hours | 50 exchanges a day leaves about 9.6 seconds for each. Waiting for Gemini doesn't count. Starting the server took about 2.5 seconds here |
| Connection length | [5 minutes](https://vercel.com/docs/functions/configuring-functions/duration) | Most conversations are shorter. Longer ones reconnect between turns |
| Data from the server | 10 GB | About 1 GB of sound at 50 exchanges a day |

If a limit is ever passed, Vercel pauses the feature for up to 30 days. It doesn't send a bill. The buddy would then use your Mac until the limit resets.

These numbers are calculated, not measured. The first step of milestone 3 tests them.

### How it is set up

- **Database:** Vercel doesn't keep files between runs, so memory and the cost log need a database. [Neon's free plan](https://neon.com/docs/introduction/free-plan) gives 1 GB, far more than this text needs. It sleeps after five quiet minutes, so the first request after that may be a little slower.
- **Location:** the free plan runs in one region, and we choose it. The server and database should sit close together and as near to home as both allow.
- **Secrets** go in Vercel's environment settings, never in the repo.
- **Deploying:** Vercel builds from the `prod` branch, so only tested code goes live. Going back to the previous version takes one click.
- **Backups:** a script on your Mac saves a copy of the database.

**A second spending guard:** the daily limit is our own code, so also set a spending cap or alert in Google's console in case that code has a bug.

**One trade-off for later:** once memory, calendar and mail arrive, their data and access keys would sit with Vercel and Neon. If you'd rather keep those at home, the server can move back to your Mac.

### Other free options I ruled out

- **Render** [sleeps after 15 quiet minutes and takes about a minute to wake](https://render.com/docs/free). That is too long to wait after "Hey Buddy".
- **Google Cloud's free machine** is [only in US regions](https://docs.cloud.google.com/free), and you would have to maintain it.
- **Oracle's free machine** is offered in Mumbai, but needs a card, is [reported to be hard to get there](https://hostethical.com/blog/free-vps-india), and can be taken back if it looks idle.

## The milestones in detail

### Milestone 1: the whole server

1. **Real Gemini check:** one recording, two tools and the reply format in a single call. Record the time and the cost.
2. Write the protocol document and `protocol.py`.
3. Rebuild `brain.py` on LangChain, with the clock, calculator, weather and search tools.
4. Add `voice.py` with both voices, recent chat, and the new costs in `spend.py`.
5. Add `/ws`, `session.py`, the timer tools and the fake board, which acts out timers too.
6. Write the tests, and run them automatically on GitHub for every push.

**Done when:**

- On your Mac, you ask by voice for the time in Tokyo, 18% of 1,499, tomorrow's weather and today's news. Each is right, and the log shows the right tool ran.
- "What about Sunday?" works after a weather question.
- Interrupting stops the reply.
- With the limit set to $0.01, the server soon refuses politely and sends nothing more.
- You have heard both voices and picked one.
- The time from the end of speech to the first sound is measured. The target is under 4 seconds, which is a guess until then.

### Milestone 2: the whole firmware

1. **Wake word check:** turn on PSRAM, add the new flash layout and run "Hey Buddy" with the face animating. Say it 20 times from normal desk distance, then leave ordinary talk or TV on for an hour.
   - Aim for at least 18 of 20 heard, no more than one false wake, and a face that still looks smooth.
   - If it misses, try "Jarvis" or "Hi ESP" before building further.
2. Settings, phone setup, Wi-Fi and the server connection.
3. Sound in and out, the clips, and the state machine.
4. Moods from the server, plus words and numbers on screen.
5. Timers, alarms, the stopwatch and ringing.
6. Failure handling: pull the plug on each part and check what the buddy does.

**Done when:**

- You hold a five-turn conversation without touching the board.
- An hour of background talk sends nothing, confirmed in the server's log. If a false wake happens, it is counted and reported, not ignored.
- "Hey Buddy" interrupts a reply at normal volume.
- A timer and an alarm both ring with the server switched off. The alarm survives a restart.
- After the router restarts, the buddy reconnects by itself.
- It runs for 24 hours without crashing or steadily losing memory.

### Milestone 3: hosting and updates

1. Put a tiny test server on Vercel and hold one real conversation through it. Measure the delay and the usage before moving anything else.
2. Create the free Postgres database, and run the storage tests against it.
3. Deploy the full server, and point the board at its address.
4. Add firmware updates over Wi-Fi. The board downloads each new version from the releases page of this public repo, which is free.
5. Release both parts as 1.0.0, following [VERSIONING.md](../VERSIONING.md).

**Done when:**

- The buddy works all day with your Mac off, and a week of normal use stays well inside the free limits.
- A connection with a wrong token is refused.
- Restoring a database backup onto a clean copy works.
- One firmware update installs over Wi-Fi, and a deliberately broken one rolls back by itself.

### Milestone 4: personal abilities

Memory of facts comes first, then reading the calendar, changing it, reading mail and finally sending it. Changes and sending wait for a spoken yes, using the approval step already tested. The safety rule in the design applies from the first calendar tool. This gets its own short plan once 1.0 has been in use.

## What could go wrong

| Risk | How we find out | What we do |
| --- | --- | --- |
| "Hey Buddy" is unreliable | First step of milestone 2 | Switch to another ready-made wake word |
| Gemini won't combine recording, tools and reply format | First step of milestone 1 | Split into two calls: one decides on tools, one writes the reply |
| Main memory runs out | Lowest free memory in the log | Smaller Wi-Fi buffers, then move the picture buffer to PSRAM and re-measure the face |
| The face slows down | Frames per second in the log | Lower its priority, then its frame rate while listening |
| The speaker drowns out the wake word | Interrupt test | Lower the volume, and move the mic away from the speaker. BOOT also stops a reply |
| Vercel is slow to wake after a quiet spell | First step of milestone 3 | The connection starts at "Hey Buddy", so it wakes while you speak. If it still feels slow, stay on the Mac |
| Replies feel slow | Timing log for every turn | Speak the first sentence sooner, or shorten the silence wait |

## Who does what

**I do:** all the code, tests, documents, builds and flashing, with the board plugged into your Mac. I also prepare the hosting files and commands.

**You do:**

- **Before milestone 1:** create a free Tavily account, and put that key and your Gemini key in `server/.env`. Check that the Gemini key belongs to the Google project with your credits. ElevenLabs is optional.
- **During milestone 2:** speak to the board for the wake word tests, and set up its Wi-Fi from your phone.
- **Before milestone 3:** choose Vercel or your Mac. For Vercel, sign in to a free account and add the free database.
- **After each milestone:** try it, and say whether to go on.

Work happens on `dev` in the Mac folder and is tested there first. It moves to `prod` only when a milestone passes. I'll explain the reasoning behind each part as it lands, so you can follow and change it.
