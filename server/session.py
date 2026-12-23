"""One connected board: listens, answers, and stops when interrupted."""

import array
import asyncio
import contextlib
import io
import itertools
import json
import logging
import math
import random
import time
import wave
from collections.abc import Callable

from fastapi import WebSocket, WebSocketDisconnect
from pydantic import ValidationError

import protocol as p
from brain import Brain, Done, Heard, Mood, NoAnswer, Sentence, UsingTool
from memory import Context, Memory
from spend import Spend
from tools.screen import screen_tools
from tools.sleep import sleep_tool, told_to_sleep
from tools.timers import Send, timer_tools
from tools.volume import volume_tool
from tools.weather import show_weather
from voice import Voice

LONGEST_QUESTION = 16 * p.MIC_RATE * 2  # bytes: the board stops at 15 s, plus a little
SHORTEST_QUESTION = p.MIC_RATE * 2 // 5  # bytes: under 0.2 s can't be a question
COMMAND_WAIT = 2  # seconds for the board to say a command worked
ANSWER_WAIT = 45  # seconds for the whole answer to be written
SOUND_AHEAD = 10  # seconds of sound the board may be holding
GATHER = 1  # seconds to wait for the rest of an answer, so that it is one voice request

# Said while a tool looks something up, so there isn't a long silence
SLOW_TOOLS = {"get_weather", "search_web"}
WAITING_WORDS = ("Let me check.", "One moment.", "Let me have a look.")

log = logging.getLogger("uvicorn.error")


class BoardGone(Exception):
    """The connection closed while we were sending."""


