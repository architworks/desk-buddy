"""Weather from Open-Meteo. Free for personal use, with no key."""

import logging
import time
from collections.abc import Callable
from contextvars import ContextVar
from datetime import date, datetime, timedelta
from zoneinfo import ZoneInfo

import httpx

FORECAST = "https://api.open-meteo.com/v1/forecast"
PLACES = "https://geocoding-api.open-meteo.com/v1/search"
DAYS_AHEAD = 15
WEEKDAYS = ["monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"]

# The weather codes that forecasts use worldwide
SKY = {
    0: "clear", 1: "mostly clear", 2: "partly cloudy", 3: "overcast", 45: "fog", 48: "freezing fog",
    51: "light drizzle", 53: "drizzle", 55: "heavy drizzle", 56: "light freezing drizzle",
    57: "freezing drizzle", 61: "light rain", 63: "rain", 65: "heavy rain", 66: "light freezing rain",
    67: "freezing rain", 71: "light snow", 73: "snow", 75: "heavy snow", 77: "snow grains",
    80: "light showers", 81: "showers", 82: "violent showers", 85: "light snow showers",
    86: "heavy snow showers", 95: "thunderstorms", 96: "thunderstorms with hail",
    97: "heavy thunderstorms", 99: "thunderstorms with heavy hail",
}

# The same in a few kinds, one picture each on the screen
KINDS = {
    "clear": (0, 1), "partly_cloudy": (2,), "cloudy": (3,), "fog": (45, 48), "drizzle": (51, 53, 55, 56, 57),
    "rain": (61, 63, 65, 66, 67, 80, 81, 82), "snow": (71, 73, 75, 77, 85, 86), "storm": (95, 96, 97, 99),
}
KIND = {code: kind for kind, codes in KINDS.items() for code in codes}

HOURS_SHOWN = 14
DAYS_SHOWN = 5
FRESH = 10 * 60  # seconds before asking again

# Gets what Buddy looked up, so that the screen can show it next to his answer. Each conversation sets its own
show_weather: ContextVar[Callable[[dict], None] | None] = ContextVar("show_weather", default=None)

log = logging.getLogger("uvicorn.error")


def which_day(day: str, today: date) -> date | None:
    """Turn "tomorrow", "sunday" or "2026-12-25" into a date."""
    day = day.strip().lower()
    if day in ("", "today", "now", "tonight"):
        return today
    if day == "tomorrow":
        return today + timedelta(days=1)
    if day in WEEKDAYS:
        return today + timedelta(days=(WEEKDAYS.index(day) - today.weekday()) % 7)
    try:
        return date.fromisoformat(day)
    except ValueError:
        return None


def day_name(day: date, today: date) -> str:
    """Today, Tomorrow, Sunday, or 2 January if that is over a week away."""
    ahead = (day - today).days
    return ("Today", "Tomorrow")[ahead] if ahead < 2 else f"{day:%A}" if ahead < 7 else f"{day.day} {day:%B}"


