"""Gemini Live 1 with a stand-in for Google: first the model's side, then a whole turn with the board."""

import asyncio
import contextlib
import dataclasses
from types import SimpleNamespace

import pytest
from fastapi.testclient import TestClient
from google.genai import types

import live as live_module
import protocol as p
import spend as money
from app import create_app
from brain import NOT_DONE, UsingTool
from conftest import UTC
from live import Face, Finished, Live, NoSound, Sound, Words, so_far
from memory import Context
from session import WAITING_WORDS
from tools.weather import show_weather
from test_server import RIGHT, SECOND, FakeBrain, FakeVoice, ask, until

TONE = b"\x05\x00" * 1001


# --- live.py ---

def tool_call(name, **args):
    return types.LiveServerMessage(tool_call=types.LiveServerToolCall(
        function_calls=[types.FunctionCall(id=name, name=name, args=args)]))


def content(heard=None, said=None, sound=None, done=None):
    return types.LiveServerMessage(server_content=types.LiveServerContent(
        input_transcription=types.Transcription(text=heard) if heard else None,
        output_transcription=types.Transcription(text=said) if said else None,
        model_turn=types.Content(parts=[types.Part(inline_data=types.Blob(data=sound, mime_type="audio/pcm"))])
        if sound else None,
        turn_complete=done))


def usage(text=1000, audio_out=100):
    return types.LiveServerMessage(usage_metadata=types.UsageMetadata(
        prompt_token_count=text, response_token_count=audio_out,
        prompt_tokens_details=[types.ModalityTokenCount(modality="TEXT", token_count=text)],
        response_tokens_details=[types.ModalityTokenCount(modality="AUDIO", token_count=audio_out)]))


class FakeGoogle:
    """Plays back a list of messages, and keeps what was sent."""

    def __init__(self, messages):
        self.messages = list(messages)
        self.sent, self.responses, self.config = [], [], None

    @contextlib.asynccontextmanager
    async def connect(self, model, config):
        assert model == money.LIVE_MODEL
        self.config = config
        yield self

    async def send_realtime_input(self, **what):
        self.sent.append(next(iter(what)))

    async def send_tool_response(self, function_responses):
        self.responses.append(function_responses)

    async def receive(self):
        if not self.messages:
            await asyncio.sleep(60)
        yield self.messages.pop(0)


def talk(spend, messages, context=None, followup=False, tools=(), board_tools=()):
    google = FakeGoogle(messages)
    model = Live("fake", spend, UTC, list(tools), "Paris, France")
    model.client = SimpleNamespace(aio=SimpleNamespace(live=google), _api_client=model.client._api_client)

    async def mic():
        yield SECOND
        yield SECOND

    async def run():
        return [piece async for piece in model.converse(mic(), context or Context(), followup, list(board_tools))]
    return asyncio.run(run()), google


def test_an_answer(spend):
    pieces, google = talk(spend, [
        content(heard="Hello"), tool_call("show_face", mood="excited"), content(sound=bytes(100)),
        content(said="Hi there!", sound=TONE), content(done=True), ])
    assert google.sent == ["activity_start", "audio", "audio", "activity_end"]
    assert pieces == [Face("excited"), Words("Hi there!"), Sound(TONE),
                      Finished("Hello", "Hi there!", "excited", False, [])]
    assert "You and your person live in Paris, France." in google.config.system_instruction
    assert google.responses[0].scheduling is None  # a silent one would leave Buddy without a word


def test_a_tool(spend):
    def double(number: int) -> int:
        """Doubles it."""
        return number * 2
    pieces, google = talk(spend, [
        content(heard="Double 4"), tool_call("double", number=4), content(said="8.", sound=TONE), content(done=True),
    ], tools=[double])
    assert pieces[0] == UsingTool("double")
    assert google.responses[0].response == {"result": "8"}
    assert pieces[-1].used == [{"name": "double", "args": {"number": 4}, "result": "8"}]
    declared = {f.name: f for f in google.config.tools[0].function_declarations}
    assert declared["double"].behavior == types.Behavior.BLOCKING
    assert declared["stay_quiet"].behavior == types.Behavior.NON_BLOCKING


