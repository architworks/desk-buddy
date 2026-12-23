import asyncio
import sqlite3
from datetime import datetime

import pytest
from conftest import UTC

import config
import memory
import spend as money
from memory import Context, Memory
from storage import Storage


def test_daily_limit(spend):
    assert not spend.limit_reached()
    usd = spend.record(money.CHAT_MODEL, 1_000_000, 0)
    assert usd == pytest.approx(0.30)
    assert spend.today() == pytest.approx(0.30)
    assert spend.limit_reached()


def test_yesterday_does_not_count(spend):
    spend.storage.add_spend(0, money.CHAT_MODEL, 1, 1, 5.0)
    assert spend.today() == 0


def test_voice_price_doubles_in_january():
    old = money.price(money.GEMINI_VOICE, datetime(2026, 12, 31, tzinfo=UTC))
    new = money.price(money.GEMINI_VOICE, datetime(2027, 1, 1, tzinfo=UTC))
    assert new == (old[0] * 2, old[1] * 2)


class FakeCompactor:
    def __init__(self, result):
        self.result = result

    async def compact(self, context):
        if isinstance(self.result, Exception):
            raise self.result
        return self.result


def test_older_turns_become_a_summary(storage):
    m = Memory(storage)
    for i in range(10):
        m.add(f"q{i}", f"a{i}")
    asyncio.run(m.compact(FakeCompactor(("They like tea.", 4))))
    context = m.context()
    assert context.summary == "They like tea."
    assert context.turns == [(f"q{i}", f"a{i}", []) for i in range(4, 10)]


@pytest.mark.parametrize("result", [None, ConnectionError()])
def test_nothing_is_lost_without_a_summary(storage, result):
    m = Memory(storage)
    m.add("q", "a")
    asyncio.run(m.compact(FakeCompactor(result)))
    assert m.context() == Context("", [("q", "a", [])])


def test_memory_forgets_after_a_quiet_spell(storage):
    storage.add_turn(datetime.now().timestamp() - memory.FORGET_AFTER_SECONDS - 1, "old", "old", [])
    storage.fold_turns("old summary", up_to=0)
    assert Memory(storage).context() == Context()
    assert storage.summary() == ""
    assert storage.recent_turns(6) == []


def test_missing_settings_are_named(monkeypatch):
    monkeypatch.setattr(config, "load_dotenv", lambda path: None)
    for name in ("GEMINI_API_KEY", "BUDDY_TOKEN"):
        monkeypatch.setenv(name, "")
    monkeypatch.setenv("TIMEZONE", "Mars/Base")
    with pytest.raises(config.BadSettings) as problem:
        config.load()
    assert all(word in str(problem.value) for word in ("GEMINI_API_KEY", "BUDDY_TOKEN", "TIMEZONE"))


def test_older_database_gains_the_tools_column(tmp_path):
    path = tmp_path / "old.db"
    old = sqlite3.connect(path)
    old.execute("CREATE TABLE turns (id INTEGER PRIMARY KEY, time REAL NOT NULL, heard TEXT NOT NULL, said TEXT NOT NULL)")
    old.execute("INSERT INTO turns (time, heard, said) VALUES (1, 'q', 'a')")
    old.commit()
    old.close()
    storage = Storage(path)
    used = [{"name": "set_timer", "args": {"minutes": 5}, "result": "Done."}]
    storage.add_turn(2, "q2", "a2", used)
    assert storage.recent_turns(9) == [("q", "a", []), ("q2", "a2", used)]
