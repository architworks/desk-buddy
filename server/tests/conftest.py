import sys
from pathlib import Path
from zoneinfo import ZoneInfo

import pytest

sys.path.insert(0, str(Path(__file__).parent.parent))

from config import Settings
from spend import Spend
from storage import Storage

UTC = ZoneInfo("UTC")


@pytest.fixture
def settings(tmp_path) -> Settings:
    return Settings(gemini_api_key="fake", buddy_token="secret", database=tmp_path / "test.db", conversation="steps")


@pytest.fixture
def storage():
    s = Storage(":memory:")
    yield s
    s.close()


@pytest.fixture
def spend(storage) -> Spend:
    return Spend(storage, daily_limit_usd=0.25, timezone=UTC)
