"""Asks the real services a few questions, and shows the time and cost.

    python scripts/check_real.py

It costs about 1 cent. It makes its own recordings with the Gemini voice, so
you don't need a microphone, and saves one reply in each voice for you to
compare. Nothing here runs in the normal tests.
"""

import asyncio
import functools
import inspect
import io
import sys
import time
import wave
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).parent.parent))
import config
import protocol as p
from brain import Brain, Done, Sentence, UsingTool
from memory import Context
from spend import Spend
from storage import Storage
from tools.calculator import calculate
from tools.clock import time_elsewhere
from tools.search import search_tool
from tools.weather import weather_tool
from voice import ElevenLabsVoice, GeminiVoice

OUT = config.HERE / "recordings"

# (question, the tool it should use, what the tool's answer should contain)
QUESTIONS = [
    ("What is eighteen percent of one thousand four hundred and ninety nine?", "calculate", "269.82"),
    ("What time is it in Tokyo right now?", "time_elsewhere", ":"),
    ("Will it rain in London tomorrow?", "get_weather", "London"),
    ("And what about on Sunday?", "get_weather", "London"),
    ("What is the biggest news in the world today?", "search_web", "- "),
]


class Watched:
    """Wraps a tool to note what it answered and how long it took."""

    def __init__(self):
        self.answers, self.seconds = {}, 0.0

    def wrap(self, tool):
        @functools.wraps(tool)
        async def watched(*args, **kwargs):
            began = time.monotonic()
            answer = tool(*args, **kwargs)
            if inspect.isawaitable(answer):
                answer = await answer
            self.answers[tool.__name__] = answer
            self.seconds += time.monotonic() - began
            return answer
        return watched


def wav(samples: bytes) -> bytes:
    file = io.BytesIO()
    with wave.open(file, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(p.SPEAKER_RATE)
        w.writeframes(samples)
    return file.getvalue()


async def main() -> None:
    s = config.load()
    storage = Storage(s.database)
    spend = Spend(storage, s.daily_limit_usd, s.timezone)
    OUT.mkdir(exist_ok=True)
    context = Context()
    all_good = True

    async with httpx.AsyncClient(timeout=20) as http:
        gemini = GeminiVoice(s.gemini_api_key, spend)
        voices = {"gemini": gemini}
        if s.elevenlabs_api_key and s.elevenlabs_voice_id:
            voices["elevenlabs"] = ElevenLabsVoice(http, s.elevenlabs_api_key, s.elevenlabs_voice_id, spend)
        watch = Watched()
        brain = Brain(s.gemini_api_key, spend, s.timezone, tools=[watch.wrap(tool) for tool in (
            time_elsewhere, calculate, weather_tool(http, s.home, s.timezone),
            search_tool(http, s.tavily_api_key, spend),
        )])

        for question, tool, expected in QUESTIONS:
            if spend.limit_reached():
                raise SystemExit("Today's limit is used up.")
            recording = b"".join([piece async for piece in gemini.speak(question, "calm")])
            before, began = spend.today(), time.monotonic()
            first, chose, reply = None, None, None
            watch.answers, watch.seconds = {}, 0.0
            async for piece in brain.answer(wav(recording), context):
                if isinstance(piece, UsingTool):
                    chose = chose or time.monotonic() - began
                elif isinstance(piece, Sentence) and first is None:
                    first = time.monotonic() - began
                elif isinstance(piece, Done):
                    reply = piece.reply
            good = expected in watch.answers.get(tool, "")
            all_good &= good
            print(f"\n{'PASS' if good else 'FAIL'}  asked:  {question}")
            print(f"      heard:  {reply.heard}")
            for name, answer in watch.answers.items():
                print(f"      {name}: {answer[:900]}")
            print(f"      answer: [{reply.mood}] {reply.text}")
            print(f"      chose a tool after {chose or 0:.1f} s, tool took {watch.seconds:.1f} s, "
                  f"first sentence after {first or 0:.1f} s, ${spend.today() - before:.4f}")
            context.turns.append((reply.heard, reply.text))

        # A long chat: the dog's name is in the part that gets summarised
        chat = [("My dog is called Biscuit and he turns five in March.", "Aw, happy early birthday, Biscuit!")]
        chat += [(f"What is {n} plus {n}?", f"That is {n + n}.") for n in range(1, 10)]
        before, began = spend.today(), time.monotonic()
        summary, folded = await brain.compact(Context("", chat))
        print(f"\nCompacted {folded} turns in {time.monotonic() - began:.1f} s, ${spend.today() - before:.4f}: {summary}")
        async for piece in brain.answer("What's my dog called?", Context(summary, chat[folded:])):
            if isinstance(piece, Done):
                good = "biscuit" in piece.reply.text.lower()
                all_good &= good
                print(f"{'PASS' if good else 'FAIL'}  asked about the dog: {piece.reply.text}")

        line = "Hey! It's going to be a lovely day. Want me to set a timer for your coffee?"
        print()
        for name, voice in voices.items():
            before, began, first, sound = spend.today(), time.monotonic(), None, b""
            async for piece in voice.speak(line, "happy"):
                first = first or time.monotonic() - began
                sound += piece
            (OUT / f"voice-{name}.wav").write_bytes(wav(sound))
            print(f"Voice {name}: first sound after {first:.1f} s, ${spend.today() - before:.4f}, "
                  f"saved as recordings/voice-{name}.wav")

    print(f"\nSpent today: ${spend.today():.4f}")
    raise SystemExit(0 if all_good else 1)


if __name__ == "__main__":
    asyncio.run(main())
