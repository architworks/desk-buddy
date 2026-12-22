"""The buddy's server. Run it with: uvicorn app:app --reload"""

import logging
import os
from pathlib import Path

from dotenv import load_dotenv
from fastapi import FastAPI, HTTPException
from pydantic import BaseModel, Field

import brain
import spend

HERE = Path(__file__).parent
load_dotenv(HERE / ".env")

log = logging.getLogger("uvicorn.error")
app = FastAPI(title="Desk buddy", version=(HERE / "version.txt").read_text().strip())


class ChatIn(BaseModel):
    message: str = Field(min_length=1, max_length=500, examples=["Tell me a fun fact"])


class ChatOut(BaseModel):
    mood: str
    text: str
    cost_usd: float
    spent_today_usd: float


@app.post("/chat")
def chat(body: ChatIn) -> ChatOut:
    if not os.getenv("GEMINI_API_KEY"):
        raise HTTPException(500, "GEMINI_API_KEY is missing from server/.env")
    if spend.limit_reached():
        raise HTTPException(429, f"Today's ${spend.daily_limit():.2f} limit is used up")

    try:
        reply, usd = brain.think(body.message)
    except Exception as error:
        log.exception("Gemini call failed")
        raise HTTPException(502, f"Gemini call failed: {type(error).__name__}. See the terminal.")

    today = spend.spent_today()
    log.info("%s | $%.6f | today $%.6f", reply.mood, usd, today)
    return ChatOut(mood=reply.mood, text=reply.text, cost_usd=round(usd, 6), spent_today_usd=round(today, 6))