def test_a_broken_tool_does_not_stop_the_answer(spend):
    def broken() -> str:
        """Breaks."""
        raise ValueError("private words")
    _, google = talk(spend, [tool_call("broken"), content(heard="x", said="Sorry.", sound=TONE, done=True)],
                     tools=[broken])
    assert google.responses[0].response == {"result": "It did not work."}


def test_stay_quiet(spend):
    pieces, google = talk(spend, [content(heard="Mum, dinner?"), tool_call("stay_quiet"), content(done=True)],
                          followup=True)
    assert [type(piece) for piece in pieces] == [Finished] and pieces[0].quiet
    assert google.responses[0].scheduling == types.FunctionResponseScheduling.SILENT


@pytest.mark.parametrize("heard", ["it is sunny in paris today", "[noise]"])
def test_its_own_echo_and_noise_do_nothing(spend, heard):
    done = []

    def set_timer() -> str:
        """Sets it."""
        done.append(1)
    context = Context(turns=[("weather?", "[happy] It is sunny in Paris today.", [])])
    pieces, _ = talk(spend, [content(heard=heard), tool_call("set_timer"), content(said="Hm", sound=TONE),
                             content(done=True)], context, followup=True, board_tools=[set_timer])
    assert [type(piece) for piece in pieces] == [Finished] and pieces[0].quiet and not done


def test_words_that_come_late_are_kept(spend):
    pieces, _ = talk(spend, [content(said="Hi", sound=TONE), content(done=True), content(heard="Hello")])
    assert pieces[-1].heard == "Hello"


def test_a_false_claim_is_noticed(spend):
    pieces, _ = talk(spend, [content(heard="Set a timer", said="Your timer is set!", sound=TONE, done=True)])
    assert pieces[-1].false_claim


def test_no_sound_is_an_error(spend):
    with pytest.raises(NoSound):
        talk(spend, [content(heard="Hello"), content(done=True)])


def test_a_silent_google_is_an_error(spend, monkeypatch):
    monkeypatch.setattr(live_module, "SIGN_WAIT", 0.05)
    with pytest.raises(TimeoutError):
        talk(spend, [])
    assert spend.today() > 0  # a guess, because it was asked


def test_an_unheard_question_is_given_up_at_once(spend, monkeypatch):
    monkeypatch.setattr(live_module, "LATE_WAIT", 60)
    with pytest.raises(NoSound):
        talk(spend, [content(done=True)], followup=True)


def test_the_cost(spend):
    talk(spend, [usage(), content(heard="x", said="Hi", sound=TONE), usage(), content(done=True)])
    assert spend.today() == pytest.approx(2 * (1000 * 0.75 + 100 * 12) / 1_000_000)


def test_cached_tokens_are_cheaper(spend):
    usd = spend.record_live(types.UsageMetadata(
        prompt_token_count=1000, cached_content_token_count=400,
        prompt_tokens_details=[types.ModalityTokenCount(modality="TEXT", token_count=1000)],
        cache_tokens_details=[types.ModalityTokenCount(modality="TEXT", token_count=400)]))
    assert usd == pytest.approx((600 * 0.75 + 400 * 0.0375) / 1_000_000)


def test_the_conversation_goes_along():
    text = so_far(Context("They like tea.", [
        ("Set a timer", "[happy] Done!", [{"name": "set_timer", "args": {"minutes": 5}, "result": "SECRET PAGE"}])]))
    assert "They like tea." in text and "Person: Set a timer" in text and "You: Done!" in text
    assert "set_timer(minutes=5)" in text and "SECRET PAGE" not in text
    assert so_far(Context()) == ""


# --- live_session.py ---

