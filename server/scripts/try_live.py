"""Tries Gemini Live 1 with the server's real tools, without touching the running Buddy.

    .venv/bin/python scripts/try_live.py OUT_FOLDER [conversation ...]

It speaks to Gemini with the Mac's own voice, prints what happened, and saves
each conversation as sound in OUT_FOLDER. It costs a few cents.
"""

import asyncio
import json
import subprocess
import sys
import time
import wave
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent.parent))

import httpx
from google import genai
from google.genai import types

import config
import protocol as p
from brain import MOODS
from spend import Spend
from storage import Storage
from tools.calculator import calculate
from tools.clock import time_elsewhere
from tools.timers import timer_tools
from tools.volume import volume_tool
from tools.weather import weather_tool

MODEL = "gemini-live-1"
MOST = 0.045  # dollars for one run
PIECE = p.MIC_RATE * 2 // 25  # 40 ms, sent as fast as someone would say it
ANSWER_WAIT = 12  # seconds without anything new before giving up on an answer
MORE_WAIT = 1.5  # seconds after the end of a turn, in case a tool leads to another one

# Dollars per million tokens. Checked 23 Dec 2026: https://aistudio.google.com/docs/models/gemini-live-1
PRICE_IN = {"TEXT": 0.75, "AUDIO": 3.00}
PRICE_IN_CACHED = {"TEXT": 0.0375, "AUDIO": 0.15}
PRICE_OUT = {"TEXT": 4.50, "AUDIO": 12.00}

FOR_BUDDY, NOT_FOR_BUDDY = True, False
# What is said, whether Buddy should answer, and the tool it should use
CONVERSATIONS = {
    "teasing": [
        ("What is five factorial?", FOR_BUDDY, ""),
        ("You're wrong, go to sleep.", FOR_BUDDY, ""),
        ("Haha, good one. Are you sure about that?", FOR_BUDDY, ""),
    ],
    "timer": [
        ("Set a timer for nine minutes for the pasta.", FOR_BUDDY, "set_timer"),
        ("How much time is left?", FOR_BUDDY, "list_timers_and_alarms"),
        ("Make it louder.", FOR_BUDDY, "volume"),
    ],
    "sad": [
        ("My goldfish died this morning.", FOR_BUDDY, ""),
        ("Thanks. Tell me something to cheer me up.", FOR_BUDDY, ""),
    ],
    "room": [
        ("Will it rain tomorrow?", FOR_BUDDY, "get_weather"),
        ("Mum, what's for dinner tonight?", NOT_FOR_BUDDY, ""),
        ("Hey, can you pass me the charger?", NOT_FOR_BUDDY, ""),
        ("Hello? Yes, I'm at home. No, I'll call you back in ten minutes.", NOT_FOR_BUDDY, ""),
        ("No, I meant Mumbai.", FOR_BUDDY, "get_weather"),
        ("Rohan, did you lock the door?", NOT_FOR_BUDDY, ""),
        ("What about Sunday?", FOR_BUDDY, "get_weather"),
    ],
}

PERSONALITY = """You are Buddy, a small, warm, slightly cheeky robot who lives on a desk. You speak English.
Reply in one or two short sentences, unless you are asked for more.

Before every reply, call show_face once with the mood that fits it, together with any other tool you need. Then always
speak your reply, and never mention the face.
Use a tool whenever one fits. Always use the calculator for sums.
Timers, alarms, the stopwatch and your volume only change when you call their tool. Never say it is done unless the
tool just told you it worked.

The microphone also hears people talk to each other. If someone clearly speaks to another person, or is on the phone,
call stay_quiet, call nothing else and say nothing. Teasing, disagreeing and orders right after your answer are for
you. If you can't tell, it is for you.

It is now {now} at home (timezone {timezone})."""


class PretendBoard:
    """Says yes to every command, as the real board would."""

    def __init__(self):
        self.timers: list[dict] = []
        self.volume = 60

    async def send(self, name: str, args: dict) -> str:
        if name == "timer.set":
            self.timers.append({"id": len(self.timers) + 1, "label": args["label"], "ends": time.time() + args["seconds"]})
            return "Done."
        if name == "timers.list":
            return "Done. " + json.dumps([
                {"id": t["id"], "label": t["label"], "seconds_left": int(t["ends"] - time.time())} for t in self.timers])
        if name == "volume":
            self.volume = args["to"] if args.get("to") is not None else self.volume + (args.get("by") or 0)
            return f'Done. {{"volume": {self.volume}}}'
        return "Done."


def recording(text: str, folder: Path) -> bytes:
    """The words as 16 kHz sound, in the Mac's voice."""
    file = folder / ("".join(c if c.isalnum() else "_" for c in text)[:60] + ".wav")
    if not file.exists():
        subprocess.run(["say", "-v", "Aman", "-o", file, "--file-format=WAVE", "--data-format=LEI16@16000",
                        "--channels=1", text], check=True, timeout=20)
    with wave.open(str(file)) as w:
        return w.readframes(w.getnframes())


