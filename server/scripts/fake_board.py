"""Pretends to be the board, using this computer's mic and speakers.

It speaks the same messages as the real board, so the whole server can be tried
without one. Start the server first, then:

    python scripts/fake_board.py                    talk to it
    python scripts/fake_board.py --wav question.wav send a recording instead
"""

import argparse
import asyncio
import contextlib
import json
import math
import sys
import time
import wave
from datetime import datetime, timedelta
from pathlib import Path

import websockets

sys.path.insert(0, str(Path(__file__).parent.parent))
import config
import protocol as p

SILENCE_SECONDS = 1.0
LONGEST_SECONDS = 15.0
NOTHING_SAID_SECONDS = 5.0
FOLLOW_UP_SECONDS = 10.0
MIC_FRAME_BYTES = p.MIC_RATE * 2 * p.FRAME_MS // 1000
DAYS = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"]


class Timers:
    """Stands in for timers.c on the board."""

    def __init__(self, on_ring):
        self.on_ring = on_ring
        self.items: dict[int, dict] = {}
        self.next_id = 1
        self.watch_started: float | None = None
        self.watch_total = 0.0
        self.volume = 60

    def do(self, name: str, args: dict) -> tuple[bool, object]:
        match name:
            case "timer.set":
                return True, self.add("timer", args["label"], time.time() + args["seconds"], None)
            case "alarm.set":
                return True, self.add("alarm", args["label"], self.next_ring(args), args)
            case "timers.list":
                return True, [self.describe(id) for id in self.items]
            case "timers.cancel":
                item = self.items.pop(args["id"], None)
                if item is None:
                    return False, "there is nothing with that id"
                item["task"].cancel()
                return True, None
            case "volume":
                if "to" in args:
                    self.volume = args["to"]
                elif "by" in args:
                    self.volume = max(10, min(100, self.volume + args["by"]))
                return True, {"volume": self.volume}
            case "stopwatch.start":
                self.watch_started = self.watch_started or time.time()
            case "stopwatch.stop":
                self.watch_total, self.watch_started = self.elapsed(), None
            case "stopwatch.reset":
                self.watch_total, self.watch_started = 0.0, None
            case "stopwatch.read":
                pass
            case _:
                return False, "unknown command"
        return True, {"seconds": round(self.elapsed(), 1), "running": self.watch_started is not None}

    def elapsed(self) -> float:
        return self.watch_total + (time.time() - self.watch_started if self.watch_started else 0)

    @staticmethod
    def next_ring(alarm: dict) -> float:
        now = datetime.now()
        if alarm["date"]:
            day = datetime.fromisoformat(alarm["date"])
            return day.replace(hour=alarm["hour"], minute=alarm["minute"]).timestamp()
        for ahead in range(8):
            ring = (now + timedelta(days=ahead)).replace(
                hour=alarm["hour"], minute=alarm["minute"], second=0, microsecond=0)
            if ring > now and DAYS[ring.weekday()] in alarm["repeat"]:
                return ring.timestamp()
        raise ValueError("no day to ring on")

    def add(self, kind: str, label: str, at: float, alarm: dict | None) -> dict:
        id, self.next_id = self.next_id, self.next_id + 1
        self.items[id] = {"kind": kind, "label": label, "at": at, "alarm": alarm,
                          "task": asyncio.create_task(self.wait(id, at))}
        return self.describe(id)

    def describe(self, id: int) -> dict:
        item = self.items[id]
        return {"id": id, "kind": item["kind"], "label": item["label"],
                "rings_at": datetime.fromtimestamp(item["at"]).isoformat(timespec="seconds"),
                "seconds_left": max(0, round(item["at"] - time.time()))}

    async def wait(self, id: int, at: float) -> None:
        await asyncio.sleep(max(0, at - time.time()))
        item = self.items.pop(id)
        if item["alarm"] and item["alarm"]["repeat"]:
            self.add("alarm", item["label"], self.next_ring(item["alarm"]), item["alarm"])
        await self.on_ring(item["kind"], id, item["label"])


