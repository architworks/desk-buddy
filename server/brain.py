"""The agent: hears or reads a message, uses tools, and writes a reply.

This is the only file that knows about LangChain.
"""

import base64
import re
from collections.abc import AsyncIterator, Callable
from dataclasses import dataclass
from datetime import datetime
from typing import Literal
from zoneinfo import ZoneInfo

from langchain.agents import create_agent
from langchain.agents.middleware import ModelCallLimitMiddleware, SummarizationMiddleware, ToolRetryMiddleware
from langchain.agents.structured_output import ProviderStrategy, StructuredOutputError
from langchain_core.callbacks import get_usage_metadata_callback
from langchain_core.messages import AIMessage, AIMessageChunk, HumanMessage
from langchain_core.utils.json import parse_partial_json
from langchain_google_genai import ChatGoogleGenerativeAI
from pydantic import BaseModel, Field

import spend as money
from memory import Context

MOST_CALLS = 5  # Gemini calls for one question, so a confused agent can't run up a bill
SHORTEST_PIECE = 20  # characters; stops "At 5 p.m." from being spoken as its own sentence

# Each turn is two messages. After 10 turns, all but the last 6 are summarised.
COMPACT_AT = ("messages", 20)
KEEP = ("messages", 12)
SUMMARY_PROMPT = """Below is the older part of a spoken chat between a person and Buddy, a desk robot.
Summarise it in at most 100 words of plain text, so that Buddy can carry on the conversation.
Keep names, he, she or they, places, numbers, choices and anything still unfinished. Leave out greetings, jokes and
facts that will go out of date, such as the weather. Don't add anything that isn't there.

{messages}"""

PERSONALITY = """You are Buddy, a small, warm, slightly cheeky robot who lives on a desk.
Your words are spoken aloud, so use plain sentences: no lists, emoji, markdown or web addresses.
Reply in one or two short sentences, unless you are asked for more.
Use a tool whenever one fits. Always use the calculator for sums.
A short follow-up is about the same thing as before. If you were just asked about the weather in
Paris, then "and on Sunday?" means the weather in Paris on Sunday, not at home.
When asked for news, name two or three actual stories from the search results and say what happened.
Never say you have set, changed or stopped something unless a tool told you it worked.
If you don't know something and no tool can find it, say so.
The newest message is usually a recording. If it has no speech in it, leave text and heard empty.

It is now {now} at home (timezone {timezone})."""


class Reply(BaseModel):
    """The form Gemini has to fill in. The order matters: see design.md."""

    # These names match the moods in firmware/main/moods.c. The ones the board
    # picks by itself (idle, thinking, asleep, busy...) are left out.
    mood: Literal[
        "happy", "calm", "excited", "content", "shy", "wink", "curious",
        "confused", "focused", "surprised", "bored", "sad", "grumpy", "sleepy",
    ] = Field(description="The face to show while saying the reply.")
    text: str = Field(description="What Buddy says out loud.")
    heard: str = Field(description="Exactly what the person said in the newest message.")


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


class NoAnswer(Exception):
    """Gemini finished without a usable reply."""


