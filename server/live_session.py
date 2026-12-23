"""One connected board, answered by Gemini Live 1.

It starts listening along when you start speaking. If Live 1 fails before the
board has noticed anything, the same recording is answered in steps instead.
"""

import asyncio
import contextlib
import logging
import random
import re
import time
from collections.abc import AsyncIterator

import protocol as p
from brain import NOT_DONE, Reply, UsingTool
from live import Face, Finished, Live, Sound, Words
from session import ANSWER_WAIT, SHORTEST_QUESTION, SLOW_TOOLS, WAITING_WORDS, BoardGone, Session, Speaker
from tools.timers import timer_tools
from tools.volume import volume_tool

HEAD_START = int(0.3 * p.SPEAKER_RATE) * 2  # bytes of sound to have before it starts, so it doesn't stutter

log = logging.getLogger("uvicorn.error")


class LiveSession(Session):
    def __init__(self, socket, brain, voice, memory, spend, live: Live):
        super().__init__(socket, brain, voice, memory, spend)
        self.live = live
        self.mic: asyncio.Queue[bytes | None] = asyncio.Queue()
        self.pieces: asyncio.Queue = asyncio.Queue()
        self.talking: asyncio.Task | None = None

    async def run(self) -> None:
        try:
            await super().run()
        finally:
            await self.hang_up()

    async def on_message(self, text: str) -> None:
        await super().on_message(text)
        if self.recording is None and not self.busy():
            await self.hang_up()  # the question was cancelled

    # --- Listening along ---

    def on_question(self) -> None:
        if self.talking:
            self.talking.cancel()
        self.mic, self.pieces, self.talking = asyncio.Queue(), asyncio.Queue(), None
        if not self.spend.limit_reached():
            self.talking = asyncio.create_task(self.talk(self.mic, self.pieces, self.followup))

    def on_samples(self, samples: bytes) -> None:
        self.mic.put_nowait(samples)

    async def talk(self, mic: asyncio.Queue, pieces: asyncio.Queue, followup: bool) -> None:
        async def question() -> AsyncIterator[bytes]:
            while (samples := await mic.get()) is not None:
                yield samples

        board_tools = [*timer_tools(self.command, self.brain.timezone), volume_tool(self.command)]
        try:
            answer = self.live.converse(question(), self.memory.context(), followup, board_tools)
            async with contextlib.aclosing(answer):
                async for piece in answer:
                    pieces.put_nowait(piece)
        except Exception as error:
            pieces.put_nowait(error)

    async def hang_up(self) -> None:
        if self.talking:
            self.talking.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self.talking
            self.talking = None

    # --- Answering ---

    async def answer(self, turn: int, recording: bytes, followup: bool) -> None:
        if len(recording) < SHORTEST_QUESTION or self.talking is None:
            await self.hang_up()
            await super().answer(turn, recording, followup)  # it says what is wrong
            return

        started, before = time.monotonic(), self.spend.today()
        self.mic.put_nowait(None)
        await self.send("status", turn=turn, state="thinking")
        speaker = LiveSpeaker(self, turn, started)
        speaking = asyncio.create_task(speaker.run())
        noticed, waiting_said, done = False, False, None  # noticed: the board has seen or done something
        try:
            async with asyncio.timeout(ANSWER_WAIT):
                while done is None:
                    match await self.pieces.get():
                        case UsingTool(name=name):
                            noticed = True
                            await self.send("status", turn=turn, state="using_tool")
                            if name in SLOW_TOOLS and not waiting_said:
                                waiting_said = True
                                speaker.add(random.choice(WAITING_WORDS))
                        case Finished() as done:
                            pass
                        case Exception() as error:
                            raise error
                        case piece:
                            noticed = noticed or not isinstance(piece, Face)
                            speaker.add(piece)
            if done.false_claim:
                speaker.add(NOT_DONE)  # the sound is already out, so take it back
            speaker.add(None)
            await speaking
        except BoardGone:
            raise
        except Exception as error:
            log.error("Live 1 failed: %s", why(error))
            await self.hang_up()
            if noticed:
                raise
            speaking.cancel()
            await super().answer(turn, recording, followup)
            return
        finally:
            if not speaking.done():
                speaking.cancel()
                with contextlib.suppress(asyncio.CancelledError):
                    await speaking
            await self.hang_up()

        log.info("Judged %s: %s", "a follow-up" if followup else "a question", "not for Buddy" if done.quiet else "buddy")
        if not done.quiet and done.heard and not done.false_claim:  # it would learn from its own mistake
            self.memory.add(done.heard, Reply(done.mood, done.said).tagged(), done.used)
            self.tidying = asyncio.create_task(self.memory.compact(self.brain))
        # Without an answer there is nothing to follow up, so it needs "Hey Buddy" again
        await self.send("reply.end", turn=turn, listen=not done.quiet)
        self.report(turn, speaker, before, recording, followup)


class LiveSpeaker(Speaker):
    """Passes on the face, the words and the sound, without getting too far ahead of the board.

    Plain text, such as "Let me check.", is spoken with the voice from voice.py.
    """

    def __init__(self, session: Session, turn: int, started: float):
        super().__init__(session, turn, started)
        self.queue: asyncio.Queue[Face | Words | Sound | str | None] = asyncio.Queue()

    def add(self, piece: Face | Words | Sound | str | None) -> None:
        self.queue.put_nowait(piece)

    async def run(self) -> None:
        shown, mood, words, left, playing = None, "happy", "", b"", False
        while (piece := await self.queue.get()) is not None:
            if isinstance(piece, Face):  # shown once there is something to say, because the board then looks busy talking
                mood = piece.mood
                continue
            face = mood
            if isinstance(piece, str):
                face = "curious" if piece in WAITING_WORDS else "confused"
            if face != shown:
                await self.session.send("reply.start", turn=self.turn, mood=face)
                shown = face
            match piece:
                case Words():
                    *sentences, words = re.split(r"(?<=[.!?])\s+", words + piece.text)
                    for sentence in sentences:
                        await self.session.send("reply.text", turn=self.turn, text=sentence.strip())
                case Sound():
                    left += piece.samples
                    playing = playing or len(left) >= HEAD_START
                    if not playing:
                        continue
                    while len(left) >= p.SPEAKER_FRAME_BYTES:
                        await self.send_frame(left[:p.SPEAKER_FRAME_BYTES])
                        left = left[p.SPEAKER_FRAME_BYTES:]
                case str():
                    await self.session.send("reply.text", turn=self.turn, text=piece)
                    await self.say(piece, face)  # with the other voice model
        if words.strip():
            await self.session.send("reply.text", turn=self.turn, text=words.strip())
        left = left[: len(left) // 2 * 2]
        for start in range(0, len(left), p.SPEAKER_FRAME_BYTES):
            await self.send_frame(left[start:start + p.SPEAKER_FRAME_BYTES])


def why(error: Exception) -> str:
    """The kind of error and Google's code for it. These never contain what was said."""
    closed = getattr(error, "rcvd", None)
    code = getattr(error, "code", None) or (closed and closed.code) or ""
    reason = (closed and closed.reason) or getattr(error, "status", None) or ""
    return f"{type(error).__name__} {code} {str(reason)[:120]}".strip()
