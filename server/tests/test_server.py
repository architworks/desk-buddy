"""Talks to the whole server as the board would, with a stand-in brain and voice."""

import array
import asyncio
import json
import time

import pytest
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

import protocol as p
import spend as money
from app import create_app
from brain import Done, Heard, Mood, NoAnswer, Reply, Sentence, UsingTool
from conftest import UTC
from session import WAITING_WORDS, loudness
from tools.weather import show_weather

RIGHT = {"Authorization": "Bearer secret"}
SECOND = b"\x01\x00" * p.MIC_RATE


class FakeBrain:
    timezone = UTC

    def __init__(self):
        self.asked = []
        self.stopped = 0
        self.compacted = 0
        self.behaviour = "reply"
        self.for_buddy = True
        self.words = "how is the weather"
        self.judged = 0

    async def listen(self, recording, context, followup):
        self.judged += 1
        await asyncio.sleep(0.05)  # after the answer has started
        if self.for_buddy is None:
            raise ConnectionError
        if self.behaviour == "silence":
            return Heard("", False)
        return Heard(self.words, self.for_buddy or not followup)

    async def compact(self, context):
        self.compacted += 1

    async def answer(self, message, context, extra_tools=()):
        self.asked.append((message, context.turns))
        try:
            if self.behaviour == "hang":
                await asyncio.sleep(60)
            if self.behaviour == "garbled":
                raise NoAnswer
            if self.behaviour == "broken":
                raise RuntimeError("private words")
            said = "It is sunny."
            if self.behaviour == "timer":
                yield UsingTool("set_timer")
                said = await extra_tools[0](minutes=10, label="pasta")
            if self.behaviour == "slow":
                yield UsingTool("get_weather")
                show_weather.get()({"day": "Today", "temp": 12})
            if self.behaviour == "sleep":
                await {tool.__name__: tool for tool in extra_tools}["go_to_sleep"]()
            yield Mood("happy")
            yield Sentence(said)
            yield Sentence("Enjoy it!")
            yield Done(Reply("happy", f"{said} Enjoy it!"))
        except asyncio.CancelledError:
            self.stopped += 1
            raise


class FakeVoice:
    def __init__(self):
        self.broken = False
        self.said = []

    async def speak(self, text, mood):
        self.said.append(text)
        if self.broken:
            raise ConnectionError
        yield b"\x05\x00" * 1001  # an awkward size on purpose
        yield b"\x05\x00" * 1000


@pytest.fixture
def server(settings):
    brain, voice = FakeBrain(), FakeVoice()
    with TestClient(create_app(settings, brain, voice)) as client:
        client.brain, client.voice = brain, voice
        yield client


@pytest.fixture
def board(server):
    with server.websocket_connect("/ws", headers=RIGHT) as ws:
        ws.send_json({"type": "hello", "protocol": 1, "firmware": "test"})
        assert ws.receive_json()["type"] == "hello"
        yield ws


def ask(ws, turn=1, sound=SECOND, reason="wake"):
    ws.send_json({"type": "listen.start", "turn": turn, "reason": reason})
    ws.send_bytes(p.pack_sound(p.MIC, turn, sound))
    ws.send_json({"type": "listen.end", "turn": turn, "reason": "silence"})


def until(ws, *types):
    """Everything up to the first message of one of these types."""
    messages, sound = [], b""
    while True:
        m = ws.receive()
        if m.get("bytes"):
            kind, turn, samples = p.unpack_sound(m["bytes"])
            assert kind == p.SPEAKER and len(samples) <= p.SPEAKER_FRAME_BYTES
            messages.append({"type": "sound", "turn": turn})
            sound += samples
        else:
            messages.append(json.loads(m["text"]))
            if messages[-1]["type"] in types:
                return messages, sound


def test_a_whole_turn(server, board):
    ask(board)
    messages, sound = until(board, "reply.end")
    order = [m["type"] for m in messages if m["type"] != "sound"]
    assert order == ["status", "reply.start", "reply.words", "reply.text", "reply.words", "reply.text", "reply.end"]
    assert "".join(m["text"] for m in messages if m["type"] == "reply.words") == "It is sunny. Enjoy it! "
    assert messages[1]["mood"] == "happy" and messages[-1]["listen"] is True
    assert all(m["turn"] == 1 for m in messages)
    assert sound == b"\x05\x00" * 2001
    assert server.voice.said == ["It is sunny. Enjoy it!"]  # one request, because Google limits them
    assert server.brain.asked[0][0].startswith(b"RIFF")
    assert len(server.brain.asked[0][0]) == len(SECOND) + 44


def test_the_next_question_remembers_the_last(server, board):
    ask(board, 1)
    until(board, "reply.end")
    ask(board, 2)
    until(board, "reply.end")
    assert server.brain.compacted == 2
    assert server.brain.asked[1][1] == [("how is the weather", "[happy] It is sunny. Enjoy it!", [])]