class Session:
    def __init__(self, socket: WebSocket, brain: Brain, voice: Voice, memory: Memory, spend: Spend):
        self.socket = socket
        self.brain = brain
        self.voice = voice
        self.memory = memory
        self.spend = spend
        self.screens: list[str] = []  # the pages the board can open
        self.turn = 0  # the question being recorded
        self.recording: bytearray | None = None
        self.answering: asyncio.Task | None = None
        self.answering_turn = 0
        self.asleep = False  # told to go to sleep, so it doesn't listen for a follow-up
        self.followup = False  # this question came without "Hey Buddy"
        self.tidying: asyncio.Task | None = None
        self.commands: dict[int, asyncio.Future] = {}
        self.command_ids = itertools.count(1)
        self.server_turns = itertools.count(p.FIRST_SERVER_TURN)

    async def run(self) -> None:
        try:
            while True:
                message = await self.socket.receive()
                if message["type"] == "websocket.disconnect":
                    break
                if message.get("bytes") is not None:
                    self.on_sound(message["bytes"])
                else:
                    await self.on_message(message.get("text") or "")
        except WebSocketDisconnect:
            pass
        finally:
            await self.stop_answering()
            if self.tidying:
                await self.tidying

    # --- What the board sends ---

    def on_sound(self, data: bytes) -> None:
        try:
            kind, turn, samples = p.unpack_sound(data)
        except ValueError:
            return
        if kind == p.MIC and turn == self.turn and self.recording is not None:
            samples = samples[:LONGEST_QUESTION - len(self.recording)]
            self.recording += samples
            self.on_samples(samples)

    async def on_message(self, text: str) -> None:
        try:
            message = p.FromBoard.validate_json(text)
        except ValidationError:
            log.warning("Ignored a message that isn't in the protocol")
            return

        match message:
            case p.ListenStart():
                await self.stop_answering()  # speaking again interrupts the last reply
                self.turn, self.recording = message.turn, bytearray()
                self.followup = message.reason == "followup"
                self.asleep = False
                self.on_question()
            case p.ListenEnd() if message.turn == self.turn and self.recording is not None:
                recording, self.recording = bytes(self.recording), None
                self.start(message.turn, self.answer(message.turn, recording, self.followup))
            case p.Cancel():
                if message.turn == self.turn:
                    self.recording = None
                if message.turn == self.answering_turn:
                    await self.stop_answering()
            case p.CommandResult():
                waiting = self.commands.get(message.id)
                if waiting and not waiting.done():
                    waiting.set_result(message)
            case p.Event() if message.kind != "stopped":
                # Never talk over a question or an answer: the board is ringing anyway
                if self.recording is None and not self.busy():
                    turn = next(self.server_turns)
                    self.start(turn, self.announce(turn, message))

    def on_question(self) -> None:
        """A question starts. The Live 1 version listens along from here."""

    def on_samples(self, samples: bytes) -> None:
        """A piece of the question came in."""

    # --- Answering ---

    def busy(self) -> bool:
        return self.answering is not None and not self.answering.done()

    def start(self, turn: int, work) -> None:
        self.answering_turn = turn
        self.answering = asyncio.create_task(self.guarded(turn, work))

    async def stop_answering(self) -> None:
        if self.busy():
            self.answering.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self.answering
        self.answering = None

    async def guarded(self, turn: int, work) -> None:
        """Whatever goes wrong, the board is told, so it never waits forever."""
        try:
            await work
        except BoardGone:
            log.info("The board left during a turn")
        except NoAnswer:
            await self.fail(turn, "not_understood")
        except Exception as error:
            # Only the kind of error: the full text could contain what was said
            log.error("Turn failed: %s", type(error).__name__)
            await self.fail(turn, "model_down")

    async def fail(self, turn: int, code: p.ErrorCode) -> None:
        with contextlib.suppress(BoardGone):
            await self.send("error", turn=turn, code=code)

    async def listen(self, recording: bytes, context: Context, followup: bool) -> Heard:
        try:
            return await self.brain.listen(recording, context, followup)
        except Exception as error:
            log.error("Couldn't judge a recording: %s", type(error).__name__)
            return Heard("", answer=not followup)  # after "Hey Buddy", an answer is expected

    async def answer(self, turn: int, recording: bytes, followup: bool) -> None:
        """Answer a question, unless nobody spoke or it wasn't said to Buddy.

        That is judged while the answer is being written, to save time. Nothing
        is said and no command goes to the board until the judgement is in.
        """
        if len(recording) < SHORTEST_QUESTION:
            await self.fail(turn, "not_understood")
            return
        if self.spend.limit_reached():
            await self.fail(turn, "daily_limit")
            return

        started = time.monotonic()
        before = self.spend.today()
        await self.send("status", turn=turn, state="thinking")

        # The brain writes sentences while the voice is still speaking earlier ones
        speaker = Speaker(self, turn, started)
        speaking = asyncio.create_task(speaker.run())
        done, mood, waiting_said = None, "happy", False
        sound, context = to_wav(recording), self.memory.context()
        judging = asyncio.create_task(self.listen(sound, context, followup))
        found: list[dict] = []  # weather for the screen
        show_weather.set(found.append)

        async def command(name: str, args: dict) -> str:
            if not (await asyncio.shield(judging)).answer:
                return "Not done: that wasn't said to you."
            return await self.command(name, args)
        try:
            async with asyncio.timeout(ANSWER_WAIT):
                board_tools = self.board_tools(command)
                try:
                    async with contextlib.aclosing(self.brain.answer(sound, context, board_tools)) as pieces:
                        async for piece in pieces:
                            if not (await asyncio.shield(judging)).answer:
                                break
                            while found:
                                await self.send("weather", turn=turn, **found.pop(0))
                            match piece:
                                case UsingTool():
                                    await self.send("status", turn=turn, state="using_tool")
                                    if piece.name in SLOW_TOOLS and not waiting_said:
                                        waiting_said = True
                                        speaker.say_soon(random.choice(WAITING_WORDS), "curious")
                                case Mood():
                                    mood = piece.name
                                case Sentence():
                                    speaker.say_soon(piece.text, mood)
                                case Done():
                                    done = piece
                except NoAnswer:
                    if (await asyncio.shield(judging)).answer:
                        raise
            if done is None:
                log.info("Turn %d: no answer, because nobody spoke to Buddy", turn)
            elif judging.result().words and not done.failed:
                self.memory.add(judging.result().words, done.reply.tagged(), done.used)
                self.tidying = asyncio.create_task(self.memory.compact(self.brain))
            speaker.finish()
            await speaking
        finally:
            judging.cancel()
            if not speaking.done():
                speaking.cancel()
                with contextlib.suppress(asyncio.CancelledError):
                    await speaking

        heard = "" if judging.cancelled() or not judging.done() else judging.result().words
        await self.end_reply(turn, done is not None, heard)
        self.report(turn, speaker, before, recording, followup)

    def report(self, turn: int, speaker: "Speaker", before: float, recording: bytes, followup: bool) -> None:
        log.info(
            "Turn %d: first sound after %s, cost $%.4f, today $%.4f", turn,
            f"{speaker.first_sound:.1f} s" if speaker.first_sound else "never",
            self.spend.today() - before, self.spend.today(),
        )
        # Collected to find out how well the words on the screen can follow the voice
        log.info("Turn %d: %d words in %.1f s of sound, sent as %s", turn, speaker.words, speaker.sound_sent,
                 ", ".join(f"{words} at {at:.1f} s" for words, at in speaker.words_sent) or "nothing")
        # Collected to find out if loudness can tell someone at the desk from talk across the room
        log.info("Turn %d: %s, %.0f dB loud", turn, "a follow-up" if followup else "a question", loudness(recording))

    async def announce(self, turn: int, event: p.Event) -> None:
        """Say what a timer or alarm was for."""
        if self.spend.limit_reached():
            return
        name = "timer" if event.kind == "timer.rang" else "alarm"
        text = f"Your {event.label} {name} is ringing!" if event.label else f"Your {name} is ringing!"
        speaker = Speaker(self, turn, time.monotonic())
        speaker.say_soon(text, "excited")
        speaker.finish()
        await speaker.run()
        await self.send("reply.end", turn=turn, listen=False)

    # --- Talking to the board ---

    def board_tools(self, send: Send) -> list[Callable]:
        return [*timer_tools(send, self.brain.timezone), volume_tool(send), *screen_tools(send, self.screens),
                sleep_tool(self.fall_asleep)]

    def fall_asleep(self) -> None:
        self.asleep = True

    async def end_reply(self, turn: int, answered: bool, heard: str) -> None:
        """Listen for a follow-up, unless there was no answer to follow up or Buddy was told to go to sleep."""
        asleep = self.asleep or told_to_sleep(heard)
        if answered and asleep:
            log.info("Turn %d: told to go to sleep", turn)
        await self.send("reply.end", turn=turn, listen=answered and not asleep)

    async def command(self, name: str, args: dict) -> str:
        """Ask the board to do something, and wait to hear whether it did."""
        id = next(self.command_ids)
        self.commands[id] = asyncio.get_running_loop().create_future()
        try:
            await self.send("command", id=id, name=name, args=args)
            async with asyncio.timeout(COMMAND_WAIT):
                result = await self.commands[id]
        except TimeoutError:
            return "It did not work: the board didn't answer."
        finally:
            del self.commands[id]
        data = json.dumps(result.data) if result.data is not None else ""
        return f"{'Done.' if result.ok else 'It did not work.'} {data}".strip()

    async def send(self, type: str, **fields) -> None:
        try:
            await self.socket.send_text(json.dumps({"type": type, **fields}))
        except (WebSocketDisconnect, RuntimeError) as error:
            raise BoardGone from error

    async def send_sound(self, turn: int, samples: bytes) -> None:
        try:
            await self.socket.send_bytes(p.pack_sound(p.SPEAKER, turn, samples))
        except (WebSocketDisconnect, RuntimeError) as error:
            raise BoardGone from error


