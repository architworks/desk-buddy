# Server

The FastAPI app that does the buddy's thinking. For now, you type a message and
Gemini returns a short reply and a mood.

| File | Its job |
|---|---|
| `app.py` | Receives requests and sends back answers |
| `brain.py` | Asks Gemini for a reply and a mood |
| `spend.py` | Logs the cost of each call and enforces the daily limit |

## Set up (once)

Needs Python 3.11 or newer.

```
cd server
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
cp .env.example .env
```

Then put your Gemini key in `.env`. Git ignores that file.

## Run

```
source .venv/bin/activate
uvicorn app:app --reload
```

Open http://127.0.0.1:8000/docs to try it. Each cost is added to `spend.jsonl`,
which git also ignores.
