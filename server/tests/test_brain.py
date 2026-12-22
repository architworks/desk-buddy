"""Runs the real agent against a stand-in for Gemini on this computer."""

import asyncio
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from conftest import UTC

from brain import MOST_CALLS, Brain, Done, Mood, NoAnswer, Sentence, UsingTool, Written
from memory import Context
from tools.calculator import calculate
from voice import GeminiVoice

REPLY = json.dumps({"mood": "excited", "text": "That is 269.82 exactly. Quite a discount, isn't it?",
                    "heard": "what's 18 percent of 1499"})


@pytest.fixture
def gemini():
    """Answers with whatever the test puts in .answers, and keeps what it was asked."""

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            server.paths.append(self.path)
            server.asked.append(json.loads(self.rfile.read(int(self.headers["content-length"]))))
            answer = server.answers.pop(0) if len(server.answers) > 1 else server.answers[0]
            self.send_response(200)
            if "stream" not in self.path:
                self.send_header("content-type", "application/json")
                self.end_headers()
                whole = {"candidates": [{"content": {"role": "model", "parts": sum(answer, [])}, "finishReason": "STOP"}],
                         "modelVersion": "gemini-3.5-flash-lite",
                         "usageMetadata": {"promptTokenCount": 500, "candidatesTokenCount": 40, "totalTokenCount": 540}}
                self.wfile.write(json.dumps(whole).encode())
                return
            self.send_header("content-type", "text/event-stream")
            self.end_headers()
            for i, parts in enumerate(answer):
                chunk = {"candidates": [{"content": {"role": "model", "parts": parts}, "index": 0}],
                         "usageMetadata": {"promptTokenCount": 1000, "candidatesTokenCount": 10 * (i + 1),
                                           "totalTokenCount": 1000 + 10 * (i + 1)}}
                if i == len(answer) - 1:
                    chunk["candidates"][0]["finishReason"] = "STOP"
                self.wfile.write(b"data: " + json.dumps(chunk).encode() + b"\n\n")

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.asked, server.answers, server.paths = [], [], []
    server.url = f"http://127.0.0.1:{server.server_port}"
    threading.Thread(target=server.serve_forever, daemon=True).start()
    yield server
    server.shutdown()


def tool_call(name, args):
    return [[{"functionCall": {"name": name, "args": args}, "thoughtSignature": "c2ln"}]]


def words(text, size=7):
    return [[{"text": text[i:i + size]}] for i in range(0, len(text), size)]


def ask(brain, message, context=Context()):
    async def collect():
        return [piece async for piece in brain.answer(message, context)]
    return asyncio.run(collect())


def test_recording_tool_and_reply_together(gemini, spend):
    gemini.answers = [tool_call("calculate", {"expression": "1499*18/100"}), words(REPLY)]
    brain = Brain("fake", spend, UTC, [calculate], base_url=gemini.url)
    pieces = ask(brain, b"RIFFfake", context=Context("They like tea.", [("hello", "Hi!")]))

    assert pieces[:4] == [UsingTool("calculate"), Mood("excited"), Sentence("That is 269.82 exactly."),
                          Sentence("Quite a discount, isn't it?")]
    assert isinstance(pieces[4], Done) and pieces[4].reply.heard.startswith("what's 18")

    assert all(path.startswith("/v1beta/") for path in gemini.paths)
    first, second = gemini.asked
    assert "inlineData" in json.dumps(first["contents"][-1])
    assert "tea" in json.dumps(first["contents"][0]) and "hello" in json.dumps(first["contents"][0:2])
    assert "269.82" in json.dumps(second["contents"])
    fields = first["generationConfig"]
    assert "responseJsonSchema" in fields or "responseSchema" in fields
    # 2 calls: 1,000 tokens in each, and the last count of tokens out
    assert spend.today() == pytest.approx((2000 * 0.30 + (10 + 10 * len(words(REPLY))) * 2.50) / 1e6)


def test_compacting(gemini, spend):
    brain = Brain("fake", spend, UTC, [], base_url=gemini.url)
    turns = [(f"question {i}", f"answer {i}") for i in range(10)]
    assert asyncio.run(brain.compact(Context("", turns[:9]))) is None
    assert gemini.asked == [] and spend.today() == 0

    gemini.answers = [words("They have a dog called Biscuit.")]
    summary, folded = asyncio.run(brain.compact(Context("", turns)))
    assert "Biscuit" in summary and folded == 4
    sent = json.dumps(gemini.asked[0])
    assert "question 3" in sent and "question 4" not in sent
    assert spend.today() > 0

    # Next time, the old summary is folded into the new one
    summary, folded = asyncio.run(brain.compact(Context(summary, turns)))
    assert "Biscuit" in json.dumps(gemini.asked[1]) and folded == 4


def test_a_broken_tool_is_explained_to_gemini(gemini, spend):
    def get_weather() -> str:
        """The weather."""
        raise ConnectionError("secret address")

    gemini.answers = [tool_call("get_weather", {}), words(REPLY)]
    pieces = ask(Brain("fake", spend, UTC, [get_weather], base_url=gemini.url), "weather?")
    assert isinstance(pieces[-1], Done)
    assert "The tool failed (ConnectionError)" in json.dumps(gemini.asked[1])
    assert "secret address" not in json.dumps(gemini.asked[1])


def test_a_confused_agent_is_stopped(gemini, spend):
    gemini.answers = [tool_call("calculate", {"expression": "1+1"})]
    with pytest.raises(Exception):
        ask(Brain("fake", spend, UTC, [calculate], base_url=gemini.url), "loop")
    assert len(gemini.asked) == MOST_CALLS
    assert spend.today() > 0


def test_a_garbled_reply(gemini, spend):
    gemini.answers = [words("sorry, no JSON today")]
    with pytest.raises(NoAnswer):
        ask(Brain("fake", spend, UTC, [], base_url=gemini.url), "hi")
    assert spend.today() > 0


@pytest.mark.parametrize("size", [1, 3, 50, 500])
def test_sentences_come_out_whole(size):
    written, out = Written(), []
    text = 'At 5 p.m. it rains 3.5 mm. Take an "umbrella!" Bye'
    raw = json.dumps({"mood": "calm", "text": text, "heard": "x"})
    for i in range(0, len(raw), size):
        out += written.add(raw[i:i + size])
    assert out[0] == Mood("calm")
    assert " ".join(s.text for s in out[1:]) == text
    assert out[1].text.endswith("mm.")


def test_gemini_voice(gemini, spend):
    import base64
    sound = base64.b64encode(b"\x01\x00" * 24000).decode()
    gemini.answers = [[[{"inlineData": {"mimeType": "audio/l16", "data": sound}}]]]

    async def speak():
        return b"".join([s async for s in GeminiVoice("fake", spend, base_url=gemini.url).speak("Hello!", "happy")])

    assert asyncio.run(speak()) == b"\x01\x00" * 24000
    assert "happy" in json.dumps(gemini.asked[0])
    assert spend.today() > 25 * 6 / 1e6  # one second is 25 tokens
    assert gemini.paths[0].startswith("/v1beta/")  # the voice settings aren't in v1
