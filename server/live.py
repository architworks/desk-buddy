"""Talks with Gemini Live 1: one model that hears the question, uses tools and speaks the answer.

The only file that knows about the Live API. Each question gets a connection of
its own, opened while you are still speaking. The conversation so far goes along
as text, which costs a quarter of the same words as sound, and an interrupted
answer can't leak into the next one.
"""

import asyncio
import inspect
import logging
from collections.abc import AsyncIterator, Callable
from dataclasses import dataclass, field
from datetime import datetime
from zoneinfo import ZoneInfo

from google import genai
from google.genai import types

import protocol as p
import spend as money
from brain import CHARACTER, CLAIM, MOOD_TAG, MOODS, UsingTool, is_echo, only_noise
from memory import Context
from voice import GEMINI_VOICE_NAME

SIGN_WAIT = 2.5  # seconds for any sign that Gemini heard something. It can miss a very short question
FIRST_WAIT = 6  # seconds for it to go on after that, or after a tool
LATE_WAIT = 1  # seconds after an answer for the words of the question, which can come last
SOUNDLESS_WAIT = 4  # seconds to wait for sound if a turn ends after only using tools

FACE, QUIET = "show_face", "stay_quiet"

PERSONALITY = CHARACTER + """

You speak English, and your voice shows how you feel: excited bursts, sighs, grumbling.
Reply in one or two short sentences, unless you are asked for more.
Before every reply, call show_face once with the mood that fits it, together with any other tool you need. Use the whole
range of moods, not just happy. Then always speak your reply, and never mention the face.
Use a tool whenever one fits. Always use the calculator for sums. When asked for news, name two or three actual stories
from the search results and say what happened.
Timers, alarms, the stopwatch and your volume only change when you call their tool, so call it every time you are asked.
Never say it is done unless the tool just told you it worked.
{who}

It is now {now} at home (timezone {timezone})."""

AFTER_WAKE = """You were just called by name, so this is for you. Only if there are no words at all, call stay_quiet and
say nothing."""
FOLLOWUP = """You just answered, so what you hear now is probably for you too: also teasing, disagreeing or an order. Only
if someone clearly speaks to another person or is on the phone, or there are no words, call stay_quiet, call nothing
else and say nothing. If you can't tell, it is for you."""

log = logging.getLogger("uvicorn.error")


# --- What it reports while it works, besides UsingTool ---
@dataclass
class Face:
    mood: str


@dataclass
class Words:
    text: str


@dataclass
class Sound:
    samples: bytes


@dataclass
class Finished:
    heard: str
    said: str
    mood: str
    quiet: bool  # it wasn't said to Buddy, or nobody spoke
    used: list[dict] = field(default_factory=list)
    false_claim: bool = False  # it said a timer or the volume changed, without the tool that does that


class NoSound(Exception):
    """Gemini ended its turn without saying anything."""


