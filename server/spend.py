"""Keeps track of what the buddy costs, and stops it at a daily limit.

Every paid call is logged with its size and cost, never with what was said.
"""

import time
from datetime import datetime
from zoneinfo import ZoneInfo

from storage import Storage

CHAT_MODEL = "gemini-3.5-flash-lite"
GEMINI_VOICE = "gemini-3.8-flash-lite-tts"
ELEVENLABS_VOICE = "eleven_flash_v2_5"
SEARCH = "search"

SEARCHES_PER_MONTH = 1000  # Tavily's free allowance


def price(service: str, when: datetime) -> tuple[float, float]:
    """US dollars per million units (in, out). Checked 22 Dec 2026.

    Units are tokens for Gemini and characters for ElevenLabs.
    https://aistudio.google.com/docs/pricing and https://elevenlabs.io/pricing/api
    """
    if service == CHAT_MODEL:
        return 0.30, 2.50
    if service == GEMINI_VOICE:  # doubles on 1 January 2027
        return (0.50, 6.00) if when.year < 2027 else (1.00, 12.00)
    if service == ELEVENLABS_VOICE:
        return 40.0, 0.0
    if service == SEARCH:
        return 0.0, 0.0
    raise ValueError(f"No price known for {service}")


class Spend:
    def __init__(self, storage: Storage, daily_limit_usd: float, timezone: ZoneInfo):
        self.storage = storage
        self.daily_limit = daily_limit_usd
        self.timezone = timezone

    def record(self, service: str, amount_in: int = 0, amount_out: int = 0) -> float:
        """Work out the cost of one call, write it down, and return it."""
        price_in, price_out = price(service, datetime.now(self.timezone))
        usd = (amount_in * price_in + amount_out * price_out) / 1_000_000
        self.storage.add_spend(time.time(), service, amount_in, amount_out, usd)
        return usd

    def today(self) -> float:
        midnight = datetime.now(self.timezone).replace(hour=0, minute=0, second=0, microsecond=0)
        return self.storage.spent_since(midnight.timestamp())

    def limit_reached(self) -> bool:
        return self.today() >= self.daily_limit

    def searches_left(self) -> int:
        start = datetime.now(self.timezone).replace(day=1, hour=0, minute=0, second=0, microsecond=0)
        return max(0, SEARCHES_PER_MONTH - self.storage.uses_since(start.timestamp(), SEARCH))
