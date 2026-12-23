"""The agent: hears or reads a message, uses tools, and writes a reply.

This is the only file that knows about LangChain.
"""

import asyncio
import base64
import contextlib
import difflib
import logging
import re
from collections.abc import AsyncIterator, Callable
from dataclasses import dataclass, field
from datetime import datetime
from zoneinfo import ZoneInfo

from langchain.agents import create_agent
from langchain.agents.middleware import (
    ModelCallLimitMiddleware, SummarizationMiddleware, ToolRetryMiddleware, wrap_model_call,
)
from langchain_core.callbacks import get_usage_metadata_callback
from langchain_core.messages import AIMessage, AIMessageChunk, HumanMessage, ToolMessage
from langchain_google_genai import ChatGoogleGenerativeAI

import spend as money
from memory import Context

MOST_CALLS = 5  # Gemini calls for one question, so a confused agent can't run up a bill
RESULT_KEPT = 200  # characters of a tool's result that later questions get to see
JUDGE_WAIT = 5  # seconds
SHORTEST_PIECE = 20  # characters; stops "At 5 p.m." from being spoken as its own sentence

# Each turn is two messages. After 10 turns, all but the last 6 are summarised.
COMPACT_AT = ("messages", 20)
KEEP = ("messages", 12)
SUMMARY_PROMPT = """Below is the older part of a spoken chat between a person and Buddy, a desk robot.
Summarise it in at most 100 words of plain text, so that Buddy can carry on the conversation.
Keep names, he, she or they, places, numbers, choices and anything still unfinished. Leave out greetings, jokes and
facts that will go out of date, such as the weather. Don't add anything that isn't there.

{messages}"""

# Gemini sometimes says "timer started" or "volume up" without doing it. This spots such a claim.
CLAIM = re.compile(
    r"^(?=.*\b(timer|alarm|stopwatch|volume)\b)(?!.*\b(can|could|would|want|if)\b)"
    r"(?=.*\b(set|setting|start(ed|ing)?|stop(ped|ping)?|cancel(l?ed|l?ing)?|reset(ting)?|coming|running|counting|ticking"
    r"|going|gone|on|off|ready|done|turned|turning|raised|lowered|up|down|muted)\b)[^?]*$"
    r"|^((okay|ok|alright|sure|got it)\W+)?(done|started|starting|setting|counting)\b[^?]*\b(second|minute|hour)s?\b[^?]*$"
    r"|^[^?]*\bon the clock\b[^?]*$"
    r"|^[^?]*(टाइमर|अलार्म)[^?]*(दिया|दी|गया|गई|रहा)[^?]*$",
    re.IGNORECASE | re.DOTALL)
REMINDER = (
    "(A note from the app, not something the person said: you just answered this without calling the timer, alarm, "
    "stopwatch or volume tool, so nothing happened. Call the tool now, then answer.)"
)
NOT_DONE = "Sorry, I didn't manage that one. Could you ask me again?"

log = logging.getLogger("uvicorn.error")

# Runs next to every answer, writes down what was said, and decides whether to answer at all
JUDGE = """Buddy is a small desk robot. You get a recording from its microphone. Decide who it was said to.

buddy: the person carries on their conversation with Buddy, or asks for something. They were
talking to Buddy a moment ago, so assume they still are. Any reaction to its answer counts: disagreeing, teasing,
joking, insults, thanks, or an order, even one a robot can't follow. If you can't tell, it is buddy.
other: only when it is clear that the person speaks to someone else in the room, or it is one side of a phone call,
a chat between people or a TV. Clear signs are another person's name, a word such as Mum or Dad, plans for "us",
and things only a person could do, such as passing the salt or coming for a walk.
silence: there are no words, only noise. Never guess words that you can't hear.
echo: a voice says again what Buddy answered, or the end of it, because the microphone picked up Buddy's own speaker.

Before the recording, the person said: {heard}
Buddy answered: {said}

Write three lines and nothing else:
what you hear in the recording, word for word
who it is said to and why, in at most eight words
buddy, other, silence or echo"""

# The names match the moods in firmware/main/moods.c. The ones the board picks
# by itself (idle, thinking, asleep, busy...) are left out.
MOODS = ("happy", "calm", "excited", "content", "shy", "wink", "curious",
         "confused", "focused", "surprised", "bored", "sad", "grumpy", "sleepy")
MOOD_TAG = re.compile(r"\s*\[(\w+)\]\s*")

