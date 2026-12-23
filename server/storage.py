"""The database: a single SQLite file next to the server.

This is the only file that writes SQL, so moving to Postgres when the server is
hosted changes nothing else.
"""

import json
import sqlite3
from pathlib import Path

TABLES = """
CREATE TABLE IF NOT EXISTS turns (
    id INTEGER PRIMARY KEY,
    time REAL NOT NULL,      -- seconds since 1970
    heard TEXT NOT NULL,     -- what you said
    said TEXT NOT NULL,      -- what Buddy answered
    used TEXT NOT NULL DEFAULT '[]'  -- the tools it used, as JSON
);
CREATE TABLE IF NOT EXISTS summary (
    id INTEGER PRIMARY KEY CHECK (id = 1),  -- there is only ever one
    text TEXT NOT NULL       -- the turns before those in the table above
);
CREATE TABLE IF NOT EXISTS spend (
    id INTEGER PRIMARY KEY,
    time REAL NOT NULL,
    service TEXT NOT NULL,   -- a model name, or "search"
    amount_in INTEGER NOT NULL,
    amount_out INTEGER NOT NULL,
    usd REAL NOT NULL
);
"""


class Storage:
    def __init__(self, path: Path | str):
        # FastAPI may call us from different threads. SQLite allows that as
        # long as we ask, and Python's driver takes care of the locking.
        self.db = sqlite3.connect(path, check_same_thread=False, isolation_level=None)
        self.db.executescript(TABLES)
        if "used" not in [column[1] for column in self.db.execute("PRAGMA table_info(turns)")]:
            self.db.execute("ALTER TABLE turns ADD COLUMN used TEXT NOT NULL DEFAULT '[]'")  # made before 23 Dec

    def close(self) -> None:
        self.db.close()

    # --- Conversation ---

    def add_turn(self, time: float, heard: str, said: str, used: list[dict]) -> None:
        self.db.execute("INSERT INTO turns (time, heard, said, used) VALUES (?, ?, ?, ?)",
                        (time, heard, said, json.dumps(used)))

    def last_turn_time(self) -> float | None:
        return self.db.execute("SELECT max(time) FROM turns").fetchone()[0]

    def recent_turns(self, count: int) -> list[tuple[str, str, list[dict]]]:
        """The newest turns, oldest first."""
        rows = self.db.execute("SELECT heard, said, used FROM turns ORDER BY id DESC LIMIT ?", (count,))
        return [(heard, said, json.loads(used)) for heard, said, used in rows][::-1]

    def turn_ids(self, count: int) -> list[int]:
        """The ids of the turns that recent_turns gives."""
        rows = self.db.execute("SELECT id FROM turns ORDER BY id DESC LIMIT ?", (count,))
        return [id for (id,) in rows][::-1]

    def summary(self) -> str:
        row = self.db.execute("SELECT text FROM summary").fetchone()
        return row[0] if row else ""

    def fold_turns(self, summary: str, up_to: int) -> None:
        """Replace the older turns with a summary, both or neither."""
        self.db.execute("BEGIN")
        try:
            self.db.execute("INSERT OR REPLACE INTO summary (id, text) VALUES (1, ?)", (summary,))
            self.db.execute("DELETE FROM turns WHERE id <= ?", (up_to,))
            self.db.execute("COMMIT")
        except BaseException:
            self.db.execute("ROLLBACK")
            raise

    def clear_conversation(self) -> None:
        self.db.execute("DELETE FROM turns")
        self.db.execute("DELETE FROM summary")

    # --- Spending ---

    def add_spend(self, time: float, service: str, amount_in: int, amount_out: int, usd: float) -> None:
        self.db.execute(
            "INSERT INTO spend (time, service, amount_in, amount_out, usd) VALUES (?, ?, ?, ?, ?)",
            (time, service, amount_in, amount_out, usd),
        )

    def spent_since(self, time: float) -> float:
        return self.db.execute("SELECT coalesce(sum(usd), 0) FROM spend WHERE time >= ?", (time,)).fetchone()[0]

    def uses_since(self, time: float, service: str) -> int:
        return self.db.execute(
            "SELECT count(*) FROM spend WHERE time >= ? AND service = ?", (time, service)
        ).fetchone()[0]