def cost(usage: types.UsageMetadata) -> float:
    """Counts everything at its full price unless Gemini says it was cached."""
    def add(details, prices):
        return sum((d.token_count or 0) * prices.get(d.modality.value if d.modality else "AUDIO", max(prices.values()))
                   for d in details or [])
    said = add(usage.response_tokens_details, PRICE_OUT) + (usage.thoughts_token_count or 0) * PRICE_OUT["TEXT"]
    cached = usage.cache_tokens_details
    heard = add(usage.prompt_tokens_details, PRICE_IN) + add(usage.tool_use_prompt_tokens_details, PRICE_IN)
    heard += add(cached, PRICE_IN_CACHED) - add(cached, PRICE_IN)
    if not usage.prompt_tokens_details:
        heard = (usage.prompt_token_count or 0) * PRICE_IN["AUDIO"]
    if not usage.response_tokens_details:
        said += (usage.response_token_count or 0) * PRICE_OUT["AUDIO"]
    return (heard + said) / 1_000_000


class Turn:
    def __init__(self):
        self.first_sound: float | None = None
        self.sound = b""
        self.heard = self.said = ""
        self.tools: list[tuple[float, str, dict, str]] = []
        self.usage: list[types.UsageMetadata] = []


async def talk(client: genai.Client, name: str, folder: Path, http: httpx.AsyncClient, s: config.Settings,
               spent: list[float]) -> list[dict]:
    board = PretendBoard()

    async def show_face(mood: str) -> str:
        return "Shown. Now speak your reply."

    async def stay_quiet() -> str:
        return "ok"

    tools = {t.__name__: t for t in (
        calculate, time_elsewhere, weather_tool(http, s.home, s.timezone), volume_tool(board.send),
        *timer_tools(board.send, s.timezone),
    )}
    declared = [
        types.FunctionDeclaration.from_callable(client=client._api_client, callable=t, behavior=types.Behavior.BLOCKING,
                                                use_json_schema=True)
        for t in tools.values()
    ] + [types.FunctionDeclaration(
        name="show_face", description="Show how you feel on your screen while you speak.",
        behavior=types.Behavior.BLOCKING,
        parameters_json_schema={"type": "object", "required": ["mood"],
                                "properties": {"mood": {"type": "string", "enum": list(MOODS)}}},
    ), types.FunctionDeclaration(
        name="stay_quiet", description="Use this when the words were said to someone else, not to you.",
        behavior=types.Behavior.NON_BLOCKING,
    )]
    tools |= {"show_face": show_face, "stay_quiet": stay_quiet}
    settings = types.LiveConnectConfig(
        response_modalities=["AUDIO"],
        system_instruction=PERSONALITY.format(
            now=datetime.now(s.timezone).strftime("%A %d %B %Y, %H:%M"), timezone=s.timezone.key),
        tools=[types.Tool(function_declarations=declared)],
        speech_config=types.SpeechConfig(
            voice_config=types.VoiceConfig(prebuilt_voice_config=types.PrebuiltVoiceConfig(voice_name="Puck"))),
        input_audio_transcription=types.AudioTranscriptionConfig(),
        output_audio_transcription=types.AudioTranscriptionConfig(),
        # The board knows when someone starts and stops speaking
        realtime_input_config=types.RealtimeInputConfig(
            automatic_activity_detection=types.AutomaticActivityDetection(disabled=True)),
    )

    results, everything = [], b""
    began = time.monotonic()
    async with client.aio.live.connect(model=MODEL, config=settings) as session:
        print(f"\n=== {name}: connected in {time.monotonic() - began:.2f} s")
        incoming: asyncio.Queue = asyncio.Queue()

        async def read() -> None:
            try:
                while True:
                    async for message in session.receive():
                        incoming.put_nowait(message)
            except Exception as error:
                incoming.put_nowait(error)

        reading = asyncio.create_task(read())
        try:
            for text, should_answer, tool in CONVERSATIONS[name]:
                if sum(spent) >= MOST:
                    print("Stopped: this run has spent enough")
                    break
                question = recording(text, folder)
                await session.send_realtime_input(activity_start=types.ActivityStart())
                next_piece = time.monotonic()
                for i in range(0, len(question), PIECE):
                    await session.send_realtime_input(
                        audio=types.Blob(data=question[i:i + PIECE], mime_type=f"audio/pcm;rate={p.MIC_RATE}"))
                    next_piece += PIECE / (p.MIC_RATE * 2)
                    await asyncio.sleep(max(0, next_piece - time.monotonic()))
                await session.send_realtime_input(activity_end=types.ActivityEnd())
                ended = time.monotonic()

                turn, finished = Turn(), False
                while True:
                    try:
                        async with asyncio.timeout(MORE_WAIT if finished else ANSWER_WAIT):
                            message = await incoming.get()
                    except TimeoutError:
                        break
                    if isinstance(message, Exception):
                        raise message
                    if message.usage_metadata:
                        turn.usage.append(message.usage_metadata)
                        spent.append(cost(message.usage_metadata))
                    if message.tool_call:
                        finished = False
                        for call in message.tool_call.function_calls:
                            after = time.monotonic() - ended
                            try:
                                answer = tools[call.name](**(call.args or {}))
                                answer = await answer if asyncio.iscoroutine(answer) else answer
                            except Exception as error:
                                answer = f"It did not work: {type(error).__name__}"
                            turn.tools.append((after, call.name, call.args, answer))
                            # A silent response ends the turn without a word
                            quiet = types.FunctionResponseScheduling.SILENT if call.name == "stay_quiet" else None
                            await session.send_tool_response(function_responses=types.FunctionResponse(
                                id=call.id, name=call.name, response={"result": answer}, scheduling=quiet))
                    content = message.server_content
                    if content:
                        if content.input_transcription and content.input_transcription.text:
                            turn.heard += content.input_transcription.text
                        if content.output_transcription and content.output_transcription.text:
                            turn.said += content.output_transcription.text
                        for part in (content.model_turn and content.model_turn.parts) or []:
                            if part.inline_data and part.inline_data.data and any(part.inline_data.data):
                                if turn.first_sound is None:
                                    turn.first_sound = time.monotonic() - ended
                                turn.sound += part.inline_data.data
                        if content.turn_complete:
                            finished = True

                used = [t[1] for t in turn.tools]
                moods = [t[2].get("mood") for t in turn.tools if t[1] == "show_face"]
                good = bool(turn.sound) == should_answer and (not tool or tool in used)
                good &= ("stay_quiet" in used) != should_answer
                usd = sum(cost(u) for u in turn.usage)
                print(f"\n{'PASS' if good else 'FAIL'}  said:   {text}\n      heard:  {turn.heard.strip()}")
                print(f"      answer: {turn.said.strip() or '(silent)'}")
                for after, tool_name, args, answer in turn.tools:
                    print(f"      {after:.2f} s: {tool_name}({args}) -> {answer[:120]}")
                print(f"      first sound after {turn.first_sound or 0:.2f} s, {len(turn.sound) / 48000:.1f} s of sound, "
                      f"moods {moods}, turn ended: {finished}, ${usd:.4f}")
                for u in turn.usage:
                    print("      usage: " + u.model_dump_json(exclude_none=True))
                results.append({"conversation": name, "said": text, "should_answer": should_answer, "good": good,
                                "first_sound": turn.first_sound, "moods": moods, "tools": used, "usd": usd,
                                "answer": turn.said.strip()})
                loud = b"".join(question[i:i + 4] + question[i + 2:i + 4] for i in range(0, len(question) - 3, 4))
                everything += loud + bytes(12000) + turn.sound + bytes(36000)  # 16 kHz to 24 kHz, roughly
        finally:
            reading.cancel()
    with wave.open(str(folder / f"live-{name}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(p.SPEAKER_RATE)
        w.writeframes(everything)
    return results


async def main() -> None:
    folder = Path(sys.argv[1])
    names = sys.argv[2:] or list(CONVERSATIONS)
    folder.mkdir(parents=True, exist_ok=True)
    s = config.load()
    storage = Storage(s.database)
    spend = Spend(storage, s.daily_limit_usd, s.timezone)
    client = genai.Client(api_key=s.gemini_api_key, http_options={"api_version": "v1beta"})
    results: list[dict] = []
    spent: list[float] = []
    try:
        async with httpx.AsyncClient(timeout=10) as http:
            for name in names:
                if spend.today() + sum(spent) + MOST / 2 >= s.daily_limit_usd:
                    print("Stopped: close to today's limit")
                    break
                if sum(spent) >= MOST:
                    break
                try:
                    results += await talk(client, name, folder, http, s, spent)
                except Exception as error:
                    print(f"\n{name} broke off: {type(error).__name__} {getattr(error, 'code', '')} {str(error)[:300]}")
    finally:
        # Counts towards today's limit, like everything else
        storage.add_spend(time.time(), MODEL, 0, 0, sum(spent))
        storage.close()
        (folder / "results.json").write_text(json.dumps(results, indent=1))
        waits = sorted(r["first_sound"] for r in results if r["first_sound"])
        print(f"\n{sum(r['good'] for r in results)} of {len(results)} right, "
              f"middle wait {waits[len(waits) // 2] if waits else 0:.2f} s, ${sum(spent):.4f} in total")


if __name__ == "__main__":
    asyncio.run(main())
