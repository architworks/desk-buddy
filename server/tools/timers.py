"""Timers, alarms and the stopwatch.

The board does the counting and ringing, so these only send it a command and
wait to hear that it worked.
"""

import json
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
        """What is set right now, and the time left."""
        return await send("timers.list", {})

    async def cancel(kind: Literal["timer", "alarm"], which: str = "") -> str:
        """Cancel a timer or alarm. Leave which out if there is one. Otherwise it is a label, an id or all."""
        # One step for Gemini, because it can lose its way between looking up an id and using it
        answer = await send("timers.list", {})
        if not answer.startswith("Done."):
            return answer
        running = [one for one in json.loads(answer.removeprefix("Done.").strip() or "[]") if one["kind"] == kind]
        which = which.strip().lower()
        if which == "all" or (not which and len(running) == 1):
            chosen = running
        else:
            chosen = [one for one in running if which and which in (str(one["id"]), one["label"].lower())]
        if not running:
            return f"There is no {kind} to cancel."
        if not chosen:
            return f"Not done yet. Ask which one: {json.dumps(running)}"
        results = [await send("timers.cancel", {"id": one["id"]}) for one in chosen]
        return next((result for result in results if not result.startswith("Done.")), f"Done. Cancelled {len(chosen)}.")

    async def stopwatch(action: Literal["start", "stop", "reset", "read"]) -> str:
        """Control the stopwatch on Buddy's screen, or read it."""
        return await send(f"stopwatch.{action}", {})

    return [set_timer, set_alarm, list_timers_and_alarms, cancel, stopwatch]