def test_interrupting_stops_the_old_answer(server, board):
    server.brain.behaviour = "hang"
    ask(board, 1)
    until(board, "status")
    server.brain.behaviour = "reply"
    ask(board, 2)
    messages, _ = until(board, "reply.end")
    assert server.brain.stopped == 1
    assert all(m["turn"] == 2 for m in messages)


def test_cancel(server, board):
    server.brain.behaviour = "hang"
    ask(board, 1)
    until(board, "status")
    board.send_json({"type": "cancel", "turn": 1})
    server.brain.behaviour = "reply"
    ask(board, 2)
    until(board, "reply.end")
    assert server.brain.stopped == 1


def test_sound_from_another_turn_is_ignored(server, board):
    board.send_json({"type": "listen.start", "turn": 2, "reason": "wake"})
    board.send_bytes(p.pack_sound(p.MIC, 1, SECOND))
    board.send_bytes(b"\x01")
    board.send_text("nonsense")
    board.send_json({"type": "listen.end", "turn": 2, "reason": "silence"})
    messages, _ = until(board, "error")
    assert messages[-1]["code"] == "not_understood"
    assert server.brain.asked == []


def test_a_very_long_question_is_cut(server, board):
    board.send_json({"type": "listen.start", "turn": 1, "reason": "wake"})
    for _ in range(20):
        board.send_bytes(p.pack_sound(p.MIC, 1, SECOND))
    board.send_json({"type": "listen.end", "turn": 1, "reason": "too_long"})
    until(board, "reply.end")
    assert len(server.brain.asked[0][0]) == 16 * len(SECOND) + 44


def test_daily_limit_sends_nothing(server, board):
    server.app.state.spend.record(money.CHAT_MODEL, 1_000_000)
    ask(board)
    messages, _ = until(board, "error")
    assert messages == [{"type": "error", "turn": 1, "code": "daily_limit"}]
    assert server.brain.asked == [] and server.voice.said == []


@pytest.mark.parametrize("behaviour, code", [("garbled", "not_understood"), ("broken", "model_down")])
def test_a_failing_brain(server, board, caplog, behaviour, code):
    server.brain.behaviour = behaviour
    ask(board)
    messages, _ = until(board, "error")
    assert messages[-1]["code"] == code
    assert "private words" not in caplog.text


def test_a_broken_voice_still_shows_the_words(server, board):
    server.voice.broken = True
    ask(board)
    messages, sound = until(board, "reply.end")
    assert [m["text"] for m in messages if m["type"] == "reply.text"] == ["It is sunny.", "Enjoy it!"]
    assert [m["code"] for m in messages if m["type"] == "error"] == ["voice_down"]
    assert sound == b""


@pytest.mark.parametrize("behaviour, words", [("sleep", "night night"), ("reply", "You're wrong, go to sleep.")])
def test_go_to_sleep_stops_the_listening(server, board, behaviour, words):
    server.brain.behaviour, server.brain.words = behaviour, words
    ask(board, 1, reason="followup")
    messages, sound = until(board, "reply.end")
    assert messages[-1]["listen"] is False and sound

    server.brain.behaviour, server.brain.words = "reply", "how is the weather"
    ask(board, 2)  # "Hey Buddy" wakes him
    assert until(board, "reply.end")[0][-1]["listen"] is True


def test_a_slow_tool_fills_the_silence(server, board):
    server.brain.behaviour = "slow"
    for turn in range(1, 9):
        ask(board, turn)
        messages, _ = until(board, "reply.end")
        assert [m["mood"] for m in messages if m["type"] == "reply.start"] == ["curious", "happy"]
        words = [m["text"] for m in messages if m["type"] == "reply.text"]
        assert words[0] in WAITING_WORDS and words[1:] == ["It is sunny.", "Enjoy it!"]
        assert [m for m in messages if m["type"] == "weather"] == [
            {"type": "weather", "turn": turn, "day": "Today", "temp": 12}]
    # Each waiting phrase is made once, then kept
    waits = [text for text in server.voice.said if text in WAITING_WORDS]
    assert len(waits) == len(set(waits))
    assert not any(words[0] in said for _, said, _ in server.app.state.memory.context().turns)


def test_nothing_said_means_no_follow_up(server, board):
    server.brain.behaviour = "silence"
    ask(board)
    messages, _ = until(board, "reply.end")
    assert messages[-1]["listen"] is False
    assert server.app.state.memory.context().turns == []


def test_a_timer_is_confirmed_by_the_board(server, board):
    server.brain.behaviour = "timer"
    ask(board)
    messages, _ = until(board, "command")
    command = messages[-1]
    assert command["name"] == "timer.set" and command["args"] == {"seconds": 600, "label": "pasta"}
    board.send_json({"type": "command.result", "id": command["id"], "ok": True, "data": {"id": 7}})
    messages, _ = until(board, "reply.end")
    assert 'Done. {"id": 7}' in [m.get("text") for m in messages]


