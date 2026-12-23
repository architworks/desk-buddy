"""The buddy's server. Run it with: python app.py"""

import asyncio
import hmac
import json
import logging
from contextlib import asynccontextmanager
from datetime import datetime

import httpx
import uvicorn
from fastapi import BackgroundTasks, Depends, FastAPI, HTTPException, WebSocket
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer
from pydantic import BaseModel, Field, ValidationError

import config
import protocol
from brain import Brain, Done, UsingTool
from live import Live
from live_session import LiveSession
from memory import Memory
from session import WAITING_WORDS, Session
from spend import Spend
from storage import Storage
from tools.calculator import calculate
from tools.clock import clock_rule, time_elsewhere
from tools.search import search_tool
from tools.weather import HomeWeather, weather_tool
from voice import Remembering, Voice, make_voice

VERSION = (config.HERE / "version.txt").read_text().strip()
HELLO_WAIT = 5  # seconds

log = logging.getLogger("uvicorn.error")


class ChatIn(BaseModel):
    message: str = Field(min_length=1, max_length=500, examples=["What is 18% of 1,499?"])


class ChatOut(BaseModel):
    mood: str
    text: str
    tools_used: list[str]
    cost_usd: float
    spent_today_usd: float


def create_app(settings: config.Settings | None = None, brain: Brain | None = None,
               voice: Voice | None = None, live: Live | None = None) -> FastAPI:
    """Build the server. Tests pass in a stand-in brain, voice and live model."""

    @asynccontextmanager
    async def life(app: FastAPI):
        s = settings or config.load()
        storage = Storage(s.database)
        # Opening a secure connection takes up to a second, so keep them open between questions
        async with httpx.AsyncClient(timeout=10, limits=httpx.Limits(keepalive_expiry=300)) as http:
            app.state.settings = s
            app.state.spend = spend = Spend(storage, s.daily_limit_usd, s.timezone)
            app.state.memory = Memory(storage)
            tools = [
                time_elsewhere,
                calculate,
                weather_tool(http, s.home, s.timezone),
                search_tool(http, s.tavily_api_key, spend),
            ]
            app.state.brain = brain or Brain(s.gemini_api_key, spend, s.timezone, tools, place=s.home_place)
            app.state.live = live or Live(s.gemini_api_key, spend, s.timezone, tools, s.home_place)
            app.state.weather = HomeWeather(http, s.home, s.timezone) if s.home else None
            app.state.voice = Remembering(voice or make_voice(s, http, spend), WAITING_WORDS)
            yield
        storage.close()

    app = FastAPI(title="Desk buddy", version=VERSION, lifespan=life)

    def right_token(given: str) -> bool:
        # compare_digest takes the same time however wrong the guess is
        return hmac.compare_digest(given.encode(), app.state.settings.buddy_token.encode())

    def check_token(given: HTTPAuthorizationCredentials = Depends(HTTPBearer())) -> None:
        if not right_token(given.credentials):
            raise HTTPException(401, "Wrong token")

    @app.get("/health")
    def health() -> dict:
        return {"ok": True, "version": VERSION}

    @app.get("/weather", dependencies=[Depends(check_token)])
    async def weather() -> dict:
        """The weather at home, for the board's screen. Costs nothing, so it ignores the daily limit."""
        if app.state.weather is None:
            raise HTTPException(404, "The home location isn't set")
        found = await app.state.weather.get()
        if found is None:
            raise HTTPException(503, "No weather right now")
        return found

    @app.post("/chat", dependencies=[Depends(check_token)])
    async def chat(body: ChatIn, later: BackgroundTasks) -> ChatOut:
        """Type to Buddy, without a voice. Shares its memory with the board."""
        state = app.state
        if state.spend.limit_reached():
            raise HTTPException(429, f"Today's ${state.spend.daily_limit:.2f} limit is used up")
        before = state.spend.today()
        used, done = [], None
        try:
            async for piece in state.brain.answer(body.message, state.memory.context()):
                if isinstance(piece, UsingTool):
                    used.append(piece.name)
                elif isinstance(piece, Done):
                    done = piece
        except Exception as error:
            log.error("Gemini call failed: %s", type(error).__name__)
            raise HTTPException(502, f"Gemini call failed: {type(error).__name__}")
        reply = done.reply
        state.memory.add(body.message, reply.tagged(), done.used)
        later.add_task(state.memory.compact, state.brain)
        today = state.spend.today()
        return ChatOut(mood=reply.mood, text=reply.text, tools_used=used,
                       cost_usd=round(today - before, 6), spent_today_usd=round(today, 6))

    @app.websocket("/ws")
    async def board(socket: WebSocket) -> None:
        scheme, _, token = socket.headers.get("authorization", "").partition(" ")
        if scheme.lower() != "bearer" or not right_token(token):
            await socket.close()  # refused before the connection opens
            return
        await socket.accept()

        try:
            async with asyncio.timeout(HELLO_WAIT):
                hello = protocol.Hello.model_validate_json(await socket.receive_text())
        except (TimeoutError, ValidationError, KeyError):
            await socket.close(4000, "expected hello")
            return
        s = app.state.settings
        await socket.send_text(json.dumps({
            "type": "hello", "protocol": protocol.VERSION, "server": VERSION,
            "time": int(datetime.now().timestamp()), "timezone": str(s.timezone),
            "clock_rule": clock_rule(str(s.timezone)),
        }))
        if hello.protocol != protocol.VERSION:
            await socket.send_text(json.dumps({"type": "error", "turn": 0, "code": "wrong_protocol"}))
            await socket.close(4001, "wrong protocol")
            return

        log.info("Board connected, firmware %s, conversation: %s", hello.firmware, s.conversation)
        parts = (socket, app.state.brain, app.state.voice, app.state.memory, app.state.spend)
        session = LiveSession(*parts, app.state.live) if s.conversation == "live" else Session(*parts)
        session.screens = hello.screens
        await session.run()
        log.info("Board disconnected")

    return app


app = create_app()

if __name__ == "__main__":
    try:
        config.load()
    except config.BadSettings as problem:
        raise SystemExit(str(problem))
    # 0.0.0.0 lets the board reach this computer over Wi-Fi
    uvicorn.run(app, host="0.0.0.0", port=8000, ws_ping_interval=15, ws_ping_timeout=30, ws_max_size=65536)
