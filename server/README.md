# Server

The FastAPI app that does the buddy's thinking. The board sends what you said,
and the server sends back a mood, words and a voice.

| File | Its job |
|---|---|
| `app.py` | The front door: `/ws` for the board, `/chat` for typing, `/health` |
| `session.py` | One conversation with the board: recording, answering, interrupting |
| `brain.py` | The agent. The only file that knows about LangChain |
| `tools/` | What the agent can do, one file each |
| `voice.py` | Text to speech, with Gemini or ElevenLabs |
| `memory.py` | The running conversation: recent turns in full, older ones summarised |
| `spend.py` | The cost of each call, and the daily limit |
| `storage.py` | The database, a file called `buddy.db` |
| `protocol.py` | The messages, as described in `../protocol/README.md` |
| `config.py` | Reads and checks `.env` |

## Set up (once)

Needs Python 3.11 or newer.

```
cd server
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements-dev.txt
cp .env.example .env
```

Then fill in `.env`. Git ignores that file.

## Try it

```
source .venv/bin/activate
python app.py
```

In a second terminal, talk to it through this computer's mic and speakers:

```
source .venv/bin/activate
python scripts/fake_board.py
```

Use headphones if Buddy's voice sets off the follow-up listening. To type
instead, open http://127.0.0.1:8000/docs, click **Authorize** and paste your
`BUDDY_TOKEN`.

## Test it

```
pytest                         # free: uses stand-ins for every paid service
python scripts/check_real.py   # about 2 cents: asks the real ones
```