class FakeLive:
    def __init__(self):
        self.behaviour = "reply"
        self.words = "how is the weather"
        self.heard, self.followups, self.contexts = [], [], []
        self.stopped = 0

    async def converse(self, mic, context, followup, board_tools):
        self.followups.append(followup)
        self.contexts.append(context.turns)
        try:
            self.heard.append(b"")
            async for samples in mic:
                self.heard[-1] += samples
            if self.behaviour == "broken":
                raise RuntimeError("private words")
            if self.behaviour == "hang":
                await asyncio.sleep(60)
            if self.behaviour == "quiet":
                yield Finished("mum?", "", "happy", True)
                return
            said, used = "It is sunny. Enjoy it!", []
            if self.behaviour == "timer":
                yield UsingTool("set_timer")
                said = await board_tools[0](minutes=10, label="pasta")
                used = [{"name": "set_timer", "args": {}, "result": said}]
            if self.behaviour == "page":
                show_page = {tool.__name__: tool for tool in board_tools}.get("show_page")
                said = await show_page("weather") if show_page else "I have no pages."
            if self.behaviour == "sleep":
                await {tool.__name__: tool for tool in board_tools}["go_to_sleep"]()
            yield Face("excited")
            if self.behaviour == "slow":
                yield UsingTool("search_web")
                yield UsingTool("get_weather")
                show_weather.get()({"day": "Today", "temp": 12})
            yield Words(said[:8])
            yield Sound(TONE)
            if self.behaviour == "breaks off":
                raise RuntimeError("private words")
            yield Words(said[8:])
            yield Sound(TONE)
            yield Finished(self.words, said, "excited", False, used, self.behaviour == "false claim")
        except asyncio.CancelledError:
            self.stopped += 1
            raise


@pytest.fixture
def server(settings):
    settings = dataclasses.replace(settings, conversation="live")
    brain, voice, model = FakeBrain(), FakeVoice(), FakeLive()
    with TestClient(create_app(settings, brain, voice, model)) as client:
        client.brain, client.voice, client.live = brain, voice, model
        yield client


@pytest.fixture
def board(server):
    with server.websocket_connect("/ws", headers=RIGHT) as ws:
        ws.send_json({"type": "hello", "protocol": 1, "firmware": "test"})
        assert ws.receive_json()["type"] == "hello"
        yield ws


def test_a_whole_turn(server, board):
    ask(board)
    messages, sound = until(board, "reply.end")
    assert [m["type"] for m in messages if m["type"] != "sound"] == [
        "status", "reply.start", "reply.words", "reply.words", "reply.text", "reply.text", "reply.end"]
    assert [m["text"] for m in messages if m["type"] == "reply.words"] == ["It is su", "nny. Enjoy it!"]
    assert [m["text"] for m in messages if m["type"] == "reply.text"] == ["It is sunny.", "Enjoy it!"]
    assert messages[1]["mood"] == "excited" and messages[-1]["listen"] is True
    assert sound == TONE * 2
    assert server.live.heard == [SECOND]
    assert not server.brain.asked and not server.brain.judged and not server.voice.said


def test_the_next_question_remembers_the_last(server, board):
    ask(board, 1)
    until(board, "reply.end")
    ask(board, 2, reason="followup")
    until(board, "reply.end")
    assert server.live.followups == [False, True]
    assert server.live.contexts[1] == [("how is the weather", "[excited] It is sunny. Enjoy it!", [])]


def test_talk_to_someone_else_shows_nothing(server, board):
    server.live.behaviour = "quiet"
    ask(board, reason="followup")
    messages, sound = until(board, "reply.end")
    assert [m["type"] for m in messages] == ["status", "reply.end"]
    assert messages[-1]["listen"] is False and not sound


def test_a_timer_is_confirmed_by_the_board(server, board):
    server.live.behaviour = "timer"
    ask(board)
    messages, _ = until(board, "command")
    assert messages[-1]["name"] == "timer.set"
    board.send_json({"type": "command.result", "id": messages[-1]["id"], "ok": True})
    messages, _ = until(board, "reply.end")
    assert "Done." in [m["text"] for m in messages if m["type"] == "reply.text"][0]


def test_a_page_opens_only_on_a_board_that_has_it(server, board):
    server.live.behaviour = "page"
    ask(board)
    messages, _ = until(board, "reply.end")
    assert "I have no pages." in [m.get("text") for m in messages]

    with server.websocket_connect("/ws", headers=RIGHT) as ws:
        ws.send_json({"type": "hello", "protocol": 1, "firmware": "new", "screens": ["weather", "home", "games"]})
        assert ws.receive_json()["type"] == "hello"
        ask(ws)
        messages, _ = until(ws, "command")
        assert messages[-1]["name"] == "screen.show" and messages[-1]["args"] == {"page": "weather"}
        ws.send_json({"type": "command.result", "id": messages[-1]["id"], "ok": True})
        until(ws, "reply.end")


