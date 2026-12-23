import asyncio
import json
from datetime import date, datetime
from typing import get_args
from zoneinfo import ZoneInfo

import httpx
import pytest
from conftest import UTC

import spend as money
from tools import weather
from tools.calculator import calculate
from tools.clock import clock_rule, time_elsewhere
from tools.screen import screen_tools
from tools.search import search_tool
from tools.sleep import told_to_sleep
from tools.timers import timer_tools
from tools.volume import volume_tool
from tools.weather import HomeWeather, day_name, show_weather, weather_tool, which_day


@pytest.mark.parametrize("sum, answer", [
    ("1499 * 18 / 100", "269.82"), ("0.1 + 0.2", "0.3"), ("-(2 + 3) * 4", "-20"),
    ("100", "100"), ("10 / 3", "3.33333333"), ("1/0", "You can't divide by zero."),
])
def test_calculator(sum, answer):
    assert calculate(sum) == answer


@pytest.mark.parametrize("sum", ["__import__('os')", "2 ** 9999999", "a + 1", "", "'x' * 9", "True + 1", "(" * 150])
def test_calculator_only_does_sums(sum):
    assert calculate(sum).startswith("I can only")


def test_clock():
    assert ":" in time_elsewhere("Asia/Tokyo")
    for bad in ("Nowhere/Land", "../../etc/passwd", ""):
        assert "not a timezone" in time_elsewhere(bad)


def test_which_day():
    wednesday = date(2026, 12, 23)
    assert which_day("tomorrow", wednesday) == date(2026, 12, 24)
    assert which_day("Sunday", wednesday) == date(2026, 12, 27)
    assert which_day("2026-12-30", wednesday) == date(2026, 12, 30)
    assert which_day("someday", wednesday) is None


def web(handler) -> httpx.AsyncClient:
    return httpx.AsyncClient(transport=httpx.MockTransport(handler))


def forecast(request):
    if request.url.host.startswith("geocoding"):
        name = request.url.params["name"]
        found = [{"name": "Paris", "country": "France", "latitude": 48.9, "longitude": 2.4, "timezone": "Europe/Paris"}]
        return httpx.Response(200, json={"results": found} if name == "Paris" else {})
    return httpx.Response(200, json={
        "current": {"temperature_2m": 11.6, "weather_code": 2, "is_day": 0},
        "daily": {"weather_code": [61], "temperature_2m_max": [14.2], "temperature_2m_min": [8.0],
                  "precipitation_probability_max": [70]},
    })


def test_weather():
    get = weather_tool(web(forecast), home=(51.5, -0.1), timezone=UTC)
    today = asyncio.run(get())
    assert "home" in today and "light rain" in today and "8 to 14 °C" in today and "right now 12" in today
    assert "right now" not in asyncio.run(get("tomorrow"))
    assert "Paris, France" in asyncio.run(get(city="Paris"))
    assert "can't find" in asyncio.run(get(city="Zzz"))
    assert "only have forecasts" in asyncio.run(get("2031-01-01"))


def test_weather_without_home():
    assert "isn't set" in asyncio.run(weather_tool(web(forecast), None, UTC)())


def test_the_weather_he_looks_up_goes_to_the_screen():
    get, shown = weather_tool(web(forecast), home=(51.5, -0.1), timezone=UTC), []

    async def look_up():
        show_weather.set(shown.append)
        await get()
        await get("tomorrow", "Paris")
        await get(city="Zzz")
    asyncio.run(look_up())
    assert shown == [
        {"day": "Today", "city": "", "sky": "partly_cloudy", "daylight": False, "temp": 12, "high": 14, "low": 8, "rain": 70},
        {"day": "Tomorrow", "city": "Paris", "sky": "rain", "daylight": True, "temp": None, "high": 14, "low": 8, "rain": 70},
    ]


def test_day_name():
    wednesday = date(2026, 12, 23)
    names = [day_name(date(2026, 12, day), wednesday) for day in (23, 24, 27, 30)]
    assert names == ["Today", "Tomorrow", "Sunday", "30 December"]


def home_forecast(request):
    return httpx.Response(200, json={
        "current": {"time": "2026-12-23T19:30", "interval": 900, "temperature_2m": 21.4, "apparent_temperature": 20.6,
                    "relative_humidity_2m": 48, "wind_speed_10m": 9.2, "weather_code": 1, "is_day": 0},
        "hourly": {"time": ["2026-12-23T19:00", "2026-12-23T20:00"], "temperature_2m": [21.4, -0.4],
                   "precipitation_probability": [10, None], "weather_code": [81, 95], "is_day": [0, 0]},
        "daily": {"time": ["2026-12-23"], "weather_code": [45], "temperature_2m_max": [24.1],
                  "temperature_2m_min": [12.2], "precipitation_probability_max": [10],
                  "sunrise": ["2026-12-23T07:00"], "sunset": ["2026-12-23T18:00"]},
    })


def test_weather_for_the_screen():
    found = asyncio.run(HomeWeather(web(home_forecast), (1, 2), ZoneInfo("Asia/Kolkata")).get())
    assert found["now"] == {"temp": 21, "feels": 21, "humidity": 48, "wind": 9, "sky": "clear",
                            "words": "mostly clear", "daylight": False}
    assert [hour["sky"] for hour in found["hours"]] == ["rain", "storm"] and found["hours"][1]["rain"] is None
    day = found["days"][0]
    assert day["date"] == "2026-12-23" and day["sky"] == "fog" and day["sunset"] - day["sunrise"] == 11 * 3600
    assert datetime.fromtimestamp(day["sunrise"], UTC).strftime("%H:%M") == "01:30"
    assert set(weather.KIND) == set(weather.SKY)


