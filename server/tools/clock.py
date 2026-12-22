"""Time in other places. The time at home is sent with every request."""

from datetime import datetime
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError


def time_elsewhere(timezone: str) -> str:
    """The current time in another place. Give its timezone name, such as Asia/Tokyo."""
    try:
        now = datetime.now(ZoneInfo(timezone))
    except (ZoneInfoNotFoundError, ValueError, OSError):
        return f"{timezone} is not a timezone name. Use one such as Asia/Tokyo."
    return now.strftime("%A %d %B %Y, %H:%M")
