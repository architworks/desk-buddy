"""Keeps track of what the buddy costs, and stops it at a daily limit.

Each paid call adds one line to spend.jsonl. The line holds token counts and
cost, never what was said. On Gemini's free tier the cost is what the call
would have cost on the paid tier.
"""

import json
import os
from datetime import datetime
from pathlib import Path

LOG = Path(__file__).parent / "spend.jsonl"

# US dollars per million tokens: (input, output). Checked 22 Dec 2026 at
# https://aistudio.google.com/docs/pricing
PRICES = {
    "gemini-3.5-flash-lite": (0.30, 2.50),
}


def daily_limit() -> float:
    return float(os.getenv("DAILY_LIMIT_USD", "0.10"))


def spent_today() -> float:
    if not LOG.exists():
        return 0.0
    today = datetime.now().date().isoformat()
    rows = (json.loads(line) for line in LOG.read_text().splitlines())
    return sum(row["usd"] for row in rows if row["time"].startswith(today))


def limit_reached() -> bool:
    return spent_today() >= daily_limit()


def record(model: str, tokens_in: int, tokens_out: int) -> float:
    """Work out the cost of one call, write it down, and return it."""
    price_in, price_out = PRICES[model]
    usd = (tokens_in * price_in + tokens_out * price_out) / 1_000_000
    row = {
        "time": datetime.now().isoformat(timespec="seconds"),
        "model": model,
        "tokens_in": tokens_in,
        "tokens_out": tokens_out,
        "usd": round(usd, 8),
    }
    with LOG.open("a") as f:
        f.write(json.dumps(row) + "\n")
    return usd
