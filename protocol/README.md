# Protocol

The messages the buddy and the server send each other, version 1. When a message
changes, change this folder, `firmware/` and `server/` in the same commit. If an
old board could misunderstand the change, raise the version number too.

The board opens a WebSocket to `/ws` when you say "Hey Buddy", and closes it when
the conversation is over. Text messages are JSON with a `type`. Binary messages
are sound.

## Connecting

The board sends the header `Authorization: Bearer <token>`. A wrong token is
refused before the connection opens. The board then sends `hello` within five
seconds:

```json
{"type": "hello", "protocol": 1, "firmware": "0.2.0", "screens": ["weather", "timers", "home"]}
```

`screens` are the pages the board can open when you ask Buddy to. Without it, Buddy can't open any.

The server answers:

```json
{"type": "hello", "protocol": 1, "server": "0.1.0", "time": 1798000000, "timezone": "Asia/Kolkata", "clock_rule": "IST-5:30"}
```

`time` is in seconds since 1970. `clock_rule` is the time zone in the short form that C understands, including when the clocks change. It may be empty. If the versions differ, the server also sends
the error `wrong_protocol` and closes the connection.

## Weather for the screen

This one is a plain request, not part of a conversation. The board asks for it by itself, about every 15 minutes, with
the same `Authorization` header: `GET /weather`. No model is involved, so it costs nothing.

```json
{"updated": 1798000000,
 "now": {"temp": 21, "feels": 20, "humidity": 48, "wind": 9, "sky": "clear", "words": "mostly clear", "daylight": true},
 "hours": [{"time": 1797996600, "temp": 20, "rain": 10, "sky": "partly_cloudy", "daylight": false}],
 "days": [{"date": "2026-12-23", "high": 24, "low": 12, "rain": 10, "sky": "rain", "sunrise": 1797990000, "sunset": 1798028000}]}
```

There are 14 `hours`, and `hours[0]` is the hour we're in, so its `time` is in the past. There are 5 `days`, and
`days[0]` is today. Temperatures are in °C, wind in km/h, and `rain` is the chance of rain or snow in percent. `updated`,
`time`, `sunrise` and `sunset` are in seconds since 1970. A number can be `null` if it isn't known.

`sky` is one of `clear`, `partly_cloudy`, `cloudy`, `fog`, `drizzle`, `rain`, `snow` and `storm`. `words` says it more
exactly.

The server asks for new weather at most every 10 minutes. If it can't get any, it sends the last weather again, so look at
`updated` before showing it as current. Status 503 means it hasn't had any weather since it started, 404 that the home
location isn't set, and 401 a wrong token.

The board also sets its clock by the `Date` header of the answer, until the internet's time servers reply.

## Turns

A turn is one question and its answer. The board numbers its turns from 1 to
32767. The server uses 32768 and up for anything it says unasked. **Throw away
anything that belongs to an old turn.** That is what makes interrupting clean.

## Sound

A four-byte header, then up to 40 ms of 16-bit little-endian samples, one channel.

| Byte | Meaning |
|---|---|
| 0 | 1 = from the mic (16 kHz), 2 = for the speaker (24 kHz) |
| 1 | Spare, always 0 |
| 2-3 | The turn number, low byte first |

The server stays at most ten seconds of sound ahead of what has been played.

## Board to server

| Message | Meaning |
|---|---|
| `listen.start` `{turn, reason}` | A question starts. `reason` is `wake` or `followup`. Stops any answer in progress |
| `listen.end` `{turn, reason}` | It ended. `reason` is `silence` or `too_long` (15 s) |
| `cancel` `{turn}` | Forget this turn |
| `command.result` `{id, ok, data}` | What happened to a command. Send it within two seconds |
| `event` `{kind, id, label}` | `timer.rang`, `alarm.rang` or `stopped`. The server speaks the label |

## Server to board

| Message | Meaning |
|---|---|
| `status` `{turn, state}` | `thinking` or `using_tool` |
| `reply.start` `{turn, mood}` | Show this face. Comes again if the mood changes during the answer. The names match `firmware/main/moods.c` |
| `reply.words` `{turn, text}` | The next few words, as they come, often a piece of a sentence. Joined exactly as they are, they are the whole answer |
| `reply.text` `{turn, text}` | The same words again, one whole sentence at a time, for boards that don't know `reply.words`. Can come late |
| `weather` `{turn, day, city, sky, daylight, temp, high, low, rain}` | Buddy looked this up for his answer, so the screen can show it. See below |
| `reply.end` `{turn, listen}` | Done. If `listen` is true, listen for a follow-up. Otherwise wait for "Hey Buddy", such as after "go to sleep" |
| `command` `{id, name, args}` | Do something: see below |
| `error` `{turn, code}` | The turn is over, except after `voice_down`, where the words still come |

`weather` comes after `using_tool`, before the answer's own `reply.start`. `day` is what to show, such as `Today`,
`Tomorrow`, `Sunday` or `2 January`. `city` is empty at home. `temp` is the temperature right now, so it is `null` unless
the day is today. The rest is as in `/weather`. If Buddy looks up two days or two cities, it comes twice. A board that
doesn't know this message ignores it.

Error codes: `daily_limit`, `model_down`, `voice_down`, `not_understood`,
`wrong_protocol`.

## Commands

| Name | Args | `data` in the result |
|---|---|---|
| `timer.set` | `seconds`, `label` | The new timer |
| `alarm.set` | `hour`, `minute`, `label`, and either `repeat` (such as `["mon", "fri"]`) or `date` (`YYYY-MM-DD`) | The new alarm |
| `timers.list` | none | A list of timers and alarms |
| `timers.cancel` | `id` | none |
| `volume` | `to` (0 to 100), or `by` (such as -20). Neither: only read it | `volume` |
| `screen.show` | `page`: `weather`, `timers` or `home` | none |
| `stopwatch.start`, `.stop`, `.reset`, `.read` | none | `seconds`, `running` |

`screen.show` opens a page once Buddy has finished talking, and the board closes it again by itself after a while.
`home` closes it at once.

A timer or alarm is described as `{id, kind, label, rings_at, seconds_left}`. An alarm that is switched off also has
`"on": false`.
