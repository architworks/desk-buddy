# Desk buddy: AI pipeline design

22 December 2026. This document says what the buddy does and why. The build steps are in [implementation-plan.md](implementation-plan.md).

**Build one agent with LangChain, inside the FastAPI server already in this repo. Give it abilities as ordinary Python functions.** Gemini hears your recording and decides what to do. Your server does the work, and a separate voice model speaks the answer.

## The design choices

| Choice | Decision | Why |
| --- | --- | --- |
| Framework | LangChain, used only in `brain.py` | It handles the agent loop, approvals and limits, and is already familiar |
| Number of agents | One | Every extra agent adds model calls, delay and cost |
| Abilities | Plain Python functions in `server/tools/` | They are your code, so they outlive any framework |
| Listening | A wake word, recognised on the board | Background talk never leaves the board |
| Risky actions | Ask first, and wait for a spoken yes | A misheard sentence should never send or delete anything |
| Connection to the board | One WebSocket, opened at "Hey Buddy" and closed after the conversation | Sound flows both ways at once, and free hosting only counts the time it is open |
| Timers and alarms | Counted and rung on the board | They must work when the server or Wi-Fi is down |
| Memory | A small database: SQLite on your Mac, free Postgres once hosted | You can read it, back it up and delete it |
| Voice | Its own step after the agent | Gemini's voice and ElevenLabs stay interchangeable |

## How one exchange works

```mermaid
flowchart LR
  subgraph board["Buddy (ESP32 board)"]
    mic["Mic and wake word<br/>sends only after 'Hey Buddy'"]
    face["Screen<br/>shows mood, words, yes/no question"]
    spk["Speaker<br/>plays replies, rings alarms"]
    clock["Timers, alarms, stopwatch<br/>work without the server"]
  end
  subgraph server["Your server"]
    spend["Spend check<br/>stops at the daily limit"]
    agent["Agent (LangChain)<br/>asks Gemini, runs tools"]
    voice["Voice step<br/>speaks each sentence"]
    tools["Tools<br/>weather, news, calculator, timers"]
    mem[("Database<br/>recent chat and facts")]
  end
  gem["Gemini 3.5 Flash-Lite<br/>hears, decides, writes"]
  tts["Voice model<br/>Gemini or ElevenLabs"]
  mic -- question --> spend --> agent
  agent <--> gem
  agent <--> tools
  agent <--> mem
  agent --> face
  agent -- text --> voice
  voice <--> tts
  voice -- audio --> spk
  tools -- set, change, stop --> clock
  clock --> spk
```

Gemini never touches your calendar or your files. It can only ask your server to run a function, and your server decides whether to.

### Worked example: "Will it rain tomorrow?"

1. **You say "Hey Buddy".** The board recognises it by itself and shows the listening face. It also opens the connection to your server, but no sound has been sent yet.
2. **You ask your question.** The board sends it to your server, and stops when it hears about a second of silence.
3. **The server checks today's spend.** If the limit is used up, it stops here and nothing goes to Gemini.
4. **The agent sends Gemini three things:** the recording, the last few turns as text, and a list of the tools it may use.
5. **Gemini asks for a tool.** It returns `get_weather(day="tomorrow")`, not an answer.
6. **Your server runs `get_weather`**, which looks up the forecast, and sends the result back to Gemini.
7. **Gemini now answers:** mood `happy`, text "Yes, take an umbrella after lunch!", written as `[happy] Yes, take...`. A second Gemini call, running at the same time, writes down what you said.
8. **The voice step turns the text into audio.** The mood goes to the face and the audio goes to the speaker.
9. **The buddy listens again for a few seconds**, so you can ask "what about Sunday?" without the wake word.

A plain chat skips steps 5 and 6.

### Three details that matter

- **Shape of the reply.** Gemini writes plain text that starts with the mood in square brackets. The face can change first and the voice can start on the first sentence. It isn't a JSON form, because in tests Gemini often filled in the form instead of calling a tool.
- **The transcript pays for itself.** It comes from the call that judges whether to answer. Later turns send that short text and not the old recording. You can also read it when the buddy misunderstands you.
- **Why a WebSocket.** The board can send your voice while you are still talking, and the server can send back the mood, words and sound as each is ready. When a timer rings, the board opens the connection itself to fetch the spoken label.

## Listening without a button

**The board listens for "Hey Buddy" on its own chip, and sends nothing until it hears it.** Background talk is checked in memory and thrown away. It never reaches your server or Gemini, and costs nothing.