def weather_tool(http: httpx.AsyncClient, home: tuple[float, float] | None, timezone: ZoneInfo):
    known: dict[str, dict] = {}  # places already looked up, which saves a request

    async def get_weather(day: str = "today", city: str = "") -> str:
        """Forecast for one day. Day is today, tomorrow, a weekday or YYYY-MM-DD. City is the place being talked about, including in earlier messages. Leave it empty only for home."""
        if city:
            if city not in known:
                found = await http.get(PLACES, params={"name": city, "count": 1})
                found.raise_for_status()
                places = found.json().get("results")
                if not places:
                    return f"I can't find a place called {city}."
                known[city] = places[0]
            place = known[city]
            lat, lon = place["latitude"], place["longitude"]
            name = ", ".join(p for p in (place["name"], place.get("country")) if p)
            zone = ZoneInfo(place["timezone"]) if place.get("timezone") else timezone
        elif home:
            (lat, lon), name, zone = home, "home", timezone
        else:
            return "The home location isn't set. Ask which city they mean."

        today = datetime.now(zone).date()
        wanted = which_day(day, today)
        if wanted is None or not today <= wanted <= today + timedelta(days=DAYS_AHEAD):
            return f"I only have forecasts from today to {DAYS_AHEAD} days ahead."

        answer = await http.get(FORECAST, params={
            "latitude": lat, "longitude": lon, "timezone": str(zone),
            "start_date": wanted.isoformat(), "end_date": wanted.isoformat(),
            "current": "temperature_2m,weather_code,is_day",
            "daily": "weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max",
        })
        answer.raise_for_status()
        data = answer.json()
        daily = {key: values[0] for key, values in data["daily"].items()}
        now = data["current"] if wanted == today else None
        if show := show_weather.get():
            show({
                "day": day_name(wanted, today), "city": known[city]["name"] if city else "",
                "sky": KIND.get(now["weather_code"] if now else daily["weather_code"], "cloudy"),
                "daylight": bool(now["is_day"]) if now else True,
                "temp": whole(now["temperature_2m"]) if now else None,
                "high": whole(daily["temperature_2m_max"]), "low": whole(daily["temperature_2m_min"]),
                "rain": whole(daily["precipitation_probability_max"]),
            })
        parts = [f"{name}, {wanted:%A %d %B}: {SKY.get(daily['weather_code'], 'unknown sky')}"]
        parts.append(f"{daily['temperature_2m_min']:.0f} to {daily['temperature_2m_max']:.0f} °C")
        if daily["precipitation_probability_max"] is not None:
            parts.append(f"{daily['precipitation_probability_max']:.0f}% chance of rain or snow")
        if now:
            parts.append(f"right now {now['temperature_2m']:.0f} °C and {SKY.get(now['weather_code'], 'unknown sky')}")
        return ", ".join(parts)

    return get_weather


class HomeWeather:
    """The weather at home for the screen: now, the coming hours and the coming days. No model is involved."""

    def __init__(self, http: httpx.AsyncClient, home: tuple[float, float], timezone: ZoneInfo):
        self.http = http
        self.home = home
        self.timezone = timezone
        self.last: dict | None = None

    async def get(self) -> dict | None:
        """The last weather it could get, which says how old it is. None if there never was any."""
        if self.last and time.time() - self.last["updated"] < FRESH:
            return self.last
        try:
            self.last = await self.look_up()
        except (httpx.HTTPError, KeyError, ValueError) as error:
            log.error("The weather for the screen failed: %s", type(error).__name__)
        return self.last

    async def look_up(self) -> dict:
        lat, lon = self.home
        answer = await self.http.get(FORECAST, params={
            "latitude": lat, "longitude": lon, "timezone": str(self.timezone),
            "forecast_days": DAYS_SHOWN, "forecast_hours": HOURS_SHOWN,
            "current": "temperature_2m,apparent_temperature,relative_humidity_2m,wind_speed_10m,weather_code,is_day",
            "hourly": "temperature_2m,precipitation_probability,weather_code,is_day",
            "daily": "weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset",
        })
        answer.raise_for_status()
        data = answer.json()
        now = data["current"]
        return {
            "updated": int(time.time()),
            "now": {
                "temp": whole(now["temperature_2m"]), "feels": whole(now["apparent_temperature"]),
                "humidity": whole(now["relative_humidity_2m"]), "wind": whole(now["wind_speed_10m"]),
                "sky": KIND.get(now["weather_code"], "cloudy"), "words": SKY.get(now["weather_code"], ""),
                "daylight": bool(now["is_day"]),
            },
            "hours": [{
                "time": self.seconds(hour["time"]), "temp": whole(hour["temperature_2m"]),
                "rain": whole(hour["precipitation_probability"]), "sky": KIND.get(hour["weather_code"], "cloudy"),
                "daylight": bool(hour["is_day"]),
            } for hour in rows(data["hourly"])],
            "days": [{
                "date": day["time"], "high": whole(day["temperature_2m_max"]), "low": whole(day["temperature_2m_min"]),
                "rain": whole(day["precipitation_probability_max"]), "sky": KIND.get(day["weather_code"], "cloudy"),
                "sunrise": self.seconds(day["sunrise"]), "sunset": self.seconds(day["sunset"]),
            } for day in rows(data["daily"])],
        }

    def seconds(self, local: str) -> int:
        """Open-Meteo gives local times, such as 2026-12-23T06:58. The board counts in seconds since 1970."""
        return int(datetime.fromisoformat(local).replace(tzinfo=self.timezone).timestamp())


def whole(number: float | None) -> int | None:
    return None if number is None else round(number)


def rows(columns: dict[str, list]) -> list[dict]:
    return [dict(zip(columns, values)) for values in zip(*columns.values())]
