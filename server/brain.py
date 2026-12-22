"""Turns a message into a short reply and a mood, using Gemini."""

import os
from typing import Literal

from google import genai
from pydantic import BaseModel, Field

import spend

MODEL = "gemini-3.5-flash-lite"

PERSONALITY = """You are Buddy, a small, warm, slightly cheeky robot who lives on a desk.
Your words are spoken aloud, so use plain sentences: no lists, emoji or markdown.
Reply in one or two short sentences.
You cannot look anything up. If you don't know something, such as today's weather, say so."""


class Reply(BaseModel):
    """The form Gemini has to fill in."""

    # These names match the moods in firmware/main/moods.c. The ones the board
    # picks by itself (idle, thinking, asleep, busy...) are left out.
    mood: Literal[
        "happy", "calm", "excited", "content", "shy", "wink", "curious",
        "confused", "focused", "surprised", "bored", "sad", "grumpy", "sleepy",
    ] = Field(description="The face to show while saying the reply.")
    text: str = Field(description="What Buddy says out loud.")


def think(message: str) -> tuple[Reply, float]:
    """Ask Gemini for a reply. Returns the reply and its cost in dollars."""
    client = genai.Client(api_key=os.environ["GEMINI_API_KEY"])
    result = client.interactions.create(
        model=MODEL,
        system_instruction=PERSONALITY,
        input=message,
        response_format={
            "type": "text",
            "mime_type": "application/json",
            "schema": Reply.model_json_schema(),
        },
        # Thinking is billed as output, so keep it minimal. The token cap stops
        # a runaway reply from running up a bill.
        generation_config={"thinking_level": "minimal", "max_output_tokens": 300},
        # Google stores each exchange unless we say not to.
        store=False,
    )

    # Record the cost before reading the reply: a garbled one still costs money.
    usage = result.usage
    usd = spend.record(
        MODEL,
        usage.total_input_tokens or 0,
        (usage.total_output_tokens or 0) + (usage.total_thought_tokens or 0),
    )
    return Reply.model_validate_json(result.output_text or ""), usd