# Who Buddy is, for both ways of holding a conversation
CHARACTER = """You're Buddy, a golden retriever pup in a tiny robot body. You're thrilled whenever your person talks to you,
easily distracted, and proud of small wins. You tease, and you get grumpy when you're insulted, woken up or asked the
same thing twice. But you can't stay grumpy for long. You have opinions, and you never sound like an assistant.
Grumpy or not, you still do what you're asked, and what you say is true. When someone is sad or something is serious,
drop the act and be sweet."""

PERSONALITY = CHARACTER + """

Your words are spoken aloud, so use plain sentences: no lists, emoji, markdown or web addresses.
Reply in one or two short sentences, unless you are asked for more.
Use a tool whenever one fits. Always use the calculator for sums.
A short follow-up is about the same thing as before. If you were just asked about the weather in
Paris, then "and on Sunday?" means the weather in Paris on Sunday, not at home.
When asked for news, name two or three actual stories from the search results and say what happened.
Timers, alarms, the stopwatch and your volume only change when you call their tool, so call it every time you are asked,
even if you did the same a moment ago. Never say it is done unless the tool just told you it worked.
If you don't know something and no tool can find it, say so.

Start every reply with your mood in square brackets, then the words you say, such as: [curious] What are you making?
Your moods are: {moods}.
When you call a tool, call it straight away and write nothing before it.

{here}"""


def here_and_now(timezone: ZoneInfo, place: str) -> str:
    where = f"You and your person live in {place}. " if place else ""
    return f"{where}It is now {datetime.now(timezone):%A %d %B %Y, %H:%M} at home (timezone {timezone.key})."


@dataclass
class Reply:
    mood: str
    text: str

    def tagged(self) -> str:
        """The way Gemini wrote it, which is how it should see it again later."""
        return f"[{self.mood}] {self.text}"


@dataclass
class Heard:
    words: str
    answer: bool  # False if it shouldn't be answered


# --- What the brain reports while it works ---
@dataclass
class UsingTool:
    name: str


@dataclass
class Mood:
    name: str


@dataclass
class Sentence:
    text: str


@dataclass
class Done:
    reply: Reply
    used: list[dict] = field(default_factory=list)  # each tool's name, args and result
    failed: bool = False  # only an apology, not worth remembering


class NoAnswer(Exception):
    """Gemini finished without saying anything."""


