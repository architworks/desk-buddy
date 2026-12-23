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
{"type": "hello", "protocol": 1, "firmware": "0.2.0"}
```

The server answers:

```json
{"type": "hello", "protocol": 1, "server": "0.1.0", "time": 1798000000, "timezone": "Asia/Kolkata", "clock_rule": "IST-5:30"}
```

`time` is in seconds since 1970. `clock_rule` is the time zone in the short form that C understands, including when the clocks change. It may be empty. If the versions differ, the server also sends
the error `wrong_protocol` and closes the connection.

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
| `reply.text` `{turn, text}` | One sentence. Its sound follows, and may be joined to the next sentence's |
| `reply.end` `{turn, listen}` | Done. If `listen` is true, listen for a follow-up |
| `command` `{id, name, args}` | Do something: see below |
| `error` `{turn, code}` | The turn is over, except after `voice_down`, where the words still come |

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
| `stopwatch.start`, `.stop`, `.reset`, `.read` | none | `seconds`, `running` |

A timer or alarm is described as `{id, kind, label, rings_at, seconds_left}`.
