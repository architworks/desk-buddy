"""Opens a page on Buddy's screen when you ask for it. The board draws it with what it already knows."""

from collections.abc import Callable
from typing import Literal

from tools.timers import Send

PAGES = ("weather", "timers", "home")


def screen_tools(send: Send, screens: list[str]) -> list[Callable]:
    """The board says in its hello which pages it has. An older one has none, and then there is no tool."""
    pages = tuple(page for page in PAGES if page in screens)
    if not pages:
        return []

    async def show_page(page: Literal[pages]) -> str:
        """Open a page on your screen, only when you are asked to show or open it. home closes the open page.

        weather is the forecast at home. timers has the timers, alarms and stopwatch.
        """
        return await send("screen.show", {"page": page})

    return [show_page]
