"""Ends the conversation when Buddy is told to go to sleep. "Hey Buddy" wakes him, and timers still ring."""

import re
from collections.abc import Callable

# In case Gemini says good night without using the tool. "I should go to sleep" is about the person, so it doesn't count
TOLD = re.compile(
    r"(?:^|[.,!?;]\s*|\b(?:now|just|please|buddy|okay|ok|you (?:can|should|need to|have to)|(?:can|could|will) you)\s+)"
    r"(?:go (?:back )?to (?:sleep|bed)|stop listening)\b(?!\s+(?:at|by|late|early|when|before|after)\b)", re.IGNORECASE)


def told_to_sleep(heard: str) -> bool:
    return bool(TOLD.search(heard.strip()))


def sleep_tool(fall_asleep: Callable[[], None]) -> Callable:
    async def go_to_sleep() -> str:
        """Stop listening until you're called by name again. Use it whenever you're told to go to sleep or to stop
        listening, also as a joke or an insult, or when you're told good night or goodbye. Reply in a few words, with
        the sleepy face."""
        fall_asleep()
        return "Done. You stop listening after this reply, so don't ask anything."

    return go_to_sleep