def test_a_silent_board_means_no_timer(server, board):
    server.brain.behaviour = "timer"
    ask(board)
    messages, _ = until(board, "reply.end")
    assert any("did not work" in m.get("text", "") for m in messages)


def test_a_ringing_timer_gets_a_spoken_label(server, board):
    board.send_json({"type": "event", "kind": "timer.rang", "id": 7, "label": "pasta"})
    messages, sound = until(board, "reply.end")
    assert messages[0]["turn"] >= p.FIRST_SERVER_TURN and messages[-1]["listen"] is False
    assert server.voice.said == ["Your pasta timer is ringing!"] and sound


@pytest.mark.parametrize("headers", [{}, {"Authorization": "Bearer wrong"}, {"Authorization": "secret"}])
def test_a_wrong_token_is_refused(server, headers):
    with pytest.raises(WebSocketDisconnect):
        with server.websocket_connect("/ws", headers=headers):
            pass
    assert server.post("/chat", json={"message": "hi"}, headers=headers).status_code in (401, 403)


def test_an_old_board_is_told(server):
    with server.websocket_connect("/ws", headers=RIGHT) as ws:
        ws.send_json({"type": "hello", "protocol": 99, "firmware": "old"})
        assert ws.receive_json()["protocol"] == p.VERSION
        assert ws.receive_json()["code"] == "wrong_protocol"


def test_weather_for_the_screen(server):
    assert server.get("/weather").status_code in (401, 403)
    assert server.get("/weather", headers=RIGHT).status_code == 404  # no home in these settings

    class Weather:
        found = {"updated": 1}

        async def get(self):
            return self.found
    server.app.state.weather = Weather()
    server.app.state.spend.daily_limit = 0  # it's free, so it still works
    assert server.get("/weather", headers=RIGHT).json() == {"updated": 1}
    Weather.found = None
    assert server.get("/weather", headers=RIGHT).status_code == 503


def test_typing(server):
    answer = server.post("/chat", json={"message": "hi"}, headers=RIGHT)
    assert answer.json()["text"] == "It is sunny. Enjoy it!"
    assert server.get("/health").json()["ok"]


def test_a_slow_answer_starts_before_it_is_finished(server, board, monkeypatch):
    import session
    monkeypatch.setattr(session, "GATHER", 0.05)

    async def answer(message, context, extra_tools=()):
        yield Mood("happy")
        yield Sentence("One.")
        yield Sentence("Two.")
        await asyncio.sleep(0.3)
        yield Sentence("Three.")
        yield Done(Reply("happy", "One. Two. Three."))

    server.brain.answer = answer
    ask(board)
    messages, _ = until(board, "reply.end")
    assert server.voice.said == ["One. Two.", "Three."]
    assert [m["text"] for m in messages if m["type"] == "reply.text"] == ["One.", "Two.", "Three."]


def test_long_answers_are_not_sent_too_far_ahead(server, board, monkeypatch):
    import session
    monkeypatch.setattr(session, "SOUND_AHEAD", 0.05)

    async def speak(text, mood):
        for _ in range(2):
            yield b"\x05\x00" * (p.SPEAKER_RATE // 4)

    server.voice.speak = speak
    began = time.monotonic()
    ask(board)
    until(board, "reply.end")
    assert time.monotonic() - began > 0.35  # half a second of sound, 0.05 ahead


@pytest.mark.parametrize("behaviour, for_buddy", [
    ("reply", False), ("slow", False), ("timer", False), ("garbled", False), ("reply", None),
])
def test_talk_to_someone_else_is_ignored(server, board, behaviour, for_buddy):
    server.brain.behaviour, server.brain.for_buddy = behaviour, for_buddy  # None: the judge is broken
    ask(board, reason="followup")
    messages, sound = until(board, "reply.end")
    assert [m["type"] for m in messages] == ["status", "reply.end"]  # no words, and no command to the board
    assert messages[-1]["listen"] is False and sound == b""
    assert server.app.state.memory.context().turns == []


@pytest.mark.parametrize("reason, for_buddy, judged", [("followup", True, 1), ("wake", None, 1), ("wake", False, 1)])
def test_talk_to_buddy_is_answered(server, board, reason, for_buddy, judged):
    server.brain.for_buddy = for_buddy  # None: the judge is broken
    ask(board, reason=reason)
    messages, _ = until(board, "reply.end")
    assert [m["text"] for m in messages if m["type"] == "reply.text"] == ["It is sunny.", "Enjoy it!"]
    assert server.brain.judged == judged


def test_loudness():
    def tone(size):
        return array.array("h", [size, -size] * 8000).tobytes()  # 1 second
    near, far = loudness(tone(8000)), loudness(tone(800))
    assert near - far == pytest.approx(20, abs=0.1)  # a tenth of the size is 20 dB less
    assert loudness(tone(8000) + bytes(32000)) == pytest.approx(near)  # a pause doesn't count
    assert loudness(b"") == loudness(b"\0") == -96
