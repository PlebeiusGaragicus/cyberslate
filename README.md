# CyberSlate

**Turn a jailbroken Kindle into a distraction-free, e-ink AI & daily companion.**

CyberSlate runs as a full-screen X window over Amazon's Kindle UI (which stays intact underneath — tap **Kindle** to return at any time). It ships as **source code only** and is designed to be cloned and installed with the help of a coding agent.

- **Interactive Showcase & App Walkthroughs:** [plebeiusgaragicus.github.io/cyberslate](https://plebeiusgaragicus.github.io/cyberslate/)
- **Setup Procedure (Agent-Guided, BYOK):** [INSTALL.md](INSTALL.md)
- **User Guide (every feature & screenshot):** [docs/guide/README.md](docs/guide/README.md)
- **Porting to Other Kindles:** [docs/porting-other-kindles.md](docs/porting-other-kindles.md)

---

## What It Includes

- **Assistant & Blank Slate** — Two voices on a self-hosted LLM (OpenAI-compatible) or Claude, the same screen for both: the Personal Assistant knows you (its own notes, calendar and to-dos); Blank Slate knows nothing of you and answers from the web, or about a book, an arXiv paper, an article or a podcast's transcript handed over from the Reader, Papers or the players. Spoken through a Bluetooth headset, typed without.
- **Read Along, Audiobooks, Podcasts, Storytime & Papers** — Custom e-ink reader (EPUB/AZW3/MOBI/KFX) with offline/Studio read-aloud, cassette audiobook player (+ YouTube audio import), podcast manager with bookmark clips, AI-authored stories, and arXiv paper feeds.
- **Journal, Calendar, To-do & Today** — Daily journal with voice memos, real-time microphone dot-waveform glyph, automatic transcription & agent briefs; Google Calendar & two-way CalDAV To-do sync; glanceable **Today** sleep screen.
- **Vibe Code (On-Device App Builder)** — Build, modify, and preview custom Python apps right on the Kindle using the typed SDK (`slate.py`, `kit.py`, `agentkit.py`, `web.py`, `views.py`), plus starter vibe-coded apps (`Quizme`, `Bitcoin`, `Eyeball`) and a built-in Vibe Store gallery.
- **Math** — Practice from middle school to college (problems made with their worked solutions, answered by choices, typing or voice), animated lessons read aloud, and any math question explained on an animated board (`py/scene.py`: manim-style scenes, full TeX by MathJax 4 on the Kindle).
- **Talk, Debate & the Academy** — Full-duplex conversational voice calls (`Talk`); Debate (`pyapps/debate/`), where you debate Socrates out loud (teach him, examine a belief, defend a thesis) and what you find you don't know goes to the Academy (`pyapps/academy/`), where Plato teaches it in narrated, sourced lessons and sends you back to teach it to Socrates.
- **Cashu & Seeds** — Hardware-isolated Cashu eCash purse (`cyberslate-vault` in Rust + `.secure` C screens + core Python UI), offline Wi-Fi P2PK receive, NIP-87 Nostr mint discovery, and Bitcoin testnet/watch-only seed tools (ephemeral mainnet generator, never saved).
- **Messages, Photos, Pink Noise & Settings** — White Noise (MLS over Nostr) & Bitchat (BLE mesh), AI photo albums, procedural sound mixer, Wi-Fi manager, Piggyback cellular relay, Web Config from your phone, Boondocking / No Emissions radio controls, PIN/pattern lock, Night Shift, and Power telemetry.

---

## Quickstart (Clone & Open with a Coding Agent)

CyberSlate ships **zero prebuilt binaries** and has **no one-click installer**. Instead:

1. **Bring Your Own Jailbroken Kindle (BYOK):** Reference hardware is the **Kindle Basic 2024** (`rossini`). Other ARMv7 Kindles can be adapted by your agent using [docs/porting-other-kindles.md](docs/porting-other-kindles.md).
2. **Clone this repository** on macOS or Linux (with `zig`, `python3`, `curl`, and `git` installed):
   ```sh
   git clone https://github.com/PlebeiusGaragicus/cyberslate.git
   cd cyberslate
   ```
3. **Open it in your coding agent** (Claude Code, Codex, Antigravity, pi, etc.) and say:
   > *"Read `AGENTS.md` and `INSTALL.md` and walk me through building and deploying CyberSlate to my jailbroken Kindle."*

Your agent will generate your local SSH key (`tools/init-ssh.sh`), cross-compile Dropbear + helpers from source (`tools/build-sshd.sh`), guide SSH setup on your Kindle, probe your device's hardware, adapt code if you're on another Kindle model, cross-compile CyberSlate (`tools/build.sh`), and deploy (`tools/deploy.sh`).

---

## Repository Layout

| Path | Contents |
|---|---|
| `src/` | Core C application (`boot/`, `shell/`, `runtime/`, `apps/`, `reader/`, `toolkit/`), pure-Linux daemons (`daemons/`), audio/voice workers (`audio/`), BLE/TeX sidecars (`sidecars/`), isolated Rust Cashu/Seeds vault (`vault/`), optional MT8110 SCO kernel module (`kmod/`), and vendored MIT/CC0/Apache libs (`third_party/`). |
| `py/` | Python app SDK (`slate.py`, `kit.py`, `agentkit.py`, `web.py`, `views.py`, `scene.py` (manim-style animated scenes, TeX by cyberslate-texd), `sceneplay.py` (a scene's frames on the panel: A2, GC16, a settling flash, a voice-over), `sessionkit.py` (a session with a model, voice first, typed without a headset: the screen and app the Assistant and Blank Slate both are; split with `session_store.py`, `session_call.py`, `session_draw.py`) with `sessionlog.py` (its archived sessions), `study.py` (the base of the practice apps, Math and Logic: a skill registry, progress, and the Practice, Problem, Solution, Lessons and Ask screens), `run.py`, `zygote.py`). |
| `pyapps/` | Built-in first-party Python apps (`assistant` (private local-only personal Assistant launched from the Assistant app's top row, `"tile": 0`: pure-Python `.git`-versioned Markdown cabinet (`cabinet.py`), read-only Calendar/To-do access + proposals done only by a tap (`calread.py`), Assistant's own Radicale calendar & to-do collections (`radicale.py`), its session screen and archive the SDK's (`py/sessionkit.py`, `py/sessionlog.py`; an orphaned call history rescued on upgrade by `device/migrations/011-assistant-sessions.sh`), voice-first `app.call` with `--history` resume + unified 3-state `kit.VoiceDock` + automatic text fallback + pinned Desk for `views.py` visuals, silent Back hold + `+` Start fresh archiving, and read-only `Files ›` `Notes`/`Sessions` viewer; root grant `local=1` + `reads=calendar` in `device/migrations/009-assistant.sh`), `blankslate` (Blank Slate, the voice that knows nothing of its owner: the same session screen with a plain model, the web's two tools and a view; or a chat about a book (its tools: ls, read, grep, search), a paper, an article or a recording's transcript, told by the runtime (`app.about`, `src/apps/books/bookctx.c`; grant `books=1` in `device/migrations/012-blankslate.sh`); its chats kept and listed on the Assistant's page (`src/apps/agent/chatdoor.c`), the old C chat's brought over by `py/chatmigrate.py`; empty-chat setup canvas holds Model & thinking › (single screen with per-model declared efforts), 1-tap Add content (up to four things via `src/apps/agent/chatpick.c`, book searched or whole), and Conversation mode chips (`modes/*.md` including Brief, or `/name` for one message), clearing once the chat begins; top-bar trash button asks before deleting an active chat; a question held: Edit (versions ‹ ›) or Delete; read aloud; an answer goes on when the chat is left; its own folder of data), `calendar`, `journal`, `debate` (`(Debate \| Interview \| Scenario)` tabbed 2×3 picture-card Home with bundled monochrome e-ink card art (`assets/{street_epistemology,oral_exam,open_interview}.jpg`), three live spoken modes on `stage.py` — Street Epistemology (`square.py`, `spectrum.py`: `CommitmentStore`, Diagnose-Before-Speak belief-revision guardrails, OARS/Kuhn scorecard), Oral exam (`exam.py`: Toulmin `ArgumentMap`, Walton Critical Questions, 4-dimension blind rubric & deterministic SOLO verdict, tight-loop Redo), Job interview (`interview.py`: pre-anchored BARS, pacing/`I`-vs-`we` telemetry, 3 blind per-answer passes, Campion #15 mechanical verdict, Redo delta, plus `scenario=` launch for `oral_board` panels) — plus **Scenarios & Takes** (`scenarios.py`, `starters.py`, `socrates_ask.py`: saved Debate threads with `Take 1 → Take 2…` history, full-screen offline Walk Take recorder, archetype-native live modes (`Interview` Live Panel, `SocraticLiveScreen` Live Dialogue, and `ProtocolLiveScreen` dynamic Live Simulation with escalating field/clinical/Mayday updates), voice-first `+ New` Ask Socrates scenario builder, ABVStudio `/debate` sync for AI-generated e-ink room scenes + Kokoro offline voice packs + Whisper/BARS/checklist background grading with local fallback, `skills.py` longitudinal 8-skill tracker, `SkillsScreen` rematches, and 1-tap `Aporia → ABVStudio` lesson launcher)), `talk`, `pray` (Experiments folder, `util: 2`: contemplative companion with `(Pray \| Timeline \| Log)` tabs, 2×3 monochrome pen-and-ink figure cards (`assets/{zen,metta,mercy,play,skeptic,checkin,custom}.jpg`), immutable safety `BASE_LAYER`, 3-part Meditation Hall with temple-bell timer, 8-era Timeline Learning Mode, Spoken `stage.py` + Quiet prayer-book dialogue, `+ New` custom guides, and local `feedback.jsonl` preference notes; voice grant in `device/migrations/006-pray-grant.sh`), `math`, `logic` (Logic, Aristotle's: reasoning drilled as Math drills equations, on `py/study.py`: `skills.py` (15 skills in four levels: everyday reasoning, syllogisms, statements, fallacies; each maker builds the problem, its answer and its explanation from the same draws), `engine.py` (what decides every answer: a search for a counterexample world, a truth table; no model), `bank.py` (the hand-written words: made-up kinds, a small real world, if-then sentences, 24 fallacy passages), `board.py` (an explanation as a scene: circles, the same shape in real words, a truth table, the four cards), `lessons/` (four narrated explainers as scenes, their cards made by `tools/math-lessons.py logic`), `ask.py` (what the model is told when a question is asked), `main.py`; no `net`: Wi-Fi comes on only when Lessons or Ask is opened; voice grant in `device/migrations/007-logic-grant.sh`), `academy` (the Academy: alphabetical 1-book-per-card bookshelf with `(Build a lesson)` / `(Ask Plato anything)` top action row, multi-edition `(Course | CliffNotes)` book hub (`00 Book Overview`, Marine Corps `Lesson Overview → Real Opening → Teach → Recap` spine, CliffNotes 60/40 continuous-audio chapter distillations with `Takeaways` tab, on-demand edition builder), `Select a book` (with LocalSend mirrored into Read Along) → `Choose what to build` (`Build a Course` | `Build CliffNotes`), `AskIntroScreen` (`assets/ask-plato-hero.jpg`) → spoken Ask Plato intake + Tier-1 web researcher (`ask.py`), `Reading assignment` → tap-to-open exact passage in Read Along (`app.open_book` / `reader_open_find`), on-device lesson & book/edition deletion (`kit.trash_button` + `kit.Confirm.ask` + tombstones), bundled intro explainer courses (`artifacts/how-you-learn-*.json`, `artifacts/how-to-think-out-loud-*.json`), study modes, flowing sentence-underlined lessons, distinct-voice typed Thinking pauses, always-on glyph, fire-and-forget ABVStudio `/academy/...` compiler (`builder.py`, `bookmaker.py`, `maker.md`) with local `app.llm_turn` fallback, deterministic FSRS spaced review (`fsrs.py`), per-objective learner model & prerequisite DAG (`learner.py`), STEM worked examples & `scene.py` diagrams (`visuals.py`), and Universal Timeline; `tools/academy-book.py` runs batch builds from the Mac), `photos`, `cashu`, `vibecoder`, `youtube`, `demo`, `music`: the user's own songs from `/mnt/us/cyberslate/music/library/`, `studio`: Settings › Studio, the Studio's queue, load, memory and heat from its `GET /system/overview`, asked on open and on Refresh only). |
| `vibe/` | Included starter vibe-coded apps (`quizme`, `blockclock`, `eyeball`). |
| `examples/` | Vibe Store gallery (`hangman`, `dario`, `nsa-press`, `eyeball`, `blockclock`, `life-left`, `phone-pics`: pictures from a phone by `app.localsend`). |
| `device/` | Device scripts, fonts, dictionary, icons, conversational skill prompts, Piggyback web page, the few words the slate says by itself (`spoken/`, made by `tools/voice-clips.py`), SSH server scripts/sources (`sshd/`), White Noise bridge (`whitenoise/`), and Library scriptlet (`scriptlets/ssh.sh`). |
| `tools/` | Build & deploy scripts (`build.sh`, `build-btstack.sh`, `build-texd.sh` (TeX → SVG: MathJax 4 in QuickJS-ng, `src/sidecars/texd/`), `build-vault.sh`, `build-sshd.sh`, `build-python.sh`, `build-hostapd.sh`, `build-kmod.sh`, `build-kobo-kmod.sh`, `deploy.sh`, `deploy-python.sh`), `init-ssh.sh`, `kssh`, `kdrive.py`, `krecord.py`, `check.sh`, host preview (`shots.sh`, `guide.py`, `build-site.py`), and live model/eval runners (`academy-{book,eval,judge}.py`, `debate-eval.py`, `spectrum-try.py`, `math-ask-try.py`, `vibe-try.py`, `vibe-replay.py`, `power-report.py`). |
| `tests/` | All 104 host test suites (`*-test.py`), tap harness (`drive.py`), and scripted stand-ins (`fake_*.py`, `fake-mic.sh`, `fake-tts.py`, `replay_coder.py`, `fx-test.c`, `reader-test.sh`). Run via `tools/check.sh`. One test runs on the Kindle over SSH and is not part of it: `call-link-device.py` (a call's transcription on a link it cuts; `call-link/` holds its harness, stand-in server and runner). |
| `agent-skills/` | Agent skills for BYOK setup (`cyberslate-setup`), SSH bringup (`kindle-ssh`), and porting (`cyberslate-porting`). |
| `docs/` | User guide (`docs/guide/`), app developer contracts (`writing-an-app.md`, `writing-a-python-app.md`), hardware/firmware docs, and porting reference (`porting-other-kindles.md`). |
| `site/` | Static GitHub Pages showcase (`index.html`, `style.css`, `app.js`, `slate3d.js`; `data/showcase.json` and `assets/{img,demo}` are written by `tools/build-site.py`; `assets/fonts` are the slate's own typefaces as web fonts): one CSS-3D slate that flies from one of the demo's chapters to the next as the scroll settles on each, plays that chapter's screens with the tap, swipe or button that leads to the next (a tap on its screen does it now), and then takes taps for the app walkthroughs. The page itself is drawn as an e-ink panel: the system's light or dark mode, a grain, and a front light that warms toward the bottom (`--warm`). No library, nothing loaded from another site. |

---

## Local Host Preview (No Kindle Required)

Try CyberSlate right on macOS or Linux without touching a Kindle:

```sh
tools/build.sh --host .build/cyberslate
tools/check.sh --quick
```

This builds `.build/cyberslate/cyberslate-host`, validates all device shell scripts, and renders 152 screenshots to `.build/cyberslate/shots-now/`.

## License

Original source code is MIT-licensed ([LICENSE](LICENSE)). Third-party libraries and fonts retain their upstream licenses ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
