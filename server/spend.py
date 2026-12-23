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
LIVE_MODEL = "gemini-live-1"
SEARCH = "search"

SEARCHES_PER_MONTH = 1000  # Tavily's free allowance

# Live 1, in dollars per million tokens: new input, input it remembered, output. Checked 23 Dec 2026.
# https://aistudio.google.com/docs/pricing
LIVE_PRICES = {"TEXT": (0.75, 0.0375, 4.50), "AUDIO": (3.00, 0.15, 12.00)}
LIVE_TOKENS_PER_SECOND = 25
LIVE_INSTRUCTIONS = 2600  # tokens: about what one question sends along, twice because of the tools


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


def _kind(details) -> str:
    kind = details.modality.value if details.modality else "AUDIO"
    return kind if kind in LIVE_PRICES else "AUDIO"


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

    def record_live(self, usage) -> float:
        """The cost of one Live 1 answer, from the token counts that Gemini sends with it."""
        def cost(details, column):
            return sum((d.token_count or 0) * LIVE_PRICES[_kind(d)][column] for d in details or [])
        tokens_in = (usage.prompt_token_count or 0) + (usage.tool_use_prompt_token_count or 0)
        tokens_out = (usage.response_token_count or 0) + (usage.thoughts_token_count or 0)
        usd = cost(usage.prompt_tokens_details, 0) + cost(usage.tool_use_prompt_tokens_details, 0)
        usd += cost(usage.cache_tokens_details, 1) - cost(usage.cache_tokens_details, 0)
        usd += cost(usage.response_tokens_details, 2) + (usage.thoughts_token_count or 0) * LIVE_PRICES["TEXT"][2]
        # Without the details, take the dearest price
        if not usage.prompt_tokens_details:
            usd += tokens_in * LIVE_PRICES["AUDIO"][0]
        if not usage.response_tokens_details:
            usd += (usage.response_token_count or 0) * LIVE_PRICES["AUDIO"][2]
        self.storage.add_spend(time.time(), LIVE_MODEL, tokens_in, tokens_out, usd / 1_000_000)
        return usd / 1_000_000

    def guess_live(self, seconds_in: float, seconds_out: float) -> float:
        """The same, for an answer that was cut off before the counts came."""
        heard, spoken = int(seconds_in * LIVE_TOKENS_PER_SECOND), int(seconds_out * LIVE_TOKENS_PER_SECOND)
        usd = (LIVE_INSTRUCTIONS * LIVE_PRICES["TEXT"][0] + 2 * heard * LIVE_PRICES["AUDIO"][0]
               + spoken * LIVE_PRICES["AUDIO"][2]) / 1_000_000
        self.storage.add_spend(time.time(), LIVE_MODEL, LIVE_INSTRUCTIONS + 2 * heard, spoken, usd)
        return usd

    def today(self) -> float:
        midnight = datetime.now(self.timezone).replace(hour=0, minute=0, second=0, microsecond=0)
        return self.storage.spent_since(midnight.timestamp())

    def limit_reached(self) -> bool:
        return self.today() >= self.daily_limit

    def searches_left(self) -> int:
        start = datetime.now(self.timezone).replace(day=1, hour=0, minute=0, second=0, microsecond=0)
        return max(0, SEARCHES_PER_MONTH - self.storage.uses_since(start.timestamp(), SEARCH))
