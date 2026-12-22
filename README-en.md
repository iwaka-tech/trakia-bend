# MoA Orchestrator — arbitrage between input and output tokens

[![CI](https://github.com/iwaka-tech/trakia-bend/actions/workflows/ci.yml/badge.svg)](https://github.com/iwaka-tech/trakia-bend/actions/workflows/ci.yml) ![C++20](https://img.shields.io/badge/C%2B%2B-20-blue) ![Qt 6.5+](https://img.shields.io/badge/Qt-6.5%2B-41cd52) [![License: MIT](https://img.shields.io/badge/license-MIT-lightgrey)](LICENSE)

**Language:** English · [Български](README-bg.md)

In the window's title bar the app is called **„Тракиа-Бенд“ (Trakia-Bend)**. The name appears only
there; it is not repeated inside the window.

A desktop app (C++20 · Qt 6 · CMake) for **Mixture-of-Agents with extractive re-ranking**: three
cheap models write in parallel, and the expensive model only *selects* the finished text, either
paragraphs or a whole answer. The strong model's output tokens cost 4–5× more than its input
tokens, so it reads a lot (cheap) and writes only `{"selected_ids": [...]}` (~20–40 tokens). Before
that, a cheap router determines the type of question and, with it, how to answer (see
[Routing](#routing-question-type)).

> **About the interface language.** The UI is in Bulgarian. This README uses English translations
> of the labels; the emoji in front of most of them make them easy to match on screen. The main
> ones:
>
> | On screen | In this README |
> |---|---|
> | ⚙ Опции · Доставчик · API ключ… · Конфигурация · ⟳ Обнови моделите | ⚙ Options · Provider · API key… · Configuration · ⟳ Refresh models |
> | Изглед: · 🖼 Фон · 🧑 Профили · Имена… · Чатове: 💾 Записване | View: · 🖼 Background · 🧑 Profiles · Names… · Chats: 💾 Saving |
> | 🌐 Търсене · 🧭 Вид · 🧠 Мислене · 📏 Отговор (Обичаен / Подробен) | 🌐 Search · 🧭 Type · 🧠 Thinking · 📏 Answer (Normal / Detailed) |
> | Авто / Винаги / Никога | Auto / Always / Never |
> | Изпрати · Нов разговор · Покажи източниците · Копирай | Send · New conversation · Show sources · Copy |
> | Модели · Етапи и цена · Под капака | Models · Stages and cost · Under the hood |
> | Няма надежден отговор | No reliable answer |
>
> Log lines and messages quoted below are translated as well.

## How it works

0. **Routing.** Greetings, thanks and goodbyes are recognised locally, with no request. Otherwise a
   cheap model (W1's by default) returns `{"category", "search", "difficulty"}`. The category picks
   a profile: mode, which workers, limits and how much the models should "think".
1. **Web search (when needed).** With "🌐 Search: Auto" the app searches when the router or the
   words in the question ("today", "the price", a recent year) call for it; "Always" and "Never"
   decide manually. W1's model searches the web **once** and returns up to 8 short facts with
   dates and sources. Both the workers and the Judge receive these facts (see
   [Reliability and web search](#reliability-and-web-search)).
2. **Parallel generation** according to the profile's mode — asynchronous POST requests to an
   OpenAI-compatible `/chat/completions` (OpenRouter, Concentrate, Google AI Studio…):
   - `paragraphs` (facts and explanations) — three different cheap models with their own roles:
     W1 *facts/structure*, W2 *examples*, W3 *risks*; no introduction or conclusion;
   - `whole` (code, maths, steps, writing) — the three models give a whole answer without the
     role prompts (those force 2–3 paragraphs of only facts, examples or risks and break code and
     step-by-step instructions);
   - `direct` (small talk) — one model answers briefly, without a Judge.

   Every request has a hard `max_tokens` and a `QTimer` timeout from the profile. A model that
   "thinks" gets extra time for thinking added to its timeout (see
   [Routing](#routing-question-type)). If a model fails or is late, orchestration continues with
   the rest. Each question is sent together with today's date, the facts from the search (if
   any), the conversation so far (see [Conversation](#conversation)) and permission to say "I have
   no reliable data" instead of guessing.
3. **Indexing.** In `paragraphs` mode the answers are split into paragraphs `[P1]…[Pn]`; for each
   one the app remembers which worker/model it came from. Noise (headings, "Here is the answer:",
   an unfinished last paragraph) is dropped, while a code block (```…```) stays a single paragraph,
   including its blank lines and `#` comments. In `whole` mode each whole answer is one candidate
   `[P1]…[P3]`, and a code block cut off by the limit is closed.
4. **Judge.** One request to the strong model: the question, the facts from the search and the
   candidates. The Judge has no internet access; it checks the text against these facts. It does
   not write text. With paragraphs it removes duplicated and unreliable ones and orders the rest
   (basics → examples → risks). With whole answers it picks exactly one. It replies in JSON.
   Parsing is tolerant (code fences, text around the JSON, `p2`/`[P3]`/`3`, truncated JSON →
   regex). If the Judge fails, the natural order is used, and for whole answers the first
   non-truncated one. If it returns an empty list for paragraphs, there is no answer and "No
   reliable answer" is shown. Which model is the Judge is chosen in the "Judge:" menu under
   "⚙ Options" (see [Choosing the Judge](#choosing-the-judge)).
5. **Assembly and calculator.** The answer is assembled from the IDs. With "Show sources" the links
   the search took its facts from appear below it (if there was a search). Above the answer it
   says who wrote it (see [Who wrote the answer](#who-wrote-the-answer)). The cost is computed from
   the real `usage` tokens (or from the billed amount — `usage.cost` on OpenRouter, `cost.total` on
   Concentrate) and compared with a hypothetical case: the strong model writing a text of the
   same length on its own. That request is never made; it is only a yardstick for the cost.
6. **ModelChecker.** At startup (or with the "⟳ Refresh models" button in "⚙ Options") it downloads
   the provider's catalogue (`https://openrouter.ai/api/v1/models` or
   `https://api.concentrate.ai/v1/models`), filters current prices and writes the best-value
   models for W1–W3 and the Judge into `models_config.json`, together with the "thinking" levels
   each of them accepts.

## Structure

```
MoAOrchestrator/
├─ CMakeLists.txt
├─ config/
│  ├─ models_config.json            built-in default configuration (:/config/…) — OpenRouter
│  └─ examples/                     built-in templates for the "Provider" menu
│     ├─ concentrate.json            Concentrate (concentrate.ai)
│     └─ google_ai_studio.json       Google AI Studio
├─ src/
│  ├─ main.cpp
│  ├─ core/                          moa_core — no UI, tested on its own
│  │  ├─ Prompts.h                   the four system prompts (verbatim)
│  │  ├─ AppConfig.h/.cpp            models_config.json: reading/atomic writing, paths
│  │  ├─ OrchestratorEngine.h/.cpp   parallel requests, paragraphs, Judge, cost calculator
│  │  └─ ModelChecker.h/.cpp         price audit and model selection
│  └─ ui/                            moa_ui — presentation only
│     ├─ MainWindow.h/.cpp
│     ├─ CollapsibleSection.h/.cpp
│     ├─ PortraitButton.h/.cpp     round button with a portrait (the three buttons above the answer)
│     ├─ BackgroundWidget.h/.cpp   the window background (PNG, JPEG, animated GIF)
│     ├─ Avatar.h/.cpp             profiles: pictures (square, circle, PNG copy) and names
│     ├─ ChatArchive.h/.cpp        saved chats: file name, Markdown, writing
│     ├─ GripSplitter.h/.cpp       splitter with a visible handle (between question and answer)
│     ├─ QueryEdit.h/.cpp          the question field: Enter sends, Shift+Enter adds a new line
│     └─ icons/                    weizenbaum.png, drinov.png, sofroniy.png (resources :/icons/)
└─ tests/
   ├─ MockLlmServer.h/.cpp           local OpenAI-compatible HTTP server
   ├─ tst_moa.cpp                    core: text, Judge, prices, configuration, ModelChecker, engine
   ├─ tst_ui.cpp                     the whole window against the mock server
   └─ tst_widgets.cpp                unit tests of the small UI parts (no window, no network)
```

**Architecture.** `OrchestratorEngine` is a `QObject`: slot `start(question, RunOptions{search,
category}, history)` / `cancel()` and signals `runStarted → [routeStarted] → routeFinished →
[searchStarted/searchFinished] → workerStarted/workerFinished ×N → judgeStarted/judgeFinished →
finished` (or `failed` / `cancelled`), plus `logMessage`. The static functions (`localRoute`,
`parseRoute`, `pickEffort`, `splitIntoParagraphs`, `parseJudgeSelection`, `buildWorkerUserMessage`,
`displaySources`, `computeCost`…) are pure and tested directly. `ModelChecker` is a separate
`QObject`. `MainWindow` only displays things and keeps the conversation; it contains no logic.

## Building

Requires Qt ≥ 6.5 (Core, Gui, Widgets, Network; Test for the tests), CMake ≥ 3.22 and a C++20
compiler. Tested with Qt 6.12.0 + MinGW 13.1 + Ninja.

**Qt Creator:** *File → Open File or Project* → `CMakeLists.txt` → kit *Desktop Qt 6.x MinGW 64-bit*
→ `Ctrl+R`. Tests: the *Tests* panel or `ctest`.

**From the command line (PowerShell)** — the paths are for a standard Qt installation:

```powershell
$env:PATH = "C:\Qt\Tools\mingw1310_64\bin;C:\Qt\Tools\Ninja;C:\Qt\Tools\CMake_64\bin;C:\Qt\6.12.0\mingw_64\bin;$env:PATH"
```

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64
```

```powershell
cmake --build build --parallel
```

```powershell
ctest --test-dir build --output-on-failure
```

Options: `-DMOA_BUILD_TESTS=OFF` (no tests), `-DMOA_DEPLOY_ON_BUILD=ON` (`windeployqt` after every
build, so the `.exe` starts with a double click from `build\`).

**Self-contained folder** (Qt DLLs, MinGW runtime, plugins — ~45 MB, runs without Qt installed):

```powershell
cmake --install build --prefix dist
```

Run `dist\bin\MoAOrchestrator.exe`.

## Running and the API key

**Provider.** The "Provider" menu in "⚙ Options" (see
[Options and the Models table](#options-and-the-models-table)) switches between OpenRouter,
Concentrate and Google AI Studio. Each provider has its own file with models and prices and its
own API key. The choice is remembered for the next start. The menu is disabled while a request is
running.

The key is **never written** into the configuration. Sources, in order of priority:

1. the environment variable named in `provider.api_key_env` (by default `OPENROUTER_API_KEY`,
   `CONCENTRATE_API_KEY` for Concentrate, `GEMINI_API_KEY` for Google AI Studio);
2. the "API key…" button in "⚙ Options" — the key is stored in the current user's `QSettings`,
   separately for each host (on Windows in the registry, `HKCU\Software\MoALab\MoAOrchestrator`,
   **unencrypted**). The dialog and the button's tooltip show which provider the key is for.

```powershell
$env:OPENROUTER_API_KEY = "sk-or-v1-..."
```

```powershell
.\build\MoAOrchestrator.exe
```

`Enter` sends (so does `Ctrl+Enter`, as before), `Shift+Enter` starts a new line, `Esc` cancels.
Enter in an empty field or while a request is running does nothing. Below the question field
there are four menus (see [Routing](#routing-question-type)):

- "🌐 Search: Auto ▾" — Auto / Always / Never;
- "🧭 Type: Auto ▾" — manual choice of the question type;
- "🧠 Thinking: Auto ▾" — manual thinking level for the workers;
- "📏 Answer: Normal ▾" — Normal / Detailed (a longer answer).

Search, thinking and length are remembered (`ui/web_search_mode`, `ui/effort_mode`,
`ui/answer_length`); the type is not, because it is meant for experiments. Above the answer there
are three portrait buttons (see [Portrait buttons](#portrait-buttons)):

- "New conversation" starts from scratch (see [Conversation](#conversation));
- "Show sources" shows the web links each answer relies on below it. If there was no search, a
  note explains why there are no links (e.g. "this answer is without a web search. For links,
  choose '🌐 Search: Always'"). It is off by default and the choice is remembered
  (`ui/show_sources`). Which model wrote which paragraph is shown in the heading above the answer
  and in "Under the hood" → "Paragraphs";
- "Copy" copies the answer as Markdown (with the web links, if any).

"Under the hood" shows all paragraphs (selected/rejected), every request with its tokens and cost,
what the search found ("Search" tab), the Judge's raw output and the log (the log also goes to Qt
Creator's *Application Output*).

## Options and the Models table

In the top right is the **"⚙ Options ▾"** button. It shows and hides the bar with the settings you
don't touch on every question:

- "Provider:";
- "API key…";
- "Configuration" — opens the file's folder; its tooltip shows the path and the date of the prices
  (they are no longer in the status bar at the bottom right);
- "Judge:" (see [Choosing the Judge](#choosing-the-judge));
- "⟳ Refresh models".

Below them, one line explains what exactly "⟳ Refresh models" changes with the current
configuration. At the very bottom is the "View:" row:

- "🖼 Background ▾" — a picture behind the window (see [Window background](#window-background));
- "🧑 Profiles ▾" — your name and the AI's name, your picture and the bot's picture in the
  conversation (see [Profiles: names and pictures](#profiles-names-and-pictures));
- "Chats: 💾 Saving: auto ▾" — the folder where conversations are saved, and when (see
  [Saved chats](#saved-chats)).

The bar is hidden by default and the choice is remembered (`ui/options_open`). If the provider
has no API key, the button becomes "⚙ Options ⚠" and the bar opens by itself so that "API key…"
is visible.

**What "⟳ Refresh models" updates.** It updates the four slots: W1 Facts, W2 Examples, W3 Risks and
the Judge. The Judge changes only if it was not chosen manually from the menu. It also saves their
prices, the prices of the options in "Judge:" and the "thinking" levels each model accepts.

The question types (🧭 Code, Maths, Steps, …) **have no models of their own**. They all use these
four slots; the type changes only the mode, the limit and the thinking level (see the profiles in
[Routing](#routing-question-type)). The router (🧭) and the search (🌐) don't have separate models
either. By default both use W1's model (`router.model_role`, `web_search.searcher`). With
`model_checker.auto_apply: false` the button only shows the recommendations without changing
anything (see [ModelChecker](#modelchecker)).

**The "Models" table.** The arrow button "Models" in the top left shows and hides it. The table is
open by default and the choice is remembered (`ui/models_open`). It has one row each for W1–W3 and
the Judge. The columns are:

| Column | What it shows |
|---|---|
| Slot | the role and extra duties — e.g. "W1 · Facts + router, search", "Judge · manual" |
| Model | the ID; the tooltip also shows `extra_params` |
| Price per 1M (input / output) | from the configuration (refreshed with "⟳ Refresh models") |
| Thinking: levels it accepts | from the catalogue — e.g. "none · low · high · max (usual none)", "doesn't think", "always thinks: low · medium · high" or "unknown" |
| On the last question | the level sent and the reasoning tokens — e.g. "low · 240 reasoning tokens" |

"Usual" is the level from the model's `extra_params`. It is sent when the question type doesn't ask
for another one.

The last column can also show:

- "default" — the request has no thinking field and the model thinks as it decides;
- "not used" — the worker isn't needed for this question type;
- "not called" — for example the Judge in small talk;
- "low (type asks for medium)" or "low (medium selected)" — the requested level (from the type or
  from "🧠 Thinking") is medium, but the model received low. Either it doesn't accept medium and got
  the closest level, or it rejected the level with HTTP 400 and the request was repeated without
  it. The tooltip says which.

Below the table it says what level each type asks for at difficulty 1 / 2 / 3. By default:

- Code — none / low / medium;
- Maths — low / medium / high;
- the other types — "usual".

With a manual level from "🧠 Thinking" it says "Thinking: chosen manually — medium for all workers".
The Judge and the router always think at their "usual" level. If the "Thinking" column shows
"unknown", ModelChecker hasn't saved the levels yet — press "⟳ Refresh models".

**"▾ Stages and cost".** The arrow above the chips hides and shows the row of stages together with
the savings card. The section is open by default and the choice is remembered (`ui/stages_open`).

**The chips** in the stages row are short, without model names (those are in the tooltips and in
the table):

- before the question — "🧭 Route · W1", "🌐 Search · W1", "W1 · Facts", "Judge";
- during the analysis — "🧭 Analysis ⏳";
- after the analysis — the type and difficulty ("🧭 Code · difficulty 2") and "🌐 No search" if the
  search was skipped.

**The "Send" and "New conversation" buttons glow.** They have a soft halo that gets stronger on
hover. When a button is disabled (for example "New conversation" before the first answer) the halo
goes out. "Copy" glows only on hover, and "Show sources" on hover and while it is switched on.

### Portrait buttons

The three buttons above the answer are round portraits with a badge, honouring three forerunners of
what they do:

- "New conversation" ("chat +" badge) — **Joseph Weizenbaum** (1923–2008), creator of ELIZA (1966),
  the first chatbot;
- "Show sources" ("open book" badge) — **Marin Drinov** (1838–1906). In June 1879, at his proposal,
  the library was given the status of a state institution as the Bulgarian National Library;
- "Copy" ("two sheets" badge) — **Sofroniy Vrachanski** (1739–1813). In 1765, still as Stoyko
  Vladislavov, he made the first copy of the "Slavonic-Bulgarian History" (*Istoriya
  slavyanobolgarskaya*).

Each button's tooltip says what it does and whom it honours. On hover the portrait grows slightly,
when pressed it shrinks, and when disabled it is grey. "Show sources" is a toggle: when on, it has a
ring and a halo, and the web links appear below the answers; a second click switches it off. After
a click a small bubble briefly appears above the button: "Copied", "Sources: shown" or "Sources:
hidden".

The pictures are `src/ui/icons/*.png` (256×256, transparent background), cut out of the concept art
for the three icons. The button scales them down to 52 px. All three share one format: a circle
centred at (126, 126) with radius 124.5 and a badge at the bottom right. The ring of the switched-on
toggle is drawn along that circle. A new picture in the same format is added by replacing the PNG
file.

### Window background

"⚙ Options" → "🖼 Background ▾" puts a picture behind the window:

- "Choose a picture (PNG, JPEG, GIF)…" — an animated GIF moves;
- "Dimming: light / medium / strong" — how opaque the layer in the window's colour over the picture
  is (medium by default), so that the text stays readable;
- "No background".

The picture fills the window, centred and without stretching ("cover"). The fields, tables and the
"⚙ Options" bar become slightly transparent only while there is a background. The GIF's frames are
scaled once each, and the animation pauses while the window is minimised. Very large pictures are
scaled down on load (to 3840 px on the long side).

The path and the dimming are remembered (`ui/background_path`, `ui/background_dim`). The file itself
is not copied: if it is moved, deleted or damaged, a message appears (in the status bar and in the
log) and the window stays without a background.

### Profiles: names and pictures

"⚙ Options" → "View:" → "🧑 Profiles ▾": "Names…" is at the top, the pictures below it.

**Names.** "Names…" opens a small dialog:

- "Your name:" — shown before every question instead of "Question:" ("**Ivaylo:** …"). Empty =
  "Question:";
- "The AI's name:" — above every answer ("**Orpheus**"). Empty = "Тракиа-Бенд". The name row is
  shown as soon as a name or a picture is set;
- "Let the AI know my name too" — off by default and disabled while you have no name.

The AI's name goes into the service note sent to the workers: "The assistant is called 'Orpheus' —
introduce yourself by this name when asked what your name is or who you are." So to "What's your
name?" the AI answers with it. Your name goes there only with the checkbox ticked — it is then sent
to the provider (OpenRouter, Concentrate, Google) with every question, and the log says "· your name
is sent to the models". The router, the search and the Judge don't receive the names. Without names
the requests are the same as before; the system prompts (`Prompts.h`) do not change.

Names are up to 40 characters: new lines and extra spaces are removed, and markdown characters (`*`,
`_`, `[` …) are shown literally. The choice is remembered (`ui/user_name`, `ui/bot_name`,
`ui/share_user_name`). In the displayed conversation the names change immediately; the models
learn them from the next question.

**Pictures.** They are round and sit next to the names in the conversation:

- "My picture…" — your picture, before every question;
- "The bot's picture…" — on the row with the AI's name above every answer. The row also stays above
  "⏳ …" while the models are working;
- "Remove my picture" and "Remove the bot's picture" — disabled while there is no picture.

The menu items show the current pictures as icons, and the button's tooltip says which one is set.
Without a picture that side of the conversation looks as before. The pictures are 40 px and stay
sharp on scaled displays (125 %, 150 %).

PNG, JPEG, GIF (first frame) and BMP are accepted; WebP only if the *Qt Image Formats* module has
been added to Qt. A photo from a phone is rotated according to EXIF. A square is cut from its
centre, scaled down to 256 px and kept as a PNG copy in the configuration folder:
`avatars/user.png` and `avatars/bot.png`. So, unlike the background, the original may be moved or
deleted. The path of the copy is remembered (`ui/avatar_user`, `ui/avatar_bot`).

- If the new picture is unusable (not a picture, damaged or missing), a message appears and the
  previous picture stays.
- If the copy is deleted or damaged, a message appears at the next start (in the status bar and in
  the log) and the picture is gone.
- Changing a picture redraws the conversation without moving the view.
- Text from the models and from web pages cannot inject a picture: the conversation is markdown
  without HTML, and the characters that stand in for the pictures are stripped from it.

### Saved chats

"⚙ Options" → "View:" → "Chats: 💾 Saving: auto ▾" (or "manual"):

- "Save automatically" — on by default;
- "Save this chat now" — works with manual saving too;
- "Chats folder…" — choose a folder; if it doesn't exist, the app creates it on the first save;
- "Open the folder (…)" — also shows the path.

Until you choose another one, the folder is `Documents\Тракиа-Бенд\Чатове`. The choice is
remembered (`chats/folder`, `chats/autosave`).

**When it saves.** Automatically — after every answer, into the same file for the whole
conversation. So on "New conversation" or when the window is closed, the chat is already saved, even
after a crash or a power cut. On "New conversation" and on closing it saves once more if anything
is unsaved (for example changed names). "New conversation" tells you in the status bar where the
previous chat was saved, or with manual saving that it wasn't saved. Turning automatic saving on
saves anything unsaved right away. When the folder changes, the current chat goes to the new one on
the next save; the old copy stays.

**The file** is Markdown and can be read in any editor, for example
`2026-12-08 21-30 Are the SoftUni people any good.md` (translated example):

```
# Are the SoftUni people any good

*Тракиа-Бенд · 8 December 2026 · OpenRouter · 2 questions*

---

**Ivaylo** · 21:30

> Are the SoftUni people any good

**Orpheus** · 21:31

…the answer…

**Web sources:**

1. [title](https://…)

*Assembled answer · 3 of 9 paragraphs from W1, W2, ordered by the Judge · $0.0089*
```

- The name comes from the date, the time and the first question (up to 60 characters). Characters
  forbidden in file names (`\ / : * ? " < > |`) become spaces; an empty question gives "Chat". If
  another chat has already taken the same name, the new one gets " (2)", " (3)" and so on.
- The web sources are in the file even if "Show sources" is off. The note below the answer says how
  it was obtained (like the heading above it in the window) and what it cost.
- Failed and cancelled questions don't go into the file, just as they don't go into the
  conversation.
- The file is written through a temporary file, so an interruption never leaves half a chat.
- Automatic saving only writes a log line ("💾 Chat saved: …") so as not to hide "Done in …". If it
  fails (no folder, no write permission), the message is in the status bar and in the log, and the
  app carries on. The chat stays unsaved until you choose a folder that can be written to. "New
  conversation" also says that the previous one wasn't saved, and why — but doesn't stop: the
  unsaved conversation is lost.

Opening a saved chat back in the app is not supported yet.

## Who wrote the answer

The Judge **never writes** the text of the answer — it only selects (and, with paragraphs, orders).
So the heading above the answer says whose text it is:

- "**Assembled answer** · 4 of 6 paragraphs from W1, W2, W3, ordered by the Judge" — `paragraphs`
  mode;
- "**Selected answer** · W2 deepseek-v4.1-flash-1017, selected by the Judge" — `whole` mode;
- "**Direct answer** · W1 mistral-small-24b-instruct-2501, without a Judge" — small talk;
- "**Answer** · none reliable — the Judge rejected all N paragraphs".

The heading's tooltip lists the models with their full IDs. The status bar and the last two lines
of the log say the same, for example:

```
■ Done in 8412 ms · the answer is from W2 deepseek/deepseek-v4.1-flash-1017 (P2) — selected by Judge anthropic/claude-sonnet-5
■ Cost: orchestration $0.012321 (5 requests) vs $0.011190 if anthropic/claude-sonnet-5 answered alone → more expensive by $0.001131 (10.1%)
```

The second line is only a cost comparison, not the source of the answer. See
[How the savings are calculated](#how-the-savings-are-calculated).

## Conversation

The app works as a chat: after the answer the field is cleared, and the next question continues the
conversation. Every request (search, workers, Judge) gets the last 3 questions and answers, each
shortened to 1500 characters. That is why follow-ups like "On the contrary, …" or "And him?" are
understood. The view shows the whole conversation, with the newest question scrolled to the top; the
label "conversation: N questions" says how many turns there are. "New conversation" clears both the
view and the history. A failed or cancelled request doesn't enter the conversation — the question
stays in the field for another try. The conversation is kept in memory only while the app is open,
but it is also saved as an `.md` file (see [Saved chats](#saved-chats)). The history makes every
request a little longer (input tokens) — and the baseline includes it, because a direct answer
would get it too.

**Field sizes.** Below the "🌐 Search … 📏 Answer" choices there is a handle: a faint line across the
window with a short bar in the middle (it lights up on hover and the cursor becomes ↕).

- Drag it down — the question field gets taller, for a long question.
- Drag it up — the answer gets more room.
- The answer takes the remaining space, also when the window gets taller.
- The field stays at least about two lines high, and the answer never disappears.
- Double-clicking the handle restores the field's usual height (92 px).

The height is remembered (`ui/query_height`). More room for the answer comes from the "Models" and
"Stages and cost" arrows, which hide the table and the stages.

## Routing: question type

One recipe for every question caused two problems. "Hello!" led to "No reliable answer": the
facts/examples/risks roles don't fit small talk, and the Judge rejected what it couldn't verify. An
SQL query, on the other hand, stopped halfway: the limit was 450 tokens, the paragraphs were cut
inside the code, and the Judge mixed paragraphs from different models. Both problems come from the
answer's **mode**, not from the models. So the first step picks a mode.

**Step 0 — local rules ($0, 0 s).** A message consisting only of a greeting, thanks, a goodbye or
"how are you" (up to 6 words, BG/EN) becomes "Small talk" without the router. "Hello, who created
C++?" contains other words too and goes to the router. Time words ("today", "now", "at the
moment", "the latest", "the price", "the exchange rate of"…) or a year from last year up to 5 years
ahead mark the question as depending on current data.

**Step 1 — router.** The cheap model of `router.model_role` (W1 by default — no "thinking", the
fastest) receives only a user message. It contains the categories, when a search is needed, the
difficulty scale, the previous turn of the conversation (the answer up to 300 characters) and the
question. The router replies with JSON following a schema with enumerated values
(`response_format: json_schema`):

```json
{"category": "code", "search": false, "difficulty": 2}
```

Instead of numeric codes (1.1, 1.2 …) the router returns words from a closed list. The output is
just as short (~15–25 tokens), and the schema doesn't allow an unknown value. If the provider
doesn't accept the schema (HTTP 400), the request is repeated without `response_format`, then with
only the required fields. On an error, a timeout (`router.timeout_ms`, 6 s) or an unintelligible
reply the app continues as "Facts and explanations", exactly as before the router existed. The 🧭
chip is then orange and the log says why.

**Step 2 — profile** from `categories` in the configuration (editable):

| Type | Mode | Workers | `max_tokens` | Timeout | Effort at difficulty 1 / 2 / 3 | Search with "Auto" |
|---|---|---|---|---|---|---|
| `chat` — small talk | `direct` | W1 | 200 | 8 s | — | never |
| `facts` — facts and explanations | `paragraphs` | W1–W3 (roles) | 450 (from `orchestration`) | 10 s | — | per router |
| `code` — code | `whole` | W1–W3 | 1500 | 30 s | none / low / medium | per router |
| `math` — maths | `whole` | W1–W3 | 2500 | 45 s | low / medium / high | per router |
| `howto` — steps and tables | `whole` | W1–W3 | 1200 | 25 s | — | per router |
| `writing` — writing | `whole` (temperature 0.8) | W1–W3 | 1200 | 25 s | — | never |

- `direct` — one model gives a short natural answer, without a Judge (the chip says "Judge — not
  needed").
- `paragraphs` — the original MoA: the three roles with the verbatim system prompts produce
  paragraphs, and the Judge selects and orders paragraphs.
- `whole` — the three models give a whole, self-contained answer **without** the role prompts. The
  instructions are in the user message, according to the type:
  - the code is in one complete block;
  - the solution is step by step, with a final answer;
  - the steps are numbered;
  - for writing — only the requested text.

  The limit is stated there too, so that they finish the answer before reaching it. The Judge
  selects **exactly one** answer, because whole answers can't be glued together. An empty selection
  here doesn't mean "no answer": the first answer not cut off by the limit is shown.

The prompts in `Prompts.h` stay verbatim. The `whole` and `direct` modes simply don't use them.

**"Thinking" effort.** The profile asks for a level according to the difficulty. It is reduced to
the levels the model accepts (`workers[].reasoning_efforts`, filled in by ModelChecker):

- DeepSeek V4.1 Flash (`none/low/high/max`) gets `low` for `medium`;
- a model without "thinking" (Mistral Small, `[]`) gets no level;
- a model about which nothing is known gets the level as requested.

The parameter depends on the provider: `reasoning.effort` on OpenRouter, `reasoning_effort`
elsewhere. Thinking tokens count towards `max_tokens`, so the limit is raised to make room for
them: minimal +256, low +1024, medium +2048, high +4096, xhigh/max +8192. If the model returns
HTTP 400 for the new level, the request is repeated with the model's own `extra_params` (e.g.
`"effort": "none"`), not with a bare body. Otherwise DeepSeek would "think" at its default level.

**Time for thinking.** Thinking takes time as well as tokens. So time is added to the profile's
timeout according to the level sent to each model (roughly 100 reasoning tokens per second):
minimal +3 s, low +10 s, medium +20 s, high +40 s, xhigh/max +80 s. A model without thinking (e.g.
Mistral) gets no allowance. The log shows it — for example for small talk with "🧠 medium":
"▶ Direct answer from W1 … (timeout 28000 ms = 8000 + 20000 for thinking medium, max_tokens 200, …)".

Before the allowance, a "Small talk" question (8 s timeout) with a manual "🧠 Thinking: medium"
stopped with "no answer in 7993 ms": the model was thinking for longer than 8 s. If the called
models still don't make it in time with the allowance, the error says so plainly: "The model did not
answer in time: W1 qwen3.7-flash (thinking medium): no answer in … ms". The advice below it is
"🧠 Thinking: Auto" or a larger `timeout_ms` for this type. The reasons listed come only from the
models that were called (not from "not used" ones), and "Check the API key…" appears only for HTTP
and network errors.

**Manual choice.** The "🧭 Type: Auto ▾" drop-down (next to the search) sets the type by hand — for
tests and comparisons. The router is then called only if needed: for the difficulty (a profile with
effort, when the level isn't chosen manually) or for the search with "Auto".

**"🧠 Thinking: Auto ▾"** sets the level by hand: none (`none`), `low`, `medium` or `high`. The manual
level replaces the level from the type and difficulty:

- it applies to all workers for every question type, including small talk;
- each model gets the closest level it accepts, and the room for thinking in `max_tokens` is
  raised, as with the profiles;
- the Judge and the router are unchanged — they think according to their own `extra_params`.

"Auto" restores the per-type levels. The choice is remembered (`ui/effort_mode`), and the log notes
it: "▶ Request #N · search: Auto · thinking: high (manual)" and "effort high (manual)". A higher
level means a slower and more expensive answer, because reasoning tokens are billed as output. The
baseline ("if X answered alone") doesn't include them — see
[How the savings are calculated](#how-the-savings-are-calculated).

**"📏 Answer: Normal / Detailed".** "Detailed" gives a longer answer with explanations and examples:

| Type | Mode | `max_tokens` | Timeout | Instruction in the user message |
|---|---|---|---|---|
| Facts (`paragraphs`) | becomes `whole`: the three models write whole answers, the Judge picks one | at least 1500 | at least 25 s | "explain thoroughly — the essentials, the reasons and the context, with examples" |
| Code, Maths, Steps, Writing (`whole`) | unchanged | ×2 | ×2 | "detailed answer … use the space" instead of "write concisely" |
| Small talk (`direct`) | unchanged | ×4 (200 → 800) | ×2 | "in detail" instead of "briefly" |

Facts switch mode because the verbatim role prompts limit each role to 2–3 short paragraphs, so the
answer wouldn't get any longer otherwise. The Judge also gets the rule "if equally accurate, prefer
the more thorough candidate". The time for thinking is added to the timeout as well. The chip shows
"🧭 Facts · detailed", and the log "answer: detailed" and "…, detailed)". "Detailed" is slower and
more expensive (more output tokens). The cost is compared as before: the strong model would write
an answer of the same length.

**"🌐 Search: Auto ▾".** The decision is made in this order:

1. small talk never searches;
2. "Never" and "Always" decide manually;
3. then — the profile's `search`;
4. then — a time word or a recent year (only for facts and steps);
5. then — the router's opinion;
6. without a router, facts and steps are searched.

The choice is remembered (`ui/web_search_mode`). The old "Web search" checkbox is converted:
ticked → "Auto", unticked → "Never".

**The 🧭 chip** shows the type and difficulty ("🧭 Code · difficulty 2"). Its tooltip says:

- who decided — a rule, the router, manual or fallback;
- the mode and the effort;
- whether a search is made, and why;
- the router request: model, time, tokens and the raw JSON.

Workers that don't take part have a dashed border.

**Router, or the Judge as router?** The idea "the Judge analyses first" is a setting:
`"router": {"model_role": "judge"}`. The router is then the strong model — with its `max_tokens`
if it is one of the "thinking" ones. Approximate figures per question:

| | Cheap router (default) | Judge as router |
|---|---|---|
| Cost | ~$0.00005 (≈ +1%) | ~$0.0015–0.009 (+35% to +200% on top of ~$0.0046 for a typical request; the upper bound is for a "thinking" Judge) |
| Time | +0.5–1.5 s | +1–15 s |
| Quality | classifies the type — a task even a small model handles | the same; may have an edge with ambiguous questions |

So by default the cheap model does the analysis, and the strong one writes only the JSON with the
IDs. Both variants can be compared live: see the "🧭 Router" row in "Under the hood" → "Models and
cost".

Why does the category pick a profile rather than a model from a leaderboard? The OpenRouter
catalogue has a data date (`knowledge_cutoff`) and Artificial Analysis indices, but as of 2026-12-07
coverage is thin:

- the date is filled in for 128 of 464 models, and among ours only for Mistral Small;
- the coding index is empty everywhere;
- there are no indices for maths or literature.

That is why the profiles live in the configuration.

## Reliability and web search

Cheap models don't know what happened after their training data ends, and by default they write
confidently even when they don't know. So (the system prompts stay exactly the same — everything is
in the user messages):

- **The date and the right to say "I don't know".** Every worker gets today's date and an
  instruction: if the answer depends on events after its data ends, or it isn't sure of a specific
  fact (date, result, ranking, number, version), it should say so explicitly instead of guessing.
  With facts from the search, the instruction is to rely on them (where they conflict, the facts
  win), and to say "I have no data" only about things that are missing from the facts.
- **A stricter Judge.** The Judge has no internet access — it only selects paragraphs. After the
  paragraphs it is sent reliability rules: exclude false and unverifiable specific claims, and don't
  select paragraphs that contradict each other. With facts from the search — exclude paragraphs
  that contradict them and (if the facts answer the question) paragraphs saying "there is no data".
  Without a search, an honest "no data" is preferable to a guess. If the question doesn't ask for
  specific facts (a greeting, an opinion, advice, a creative task), a paragraph is not excluded just
  because it can't be verified. If nothing is reliable, return `{"selected_ids": []}`. The app then
  shows "No reliable answer" (not all the paragraphs), and the indicator shows "—" and only the
  amount paid.
- **One answer to "which model are you".** The workers are different models and each would say
  something different about itself. So they get a service note with the names of the three worker
  models and the Judge: if the question is about the assistant itself, they answer on behalf of the
  "MoA Orchestrator" system. The Judge, in turn, picks paragraphs from only one role.
- **Web search — one for everyone.** Before the workers, the model of `web_search.searcher` (by
  default "Facts", i.e. W1's model) searches the web once — without a system prompt (the verbatim
  prompts are for the workers). Its task is not to answer but to return up to 8 short facts, each
  with a date and a markdown link to the page. It should prefer official sources and established
  media, avoiding fan wikis, forums and social networks. Anything unconfirmed should be marked
  "Unconfirmed: …". The step has its own timeout (`web_search.timeout_ms`, 25 s) and limit
  (`web_search.max_tokens`, 900); the workers start after it. The facts reach the three workers and
  the Judge without the link addresses.
  - **The sources below the answer** are the pages the search cites (citations and links in the
    text). If there are none, the visited pages, excluding social networks, fan wikis and bare home
    pages. Duplicates and `utm_*` are dropped; up to 8 are shown, `http(s)` only. They open in the
    external browser.
  - OpenRouter (`web_search.api: chat_completions`): `{"plugins":[{"id":"web","max_results":3}]}`
    in `/chat/completions` — Exa search, ~$0.007 per request; sources from `message.annotations`
    ([documentation](https://openrouter.ai/docs/guides/features/plugins/web-search)).
  - Concentrate (`web_search.api: responses`): the search goes through `POST /responses` with the
    tool `{"type":"web_search","search_context_size":"medium"}`, `tool_choice: "required"` (the model
    must search), `max_tool_calls: 2` and `include: ["web_search_call.action.sources"]`. It uses the
    model's built-in search if it has one, otherwise Exa (~$0.007 for 3 results). The sources are the
    cited ones (`url_citation`) and the visited ones (`web_search_call.action.sources`), and
    `tool_usage` says how many searches there were. `medium` gives more text from the pages — the
    facts for everyone depend on this one search. A file from before the shared search (without
    `searcher`, with `"low"`) is converted automatically. `web_search_options` in Chat Completions is
    accepted but **does not search** (0 sources, an answer from memory), so old files with it are
    converted too ([documentation](https://concentrate.ai/docs/api-reference/endpoint/web-search)).
  - Google AI Studio (the OpenAI-compatible endpoint): no search is configured — the "🌐 Search"
    choice is disabled.

  On HTTP 400 the search is tried once more with fewer parameters (for Concentrate — without
  `temperature`, `tool_choice`, `max_tool_calls` and `include`), but still with search. There is no
  variant without search: facts "from memory" would look as if they had been found online. If the
  search fails, the workers answer without facts, and the "🌐 Search" chip and the log say why. If
  the provider reports 0 searches, the chip shows "didn't search" (orange): the model's text is from
  memory and is not passed on, and no search is added to either the cost or the baseline.

The search doesn't make the models infallible: it gives everyone current facts, and the Judge
decides what to trust. For questions about today's events, check the sources; the raw facts and all
visited pages are in "Under the hood" → "Search".

## Choosing the Judge

The "Judge:" menu in "⚙ Options" chooses which strong model orders the paragraphs:

- **Auto** — [ModelChecker](#modelchecker)'s choice: the cheapest of the priority families, only
  among models whose "thinking" (reasoning) can be switched off. It changes on every check.
- **A ready-made option** from `judge_options` in the provider's configuration:

| Option | OpenRouter | Concentrate | $ per 1M (input / output) | "Thinking" |
|---|---|---|---|---|
| Claude Sonnet 5 | `anthropic/claude-sonnet-5` | `claude-sonnet-5` | 2 / 10 | off (`none`) |
| GPT-6.2 Sol | `openai/gpt-6.2-sol` | `gpt-6.2-sol` | 2 / 10 | mandatory, effort `low` |
| Gemini 4 Neon | `google/gemini-4-neon` | `gemini-4-neon` | 3 / 15 | mandatory, effort `low` |
| Gemini 4 Carbon | `google/gemini-4-carbon` | `gemini-4-carbon` | 4 / 20 | mandatory, effort `low` |
| Gemini Decision 2 | `google/gemini-decision-2` | — | 0.10 / 0 | doesn't think (Decisions API, see below) |

The prices are from the public catalogues as of 2026-12-06; ModelChecker refreshes them on every
check. The chosen option is written to `judge` immediately with `"pinned": true`, and ModelChecker
no longer changes it (the log says what the automatic choice would have been). "Auto" restores its
latest recommendation (`recommendations.judge`). The menu is disabled during a request and during a
price check. Google AI Studio has no options (the IDs there can't be checked without a key) — the
menu is disabled. Another model is added as a new entry in `judge_options` (`title`, `model`,
prices, `extra_params`, `max_tokens`).

**Gemini Decision 2 (Decisions API).** This is not a chat model: it writes no text, it answers
questions with probabilities through `POST {base_url}/decisions` (`"api": "decisions"` on the
option). Only input is billed ($0.10 per 1M); output tokens are free. It is available on OpenRouter
only. Instead of `{"selected_ids": [...]}` the Judge gets:

- with paragraphs — one yes/no question (`noul`) per paragraph: "should it stay in the final
  answer". Paragraphs with probability ≥ `decision_threshold` (0.5 by default) stay, in the natural
  order (facts → examples → risks). If none passes the threshold — "No reliable answer", as with an
  empty selection;
- with whole answers — one `choice` question between P1…Pn; the most probable one wins.

A refusal by the model or an HTTP error leads to the fallback order, as with the regular Judge.
"Under the hood" → "Judge" shows the questions sent and the probabilities. A Decision model can't
write the answer itself, so the cost is compared with the first option that writes text (Claude
Sonnet 5 by default). The option is added once to older configuration files too
(`judge_options_revision: 2`); if you delete it, it doesn't come back. ModelChecker doesn't refresh
its price, because it isn't in the chat-model catalogue.

**Judges that "think".** GPT-6.2 Sol and Gemini 4 Neon/Carbon don't allow reasoning to be switched
off. So their options send the lowest effort (`{"reasoning":{"effort":"low"}}` on OpenRouter,
`{"reasoning_effort":"low"}` on Concentrate) and `max_tokens: 2000`: room for the thinking tokens
plus the JSON. The general cap of 100 tokens would be eaten by the thinking and the reply would be
empty. Thinking tokens are billed as output — e.g. 300 tokens × $10 per 1M = $0.003 per request, as
much as the whole Judge without thinking. That's why for them the baseline also includes the
measured reasoning tokens (the same model would think when answering directly), and the Judge's chip
and "Under the hood" → "Judge" show how many of its output tokens are reasoning. If the Judge
doesn't make it within 30 s, increase `orchestration.judge_timeout_ms`.

## Configuration (`models_config.json`)

Which file is used:

1. `--config <path>` on the command line — it is the first entry in the "Provider" menu;
2. otherwise — the file of the last chosen provider (`models_config.json` for OpenRouter,
   `concentrate.json`, `google_ai_studio.json`) in the configuration folder:
   - next to the `.exe`, if there is a `models_config.json` there (portable mode);
   - otherwise `%LOCALAPPDATA%\MoALab\MoAOrchestrator\`.

A missing file is created from the built-in template of the same name (also with `--config`). The
name `concentrate.json` gives the Concentrate template, and an unknown name the OpenRouter one. The
"Configuration" button opens the current file's folder.

| Field | Default | Meaning |
|---|---|---|
| `provider.base_url` | `https://openrouter.ai/api/v1` | root of the OpenAI-compatible API; requests go to `{base_url}/chat/completions` |
| `provider.api_key_env` | `OPENROUTER_API_KEY` | which environment variable the key is read from |
| `provider.kind` | `auto` | API quirks: `openrouter`, `concentrate` or `generic`; `auto` detects them from the host in `base_url` |
| `provider.extra_params` | — | merged into the body of every request (the model's take precedence), e.g. `{"routing":{"provider":{"sort":"cost"}}}` |
| `orchestration.worker_timeout_ms` | `10000` | timeout of each worker (including a possible retry) when the type's profile has no `timeout_ms` of its own; time for thinking is added according to the level sent |
| `orchestration.judge_timeout_ms` | `30000` | Judge timeout |
| `orchestration.worker_max_tokens` | `450` | hard limit on each worker's output |
| `orchestration.judge_max_tokens` | `100` | safety cap; only the ~20–40 tokens actually generated are paid for |
| `orchestration.judge_response_format` | `json_object` | `json_object`, `json_schema` (strict schema with an enum of the valid IDs) or `none` |
| `orchestration.min_paragraph_chars` / `max_paragraphs_per_worker` | `25` / `4` | paragraph filter |
| `orchestration.drop_truncated_tail` | `true` | with `finish_reason=length`, skips the unfinished last paragraph |
| `workers[]` / `judge` | — | `model`, `input_price_per_m`, `output_price_per_m` ($ per 1M tokens), optionally `extra_params` (merged into the request body, e.g. `{"reasoning":{"effort":"none"}}`) and `max_tokens` |
| `judge.api` / `judge_options[].api` | — | `decisions` = a Decision model via `POST {base_url}/decisions` (e.g. Gemini Decision 2); absent — `/chat/completions` |
| `decision_threshold` | `0.5` | only with `"api": "decisions"`: a paragraph stays if its probability is ≥ the threshold |
| `judge.pinned` | `false` | `true` = the Judge was chosen from the "Judge" menu and ModelChecker doesn't change it (only refreshes the price) |
| `judge_options[]` | per provider | the options in the "Judge" menu: `title` + the model fields above. If missing, the provider template's are used (OpenRouter, Concentrate; others → none); `[]` — no options |
| `web_search.searcher` | `facts` | whose worker model searches (once for everyone): `facts`, `examples` or `risks`. The old `roles` is read as its first role |
| `web_search.api` | per provider | `chat_completions` (OpenRouter) or `responses` (Concentrate → `POST /responses`) |
| `web_search.params` | per provider | merged into the search request body; `{}` turns search off. If missing, the provider's are used (OpenRouter → `plugins`, Concentrate → `tools: web_search` with `medium` + `tool_choice`, others → none) |
| `web_search.max_tokens` | `900` | output limit of the search (up to 8 facts with links) |
| `web_search.timeout_ms` | `25000` | timeout of the "Search" step (the workers start after it) |
| `web_search.price_per_request` | `0.007` | $ per search — for the estimate when the provider doesn't return the billed amount |
| `workers[].reasoning_efforts` / `reasoning_mandatory` | from ModelChecker | the "thinking" levels the model accepts (`[]` = doesn't think; field absent = unknown), and whether "thinking" is mandatory. Also apply to `judge` |
| `router.enabled` | `true` | `false` = no router: greetings are still "Small talk", everything else "Facts and explanations" (as before) |
| `router.model_role` | `facts` | whose model analyses the question: `facts`, `examples`, `risks` or `judge` |
| `router.max_tokens` / `router.timeout_ms` | `150` / `6000` | router limit and timeout; if the model has its own `max_tokens` (e.g. a "thinking" Judge), the larger one applies |
| `router.response_format` | `json_schema` | `json_schema` (schema with enumerated values), `json_object` or `none` |
| `categories.<type>` | see [Routing](#routing-question-type) | profile for `chat`, `facts`, `code`, `math`, `howto`, `writing`: `mode` (`direct` / `paragraphs` / `whole`), `workers` (roles), `max_tokens`, `timeout_ms`, `temperature`, `effort` (levels for difficulty 1–3 or a single level), `search` (`auto` / `always` / `never`). A missing type gets the built-in values |
| `model_checker.*` | — | see below |

Unknown fields are preserved on write, and writing is atomic (`QSaveFile`). If the provider
returns HTTP 400 because of an optional parameter (`temperature`, `response_format`,
`reasoning`…), the request is repeated with fewer parameters within the same timeout. With a new
"thinking" effort, the variant with the model's `extra_params` comes first, then only the required
fields.

**Google AI Studio:** "Provider" → "Google AI Studio" (template
`config/examples/google_ai_studio.json`, `base_url`
`https://generativelanguage.googleapis.com/v1beta/openai`, key in `GEMINI_API_KEY`).

### Concentrate (concentrate.ai)

`config/examples/concentrate.json`: `https://api.concentrate.ai/v1`, key in `CONCENTRATE_API_KEY`.
ModelChecker reads their public catalogue `https://api.concentrate.ai/v1/models` and changes the
models automatically, as with OpenRouter. Quirks (`provider.kind: "concentrate"`):

- models are slugs (`qwen3.7-flash`, `claude-sonnet-5`). Concentrate picks the host (deepinfra,
  alibaba, anthropic…), and `provider.extra_params` = `{"routing":{"provider":{"sort":"cost"}}}`
  makes it take the cheapest one;
- the limit is sent as `max_completion_tokens` (with them `max_tokens` is deprecated), and
  reasoning is switched off with `"reasoning_effort": "none"`;
- the real cost of every request comes in `cost.total` (USD) and is marked ✓ in the table. With
  BYOK keys (your own keys to the providers) the estimate from the configured prices remains;
- the log says which host answered ("served by deepinfra/…").

**How to use it:**

1. "Provider" → "Concentrate". On the first choice the app creates
   `%LOCALAPPDATA%\MoALab\MoAOrchestrator\concentrate.json` from the built-in template. ModelChecker
   refreshes the models and prices in that file; the example in the repository doesn't change.
2. "API key…" → paste the key from concentrate.ai. It is stored only for the host
   `api.concentrate.ai`, separately from the OpenRouter key. Alternatively, set the environment
   variable before starting the app:

```powershell
$env:CONCENTRATE_API_KEY = "<your key>"
```

3. Ask a question. In "Under the hood" → "Models and cost" the amounts marked ✓ are the ones billed
   by Concentrate.

If requests return `HTTP 403: HTML page "… Cloudflare"`, the protection in front of Concentrate's
API stopped the request before it reached the model. This is not a key problem — contact their
support.

## How the savings are calculated

- **Orchestration** = Σ (input × input_price + output × output_price) for the router (if called),
  the search (if there was one), the workers and the Judge. When the provider returns the billed
  amount (`usage.cost` on OpenRouter, `cost.total` on Concentrate), that is used (✓ in the table).
- **Router:** the "🧭 Router" row in "Models and cost". It is part of the orchestration cost but not
  of the baseline: the strong model would answer directly, without an analysis.
- **Baseline ("if X answered alone")** — hypothetical: the strong (Judge) model writes an answer of
  the same length on its own. That request **is not made** and the answer is not from that model.
  It is only a measure of what the same text would cost without orchestration. The tokens are
  computed with the real *tokens/character* ratio measured from the request to the Judge
  (`prompt_tokens` ÷ the characters of its input):
  - output = characters of the displayed answer × the ratio;
  - input = characters of the question (and of the conversation so far) × the ratio + 10.

  In "Models and cost" this is the "Comparison: if it answered alone" row, and in the savings card
  "For comparison — if X answered alone: $…".
- **Saved** = Baseline − Orchestration, and % = Saved ÷ Baseline. If orchestration turns out more
  expensive, the card turns red, says "ORCHESTRATION IS MORE EXPENSIVE BY" and shows the difference
  without a minus sign. The log then says "→ more expensive by $… (…%)" instead of negative savings.
- **Web search:** a separate "🌐 Search" row in "Models and cost" — the step's tokens plus
  `price_per_request` for each real search (by the count the provider reports), unless the provider
  returned the billed amount (which already includes it). The workers don't search, so there is one
  search per request, not one per worker. A request with search is compared with a strong model that
  also searches once, so the search is in the baseline too. If the model didn't search ("didn't
  search") or the search request failed, there is no search in either the cost or the baseline.
  About $0.007 per search is more than the tokens of the whole orchestration, so a request with
  search costs several times more than one without. That's why "Auto" searches only when needed.
- **Judge with "thinking":** its reasoning tokens (`usage.completion_tokens_details.reasoning_tokens`)
  are added to the baseline's output — a direct answer from the same model would also think.
- **Workers with "thinking"** (a profile with a level, or "🧠 Thinking"): their reasoning tokens are
  paid for in the orchestration but are **not** added to the baseline, because it's unknown how much
  the strong model would think. So at `medium` / `high` the comparison is less favourable to
  orchestration than it really is.
- **No reliable answer** (the Judge rejected everything): only the amount paid is shown, without a
  comparison.

Roughly, at typical volumes and the default prices (`paragraphs` mode): the workers cost ~$0.0003 in
total, the Judge (1500 input + 30 output tokens at $2/$10 per 1M) ~$0.0033, and the ~700 direct
output tokens from the same model ~$0.007 — about **50% savings**. With very short answers
orchestration can be more expensive; the card then turns red ("ORCHESTRATION IS MORE EXPENSIVE
BY").

The other modes:

- **Whole answers (`whole`).** The Judge reads all three whole answers, and the baseline is the
  strong model writing the selected one. At $2/$10 prices the upper bound is ~35%: three times $2 for
  input versus $10 for the output of the same text. For long answers (over ~1000 tokens) the savings
  are about 20–35%, for typical ones less. For short answers the request may come out more expensive
  than the direct one because of the fixed part (the prompt and the Judge's rules). This mode exists
  for quality: a whole answer checked by the Judge instead of a truncated one or one glued together
  from different models' paragraphs.
- **Small talk (`direct`).** One cheap request without a Judge, so the savings are over 90%.

## ModelChecker

Runs at startup (`refresh_on_startup`) or with "⟳ Refresh models" in "⚙ Options". It changes the
models of the four slots — W1 Facts, W2 Examples, W3 Risks and the Judge (unless chosen manually).
The question types, the router and the search have no models of their own and use these slots (see
[Options and the Models table](#options-and-the-models-table)). A GET to `source_url` without a key.
The OpenRouter and Concentrate catalogues are supported (the format is detected automatically), as
are a local file/`file://` and pagination. A model is eligible if:

- it is text → text, has `/chat/completions`, is not an alias (`~…`) and not a `:…` variant
  (`:free` only with `allow_free_models`);
- it doesn't expire in the next `expiry_margin_days` days and supports `max_tokens`;
- its reasoning can be switched off (otherwise paid "thinking" tokens eat up `max_tokens`);
- by name it has at least `min_params_b` billion parameters (if the size shows in the name);
- it passes the `allow`/`deny` patterns (`*` = any text), `min_context` and
  `max_output_price_per_m`.

**Workers:** lowest cost for a typical request (`typical_input_tokens` / `typical_output_tokens`),
from **three different providers** (diversity of opinion — the idea behind MoA).
**Judge:** `allow` is ordered by priority — from the first pattern that has candidates, the
cheapest is taken. If the model supports switching reasoning off, `extra_params` gets
`{"reasoning":{"effort":"none"}}` (OpenRouter) or `{"reasoning_effort":"none"}` (Concentrate). A
Judge chosen from the menu (`judge.pinned`) isn't changed; its price and the prices of
`judge_options` are refreshed, and an option missing from the catalogue gives a warning.

**"Thinking" levels.** From the catalogue, `reasoning_efforts` (the levels the model accepts;
`[]` = doesn't think) and `reasoning_mandatory` are saved too. The profiles reduce the requested
effort according to them (see [Routing](#routing-question-type)).

- OpenRouter: `reasoning.supported_efforts` and `mandatory`. A model whose `supported_parameters`
  don't include `reasoning` doesn't think.
- Concentrate: the levels from the hosts' `supports.reasoning.effort`.
  `capabilities.thinking.supported: false` means the model doesn't think.

They are saved silently, because they are a fact about the model, not a change. A catalogue without
the data doesn't erase manually entered ones, and when the model changes the old levels are cleared.

**The Concentrate catalogue** gives prices and capabilities per host. The model's price is that of
the cheapest host that will serve the request. So the host must:

- support `reasoning_effort: none` (if the model thinks) and `temperature` — that's also how
  Concentrate's router chooses;
- have no announced deprecation (`deprecated_at`).

The base price is taken: the entry without a `condition` (region, time of day, volume,
`service_tier`) — or, if already in effect, the newer entry with only a start date (`date_gte`).
After a promotion ends, the catalogue keeps the old unconditional entry: e.g. `gemini-4-carbon`
costs $4/$20 from 2026-12-01, while the unconditional entry still says $2/$10. The `allow`/`deny`
patterns are matched against `author/slug` (e.g. `alibaba/qwen3.7-flash`), and "different provider"
means a different author.

With `auto_apply: true` and the provider's own catalogue (OpenRouter → OpenRouter, Concentrate →
Concentrate) the models and prices are written to the configuration. The summary and
recommendations are in `model_checker.last_summary` and `recommendations`. Otherwise (e.g. Google
with the OpenRouter catalogue) the models are not changed; only their prices are refreshed by name
match. To pin the models: `auto_apply: false` (or `refresh_on_startup: false`). The default models
were chosen by ModelChecker itself: for OpenRouter on 2026-12-03, for Concentrate on 2026-12-04.

## Tests

- `tst_moa` — paragraph splitting, Judge parsing (10 output variants), the calculator,
  configuration, ModelChecker on synthetic OpenRouter and Concentrate catalogues (also via
  `file://`), and the whole flow against a local mock server: a failed worker (HTTP 500), a timeout,
  a bad Judge → fallback order, a retry on HTTP 400 (without `temperature`), cancellation, the shape
  of Concentrate requests (`max_completion_tokens`, `routing`, `reasoning_effort`) and `cost.total`;
  the date, the service note, the conversation and the reliability rules in the messages (with and
  without search facts), web search as a separate first step (OpenRouter `plugins` with sources from
  `annotations`; Concentrate via `/responses` with `tools: web_search` and no `instructions`; the
  facts without addresses for the three workers and the Judge; "the model didn't search" with no
  charge and no facts; a retry on HTTP 400 and workers without facts if the search fails; the
  "Search" row in the cost and search in the baseline only when there was one), source selection
  (links in the text, bare home pages, `utm_*`, social networks), configuration migrations (`roles`
  → `searcher`, `low` → `medium`, old `web_search_options`), continuing the conversation (the last 3
  turns in all requests, larger baseline input), a Judge that rejects everything; the Judge options
  (templates, pinning, "Auto", ModelChecker doesn't change a pinned Judge), prices with `date_gte`
  in the Concentrate catalogue and a Judge with "thinking" (`max_tokens` of the option, effort
  `low`, reasoning tokens in the baseline).

  Routing — pure functions:
  - the local rules: greetings, time words, years;
  - the router's message and schema, and tolerant parsing of its reply;
  - reducing the effort and its parameters per provider;
  - code blocks in paragraphs;
  - the profiles in the configuration: writing and reading, files from before the router, errors.

  Routing — in the engine:
  - "Hello!" → 1 request, no router and no Judge;
  - code → 3 whole answers without a system prompt, with `reasoning_effort` and room for thinking;
    the Judge picks one, and the unfinished block is closed;
  - "Auto" searches per the router and for "today"; "Never" and "Always";
  - router with HTTP 500, a timeout or a reply without JSON → "Facts", as before;
  - the Judge as router and a manual type;
  - HTTP 400 for the effort → a retry with the model's parameters;
  - an empty selection with whole answers → fallback.

  Also: the "thinking" levels from both catalogues in ModelChecker; which level was sent in the
  request the model answered (`sentEffort` — also after a retry without a level); whose paragraphs
  are in the final answer (`answerWorkers`). The manual level ("🧠 Thinking"):
  - replaces the profile's level;
  - is reduced to what the model supports (`medium` → `low` for DeepSeek);
  - raises `max_tokens`;
  - doesn't touch the Judge;
  - with a manual type and "Never" runs without the router;
  - applies to small talk too;
  - an unknown level is an error.

  Time for thinking (`engine_thinkingTimeAllowance`):
  - the allowance for each level;
  - small talk with a 300 ms timeout against a mock that answers after 600 ms: without thinking —
    "The model did not answer in time: W1 …", with no "not used" and no "Check the API key"; with
    `medium` — an answer and "timeout 20300 ms = 300 + 20000 for thinking medium" in the log;
  - "Facts" where all three models are late — "The models did not answer in time" with the three
    names and `timeout_ms` for the type; with a manual level — "(thinking minimal)" and the advice
    about "🧠 Thinking: Auto".

  "📏 Detailed" (`engine_detailedAnswers`):
  - facts → three whole answers of 1500 tokens each, without a system prompt, with the instruction
    and the rule for the Judge;
  - code with `none` → 3000 tokens and 60000 ms;
  - small talk → 800 tokens and "Answer in detail";
  - "Normal" → paragraphs with 450 tokens, as before.

  Names (`engine_namesInSystemNote`):
  - without names the service note is word for word as before;
  - the AI's name is in the requests to the workers (both for small talk and for paragraphs);
  - your name — only when allowed, never to the Judge, with "· your name is sent to the models" in
    the log.
- `tst_ui` — the real `MainWindow` against the mock server (without being shown on screen): the
  answer, the indicator, "Under the hood", the chips, "Show sources", an error (and a failed
  search), switching the provider from the menu (file, key, request format, remembered choice), the
  "🌐 Search" chip (number of sources, "didn't search"), web sources as links, the "Search" tab, "No
  reliable answer", search switched off, the conversation ("conversation: N questions", the history
  in the requests, "New conversation") and the "Judge" menu (options, saved choice, the request,
  "Auto", a manually entered Judge, a provider without options). Routing in the window:
  - the 🧭 chip for small talk, code, a manual type and a disabled router;
  - the skipped workers and "Judge — not needed";
  - the "🧭 Router" row in the cost;
  - "🌐 Search: Auto / Always / Never" and the conversion of the old checkbox;
  - the "🧭 Type" menu.

  The view:
  - "Тракиа-Бенд" only in the title bar (no label in the window), the configuration path only in the
    "Configuration" tooltip, the halo of "Send" and "New conversation" (goes out on a disabled
    button) and of "Copy" (only on hover);
  - the portraits of "New conversation", "Show sources" and "Copy" — the loaded picture, the square
    size, the accessibility text, the tooltips (Weizenbaum, ELIZA, Marin Drinov, 1879, Sofroniy
    Vrachanski) and the "Copied" bubble above the portrait, which disappears by itself;
  - "Show sources" as a toggle:
    - the web links below the answer only while it is on, without "P1 · W3" labels in the text;
    - the note "No web sources …" when there was no search or the search gave no facts;
    - the links of earlier turns in the conversation;
    - the remembered choice (`ui/show_sources`), the halo while it is on, and the bubbles
      "Sources: shown / hidden";
  - "📏 Answer" — both choices, the tooltip, the remembered choice, the requests with 1500 tokens and
    the instruction, the "· detailed" chip, back to paragraphs;
  - "🖼 Background" — the menu in "⚙ Options", PNG and JPEG ("cover" for the window size, also after
    resizing), animated GIF (frames change, pauses with a minimised window), the dimming, the
    semi-transparent panels only with a background, a damaged and a missing file (message, no
    background), the remembered and later deleted file, "No background";
  - "🧑 Profiles" — the pictures:
    - the menu in the "View:" row and "Remove …", disabled while there is no picture;
    - the two 256×256 PNG copies and the remembered keys;
    - the picture before "Question:" and on the "Тракиа-Бенд" row above the answer — a 40×40 px
      circle drawn in screen pixels;
    - the pictures on every turn and scrolling to the last question;
    - changing a picture without moving the view; "Remove my picture";
    - a damaged file — the previous picture stays;
    - the remembered picture in a new window, then the deleted copy — message, no picture;
  - "🧑 Profiles" — the names and "💾 Saving" (`namesAndChats`; the dialogs aren't shown on screen):
    - "Names…" first in the menu; the dialog — the tooltips, 40 characters, the checkbox disabled
      without a name, "Cancel" changes nothing;
    - "Ivaylo:" before the question and "Orpheus" above the answer — with and without pictures;
      scrolling to the last question;
    - the requests: the AI's name for the workers, yours only with the checkbox, never for the
      Judge;
    - names with markdown characters — literal and bold, no link; escaped in the file;
    - the file after every answer: the name (date, time, question), the title, both questions in one
      file, the note below the answer; a log line, while "Done …" stays;
    - "New conversation" — saves anything unsaved, says where, and the next answer goes into a new
      file;
    - manual saving — no file, "not saved", "Save this chat now", turning it on saves right away;
    - another folder (gets created), a folder that can't be written to (message, no crash; "New
      conversation" says the previous one wasn't saved, and why), and saving when the window
      closes;
    - the remembered names, checkbox, folder and saving mode in a new window; empty names and the
      default folder delete the keys;
  - "▾ Stages and cost" — hiding the chips and the card, the remembered open state;
  - the splitter between question and answer (`resizableQuestionAndAnswer`):
    - the handle is below the choices and above "Stages and cost", with a ↕ cursor and a tooltip;
    - the field is 92 px by default;
    - dragging down by 120 px — the field is exactly that much taller, the answer that much shorter;
    - the field doesn't snap back after a question and answer;
    - all the way up — two lines; all the way down — the answer stops at its minimum height;
    - a taller window — the difference goes to the answer;
    - the remembered height in a new window; double click — 92 px and the key is deleted;
  - keys in the question field (`enterSendsQuestion`):
    - Enter in an empty field (or one with only spaces) doesn't send;
    - Shift+Enter adds a new line without a request, and Enter sends the two-line question — exactly
      as it reaches the workers;
    - Ctrl+Enter sends as before;
    - while a request is running — neither a second request nor a new line;
  - "⚙ Options" — hidden by default, the five controls in the bar, the explanation of "⟳ Refresh
    models", the remembered open state;
  - the "Models" table — the W1–W3 and Judge rows, the thinking levels ("usual low"), the "On the
    last question" column (level, reasoning tokens, "not used", "not called"), the arrow;
  - the answer heading — assembled, selected or direct answer, "none reliable";
  - the cost comparison — "if X answered alone", "ORCHESTRATION IS MORE EXPENSIVE BY" without a
    minus, "→ more expensive by $" in the log;
  - "🧠 Thinking":
    - "Auto" and the four levels;
    - the remembered choice;
    - the requests with `medium` (and `low` for a model without `medium`), and the Judge without a
      level;
    - "low (medium selected) · 320 reasoning tokens" in the table and the line below it;
    - the tooltip of the 🧭 chip.
- `tst_widgets` — unit tests of the small UI parts on their own: no `MainWindow`, no network and no
  mock server, under a second:
  - profile pictures (`Avatar`) — the square from the centre of a wide and of a tall picture; the
    circle (transparent corners, solid centre, smooth edge); the 256×256 PNG copy (also from a GIF,
    and when overwriting); the errors (missing file, empty path, text instead of a picture), in
    which the old copy stays; EXIF rotation; paths and keys;
  - names (`Avatar::cleanName`) — spaces and new lines, private-use and control characters, 40
    characters without half an emoji;
  - saved chats (`ChatArchive`):
    - escaping — only characters that mean something in the middle of a line ("Тракиа-Бенд" and
      "C++" stay readable), shown literally;
    - the title and file name — forbidden characters, trailing dots, a long question, empty →
      "Chat";
    - the whole Markdown — names, a multi-line question, sources, the note, "No reliable answer", a
      time after midnight, "#" at the end of the title;
    - " (2)", " (3)" for someone else's file versus our own file, `%1` in the name, `samePath`;
    - writing — new folders, UTF-8, overwriting without temporary files, errors with the path;
    - the default folder (`Documents\Тракиа-Бенд\Чатове`, a test folder in test mode);
  - the background (`BackgroundWidget`) — the dimming keys; "cover" without stretching; missing,
    damaged and empty file; the GIF changes frames and pauses while hidden;
  - portraits (`PortraitButton`) — the size; the grey disabled button; the ring of the switched-on
    toggle; the bubble;
  - `CollapsibleSection` — collapsing and expanding, the signal, changing the content and the title;
  - the splitter (`GripSplitter`):
    - the handle — thickness, the ↕ / ↔ cursor and the tooltip (also for handles added later);
    - the bar in the middle (its length) and the faint line at the sides, transparent at the top and
      bottom;
    - the accent colour on hover;
    - dragging — the parts change by exactly that many pixels;
    - double click — a signal, without moving anything; with the right button — nothing;
  - the question field (`QueryEdit`):
    - Enter, keypad Enter and Ctrl+Enter emit the signal, without a new line;
    - Shift+Enter makes a real new paragraph (not U+2028), replaces selected text and is undone with
      Ctrl+Z;
    - a held-down Enter doesn't send again;
    - a read-only field neither sends nor types;
    - Alt+Enter and Ctrl+Shift+Enter do nothing, and other keys type as usual.
- Optional — a check against the real OpenRouter and Concentrate catalogues (network, no key):

```powershell
$env:MOA_LIVE_CHECK = "1"; .\build\tst_moa.exe checker_liveCatalog
```

With `MOA_UI_SCREENSHOT_DIR=<folder>`, `tst_ui` saves screenshots of the window (and `ui_chat.md` —
one saved chat). The tests don't write to the real folders: settings go to a temporary folder, and
so do the chats (`chats/folder`); in test mode the default folder is a test one.

## Limitations and notes

- **Developed without an API key:** the flow has been checked against a mock server, and
  ModelChecker against the real OpenRouter and Concentrate catalogues. Real requests are run by the
  user. If in doubt, look at "Under the hood" → "Models and cost" and "Log".
- **The router and the `whole` / `direct` modes have not been run with a real key.** The "Log"
  should say "✓ Router … tokens: code, search no, difficulty 2", and the 🧭 chip should show the
  type. If the router is often wrong, choose the type from "🧭 Type" or try
  `router.model_role: "judge"`. If the provider doesn't accept `json_schema`, the router repeats the
  request without the schema by itself. `router.response_format: "json_object"` can also be set.
- **Concentrate:** ordinary requests follow their Chat Completions documentation (in beta), and the
  search the Responses API; neither has been run with a real key. A test POST request without a key
  was stopped by Cloudflare before it reached the API.
- **The shared search has not been run with a real key.** The formats follow the documentation and
  OpenAPI specifications of OpenRouter and Concentrate. Check that the chip shows "🌐 Search ✓ … · N
  sources", and "Under the hood" → "Search" the facts and the sources. The "Log" should say
  "✓ Search … → the facts go to the workers and the Judge". If it says "the model didn't search",
  there was no search (and no charge), and the workers answered without facts.
- **Search adds seconds:** the workers wait for the facts (up to `web_search.timeout_ms`), so a
  request with search is slower than one without. How much exactly depends on the provider.
- **The "thinking" Judges (GPT-6.2 Sol, Gemini 4 Neon/Carbon) have not been run with a real key.**
  The IDs, prices and supported efforts have been checked in the public OpenRouter and Concentrate
  catalogues. On the first request, look at "Under the hood" → "Judge": how many reasoning tokens it
  spent and whether the JSON is complete. An empty reply with `finish_reason=length` means the
  option's `max_tokens` isn't enough.
- **Date:** taken from the computer's clock on every request.
- **Reasoning models:** `max_tokens` includes the "thinking" tokens. With a profile that has an
  effort, the limit is raised automatically and the timeout gets time for thinking (see
  [Time for thinking](#routing-question-type)). If a worker still returns an empty reply with
  `finish_reason=length`, switch reasoning off via `extra_params` or increase `max_tokens`.
- **The time for thinking is a rough estimate (about 100 tokens per second).** A slow provider at a
  busy hour may not make it even with the allowance. The error then says "did not answer in time"
  and advises "🧠 Thinking: Auto" or a larger `timeout_ms` for the type.
- **"📏 Detailed" has only been checked against the mock server.** With a real key, check the log
  line "▶ … (timeout …, max_tokens 1500, detailed)" and whether the answer really is longer. If the
  models still write briefly, the instruction in the user message can be strengthened.
- **The baseline is a hypothetical estimate:** the strong model is not called for it. If it really
  answered alone, it might write a shorter or a longer answer.
- **The "Models" table and "🧠 Thinking" have only been checked against the mock server.** On the
  first question with a real key, look at the "On the last question" column. With "🧭 Code ·
  difficulty 2" it should say `low` (or the closest level the model accepts), and with "🧠 Thinking:
  high" — `high`. "default (high selected)" means the model rejected the level with HTTP 400 and the
  request was repeated without it.
- **Gemini Decision 2 has not been run with a real key.** The request and response formats follow
  the OpenRouter Decisions API documentation, and the endpoint responds (HTTP 401 without a key).
  On the first question, look at "Under the hood" → "Judge": the probabilities and which paragraphs
  passed the threshold. If too few or too many stay, change `decision_threshold` on the option.
- **Timeouts:** an interrupted request may still be billed by the provider; in the table it shows
  "?".
- **Google AI Studio:** the names and parameters in the example have not been checked with a real
  key. The strong Gemini models (Pro, 3.5+ Flash, 4.x) always think, so the Judge spends more output
  tokens; that's why the Judge in the example is `gemini-3-flash-preview` and the savings are smaller.
- **Free models** are excluded by default (rate limits and a different data policy).
- The question (with the last 3 turns of the conversation) is sent through the chosen provider in up
  to 5 requests (router + 3 workers + Judge), and with search in up to 6. A greeting takes 1 request.