class Brain:
    def __init__(self, key: str, spend: money.Spend, timezone: ZoneInfo, tools: list[Callable],
                 base_url: str | None = None):
        self.spend = spend
        self.timezone = timezone
        self.tools = tools
        self.model = ChatGoogleGenerativeAI(
            model=money.CHAT_MODEL, api_key=key, base_url=base_url,
            # Thinking is billed as output, so keep it minimal. The token cap
            # stops a runaway reply from running up a bill.
            thinking_level="minimal", max_output_tokens=600,
            timeout=30, max_retries=2,
        )

        summary_model = ChatGoogleGenerativeAI(
            model=money.CHAT_MODEL, api_key=key, base_url=base_url,
            thinking_level="minimal", max_output_tokens=300, timeout=30, max_retries=1,
        )
        self.compactor = SummarizationMiddleware(
            summary_model, trigger=COMPACT_AT, keep=KEEP, summary_prompt=SUMMARY_PROMPT)

    async def compact(self, context: Context) -> tuple[str, int] | None:
        """Summarise the older turns. Returns the summary and how many turns it covers.

        LangChain normally does this inside an answer, which would make you wait.
        Calling it directly lets the server do it once the answer is finished.
        """
        with get_usage_metadata_callback() as usage:
            try:
                result = await self.compactor.abefore_model({"messages": as_messages(context)}, runtime=None)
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
        """Answer a WAV recording or a typed message, piece by piece."""
        now = datetime.now(self.timezone).strftime("%A %d %B %Y, %H:%M")
        agent = create_agent(
            self.model,
            tools=[*self.tools, *extra_tools],
            system_prompt=PERSONALITY.format(now=now, timezone=self.timezone),
            response_format=ProviderStrategy(Reply),
            middleware=[
                ModelCallLimitMiddleware(run_limit=MOST_CALLS, exit_behavior="error"),
                # A broken tool is reported to Gemini, which explains it in plain words
                ToolRetryMiddleware(max_retries=0, on_failure=lambda e: f"The tool failed ({type(e).__name__})."),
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

        written = Written()
        call_id = None
        tokens_in = tokens_out = 0
        try:
            async for chunk, _ in agent.astream({"messages": messages}, stream_mode="messages"):
                if not isinstance(chunk, AIMessageChunk):
                    continue
                if chunk.id != call_id:  # a new Gemini call starts a new reply
                    call_id, written = chunk.id, Written()
                if chunk.usage_metadata:
                    tokens_in += chunk.usage_metadata["input_tokens"]
                    tokens_out += chunk.usage_metadata["output_tokens"]
                for call in chunk.tool_call_chunks:
                    if call.get("name"):
                        yield UsingTool(call["name"])
                for piece in written.add(chunk.text):
                    yield piece
        except StructuredOutputError:
            # LangChain's own message quotes the reply, so it isn't passed on
            raise NoAnswer("Gemini's reply didn't fit the form") from None
        finally:
            # Runs even when you interrupt, because the call may still be billed
            if not tokens_in:
                tokens_in = 2000
            self.spend.record(money.CHAT_MODEL, tokens_in, tokens_out)

        try:
            reply = Reply.model_validate_json(written.raw)
        except ValueError:
            raise NoAnswer("Gemini's reply didn't fit the form") from None
        for piece in written.rest(reply):
            yield piece
        yield Done(reply)


def as_messages(context: Context) -> list:
    messages = [HumanMessage(context.summary)] if context.summary else []
    for heard, said in context.turns:
        messages += [HumanMessage(heard), AIMessage(said)]
    return messages


class Written:
    """Reads a reply while Gemini is still writing it.

    The reply arrives as pieces of JSON, such as '{"mood": "hap'. This picks out
    the mood, and each sentence, as soon as it is complete.
    """

    def __init__(self):
        self.raw = ""
        self.mood_sent = False
        self.used = 0  # characters of the text already passed on

    def add(self, piece: str) -> list[Mood | Sentence]:
        if not piece:
            return []
        self.raw += piece
        so_far = parse_partial_json(self.raw) if self.raw.lstrip().startswith("{") else None
        # The mood is only complete once the next field has started
        if not isinstance(so_far, dict) or "text" not in so_far or not isinstance(so_far["text"], str):
            return []
        return self._new(so_far.get("mood"), so_far["text"], finished="heard" in so_far)

    def rest(self, reply: Reply) -> list[Mood | Sentence]:
        return self._new(reply.mood, reply.text, finished=True)

    def _new(self, mood: str | None, text: str, finished: bool) -> list[Mood | Sentence]:
        out = []
        if mood and not self.mood_sent:
            self.mood_sent = True
            out.append(Mood(mood))
        while True:
            left = text[self.used:]
            end = next(
                (m.end() for m in re.finditer(r"[.!?…]+[\"')\]]*\s+", left) if m.end() >= SHORTEST_PIECE), None
            )
            if end is None:
                break
            self.used += end
            out.append(Sentence(left[:end].strip()))
        if finished and text[self.used:].strip():
            out.append(Sentence(text[self.used:].strip()))
            self.used = len(text)
        return out
