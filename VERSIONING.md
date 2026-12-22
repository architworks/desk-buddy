# Versioning

The firmware and the server have separate version numbers, because the server
changes much more often than the board is flashed.

| Part | Version is written in | Git tag |
|---|---|---|
| Firmware | `firmware/version.txt` | `firmware-v0.1.0` |
| Server | `server/version.txt` | `server-v0.1.0` |

ESP-IDF reads `firmware/version.txt` by itself and builds it into the program.
The board can then print its version at start-up, and later send it to the server.

## Choosing the next number

Versions are `MAJOR.MINOR.PATCH`. While we are on `0.x`:

- **PATCH** (0.1.0 to 0.1.1): a fix, with nothing new.
- **MINOR** (0.1.1 to 0.2.0): something new, or a change to the messages in `protocol/`.
- **1.0.0**: the buddy holds a real conversation and we would be happy to leave it running.

Between releases the file ends in `-dev`, such as `0.2.0-dev`. A board reporting
`-dev` is running unreleased code.

## Making a firmware release

A tag is a permanent name for one commit, so we can always rebuild exactly what
was on the board that day.

1. Test it on the real board.
2. Remove `-dev` from `firmware/version.txt` and commit.
3. Tag that commit: `git tag -a firmware-v0.1.0 -m "Face with moods"`
4. Push both: `git push && git push origin firmware-v0.1.0`
5. Set `firmware/version.txt` to the next `-dev` version and commit.

The server works the same way with its own file and `server-v` tags.
