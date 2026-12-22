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

## Branches

| Branch | What it holds |
|---|---|
| `dev` | Daily work. It may be half-finished. |
| `prod` | Only code that has been tested, on the real board for firmware. |

All commits are made on `dev`. `prod` never gets commits of its own: at a release
it moves forward to match `dev`. That move brings the firmware and the server
together, so both must be working, even when only one gets a new version.

## Making a firmware release

A tag is a permanent name for one commit, so we can always rebuild exactly what
was on the board that day. Release tags are made on `prod`.

1. On `dev`, remove `-dev` from `firmware/version.txt` and commit.
2. Build that commit and test it on the real board. If it fails, fix it on `dev`
   and test again.
3. Move `prod` up to `dev`: `git switch prod && git merge --ff-only dev`
4. Tag it: `git tag -a firmware-v0.1.0 -m "Face with moods"`
5. Push both: `git push origin prod firmware-v0.1.0`
6. Go back with `git switch dev`, set `firmware/version.txt` to the next `-dev`
   version, commit and push.

`--ff-only` makes git stop if `prod` has a commit that `dev` lacks, instead of
quietly mixing the two.

The server works the same way with its own file and `server-v` tags.
