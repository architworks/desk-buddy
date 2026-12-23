"""Reads the settings from .env, and says clearly what is wrong with them."""

import os
from dataclasses import dataclass
from pathlib import Path
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

from dotenv import load_dotenv

HERE = Path(__file__).parent


@dataclass(frozen=True)
class Settings:
    gemini_api_key: str
    buddy_token: str
    tavily_api_key: str = ""
    elevenlabs_api_key: str = ""
    elevenlabs_voice_id: str = ""
    voice_provider: str = "gemini"
    conversation: str = "live"
    home: tuple[float, float] | None = None
    home_place: str = ""
    timezone: ZoneInfo = ZoneInfo("UTC")
    daily_limit_usd: float = 0.25
    database: Path = HERE / "buddy.db"


class BadSettings(Exception):
    pass


def load() -> Settings:
    load_dotenv(HERE / ".env")

    def get(name: str, default: str = "") -> str:
        return os.getenv(name, "").strip() or default

    problems = []
    for name in ("GEMINI_API_KEY", "BUDDY_TOKEN"):
        if not get(name):
            problems.append(f"{name} is empty")

    provider = get("VOICE_PROVIDER", "gemini").lower()
    if provider not in ("gemini", "elevenlabs"):
        problems.append("VOICE_PROVIDER must be gemini or elevenlabs")
    if provider == "elevenlabs" and not (get("ELEVENLABS_API_KEY") and get("ELEVENLABS_VOICE_ID")):
        problems.append("the ElevenLabs voice needs ELEVENLABS_API_KEY and ELEVENLABS_VOICE_ID")

    conversation = get("CONVERSATION", "live").lower()
    if conversation not in ("live", "steps"):
        problems.append("CONVERSATION must be live or steps")

    timezone = ZoneInfo("UTC")
    try:
        timezone = ZoneInfo(get("TIMEZONE", "UTC"))
    except (ZoneInfoNotFoundError, ValueError):
        problems.append("TIMEZONE must be a name such as Europe/London")

    home = None
    lat, lon = get("HOME_LAT"), get("HOME_LON")
    if lat or lon:
        try:
            home = (float(lat), float(lon))
        except ValueError:
            problems.append("HOME_LAT and HOME_LON must both be numbers")

    limit = 0.0
    try:
        limit = float(get("DAILY_LIMIT_USD", "0.25"))
    except ValueError:
        problems.append("DAILY_LIMIT_USD must be a number")

    if problems:
        raise BadSettings("Fix server/.env: " + "; ".join(problems))

    return Settings(
        gemini_api_key=get("GEMINI_API_KEY"),
        buddy_token=get("BUDDY_TOKEN"),
        tavily_api_key=get("TAVILY_API_KEY"),
        elevenlabs_api_key=get("ELEVENLABS_API_KEY"),
        elevenlabs_voice_id=get("ELEVENLABS_VOICE_ID"),
        voice_provider=provider,
        conversation=conversation,
        home=home,
        home_place=get("HOME_PLACE"),
        timezone=timezone,
        daily_limit_usd=limit,
    )