def test_weather_for_the_screen_survives_an_outage(monkeypatch):
    asked = []

    def flaky(request):
        asked.append(1)
        return home_forecast(request) if len(asked) == 1 else httpx.Response(500)
    home, now = HomeWeather(web(flaky), (1, 2), UTC), [1798000000]
    monkeypatch.setattr(weather.time, "time", lambda: now[0])
    first = asyncio.run(home.get())
    assert asyncio.run(home.get()) is first and len(asked) == 1  # still fresh
    now[0] += weather.FRESH
    assert asyncio.run(home.get()) is first and len(asked) == 2


def test_no_weather_at_all():
    assert asyncio.run(HomeWeather(web(lambda r: httpx.Response(500)), (1, 2), UTC).get()) is None


def test_search(spend):
    asked = []

    def tavily(request):
        asked.append((request.headers["authorization"], json.loads(request.content)))
        return httpx.Response(200, json={"results": [{"title": "Big news", "content": "word " * 400}]})

    text = asyncio.run(search_tool(web(tavily), "key", spend)("rockets", kind="news", since="day"))
    assert "Big news" in text and len(text) < 700
    header, body = asked[0]
    assert header == "Bearer key"
    assert body["topic"] == "news" and body["time_range"] == "day" and body["search_depth"] == "basic"
    assert spend.searches_left() == money.SEARCHES_PER_MONTH - 1


def test_search_stops_at_the_free_limit(spend, monkeypatch):
    monkeypatch.setattr(money, "SEARCHES_PER_MONTH", 0)
    text = asyncio.run(search_tool(web(lambda r: pytest.fail("searched anyway")), "key", spend)("x"))
    assert "used up" in text


def test_timers():
    sent = []

    async def send(name, args):
        sent.append((name, args))
        return "Done."

    set_timer, set_alarm, _, cancel, stopwatch = timer_tools(send, UTC)
    asyncio.run(set_timer(minutes=10, label="pasta"))
    assert sent[-1] == ("timer.set", {"seconds": 600, "label": "pasta"})
    assert "between" in asyncio.run(set_timer())
    asyncio.run(set_alarm(7, repeat=["mon", "tue"]))
    assert sent[-1][1]["repeat"] == ["mon", "tue"] and sent[-1][1]["date"] is None
    asyncio.run(set_alarm(7))
    assert sent[-1][1]["date"]
    assert "isn't a time" in asyncio.run(set_alarm(25))
    asyncio.run(stopwatch("start"))
    assert sent[-1][0] == "stopwatch.start"


@pytest.mark.parametrize("kind, which, cancelled, said", [
    ("alarm", "", [3], "Done."),
    ("timer", "Pasta", [1], "Done."),
    ("timer", "2", [2], "Done."),
    ("timer", "all", [1, 2], "Done."),
    ("timer", "", [], "Ask which"),
    ("timer", "eggs", [], "Ask which"),
])
def test_cancelling(kind, which, cancelled, said):
    gone = []

    async def send(name, args):
        if name == "timers.cancel":
            gone.append(args["id"])
            return "Done."
        return "Done. " + json.dumps([
            {"id": 1, "kind": "timer", "label": "pasta"}, {"id": 2, "kind": "timer", "label": ""},
            {"id": 3, "kind": "alarm", "label": ""}])
    cancel = timer_tools(send, UTC)[3]
    assert said in asyncio.run(cancel(kind, which)) and gone == cancelled


def test_cancelling_nothing():
    async def send(name, args):
        return "Done. []"
    assert "no timer" in asyncio.run(timer_tools(send, UTC)[3]("timer"))


def test_clock_rule():
    assert clock_rule("Asia/Kolkata") == "IST-5:30"
    assert clock_rule("Europe/London") == "GMT0BST,M3.5.0/1,M10.5.0"
    assert clock_rule("Nowhere/Land") == ""


def test_pages():
    sent = []

    async def send(name, args):
        sent.append((name, args))
        return "Done."

    assert screen_tools(send, []) == [] and screen_tools(send, ["games"]) == []
    [show_page] = screen_tools(send, ["home", "weather", "games"])
    assert get_args(show_page.__annotations__["page"]) == ("weather", "home")  # Gemini only gets to see these
    asyncio.run(show_page("weather"))
    assert sent == [("screen.show", {"page": "weather"})]


@pytest.mark.parametrize("heard, told", [
    ("Go to sleep.", True), ("You're wrong, go to sleep", True), ("Okay buddy go to sleep now", True),
    ("Can you go back to sleep?", True), ("You should go to bed", True), ("Please stop listening.", True),
    ("I should go to sleep", False), ("When do dogs go to sleep?", False), ("Don't go to sleep", False),
    ("Wake me up before I go to sleep", False), ("What time should I go to bed?", False), ("", False),
])
def test_told_to_sleep(heard, told):
    assert told_to_sleep(heard) is told


def test_volume():
    sent = []

    async def send(name, args):
        sent.append((name, args))
        return "Done."

    volume = volume_tool(send)
    asyncio.run(volume(to=140))
    asyncio.run(volume(by=-20))
    asyncio.run(volume())
    assert sent == [("volume", {"to": 100}), ("volume", {"by": -20}), ("volume", {})]