class Live:
    def __init__(self, key: str, spend: money.Spend, timezone: ZoneInfo, tools: list[Callable]):
        self.client = genai.Client(api_key=key, http_options={"api_version": "v1beta"})
        self.spend = spend
        self.timezone = timezone
        self.tools = tools

    async def converse(
        self, mic: AsyncIterator[bytes], context: Context, followup: bool, board_tools: list[Callable],
    ) -> AsyncIterator[UsingTool | Face | Words | Sound | Finished]:
        """Send the question while it is being spoken, then pass on the answer."""
        tools = {tool.__name__: tool for tool in [*self.tools, *board_tools]}
        last_said = MOOD_TAG.sub("", context.turns[-1][1]) if context.turns else ""
        heard, said, mood, used = "", "", "happy", []
        sent = made = 0  # bytes of sound
        asked = quiet = over = counted = sign = False

        try:
            async with self.client.aio.live.connect(
                model=money.LIVE_MODEL, config=self._settings(tools, context, followup),
            ) as session:
                await session.send_realtime_input(activity_start=types.ActivityStart())
                async for samples in mic:
                    sent += len(samples)
                    await session.send_realtime_input(
                        audio=types.Blob(data=samples, mime_type=f"audio/pcm;rate={p.MIC_RATE}"))
                asked = True
                await session.send_realtime_input(activity_end=types.ActivityEnd())

                wait = SIGN_WAIT
                while True:
                    try:
                        async with asyncio.timeout(wait):
                            message = await anext(session.receive())
                    except TimeoutError:
                        if over:
                            break
                        raise
                    if message.usage_metadata:
                        self.spend.record_live(message.usage_metadata)
                        counted = True

                    content = message.server_content
                    if content and content.input_transcription and content.input_transcription.text:
                        heard += content.input_transcription.text
                    if not made and (only_noise(heard) or is_echo(heard, last_said)):
                        quiet = True
                    if not sign and (heard or message.tool_call or (content and content.model_turn)):
                        sign, wait = True, FIRST_WAIT

                    for call in (message.tool_call and message.tool_call.function_calls) or []:
                        args = call.args or {}
                        scheduling = None
                        if call.name == QUIET:
                            quiet, result = quiet or not made, "ok"
                            scheduling = types.FunctionResponseScheduling.SILENT  # ends the turn without a word
                        elif call.name == FACE:
                            mood = args.get("mood") if args.get("mood") in MOODS else "happy"
                            result = "Shown. Now speak your reply."
                            if not quiet:
                                yield Face(mood)
                        elif quiet:
                            result = "Not done: that wasn't said to you."
                        else:
                            yield UsingTool(call.name)
                            result = await self._use(tools.get(call.name), args)
                            used.append({"name": call.name, "args": args, "result": result})
                        await session.send_tool_response(function_responses=types.FunctionResponse(
                            id=call.id, name=call.name, response={"result": result}, scheduling=scheduling))
                        wait = FIRST_WAIT

                    if not content:
                        continue
                    sound = b"".join(
                        part.inline_data.data for part in (content.model_turn and content.model_turn.parts) or []
                        if part.inline_data and part.inline_data.data)
                    if not quiet:
                        if content.output_transcription and content.output_transcription.text:
                            said += content.output_transcription.text
                            yield Words(content.output_transcription.text)
                        if any(sound) or (sound and made):  # it can start with empty sound
                            made += len(sound)
                            yield Sound(sound)

                    if content.turn_complete:
                        if used and not made and not quiet:
                            wait = SOUNDLESS_WAIT
                            continue
                        if heard or quiet or not sign:
                            break
                        over, wait = True, LATE_WAIT
                    elif over and heard:
                        break
        finally:
            if asked and not counted:
                # Interrupted before Gemini said what it cost
                self.spend.guess_live(sent / (p.MIC_RATE * 2), made / (p.SPEAKER_RATE * 2))

        if not made and not quiet:
            raise NoSound
        false_claim = bool(CLAIM.match(said.strip())) and not used
        if false_claim:
            log.warning("Live 1 claimed to use a board tool and didn't")
        yield Finished(heard.strip(), said.strip(), mood, quiet, used, false_claim)

    async def _use(self, tool: Callable | None, args: dict) -> str:
        if tool is None:
            return "There is no such tool."
        try:
            result = tool(**args)
            return str(await result if inspect.isawaitable(result) else result)
        except Exception as error:
            log.error("The tool %s failed: %s", tool.__name__, type(error).__name__)
            return "It did not work."

    def _settings(self, tools: dict[str, Callable], context: Context, followup: bool) -> types.LiveConnectConfig:
        blocking = types.Behavior.BLOCKING  # it waits for the result, so it can't claim what didn't happen
        declared = []
        for tool in tools.values():
            made = types.FunctionDeclaration.from_callable(
                client=self.client._api_client, callable=tool, behavior=blocking, use_json_schema=True)
            made.response_json_schema = None
            made.parameters_json_schema = shorter(made.parameters_json_schema)
            declared.append(made)
        declared.append(types.FunctionDeclaration(
            name=FACE, description="Show how you feel on your screen while you speak.", behavior=blocking,
            parameters_json_schema={"type": "object", "required": ["mood"],
                                    "properties": {"mood": {"type": "string", "enum": list(MOODS)}}}))
        declared.append(types.FunctionDeclaration(
            name=QUIET, description="Use this when there is nothing for you to answer.",
            behavior=types.Behavior.NON_BLOCKING))
        return types.LiveConnectConfig(
            response_modalities=["AUDIO"],
            system_instruction=PERSONALITY.format(
                who=FOLLOWUP if followup else AFTER_WAKE,
                now=datetime.now(self.timezone).strftime("%A %d %B %Y, %H:%M"), timezone=self.timezone.key,
            ) + so_far(context),
            tools=[types.Tool(function_declarations=declared)],
            speech_config=types.SpeechConfig(voice_config=types.VoiceConfig(
                prebuilt_voice_config=types.PrebuiltVoiceConfig(voice_name=GEMINI_VOICE_NAME))),
            input_audio_transcription=types.AudioTranscriptionConfig(),
            output_audio_transcription=types.AudioTranscriptionConfig(),
            # The board knows when someone starts and stops speaking
            realtime_input_config=types.RealtimeInputConfig(
                automatic_activity_detection=types.AutomaticActivityDetection(disabled=True)),
        )


def so_far(context: Context) -> str:
    """The conversation as text, to go under the instructions.

    The tools it used are named, because otherwise Gemini learns from its own
    words that it can set a timer by saying so. What they answered is left out:
    text from web pages doesn't belong among the instructions.
    """
    if not context.turns and not context.summary:
        return ""
    lines = ["\n\nThe conversation so far, for you to carry on:"]
    if context.summary:
        lines.append(f"(Earlier: {context.summary})")
    for heard, said, used in context.turns:
        lines.append(f"Person: {heard}")
        for call in used:
            args = ", ".join(f"{name}={value!r}" for name, value in call["args"].items())
            lines.append(f"(You called {call['name']}({args}).)")
        lines.append(f"You: {MOOD_TAG.sub('', said)}")
    return "\n".join(lines)


def shorter(schema: dict | None) -> dict | None:
    """The same parameters in fewer words, because they are paid for with every question."""
    if not schema:
        return schema
    for name, about in schema.get("properties", {}).items():
        about.pop("default", None)
        about.pop("title", None)
        kinds = [kind for kind in about.get("anyOf", []) if kind.get("type") != "null"]
        if len(kinds) == 1:
            schema["properties"][name] = kinds[0]
    if not schema.get("required"):
        schema.pop("required", None)
    return schema
