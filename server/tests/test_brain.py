"""Runs the real agent against a stand-in for Gemini on this computer."""

import asyncio
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest
from conftest import UTC

import brain as brain_module
from brain import MOST_CALLS, Brain, Done, Heard, Mood, NoAnswer, Sentence, UsingTool, Written
from memory import Context
from tools.calculator import calculate
from tools.weather import show_weather
from voice import GeminiVoice

REPLY = "[excited] That is 269.82 exactly. Quite a discount, isn't it?"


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
    pieces = ask(brain, b"RIFFfake", context=Context("They like tea.", [("hello", "Hi!", [])]))

    assert pieces[:4] == [UsingTool("calculate"), Mood("excited"), Sentence("That is 269.82 exactly."),
                          Sentence("Quite a discount, isn't it?")]
    assert isinstance(pieces[4], Done) and pieces[4].reply.tagged() == REPLY

    assert all(path.startswith("/v1beta/") for path in gemini.paths)
    first, second = gemini.asked
    assert "inlineData" in json.dumps(first["contents"][-1])
    assert "tea" in json.dumps(first["contents"][0]) and "hello" in json.dumps(first["contents"][0:2])
    assert "269.82" in json.dumps(second["contents"])
    # 2 calls: 1,000 tokens in each, and the last count of tokens out
    assert spend.today() == pytest.approx((2000 * 0.30 + (10 + 10 * len(words(REPLY))) * 2.50) / 1e6)


def test_it_knows_where_home_is(gemini, spend):
    gemini.answers = [words(REPLY), words(REPLY)]
    ask(Brain("fake", spend, UTC, [], base_url=gemini.url, place="Paris, France"), "where are we?")
    ask(Brain("fake", spend, UTC, [], base_url=gemini.url), "where are we?")
    known, unknown = (json.dumps(asked["systemInstruction"]) for asked in gemini.asked)
    assert "You and your person live in Paris, France. It is now" in known and "live in" not in unknown


def test_compacting(gemini, spend):
    brain = Brain("fake", spend, UTC, [], base_url=gemini.url)
    turns = [(f"question {i}", f"answer {i}", []) for i in range(10)]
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


def test_a_tool_can_reach_the_screen(gemini, spend):
    shown = []

    async def get_weather() -> str:
        """The weather."""
        show_weather.get()({"temp": 12})
        return "12 °C"

    async def look_up():
        show_weather.set(shown.append)
        brain = Brain("fake", spend, UTC, [get_weather], base_url=gemini.url)
        return [piece async for piece in brain.answer("weather?", Context())]
    gemini.answers = [tool_call("get_weather", {}), words(REPLY)]
    asyncio.run(look_up())
    assert shown == [{"temp": 12}]


def test_a_confused_agent_is_stopped(gemini, spend):
    gemini.answers = [tool_call("calculate", {"expression": "1+1"})]
    with pytest.raises(Exception):
        ask(Brain("fake", spend, UTC, [calculate], base_url=gemini.url), "loop")
    assert len(gemini.asked) == MOST_CALLS
    assert spend.today() > 0


def test_an_empty_reply(gemini, spend):
    gemini.answers = [[[{"text": ""}]]]
    with pytest.raises(NoAnswer):
        ask(Brain("fake", spend, UTC, [], base_url=gemini.url), "hi")
    assert spend.today() > 0


@pytest.mark.parametrize("size", [1, 3, 50, 500])
@pytest.mark.parametrize("tag, mood", [("[calm] ", "calm"), ("", "happy"), ("[furious] ", "happy"), (" [Calm]\n", "calm")])
def test_sentences_come_out_whole(size, tag, mood):
    written, out = Written(), []
    text = 'At 5 p.m. it rains 3.5 mm. Take an "umbrella!" Bye'
    raw = tag + text
    for i in range(0, len(raw), size):
        out += written.add(raw[i:i + size])
    out += written.rest()
    assert out[0] == Mood(mood)
    assert " ".join(s.text for s in out[1:]) == text == written.text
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


def test_past_tool_calls_are_shown_to_gemini(gemini, spend):
    # Without them Gemini copies "I've set a timer" and doesn't set the next one
    gemini.answers = [tool_call("calculate", {"expression": "2+2"}), words(REPLY)]
    brain = Brain("fake", spend, UTC, [calculate], base_url=gemini.url)
    done = ask(brain, "What is 2+2?")[-1]
    assert done.used == [{"name": "calculate", "args": {"expression": "2+2"}, "result": "4"}]

    gemini.answers = [words(REPLY)]
    ask(brain, "And again?", Context("", [("What is 2+2?", "Four.", done.used)]))
    past = gemini.asked[-1]["contents"]
    assert [next(iter(c["parts"][0].keys() & {"text", "functionCall", "functionResponse"})) for c in past] == [
        "text", "functionCall", "functionResponse", "text", "text"]
    assert past[1]["parts"][0]["functionCall"]["args"] == {"expression": "2+2"}


