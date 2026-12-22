"""Timers, alarms and the stopwatch.

The board does the counting and ringing, so these only send it a command and
wait to hear that it worked.
"""

from collections.abc import Awaitable, Callable
from datetime import datetime, timedelta
from typing import Literal
from zoneinfo import ZoneInfo

Day = Literal["mon", "tue", "wed", "thu", "fri", "sat", "sun"]
LONGEST_TIMER = 24 * 60 * 60

# Sends a command to the board and returns what it says happened
Send = Callable[[str, dict], Awaitable[str]]


def timer_tools(send: Send, timezone: ZoneInfo) -> list[Callable]:
    async def set_timer(hours: int = 0, minutes: int = 0, seconds: int = 0, label: str = "") -> str:
        """Start a countdown. The label says what it is for, such as pasta."""
        total = hours * 3600 + minutes * 60 + seconds
        if not 1 <= total <= LONGEST_TIMER:
            return "A timer can be between 1 second and 24 hours."
        return await send("timer.set", {"seconds": total, "label": label[:40]})

    async def set_alarm(hour: int, minute: int = 0, repeat: list[Day] | None = None, label: str = "") -> str:
        """Set an alarm at a 24-hour time. Without repeat, it rings once, the next time it is that hour."""
        if not (0 <= hour <= 23 and 0 <= minute <= 59):
            return "That isn't a time of day."
        date = None
        if not repeat:
            now = datetime.now(timezone)
            ring = now.replace(hour=hour, minute=minute, second=0, microsecond=0)
            if ring <= now:
                ring += timedelta(days=1)
            date = ring.date().isoformat()
        return await send("alarm.set", {
            "hour": hour, "minute": minute, "repeat": repeat or [], "date": date, "label": label[:40],
        })

    async def list_timers_and_alarms() -> str:
        """What is set right now, with the id of each and the time left."""
        return await send("timers.list", {})

    async def cancel_timer_or_alarm(id: int) -> str:
        """Cancel one timer or alarm. Get its id from list_timers_and_alarms first."""
        return await send("timers.cancel", {"id": id})

    async def stopwatch(action: Literal["start", "stop", "reset", "read"]) -> str:
        """Control the stopwatch on Buddy's screen, or read it."""
        return await send(f"stopwatch.{action}", {})

    return [set_timer, set_alarm, list_timers_and_alarms, cancel_timer_or_alarm, stopwatch]