@pytest.mark.parametrize("behaviour, words", [("sleep", "night night"), ("reply", "You're wrong, go to sleep.")])
def test_go_to_sleep_stops_the_listening(server, board, behaviour, words):
    server.live.behaviour, server.live.words = behaviour, words
    ask(board, 1, reason="followup")
    messages, sound = until(board, "reply.end")
    assert messages[-1]["listen"] is False and sound

    server.live.behaviour, server.live.words = "reply", "how is the weather"
    ask(board, 2)  # "Hey Buddy" wakes him
    assert until(board, "reply.end")[0][-1]["listen"] is True


def test_a_slow_tool_fills_the_silence(server, board):
    server.live.behaviour = "slow"
    ask(board)
    messages, _ = until(board, "reply.end")
    texts = [m["text"] for m in messages if m["type"] == "reply.text"]
    assert texts[0] in WAITING_WORDS and texts[1:] == ["It is sunny.", "Enjoy it!"]
    assert [m["mood"] for m in messages if m["type"] == "reply.start"] == ["curious", "excited"]
    assert messages[1] == {"type": "status", "turn": 1, "state": "using_tool"}  # before it looks like talking
    card = messages.index({"type": "weather", "turn": 1, "day": "Today", "temp": 12})
    assert card < [m.get("mood") for m in messages].index("excited")


def test_if_live_fails_it_answers_in_steps(server, board, caplog):
    server.live.behaviour = "broken"
    ask(board)
    messages, sound = until(board, "reply.end", "error")
    assert messages[-1]["type"] == "reply.end" and sound
    assert server.brain.asked and "private words" not in caplog.text


def test_if_live_missed_a_noise_nothing_is_said(server, board):
    server.live.behaviour, server.brain.behaviour = "broken", "silence"
    ask(board, reason="followup")
    messages, sound = until(board, "reply.end", "error")
    assert messages[-1]["type"] == "reply.end" and messages[-1]["listen"] is False and not sound


def test_if_live_breaks_off_halfway_the_board_is_told(server, board):
    server.live.behaviour = "breaks off"
    ask(board)
    messages, _ = until(board, "reply.end", "error")
    assert messages[-1]["code"] == "model_down" and not server.brain.asked


def test_a_false_claim_is_taken_back(server, board):
    server.live.behaviour = "false claim"
    ask(board)
    messages, _ = until(board, "reply.end")
    assert [m["mood"] for m in messages if m["type"] == "reply.start"] == ["excited", "confused"]
    assert server.voice.said == [NOT_DONE]
    ask(board, 2)
    until(board, "reply.end")
    assert server.live.contexts[1] == []


def test_interrupting(server, board):
    server.live.behaviour = "hang"
    ask(board, 1)
    until(board, "status")
    server.live.behaviour = "reply"
    ask(board, 2)
    messages, _ = until(board, "reply.end")
    assert server.live.stopped == 1 and all(m["turn"] == 2 for m in messages)


def test_a_cancelled_question_closes_the_line(server, board):
    board.send_json({"type": "listen.start", "turn": 1, "reason": "wake"})
    board.send_bytes(p.pack_sound(p.MIC, 1, SECOND))
    board.send_json({"type": "cancel", "turn": 1})
    ask(board, 2)
    until(board, "reply.end")
    assert server.live.stopped == 1


def test_leaving_closes_the_line(server):
    with server.websocket_connect("/ws", headers=RIGHT) as ws:
        ws.send_json({"type": "hello", "protocol": 1, "firmware": "test"})
        ws.receive_json()
        ws.send_json({"type": "listen.start", "turn": 1, "reason": "wake"})
        ws.send_bytes(p.pack_sound(p.MIC, 1, SECOND))
    assert server.live.stopped == 1


def test_the_daily_limit_sends_nothing(server, board):
    server.app.state.spend.daily_limit = 0
    ask(board)
    messages, _ = until(board, "error")
    assert messages[-1]["code"] == "daily_limit" and not server.live.heard


def test_a_click_is_not_a_question(server, board):
    ask(board, sound=SECOND[:1000])
    messages, _ = until(board, "error")
    assert messages[-1]["code"] == "not_understood"
