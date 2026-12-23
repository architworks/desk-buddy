"""The messages between the board and the server. Explained in protocol/README.md."""

import struct
from typing import Annotated, Any, Literal

from pydantic import BaseModel, Field, TypeAdapter

VERSION = 1

MIC_RATE = 16000
SPEAKER_RATE = 24000
FRAME_MS = 40
SPEAKER_FRAME_BYTES = SPEAKER_RATE * 2 * FRAME_MS // 1000  # 2 bytes per sample

FIRST_SERVER_TURN = 32768  # the board numbers its own turns below this

# --- Sound: a four-byte header, then 16-bit samples ---
HEADER = struct.Struct("<BBH")  # kind, spare, turn
MIC = 1
SPEAKER = 2


def pack_sound(kind: int, turn: int, samples: bytes) -> bytes:
    return HEADER.pack(kind, 0, turn) + samples


def unpack_sound(data: bytes) -> tuple[int, int, bytes]:
    if len(data) < HEADER.size or len(data) % 2:
        raise ValueError("bad sound message")
    kind, _, turn = HEADER.unpack_from(data)
    return kind, turn, data[HEADER.size:]


# --- Board to server ---
Turn = Annotated[int, Field(ge=1, lt=FIRST_SERVER_TURN)]


class Hello(BaseModel):
    type: Literal["hello"]
    protocol: int
    firmware: str = Field(max_length=40)
    screens: list[str] = []  # the pages it can open when asked


class ListenStart(BaseModel):
    type: Literal["listen.start"]
    turn: Turn
    reason: Literal["wake", "followup"]


class ListenEnd(BaseModel):
    type: Literal["listen.end"]
    turn: Turn
    reason: Literal["silence", "too_long"]


class Cancel(BaseModel):
    type: Literal["cancel"]
    turn: int


class CommandResult(BaseModel):
    type: Literal["command.result"]
    id: int
    ok: bool
    data: Any = None


class Event(BaseModel):
    type: Literal["event"]
    kind: Literal["timer.rang", "alarm.rang", "stopped"]
    id: int
    label: str = Field(default="", max_length=40)


FromBoard = TypeAdapter(
    Annotated[
        Hello | ListenStart | ListenEnd | Cancel | CommandResult | Event,
        Field(discriminator="type"),
    ]
)

ErrorCode = Literal["daily_limit", "model_down", "voice_down", "not_understood", "wrong_protocol"]