class Speaker:
    """Speaks a reply, in order.

    Google limits how many voice requests we get a day, so sentences that come
    quickly after each other are spoken in one request.
    """

    def __init__(self, session: Session, turn: int, started: float):
        self.session = session
        self.turn = turn
        self.started = started
        self.sentences: asyncio.Queue[tuple[str, str] | None] = asyncio.Queue()
        self.first_sound: float | None = None
        self.sound_sent = 0.0  # seconds
        self.voice_works = True
        self.words = 0
        self.words_sent: list[tuple[int, float]] = []  # how many, and the seconds of sound sent by then

    def say_soon(self, text: str, mood: str) -> None:
        self.sentences.put_nowait((text, mood))

    def finish(self) -> None:
        self.sentences.put_nowait(None)

    async def run(self) -> None:
        face = None
        next_one = await self.sentences.get()
        while next_one is not None:
            text, mood = next_one
            if mood != face:
                await self.session.send("reply.start", turn=self.turn, mood=mood)
                face = mood
            await self.send_words(text + " ")
            await self.send_text(text)
            if text in WAITING_WORDS:  # has to be said at once
                await self.say(text, mood)
                next_one = await self.sentences.get()
                continue

            late = False
            try:
                async with asyncio.timeout(GATHER):
                    while (next_one := await self.sentences.get()) is not None and next_one[1] == mood:
                        await self.send_words(next_one[0] + " ")
                        await self.send_text(next_one[0])
                        text += " " + next_one[0]
            except TimeoutError:
                late = True
            await self.say(text, mood)
            if late:
                next_one = await self.sentences.get()

    async def say(self, text: str, mood: str) -> None:
        if not self.voice_works:
            return
        left = b""
        sound = self.session.voice.speak(text, mood)
        try:
            async with contextlib.aclosing(sound):
                async for piece in sound:
                    left += piece
                    while len(left) >= p.SPEAKER_FRAME_BYTES:
                        await self.send_frame(left[:p.SPEAKER_FRAME_BYTES])
                        left = left[p.SPEAKER_FRAME_BYTES:]
            if len(left) >= 2:
                await self.send_frame(left[: len(left) // 2 * 2])
        except BoardGone:
            raise
        except Exception as error:
            # The words are already on the screen, so carry on without sound
            log.error("The voice failed: %s %s", type(error).__name__, getattr(error, "code", ""))
            self.voice_works = False
            await self.session.fail(self.turn, "voice_down")

    async def send_text(self, text: str) -> None:
        """A whole sentence."""
        await self.session.send("reply.text", turn=self.turn, text=text)

    async def send_words(self, text: str) -> None:
        """The next words, often a piece of a sentence, so that the screen can keep up with the voice."""
        count = len(text.split())
        self.words += count
        self.words_sent.append((count, self.sound_sent))
        await self.session.send("reply.words", turn=self.turn, text=text)

    async def send_frame(self, samples: bytes) -> None:
        now = time.monotonic()
        if self.first_sound is None:
            self.first_sound = now - self.started
        played = now - self.started - self.first_sound
        ahead = self.sound_sent - played
        if ahead > SOUND_AHEAD:
            await asyncio.sleep(ahead - SOUND_AHEAD)
        await self.session.send_sound(self.turn, samples)
        self.sound_sent += len(samples) / (p.SPEAKER_RATE * 2)


def loudness(samples: bytes) -> float:
    """How loud the loudest tenth of a recording is, in dB. 0 is the most the mic can give, so it's below 0.

    The loudest tenth is the voice. An average would also count the pauses.
    """
    sound = array.array("h", samples[:len(samples) // 2 * 2])
    step = p.MIC_RATE // 50  # 20 ms
    pieces = sorted(sum(s * s for s in sound[i:i + step]) / step for i in range(0, len(sound) - step + 1, step))
    if not pieces:
        return -96.0
    return 10 * math.log10(max(pieces[len(pieces) * 9 // 10], 1) / 32768 ** 2)


def to_wav(samples: bytes) -> bytes:
    file = io.BytesIO()
    with wave.open(file, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(p.MIC_RATE)
        w.writeframes(samples)
    return file.getvalue()
