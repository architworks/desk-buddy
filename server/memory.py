"""The running conversation, as text: recent turns in full, older ones as a summary."""

import asyncio
import logging
import time
from dataclasses import dataclass, field

from storage import Storage

FORGET_AFTER_SECONDS = 2 * 60 * 60
MOST_TURNS = 20  # only reached if summarising keeps failing

log = logging.getLogger("uvicorn.error")


@dataclass
class Context:
    """What Gemini is told about the conversation so far."""

    summary: str = ""
    # (you said, Buddy said, the tools it used: each has a name, args and result)
    turns: list[tuple[str, str, list[dict]]] = field(default_factory=list)


class Memory:
    def __init__(self, storage: Storage):
        self.storage = storage
        self.compacting = asyncio.Lock()

    def context(self) -> Context:
        last = self.storage.last_turn_time()
        if last is None:
            return Context()
        if time.time() - last > FORGET_AFTER_SECONDS:
            self.storage.clear_conversation()
            return Context()
        return Context(self.storage.summary(), self.storage.recent_turns(MOST_TURNS))

    def add(self, heard: str, said: str, used: list[dict] = ()) -> None:
        self.context()  # clears an old conversation first
        self.storage.add_turn(time.time(), heard, said, list(used))

    async def compact(self, brain) -> None:
        """Fold older turns into the summary, if there are enough of them.

        Runs after an answer, so nobody waits for it. If it fails, nothing is
        lost: the turns stay, and it tries again after the next answer.
        """
        async with self.compacting:
            turns = self.storage.turn_ids(MOST_TURNS)
            try:
                result = await brain.compact(self.context())
            except Exception as error:
                log.error("Summarising failed: %s", type(error).__name__)
                return
            if result:
                summary, turns_folded = result
                self.storage.fold_turns(summary, up_to=turns[turns_folded - 1])
