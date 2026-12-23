"""Puts sound files on the board, for the test build that hears them instead of the mic.

    python tools/test_recording.py --port /dev/cu.usbserial-1130 3 hey.wav 0.3 question.wav 12

Numbers are seconds of silence. The files are 16 kHz, 16-bit, one channel.
Build the firmware with CONFIG_BUDDY_TEST_MIC=y to use them.
"""

import argparse
import random
import struct
import subprocess
import sys
import tempfile
import wave
from array import array
from pathlib import Path

ASSETS_AT, ASSETS_SIZE = "0xa00000", 0x200000     # the assets line in partitions.csv
RATE = 16000


def sound(part: str) -> bytes:
    try:
        count = round(float(part) * RATE)
    except ValueError:
        with wave.open(part) as w:
            if (w.getframerate(), w.getsampwidth(), w.getnchannels()) != (RATE, 2, 1):
                sys.exit(f"{part} must be 16 kHz, 16-bit, one channel")
            return w.readframes(w.getnframes())
    return array("h", (random.randint(-12, 12) for _ in range(count))).tobytes()   # a quiet room, not digital silence


parser = argparse.ArgumentParser()
parser.add_argument("--port")
parser.add_argument("--save", type=Path, help="write the image to a file instead of the board")
parser.add_argument("parts", nargs="+")
args = parser.parse_args()

samples = b"".join(map(sound, args.parts))
image = struct.pack("<I", len(samples)) + samples
if len(image) > ASSETS_SIZE:
    sys.exit(f"Too long: at most {ASSETS_SIZE // RATE // 2} seconds")
if args.save:
    args.save.write_bytes(image)
else:
    with tempfile.TemporaryDirectory() as folder:
        file = Path(folder, "assets.bin")
        file.write_bytes(image)
        subprocess.run([sys.executable, "-m", "esptool", "--port", args.port, "--baud", "115200",
                        "write-flash", ASSETS_AT, file], check=True)