class Board:
    def __init__(self, socket, speaker=None, save: list | None = None):
        self.socket = socket
        self.speaker = speaker
        self.save = save
        self.turn = 0
        self.speaking_turn = 0
        self.asked_at = 0.0
        self.first_sound: float | None = None
        self.finished = asyncio.Event()
        self.listen_again = False
        self.timers = Timers(self.ring)

    async def send(self, type: str, **fields) -> None:
        await self.socket.send(json.dumps({"type": type, **fields}))

    async def hello(self) -> None:
        await self.send("hello", protocol=p.VERSION, firmware="fake-board")
        answer = json.loads(await self.socket.recv())
        print(f"Connected to server {answer['server']}")

    async def ring(self, kind: str, id: int, label: str) -> None:
        print(f"\a\n*** {kind.upper()} {label} ***")
        await self.send("event", kind=f"{kind}.rang", id=id, label=label)

    # --- Asking ---

    async def start_turn(self, reason: str) -> None:
        if self.speaker:
            self.speaker.clear()
        self.turn = self.turn % (p.FIRST_SERVER_TURN - 1) + 1
        self.finished.clear()
        self.first_sound = None
        await self.send("listen.start", turn=self.turn, reason=reason)

    async def sound(self, samples: bytes) -> None:
        await self.socket.send(p.pack_sound(p.MIC, self.turn, samples))

    async def end_turn(self, reason: str = "silence") -> None:
        self.asked_at = time.monotonic()
        await self.send("listen.end", turn=self.turn, reason=reason)

    # --- Hearing back ---

    async def receive(self) -> None:
        async for message in self.socket:
            if isinstance(message, bytes):
                self.on_sound(message)
                continue
            m = json.loads(message)
            # Anything from an interrupted turn is thrown away
            old = "turn" in m and m["turn"] != self.turn and m["turn"] < p.FIRST_SERVER_TURN
            if old:
                continue
            match m["type"]:
                case "status":
                    print(f"  ({m['state'].replace('_', ' ')})")
                case "reply.start":
                    self.speaking_turn = m["turn"]
                    print(f"  [{m['mood']}]")
                case "reply.text":
                    print(f"Buddy: {m['text']}")
                case "reply.end":
                    if self.first_sound is not None:
                        print(f"  (first sound {self.first_sound:.1f} s after you stopped)")
                    self.listen_again = m["listen"]
                    self.finished.set()
                case "error":
                    print(f"  ERROR: {m['code']}")
                    if m["code"] != "voice_down":
                        self.listen_again = False
                        self.finished.set()
                case "command":
                    try:
                        ok, data = self.timers.do(m["name"], m["args"])
                    except (KeyError, ValueError) as error:
                        ok, data = False, str(error)
                    print(f"  (board did {m['name']}: {'ok' if ok else 'failed'})")
                    await self.send("command.result", id=m["id"], ok=ok, data=data)

    def on_sound(self, message: bytes) -> None:
        kind, turn, samples = p.unpack_sound(message)
        if kind != p.SPEAKER or (turn != self.turn and turn < p.FIRST_SERVER_TURN):
            return
        if turn == self.turn and self.first_sound is None:
            self.first_sound = time.monotonic() - self.asked_at
        if self.speaker:
            self.speaker.add(samples)
        if self.save is not None:
            self.save.append(samples)


def loudness(samples: bytes) -> float:
    import numpy as np
    values = np.frombuffer(samples, dtype=np.int16).astype(np.float32)
    return math.sqrt(float((values**2).mean())) if len(values) else 0.0


