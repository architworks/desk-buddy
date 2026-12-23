"""How loud Buddy speaks. The board remembers it, so this only sends a command."""

from collections.abc import Callable

from tools.timers import Send


def volume_tool(send: Send) -> Callable:
    async def volume(to: int | None = None, by: int | None = None) -> str:
        """Change how loud you speak, or read it. 0 is silent and 100 is loudest.

        Use to for an exact level. Use by for louder or quieter, such as 20 or -20.
        Leave both out to only read it.
        """
        if to is not None:
            return await send("volume", {"to": max(0, min(100, to))})
        return await send("volume", {} if by is None else {"by": max(-100, min(100, by))})

    return volume