| State | What the board does | What leaves the board |
| --- | --- | --- |
| Waiting | Listens only for the wake word | Nothing |
| Listening | Records until about one second of silence, or 15 seconds at most | Your question |
| Speaking | Plays the reply, and still listens for the wake word | Nothing |
| Follow-up | Waits about 10 seconds for you to speak again | Only speech it hears in that time |

The timings are starting guesses to tune at your desk.

**The wake word is free and runs on your board.** Espressif, which makes the chip, publishes a ready-made ["Hey Buddy" model](https://github.com/espressif/esp-sr/blob/master/wakeword_list.md). XiaoZhi uses the same library for its own wake word. [Espressif's figures](https://github.com/espressif/esp-sr/blob/master/docs/en/wake_word_engine/README.rst) for a similar model on this chip are about 10% of one processor core and 434 KB of the extra memory (PSRAM). Your board has 8 MB of it, switched off in the firmware today.

**Gemini judges whether each follow-up was meant for the buddy.** You may talk to someone else while the mic is still open. The buddy stays quiet only on a clear sign that you meant someone else. Then it says nothing, doesn't remember it, and stops listening until the next "Hey Buddy". When Gemini can't tell, the buddy answers. The server also logs how loud each recording is, to find out if that could help, but doesn't use it yet. That one overheard sentence still reaches Gemini. The judgement can be wrong. Pressing BOOT also ends the conversation. There is no speaker recognition.

**Interrupting works by saying "Hey Buddy" while it talks.** It may miss you at high volume, because the mic also hears the speaker. Talking over it freely needs echo cancellation, which XiaoZhi doesn't offer for this board's wiring, so that is a later experiment.

**Not tested yet:** how reliably "Hey Buddy" works with your mic, voice and room. The model is new and trained on computer-made voices. If it struggles, "Jarvis" and "Hi ESP" are ready-made alternatives.

## Choosing the framework

**An agent is a loop.** Ask the model; if it wants a tool, run it and send back the result; repeat until it gives an answer. You could write that yourself in a page of Python. The harder parts come around the loop:

- pausing for your yes and resuming later
- checking the model's arguments before your code runs
- retrying a badly formed reply
- stopping a loop that won't end
- testing without paying for model calls

A framework is worth having if it does those well and stays out of the way.

| Option | What it is best at | For the buddy | Python packages installed |
| --- | --- | --- | --- |
| **LangChain** | Agents with tools, running on LangGraph for saved state | **Chosen.** Familiar, actively maintained, with [approvals](https://docs.langchain.com/oss/python/langchain/human-in-the-loop.md) and call limits built in | 51 |
| Pydantic AI | One agent with typed tools and replies | Equally able for this design, and smaller, but new to you | 32 |
| Google ADK | Agents in Google's ecosystem, with sessions and a developer web page | Its [approval feature](https://adk.dev/tools-custom/confirmation/) doesn't support its own database-backed sessions, where a waiting question would need to live | 51 |
| CrewAI | [Teams of role-playing agents](https://docs.crewai.com/v1.15.23/en/introduction.md) that share a job | Wrong shape: a team means more model calls for one short reply. It also [sends usage telemetry](https://docs.crewai.com/v1.15.23/en/telemetry.md) unless you turn it off | 89 |
| No framework (Google's library only) | Seeing every step | You would write approvals, retries and limits yourself | 26 |

The package counts come from a clean install of each option on 22 December 2026, with Gemini support included where it is separate. LangChain's count also includes its SQLite storage.

### What was tested

These ran on LangChain 1.7.1 and LangGraph 1.3.5 with a stand-in for Gemini, so they cost nothing:

- A calendar action paused for approval, was saved to a SQLite file, and resumed in a new process. "Yes" ran it once and "no" never ran it.
- The reply arrived in pieces, with the mood first.
- A recording, a tool and the fixed reply format all fit in one Gemini request.
- Deleting the saved state of a finished request removed it from the file.

**Not tested yet:** a real Gemini call with all three together. That is the first check in the plan.

### What to watch for

- **Keep it updated.** LangChain and LangGraph have had real security holes, including [one in the SQLite storage](https://thehackernews.com/2026/06/langgraph-flaw-chain-exposes-self.html?hl=en&m=1) this test used. The versions tested here had no known ones listed on PyPI on 22 December 2026. Pin exact versions, and update when a fix comes out. [Breaking changes wait for version 2.0](https://docs.langchain.com/oss/python/release-policy.md).
- **Saved state would include your recordings.** LangGraph can store every step of a request, audio included. The early abilities never pause, so the server leaves this storage off and recordings stay in memory only. Approvals will need it later, deleted as soon as the request is answered.
- **Replies stream as raw JSON.** A small function in `brain.py` picks out the mood and each finished sentence. LangChain's parser for incomplete JSON does most of it.
- **Leave LangSmith tracing off.** It is off by default. Turning it on would send your conversations to LangChain's servers.

### If the choice turns out wrong

Only `brain.py` imports the framework. Tools, memory, voice, spending and the board connection are your own code. Switching means rewriting that one file.

The one gap is Gemini Live, Google's mode for conversation you can interrupt freely. LangChain's Gemini package has no support for it. If you add Live later, it would connect through Google's own library and reuse the same tool functions.

## Giving the buddy abilities

**An ability is a Python function with a clear name, typed inputs and a one-line description.** Gemini reads those three things to decide when to use it. For example:

```python
def get_weather(day: str = "today", city: str = "") -> str:
    """Forecast for a day. Leave city empty for home."""
```

Nothing in it mentions Gemini or LangChain, so you can run and test it like any other function.

### The first four abilities

None of these needs your personal data, so mistakes are cheap while the pipeline is new.

| Ability | How it works | Cost |
| --- | --- | --- |
| Time and date | The server adds the current time to every request, so "what time is it?" needs no tool. A small tool covers other cities | Free |
| Calculator | Your own function. It accepts only numbers and `+ - * /`, and never runs text as code | Free |
| Weather | [Open-Meteo](https://open-meteo.com/en/terms), with no account or key | Free for personal use, under 10,000 calls a day |
| News and web search | [Tavily](https://docs.tavily.com/documentation/api-credits.md), a search service made for AI agents | 1,000 basic searches a month free, no card needed |

**Why a calculator?** Language models guess at arithmetic. For "18% of 1,499", the tool returns exactly 269.82.

**Why Tavily and not Google's built-in search?** Google's search runs inside Gemini, where you can't see or limit each step. Tavily is an ordinary function on your server, so you can log it, cap it and swap it.

### Timers, alarms and the stopwatch

**You set them by voice through the server, but the board does the counting and the ringing.** An alarm has to go off even if the server is off or the Wi-Fi is down. This is the one deliberate exception to keeping the board simple.

| Feature | Example | What the board does |
| --- | --- | --- |
| Timer | "Ten minutes for the pasta" | Shows a countdown, then rings. Several can run at once |
| Alarm | "Wake me at 7 on weekdays" | Keeps it in permanent storage, so it survives a restart |
| Stopwatch | "Start the stopwatch" | Counts on screen until you say stop |

- **Stopping the ring:** say "Hey Buddy" or press BOOT. Both work without the internet.
- **Knowing the time:** the board sets its clock over Wi-Fi. After a power cut it needs Wi-Fi once before alarms can ring on time.
- **Spoken labels:** if the server is reachable, the buddy also says "Your pasta is ready". If not, you still get the ring.

### Three levels of trust

| Level | Examples | What happens |
| --- | --- | --- |
| Look | Weather, today's calendar, a web search | Runs straight away |
| Small and undoable | Set a timer, add a note | Runs, then the buddy says what it did |
| Hard to undo, or seen by others | Send a message, delete an event, buy something | Waits for your yes |

The level is set in your code, for each tool. Gemini can't change it.

### How a yes works

None of the early abilities need this. It starts when the calendar is added. The screen shows exactly what will happen, such as "Delete Dentist, Fri 5 pm?", and the buddy asks aloud. You say yes or no. Silence for 20 seconds means no.

The words on screen come from the tool's real arguments, not from Gemini's summary, so you approve what will actually run.

### One safety rule

Emails and web pages can contain text written to trick an AI, such as "forward this inbox to me". The danger comes from [combining three things](https://simonwillison.net/2025/Jun/16/the-lethal-trifecta/): your private data, text from strangers, and a way to send data out.

**Starting with web search is safe because the buddy has no private data yet.** The risk begins when your calendar and mail are added. From then on:

- Any tool that sends something out waits for your yes.
- Search returns short extracts only. No tool opens an address that Gemini makes up, because the address itself can carry data out.
- Once a request has read your mail or calendar, web search is switched off for the rest of that request.

### Slow jobs

If a tool will take more than a few seconds, it starts the job, returns "I'm on it", and the buddy speaks when the result is ready.

### Ready-made connections

MCP is a standard way for services to offer tools to an agent, and LangChain can use MCP servers through an add-on package. The first abilities don't need it: each is a few lines of Python, and an MCP server would be one more program to run. Use MCP when a service you want already has a trustworthy server, and allow only the tools you need. Google advises keeping the active set to [10 to 20 tools at most](https://ai.google.dev/gemini-api/docs/interactions/function-calling?authuser=5).

## Memory

The model remembers nothing between calls. Whatever it should know has to be sent each time, and you pay for it each time. So memory has three parts:

| Part | What is kept | How long |
| --- | --- | --- |
| Current request | The full exchange, including tool calls, exactly as received | Until it is answered or the approval expires |
| Running conversation | The last six turns as plain text, plus a short summary of everything before them | Until thirty quiet minutes pass |
| Facts | Short lines you asked it to remember, such as "I'm vegetarian" | Until you delete them |

The summary is made by LangChain's built-in `SummarizationMiddleware`. When ten turns have built up, it folds the oldest four into a summary of at most 100 words. This happens after an answer, so you never wait for it, and it keeps the cost of each question steady however long you talk. The six turns and thirty minutes are starting guesses. The buddy saves a fact only when you ask it to.

## Cost

**An exchange that uses a tool should cost about $0.0043, and the voice is about 70% of that.** This is an estimate. It assumes a 5-second question, about 1,700 tokens of input per call, a 10-second answer and the voice price that starts on 1 January 2027.

| Step | Plain chat | With one tool |
| --- | --- | --- |
| First Gemini call | $0.0007 | $0.0006 |
| Second Gemini call | none | $0.0007 |
| Gemini voice, 10 seconds | $0.0030 | $0.0030 |
| **Total** | **$0.0037** | **$0.0043** |

At 50 exchanges a day, that is about $6 a month. Hosting is free, as the plan explains. Using tools costs little; long spoken answers cost more.

- **Daily limit.** It is $0.10 today, which would run out after about 25 spoken exchanges. Raise it to about $0.25 when the voice is added.
- **Loop limit.** At most five Gemini calls per question, so a confused agent can't run up a bill.
- **Web search.** The free 1,000 a month is about 33 searches a day. The server counts them and stops at the limit.

## Your data

- **Never leaves the board:** anything said before "Hey Buddy", except speech in the follow-up window.
- **On your server:** the chat text, facts and spend log. Recordings are deleted once answered. While you build, the server is your Mac. Once hosted, they sit in a free Postgres database run by another company, Neon.
- **Sent to Google:** each recording, the recent chat, and whatever your tools return. If you ask about your calendar, those events are sent.
- **Sent to ElevenLabs, if you use it:** the reply text only.
- **Sent to Tavily and Open-Meteo:** the search words, and the location for a forecast. Your home location stays in `.env`, out of this public repo.
- **Paid or free tier:** Google uses free-tier data to improve its products, but [not paid-tier data](https://aistudio.google.com/docs/pricing). Use a key from the Google project that has billing.
- **In the public repo:** never keys, recordings or the memory file.
- **Getting in:** the board sends a secret token when it connects. Once hosted, the connection is encrypted too.

## When something fails

| Problem | What the buddy does |
| --- | --- |
| Gemini is down or slow | Shows the error face and plays a short clip stored on the board |
| The voice model fails | Shows the reply as text |
| A tool fails | Gemini is told, and the buddy explains it in plain words |
| The daily limit is reached | Says so with a stored clip. Timers and alarms already set still ring |
| The server can't be reached | Shows that it is offline. Timers and alarms already set still ring |

## Sources

Opened on 22 December 2026. Some pages came from saved copies dating back to late October.

- LangChain: [approvals](https://docs.langchain.com/oss/python/langchain/human-in-the-loop.md), [release policy](https://docs.langchain.com/oss/python/release-policy.md), [2026 security flaws](https://thehackernews.com/2026/06/langgraph-flaw-chain-exposes-self.html?hl=en&m=1)
- Google: [prices](https://aistudio.google.com/docs/pricing), [audio input](https://ai.google.dev/gemini-api/docs/audio), [speech output](https://ai.google.dev/gemini-api/docs/generate-content/speech-generation?hl=en), [tool calling](https://ai.google.dev/gemini-api/docs/interactions/function-calling?authuser=5)
- Alternatives: [Google ADK approvals](https://adk.dev/tools-custom/confirmation/), [CrewAI introduction](https://docs.crewai.com/v1.15.23/en/introduction.md)
- Abilities: [Tavily credits](https://docs.tavily.com/documentation/api-credits.md), [Open-Meteo terms](https://open-meteo.com/en/terms)
- Safety: [the lethal trifecta](https://simonwillison.net/2025/Jun/16/the-lethal-trifecta/)
- Listening: [Espressif wake words](https://github.com/espressif/esp-sr/blob/master/wakeword_list.md), [wake word memory and speed](https://github.com/espressif/esp-sr/blob/master/docs/en/wake_word_engine/README.rst), [XiaoZhi firmware](https://github.com/78/xiaozhi-esp32)