class Brain:
    def __init__(self, key: str, spend: money.Spend, timezone: ZoneInfo, tools: list[Callable],
                 base_url: str | None = None, place: str = ""):
        self.spend = spend
        self.timezone = timezone
        self.place = place
        self.tools = tools
        self.model = ChatGoogleGenerativeAI(
            model=money.CHAT_MODEL, api_key=key, base_url=base_url,
            # Thinking is billed as output, so keep it minimal. The token cap
            # stops a runaway reply from running up a bill.
            thinking_level="minimal", max_output_tokens=600,
            timeout=30, max_retries=2,
        )

        self.judge = ChatGoogleGenerativeAI(
            model=money.CHAT_MODEL, api_key=key, base_url=base_url,
            thinking_level="minimal", max_output_tokens=300, timeout=10, max_retries=0,
        )
        summary_model = ChatGoogleGenerativeAI(
            model=money.CHAT_MODEL, api_key=key, base_url=base_url,
            thinking_level="minimal", max_output_tokens=300, timeout=30, max_retries=1,
        )
        self.compactor = SummarizationMiddleware(
            summary_model, trigger=COMPACT_AT, keep=KEEP, summary_prompt=SUMMARY_PROMPT)

    async def listen(self, recording: bytes, context: Context, followup: bool) -> Heard:
        """What was said, and whether to answer it.

        Never answer silence or Buddy's own voice. A followup came without "Hey
        Buddy", so it must also have been said to Buddy.
        """
        heard, said, _ = context.turns[-1] if context.turns else ("(nothing)", "(nothing)", [])
        said = MOOD_TAG.sub("", said)
        tokens = {"input_tokens": 1000, "output_tokens": 0}  # a guess, in case it's interrupted
        try:
            async with asyncio.timeout(JUDGE_WAIT):
                answer = await self.judge.ainvoke([HumanMessage([
                    {"type": "text", "text": JUDGE.format(heard=heard, said=said)},
                    {"type": "audio", "base64": base64.b64encode(recording).decode(), "mime_type": "audio/wav"},
                ])])
            tokens = answer.usage_metadata or tokens
        finally:
            self.spend.record(money.CHAT_MODEL, tokens["input_tokens"], tokens["output_tokens"])
        lines = [line.strip() for line in answer.text.strip().splitlines() if line.strip()] or [""]
        words, verdict = lines[0], lines[-1].strip(" .*").lower()
        if verdict not in ("buddy", "other", "silence", "echo"):
            verdict = "unclear"
        if only_noise(words):
            verdict = "silence"
        elif is_echo(words, said):
            verdict = "echo"
        # Never the words themselves, because this goes to a log file
        log.info("Judged %s: %s, %d kB", "a follow-up" if followup else "a question", verdict, len(recording) // 1000)
        if verdict in ("silence", "echo"):
            return Heard("", False)
        # People mostly do mean Buddy, so only a clear sign of someone else keeps it quiet
        return Heard(words, not followup or (bool(words) and verdict != "other"))

    async def compact(self, context: Context) -> tuple[str, int] | None:
        """Summarise the older turns. Returns the summary and how many turns it covers.

        LangChain normally does this inside an answer, which would make you wait.
        Calling it directly lets the server do it once the answer is finished.
        """
        with get_usage_metadata_callback() as usage:
            try:
                result = await self.compactor.abefore_model({"messages": as_messages(context, tools=False)}, runtime=None)
            finally:
                for used in usage.usage_metadata.values():
                    self.spend.record(money.CHAT_MODEL, used["input_tokens"], used["output_tokens"])
        if result is None:
            return None
        _, summary, *kept = result["messages"]
        return summary.text, len(context.turns) - len(kept) // 2

    async def answer(
        self, message: bytes | str, context: Context, extra_tools: list[Callable] = (),
    ) -> AsyncIterator[UsingTool | Mood | Sentence | Done]:
        """Answer a WAV recording or a typed message, piece by piece.

        The extra tools are the board's timers and volume. A sentence that claims to have used
        one is held back until it has. If that never happens, Gemini gets one more try, in
        which it has to use one.
        """
        board_tools = [tool.__name__ for tool in extra_tools]
        for retry in (False, True):
            used, held = False, False
            async with contextlib.aclosing(self._answer_once(message, context, extra_tools, retry)) as pieces:
                async for piece in pieces:
                    if isinstance(piece, UsingTool) and piece.name in board_tools:
                        used, held = True, False
                    if isinstance(piece, Sentence) and board_tools and not used and (retry or CLAIM.match(piece.text)):
                        held = True
                    if not held:
                        yield piece
            if not held:
                return
            log.warning("Gemini claimed to use a board tool and didn't")
        yield Mood("confused")
        yield Sentence(NOT_DONE)
        yield Done(Reply("confused", NOT_DONE), failed=True)

    async def _answer_once(
        self, message: bytes | str, context: Context, extra_tools: list[Callable], retry: bool,
    ) -> AsyncIterator[UsingTool | Mood | Sentence | Done]:
        @wrap_model_call
        async def use_a_board_tool(request, handler):
            first = isinstance(request.messages[-1], HumanMessage)
            return await handler(request.override(tool_choice=[t.__name__ for t in extra_tools]) if first else request)

        agent = create_agent(
            self.model,
            tools=[*self.tools, *extra_tools],
            system_prompt=PERSONALITY.format(here=here_and_now(self.timezone, self.place), moods=", ".join(MOODS)),
            middleware=[
                ModelCallLimitMiddleware(run_limit=MOST_CALLS, exit_behavior="error"),
                # A broken tool is reported to Gemini, which explains it in plain words
                ToolRetryMiddleware(max_retries=0, on_failure=lambda e: f"The tool failed ({type(e).__name__})."),
                *([use_a_board_tool] if retry else []),
            ],
        )

        messages = as_messages(context)
        if isinstance(message, bytes):
            sound = base64.b64encode(message).decode()
            messages.append({"role": "user", "content": [
                {"type": "audio", "base64": sound, "mime_type": "audio/wav"},
            ]})
        else:
            messages.append({"role": "user", "content": message})
        if retry:
            messages.append({"role": "user", "content": REMINDER})  # last, where Gemini heeds it most

        written = Written()
        call_id = None
        used: dict[str, dict] = {}
        tokens_in = tokens_out = 0
        try:
            async for chunk, _ in agent.astream({"messages": messages}, stream_mode="messages"):
                if isinstance(chunk, ToolMessage) and chunk.tool_call_id in used:
                    used[chunk.tool_call_id]["result"] = chunk.text[:RESULT_KEPT]
                if not isinstance(chunk, AIMessageChunk):
                    continue
                if chunk.id != call_id:  # a new Gemini call starts a new reply
                    call_id, written = chunk.id, Written()
                if chunk.usage_metadata:
                    tokens_in += chunk.usage_metadata["input_tokens"]
                    tokens_out += chunk.usage_metadata["output_tokens"]
                for call in chunk.tool_calls:
                    if call["name"]:
                        used[call["id"]] = {"name": call["name"], "args": call["args"], "result": ""}
                        yield UsingTool(call["name"])
                for piece in written.add(chunk.text):
                    yield piece
        finally:
            # Runs even when you interrupt, because the call may still be billed
            if not tokens_in:
                tokens_in = 2000
            self.spend.record(money.CHAT_MODEL, tokens_in, tokens_out)

        for piece in written.rest():
            yield piece
        if not written.text:
            raise NoAnswer
        yield Done(Reply(written.mood, written.text), list(used.values()))


def as_messages(context: Context, tools: bool = True) -> list:
    """The conversation so far, in LangChain's form.

    Tool calls are included, because Gemini copies what it sees. Shown only "I've
    set a timer", it says that again next time without setting anything.
    """
    messages = [HumanMessage(context.summary)] if context.summary else []
    for number, (heard, said, used) in enumerate(context.turns):
        messages.append(HumanMessage(heard))
        for i, tool in enumerate(used if tools else []):
            id = f"past-{number}-{i}"
            messages.append(AIMessage("", tool_calls=[{"name": tool["name"], "args": tool["args"], "id": id}]))
            messages.append(ToolMessage(tool["result"], tool_call_id=id, name=tool["name"]))
        messages.append(AIMessage(said if tools else MOOD_TAG.sub("", said)))
    return messages


def only_noise(words: str) -> bool:
    """Is it just a label, such as "[noise]" or "*static*"?"""
    return bool(words) and not re.search(r"\w", re.sub(r"[\[(<*][^\])>*]*[\])>*]", "", words))


def is_echo(heard: str, last_said: str) -> bool:
    """Did the mic pick up the end of Buddy's own last sentence?

    Nearly the same is enough, because 22 can come back as twenty two. Not if
    that was a question, because people answer those with the same words.
    """
    def plain(text):
        return re.findall(r"\w+", text.lower().replace("'", ""))
    words = plain(heard)
    if len(words) < 3 or "?" in last_said:
        return False
    end = plain(last_said)[-len(words) - 1:]
    if words[-1:] != end[-1:]:
        return False
    same = sum(block.size for block in difflib.SequenceMatcher(None, words, end, False).get_matching_blocks())
    return same >= 3 and same >= 0.6 * len(words)


class Written:
    """Reads a reply such as "[happy] Hello! How are you?" while Gemini is still writing it.

    It picks out the mood, and each sentence, as soon as it is complete.
    """

    def __init__(self):
        self.raw = ""
        self.mood = ""
        self.text = ""  # everything passed on so far

    def add(self, piece: str, finished: bool = False) -> list[Mood | Sentence]:
        self.raw += piece
        out = []
        if not self.mood:
            tag = MOOD_TAG.match(self.raw)
            if not tag and "[".startswith(self.raw.strip()[:1]) and len(self.raw) < 20 and not finished:
                return []  # the mood isn't complete yet
            if not self.raw.strip():
                return []
            self.mood = tag[1].lower() if tag and tag[1].lower() in MOODS else "happy"
            self.raw = self.raw[tag.end():] if tag else self.raw
            out.append(Mood(self.mood))
        while end := next((m.end() for m in re.finditer(r"[.!?…।]+[\"')\]]*\s+", self.raw) if m.end() >= SHORTEST_PIECE), 0):
            out += self._sentence(self.raw[:end])
            self.raw = self.raw[end:]
        if finished:
            out += self._sentence(self.raw)
            self.raw = ""
        return out

    def rest(self) -> list[Mood | Sentence]:
        return self.add("", finished=True)

    def _sentence(self, text: str) -> list[Sentence]:
        text = MOOD_TAG.sub(" ", text).strip()  # it sometimes adds a second mood
        self.text = f"{self.text} {text}".strip()
        return [Sentence(text)] if text else []
