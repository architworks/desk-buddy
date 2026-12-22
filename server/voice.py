"""Turns text into speech. Both voices give 24 kHz, 16-bit, one-channel sound."""

from collections.abc import AsyncIterator
from contextlib import aclosing
from typing import Protocol

import httpx
from google import genai

import spend as money
from config import Settings
from protocol import SPEAKER_RATE

GEMINI_VOICE_NAME = "Puck"
TOKENS_PER_SECOND = 25  # how Gemini counts the sound it makes


class Voice(Protocol):
    def speak(self, text: str, mood: str) -> AsyncIterator[bytes]: ...


class Remembering:
    """Keeps the sound of a few stock phrases, so they play at once and cost nothing again."""

    def __init__(self, voice: Voice, phrases: tuple[str, ...]):
        self.voice = voice
        self.phrases = phrases
        self.kept: dict[str, bytes] = {}

    async def speak(self, text: str, mood: str) -> AsyncIterator[bytes]:
        if text in self.kept:
            yield self.kept[text]
            return
        sound = b""
        async with aclosing(self.voice.speak(text, mood)) as pieces:
            async for piece in pieces:
                sound += piece
                yield piece
        if text in self.phrases:
            self.kept[text] = sound


class GeminiVoice:
    def __init__(self, key: str, spend: money.Spend, base_url: str | None = None):
        # The voice settings below only exist in v1beta, and the library would pick v1
        options = {"api_version": "v1beta", "base_url": base_url}
        self.client = genai.Client(api_key=key, http_options=options)
        self.spend = spend

    async def speak(self, text: str, mood: str) -> AsyncIterator[bytes]:
        sent = 0
        usage = None
        accepted = False
        try:
            stream = await self.client.aio.models.generate_content_stream(
                model=money.GEMINI_VOICE,
                contents=[{"role": "user", "parts": [
                    {"text": text, "speech_metadata": {"style": f"warm and friendly, sounding {mood}"}},
                ]}],
                config={
                    "response_modalities": ["AUDIO"],
                    "speech_config": {"voice_config": {"voice": GEMINI_VOICE_NAME}},
                },
            )
            async for chunk in stream:
                accepted = True
                usage = chunk.usage_metadata or usage
                for part in chunk.parts or []:
                    if part.inline_data and part.inline_data.data:
                        sound = part.inline_data.data
                        if sent == 0 and sound[:4] == b"RIFF":  # a WAV header, not sound
                            sound = sound[sound.index(b"data") + 8:]
                        sent += len(sound)
                        yield sound
        finally:
            # Runs even when you interrupt. What was already made still costs money.
            # A request Google refused costs nothing.
            made = -(-sent * TOKENS_PER_SECOND // (SPEAKER_RATE * 2))
            tokens_in = (usage and usage.prompt_token_count) or len(text) // 3 + 10
            tokens_out = max(made, (usage and usage.candidates_token_count) or 0)
            if accepted:
                self.spend.record(money.GEMINI_VOICE, tokens_in, tokens_out)
        if sent == 0:
            raise RuntimeError("Gemini returned no sound")


class ElevenLabsVoice:
    def __init__(self, http: httpx.AsyncClient, key: str, voice_id: str, spend: money.Spend):
        self.http = http
        self.key = key
        self.url = f"https://api.elevenlabs.io/v1/text-to-speech/{voice_id}/stream"
        self.spend = spend

    async def speak(self, text: str, mood: str) -> AsyncIterator[bytes]:
        async with self.http.stream(
            "POST", self.url,
            params={"output_format": "pcm_24000"},
            headers={"xi-api-key": self.key},
            json={"text": text, "model_id": money.ELEVENLABS_VOICE},
        ) as answer:
            answer.raise_for_status()
            self.spend.record(money.ELEVENLABS_VOICE, len(text))  # charged per character
            async for sound in answer.aiter_bytes():
                yield sound


def make_voice(settings: Settings, http: httpx.AsyncClient, spend: money.Spend) -> Voice:
    if settings.voice_provider == "elevenlabs":
        return ElevenLabsVoice(http, settings.elevenlabs_api_key, settings.elevenlabs_voice_id, spend)
    return GeminiVoice(settings.gemini_api_key, spend)