def reply(text):
    return words(f"[happy] {text}")


def set_timer(minutes: int) -> str:
    """Start a countdown."""
    return "Done."


def ask_with_timer(gemini, spend, context=Context()):
    brain = Brain("fake", spend, UTC, [calculate], base_url=gemini.url)

    async def collect():
        return [piece async for piece in brain.answer("Set a timer", context, [set_timer])]
    return asyncio.run(collect())


def test_a_false_timer_claim_is_never_spoken(gemini, spend):
    claim = reply("I've started a five minute timer. Good luck with the pasta!")
    gemini.answers = [claim, tool_call("set_timer", {"minutes": 5}), reply("Your timer is running now.")]
    pieces = ask_with_timer(gemini, spend)
    assert [p.text for p in pieces if isinstance(p, Sentence)] == ["Your timer is running now."]
    assert pieces[-1].used[0]["name"] == "set_timer"

    first, retry, after = gemini.asked
    assert "without calling the timer" in json.dumps(retry["contents"][-1])
    forced = retry["toolConfig"]["functionCallingConfig"]  # it has to use a board tool, once
    assert forced["mode"] == "ANY" and forced["allowedFunctionNames"] == ["set_timer"]
    assert "ANY" not in json.dumps([first.get("toolConfig"), after.get("toolConfig")])

    gemini.answers = [claim, reply("There you go, ten seconds running on the clock.")]
    pieces = ask_with_timer(gemini, spend)
    assert [p.text for p in pieces if isinstance(p, Sentence)] == [brain_module.NOT_DONE]
    assert pieces[-1].failed


def test_words_before_the_tool_are_no_false_claim(gemini, spend):
    call = [[{"text": "[happy] Setting a timer now. "}], *tool_call("set_timer", {"minutes": 5})]
    gemini.answers = [call, reply("Your timer is running.")]
    pieces = ask_with_timer(gemini, spend)
    assert [p.text for p in pieces if isinstance(p, Sentence)] == ["Your timer is running."]
    assert len(gemini.asked) == 2


@pytest.mark.parametrize("text, claim", [
    ("I have started a ten-second timer for tea.", True),
    ("Your alarm is set for seven!", True),
    ("Setting a ten second timer for tea now.", True),
    ("The stopwatch has stopped at one minute.", True),
    ("Okay, I've turned the volume down.", True),
    ("I can set a timer or an alarm, and find the news.", False),
    ("How long should the timer be set for?", False),
    ("Done, ten minutes on the clock!", True),
    ("Okay, starting ten minutes now.", True),
    ("टाइमर लगा दिया है।", True),
    ("Boil them for nine minutes and you're done.", False),
    ("It is sunny in London.", False),
])
def test_spotting_a_claim(text, claim):
    assert bool(brain_module.CLAIM.match(text)) == claim


def test_echo():
    assert brain_module.is_echo("Sitting on your desk", "Not much, just sitting on your desk!")
    assert brain_module.is_echo("a high of twenty two degrees", "Sunny, with a high of 22 degrees.")
    assert not brain_module.is_echo("your desk", "Not much, just sitting on your desk!")  # too short to be sure
    assert not brain_module.is_echo("the weather in Pune", "Do you mean the weather in Pune?")
    assert not brain_module.is_echo("what about tomorrow", "It is sunny today.")
    assert not brain_module.is_echo("set a timer for ten minutes", "A timer for five minutes is running.")


@pytest.mark.parametrize("answer, words, wake, followup", [
    ("and tomorrow?\nto Buddy, about the weather\nbuddy", "and tomorrow?", True, True),
    ("Pass me the charger, buddy\nto a friend\nOther.", "Pass me the charger, buddy", True, False),
    ("silence", "", False, False),
    ("That's great\nBuddy's own speaker\necho", "", False, False),
    ("[noise]\nnobody\nother", "", False, False),
    ("No way!\nnot sure\nunclear", "No way!", True, True),  # people mostly do mean Buddy
    ("sitting on your desk\nto Buddy\nbuddy", "", False, False),  # its own voice
    ("", "", True, False),
])
def test_what_is_answered(gemini, spend, answer, words, wake, followup):
    brain = Brain("fake", spend, UTC, [], base_url=gemini.url)
    gemini.answers = [[[{"text": answer}]]]
    context = Context("", [("what's up", "[happy] Not much, just sitting on your desk.", [])])
    for is_followup, expected in ((False, wake), (True, followup)):
        assert asyncio.run(brain.listen(b"RIFFfake", context, is_followup)) == Heard(words, expected)
    assert "Buddy answered: Not much" in json.dumps(gemini.asked[-1])
    assert spend.today() > 0
