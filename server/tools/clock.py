"""Time in other places. The time at home is sent with every request."""

from datetime import datetime
from importlib import resources
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError


def time_elsewhere(timezone: str) -> str:
    """The current time in another place. Give its timezone name, such as Asia/Tokyo."""
    try:
        now = datetime.now(ZoneInfo(timezone))
    except (ZoneInfoNotFoundError, ValueError, OSError):
        return f"{timezone} is not a timezone name. Use one such as Asia/Tokyo."
    return now.strftime("%A %d %B %Y, %H:%M")


def clock_rule(timezone: str) -> str:
    """The time zone in the short form the board understands, such as IST-5:30.

    Every time zone file ends with this rule on its last line.
    """
    try:
        data = resources.files("tzdata").joinpath("zoneinfo", *timezone.split("/")).read_bytes()
    except (OSError, ModuleNotFoundError):
        return ""
    return data.rstrip(b"\n").rpartition(b"\n")[2].decode("ascii", "replace")