class Mic:
    def __init__(self):
        import sounddevice
        self.frames: asyncio.Queue[bytes] = asyncio.Queue()
        loop = asyncio.get_running_loop()
        self.on = False

        def heard(data, *_):
            if self.on:
                loop.call_soon_threadsafe(self.frames.put_nowait, bytes(data))

        self.stream = sounddevice.RawInputStream(
            samplerate=p.MIC_RATE, channels=1, dtype="int16",
            blocksize=MIC_FRAME_BYTES // 2, callback=heard)
        self.stream.start()

    def start(self) -> None:
        self.frames = asyncio.Queue()
        self.on = True

    def stop(self) -> None:
        self.on = False


class Speakers:
    def __init__(self):
        import sounddevice
        self.waiting = bytearray()

        def play(out, *_):
            piece = bytes(self.waiting[:len(out)])
            del self.waiting[:len(out)]
            out[:] = piece + bytes(len(out) - len(piece))

        self.stream = sounddevice.RawOutputStream(
            samplerate=p.SPEAKER_RATE, channels=1, dtype="int16", blocksize=480, callback=play)
        self.stream.start()

    def add(self, samples: bytes) -> None:
        self.waiting += samples

    def clear(self) -> None:
        self.waiting.clear()

    async def quiet(self) -> None:
        while self.waiting:
            await asyncio.sleep(0.05)
        await asyncio.sleep(0.3)  # the last bit is still in the speaker


async def listen(board: Board, mic: Mic, noise: float, reason: str) -> bool:
    """Record one question. Returns False if nobody spoke."""
    follow_up = reason == "followup"
    speech_level = max(noise * 3, 300)
    mic.start()
    before: list[bytes] = []  # the moment before speech, so the first word isn't clipped
    sending = not follow_up
    if sending:
        await board.start_turn(reason)
    spoke, quiet, total = False, 0.0, 0.0
    try:
        while True:
            samples = await mic.frames.get()
            total += p.FRAME_MS / 1000
            loud = loudness(samples) > speech_level
            if not sending:
                before = [*before[-7:], samples]
                if loud:
                    await board.start_turn(reason)
                    for old in before:
                        await board.sound(old)
                    sending = spoke = True
                    total = 0.0
                elif total > FOLLOW_UP_SECONDS:
                    return False
                continue
            await board.sound(samples)
            spoke = spoke or loud
            quiet = 0.0 if loud else quiet + p.FRAME_MS / 1000
            if not spoke and total > NOTHING_SAID_SECONDS:
                await board.send("cancel", turn=board.turn)
                return False
            if spoke and quiet >= SILENCE_SECONDS:
                await board.end_turn("silence")
                return True
            if total >= LONGEST_SECONDS:
                await board.end_turn("too_long")
                return True
    finally:
        mic.stop()


async def talk(board: Board) -> None:
    mic = Mic()
    print("Stay quiet for a second while I measure the room...")
    mic.start()
    levels = [loudness(await mic.frames.get()) for _ in range(25)]
    mic.stop()
    noise = sorted(levels)[len(levels) // 2]

    loop = asyncio.get_running_loop()
    enter: asyncio.Queue[None] = asyncio.Queue()
    loop.add_reader(sys.stdin, lambda: (sys.stdin.readline(), enter.put_nowait(None)))
    print("\nPress Enter instead of saying 'Hey Buddy'. Press it again to interrupt. Ctrl+C to stop.\n")

    async def reply_over() -> None:
        await board.finished.wait()
        await board.speaker.quiet()

    reason = "wake"
    await enter.get()
    while True:
        print("Listening..." if reason == "wake" else "Anything else? (just speak)")
        if not await listen(board, mic, noise, reason):
            print("Waiting. Press Enter to talk.\n")
            await enter.get()
            reason = "wake"
            continue
        over = asyncio.create_task(reply_over())
        pressed = asyncio.create_task(enter.get())
        await asyncio.wait({over, pressed}, return_when=asyncio.FIRST_COMPLETED)
        if pressed.done():
            over.cancel()
            print("(interrupted)")
            reason = "wake"
            continue
        pressed.cancel()
        if board.listen_again:
            reason = "followup"
        else:
            print("Waiting. Press Enter to talk.\n")
            await enter.get()
            reason = "wake"


def read_wav(path: str) -> bytes:
    with wave.open(path) as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (1, 2, p.MIC_RATE):
            raise SystemExit("The recording must be 16 kHz, 16-bit, one channel")
        return w.readframes(w.getnframes())


async def send_recording(board: Board, path: str) -> None:
    samples = read_wav(path)
    await board.start_turn("wake")
    for i in range(0, len(samples), MIC_FRAME_BYTES):
        await board.sound(samples[i:i + MIC_FRAME_BYTES])
        await asyncio.sleep(p.FRAME_MS / 1000)
    await board.end_turn()
    await asyncio.wait_for(board.finished.wait(), 60)
    if board.speaker:
        await board.speaker.quiet()


async def main() -> None:
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument("--server", default="ws://127.0.0.1:8000/ws")
    options.add_argument("--wav", help="send this recording and stop")
    options.add_argument("--save", help="save Buddy's voice to this file")
    options.add_argument("--silent", action="store_true", help="don't play the voice")
    chosen = options.parse_args()

    token = config.load().buddy_token
    speaker = None if chosen.silent else Speakers()
    save = [] if chosen.save else None
    async with websockets.connect(
        chosen.server, additional_headers={"Authorization": f"Bearer {token}"}
    ) as socket:
        board = Board(socket, speaker, save)
        await board.hello()
        work = asyncio.create_task(send_recording(board, chosen.wav) if chosen.wav else talk(board))
        receiving = asyncio.create_task(board.receive())
        done, _ = await asyncio.wait({work, receiving}, return_when=asyncio.FIRST_COMPLETED)
        for task in (work, receiving):
            task.cancel()
        for task in done:
            task.result()  # shows any error
    if chosen.save:
        with wave.open(chosen.save, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(p.SPEAKER_RATE)
            w.writeframes(b"".join(save))


if __name__ == "__main__":
    with contextlib.suppress(KeyboardInterrupt):
        asyncio.run(main())
