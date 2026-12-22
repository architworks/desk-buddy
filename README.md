# Desk buddy

A desk companion that listens, speaks and shows a face.

| Folder | What it holds |
|---|---|
| `firmware/` | The program on the ESP32-S3 (C, ESP-IDF v6.1.1): mic, speaker, screen |
| `server/` | The FastAPI app that does the thinking and holds the Gemini key |
| `protocol/` | The messages the two send each other |
| `hardware-tests/` | Small programs that each check one part of the wiring |

The device and the server share one repository so that a change to a message can
update both sides in a single commit.

See [VERSIONING.md](VERSIONING.md) for version numbers and releases.
