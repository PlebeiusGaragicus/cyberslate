# CyberSlate

**Turn a jailbroken Kindle into a distraction-free, e-ink AI & daily companion.**

CyberSlate runs as a full-screen X window over Amazon's Kindle UI (which stays intact underneath — tap **Kindle** to return at any time). It ships as **source code only** and is designed to be cloned and installed with the help of a coding agent.

- **Interactive Showcase & App Walkthroughs:** [plebeiusgaragicus.github.io/cyberslate](https://plebeiusgaragicus.github.io/cyberslate/)
- **Setup Procedure (Agent-Guided, BYOK):** [INSTALL.md](INSTALL.md)
- **User Guide (every feature & screenshot):** [docs/guide/README.md](docs/guide/README.md)
- **Porting to Other Kindles:** [docs/porting-other-kindles.md](docs/porting-other-kindles.md)

---

## What It Includes

- **Agent & Voice Mode** — Chat with a self-hosted LLM (OpenAI-compatible) or Claude; attach up to four books, arXiv papers, articles, or audio transcripts; call the Agent hands-free through a Bluetooth headset with barge-in and push-to-talk.
- **Read Along, Audiobooks, Podcasts, Storytime & Papers** — Custom e-ink reader (EPUB/AZW3/MOBI/KFX) with offline/Studio read-aloud, cassette audiobook player (+ YouTube audio import), podcast manager with bookmark clips, AI-authored stories, and arXiv paper feeds.
- **Journal, Calendar, To-do & Today** — Daily journal with voice memos, real-time microphone dot-waveform glyph, automatic transcription & agent briefs; Google Calendar & two-way CalDAV To-do sync; glanceable **Today** sleep screen.
- **Vibe Code (On-Device App Builder)** — Build, modify, and preview custom Python apps right on the Kindle using the typed SDK (`slate.py`, `kit.py`, `agentkit.py`, `web.py`, `views.py`), plus starter vibe-coded apps (`Quizme`, `Bitcoin`, `Eyeball`) and a built-in Vibe Store gallery.
- **Math** — Practice from middle school to college (problems made with their worked solutions, answered by choices, typing or voice), animated lessons read aloud, and any math question explained on an animated board (`py/scene.py`: manim-style scenes, full TeX by MathJax 4 on the Kindle).
- **Talk, Debate & the Academy** — Full-duplex conversational voice calls (`Talk`); Debate (`pyapps/debate/`), where you debate Socrates out loud (teach him, examine a belief, defend a thesis) and what you find you don't know goes to the Academy (`pyapps/academy/`), where Plato teaches it in narrated, sourced lessons and sends you back to teach it to Socrates.
- **Cashu & Seeds** — Hardware-isolated Cashu eCash purse (`rossini-vault` in Rust + `.secure` C screens + core Python UI), offline Wi-Fi P2PK receive, NIP-87 Nostr mint discovery, and Bitcoin testnet/watch-only seed tools (ephemeral mainnet generator, never saved).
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

Your agent will generate your local SSH key (`tools/init-ssh.sh`), cross-compile Dropbear + helpers from source (`tools/build-sshd.sh`), guide SSH setup on your Kindle, probe your device's hardware, adapt code if you're on another Kindle model, cross-compile CyberSlate (`tools/build-rossini.sh`), and deploy (`tools/deploy-rossini.sh`).

---

## Repository Layout

| Path | Contents |
|---|---|
| `src/` | Core C application (`system/`, `apps/`, `reader/`, `toolkit/`), isolated Rust Cashu/Seeds vault (`vault/`), standalone glibc helpers (`helpers/`), optional MT8110 SCO kernel module (`kmod/`), and vendored MIT/CC0/Apache libs (`third_party/`). |
| `py/` | Python app SDK (`slate.py`, `kit.py`, `agentkit.py`, `web.py`, `views.py`, `scene.py` (manim-style animated scenes, TeX by rossini-texd), `sceneplay.py` (a scene's frames on the panel: A2, GC16, a settling flash, a voice-over), `study.py` (the base of the practice apps, Math and Logic: a skill registry, progress, and the Practice, Problem, Solution, Lessons and Ask screens), `run.py`, `zygote.py`, `skills/`). |
| `pyapps/` | Built-in first-party Python apps (`calendar`, `journal`, `debate` (`(Debate \| Interview \| Scenario)` tabbed 2×3 picture-card Home with bundled monochrome e-ink card art (`assets/{street_epistemology,oral_exam,open_interview}.jpg`), three live spoken modes on `stage.py` — Street Epistemology (`square.py`, `spectrum.py`: `CommitmentStore`, Diagnose-Before-Speak belief-revision guardrails, OARS/Kuhn scorecard), Oral exam (`exam.py`: Toulmin `ArgumentMap`, Walton Critical Questions, 4-dimension blind rubric & deterministic SOLO verdict, tight-loop Redo), Job interview (`interview.py`: pre-anchored BARS, pacing/`I`-vs-`we` telemetry, 3 blind per-answer passes, Campion #15 mechanical verdict, Redo delta, plus `scenario=` launch for `oral_board` panels) — plus **Scenarios & Takes** (`scenarios.py`, `starters.py`, `socrates_ask.py`: saved Debate threads with `Take 1 → Take 2…` history, full-screen offline Walk Take recorder, archetype-native live modes (`Interview` Live Panel, `SocraticLiveScreen` Live Dialogue, and `ProtocolLiveScreen` dynamic Live Simulation with escalating field/clinical/Mayday updates), voice-first `+ New` Ask Socrates scenario builder, ABVStudio `/debate` sync for AI-generated e-ink room scenes + Kokoro offline voice packs + Whisper/BARS/checklist background grading with local fallback, `skills.py` longitudinal 8-skill tracker, `SkillsScreen` rematches, and 1-tap `Aporia → ABVStudio` lesson launcher)), `talk`, `pray` (Experiments folder, `util: 2`: contemplative companion with `(Pray \| Timeline \| Log)` tabs, 2×3 monochrome pen-and-ink figure cards (`assets/{zen,metta,mercy,play,skeptic,checkin,custom}.jpg`), immutable safety `BASE_LAYER`, 3-part Meditation Hall with temple-bell timer, 8-era Timeline Learning Mode, Spoken `stage.py` + Quiet prayer-book dialogue, `+ New` custom guides, and local `feedback.jsonl` preference notes; voice grant in `device/migrations/006-pray-grant.sh`), `math`, `logic` (Logic, Aristotle's: reasoning drilled as Math drills equations, on `py/study.py`: `skills.py` (15 skills in four levels: everyday reasoning, syllogisms, statements, fallacies; each maker builds the problem, its answer and its explanation from the same draws), `engine.py` (what decides every answer: a search for a counterexample world, a truth table; no model), `bank.py` (the hand-written words: made-up kinds, a small real world, if-then sentences, 24 fallacy passages), `board.py` (an explanation as a scene: circles, the same shape in real words, a truth table, the four cards), `lessons/` (four narrated explainers as scenes, their cards made by `tools/math-lessons.py logic`), `ask.py` (what the model is told when a question is asked), `main.py`; no `net`: Wi-Fi comes on only when Lessons or Ask is opened; voice grant in `device/migrations/007-logic-grant.sh`), `academy` (the Academy: alphabetical 1-book-per-card bookshelf with `(Build a lesson)` / `(Ask Plato anything)` top action row, multi-edition `(Course | CliffNotes)` book hub (`00 Book Overview`, Marine Corps `Lesson Overview → Real Opening → Teach → Recap` spine, CliffNotes 60/40 continuous-audio chapter distillations with `Takeaways` tab, on-demand edition builder), `Select a book` (with LocalSend mirrored into Read Along) → `Choose what to build` (`Build a Course` | `Build CliffNotes`), `AskIntroScreen` (`assets/ask-plato-hero.jpg`) → spoken Ask Plato intake + Tier-1 web researcher (`ask.py`), `Reading assignment` → tap-to-open exact passage in Read Along (`app.open_book` / `reader_open_find`), on-device lesson & book/edition deletion (`kit.trash_button` + `kit.Confirm.ask` + tombstones), bundled intro explainer courses (`artifacts/how-you-learn-*.json`, `artifacts/how-to-think-out-loud-*.json`), study modes, flowing sentence-underlined lessons, distinct-voice typed Thinking pauses, always-on glyph, fire-and-forget ABVStudio `/academy/...` compiler (`builder.py`, `bookmaker.py`, `maker.md`) with local `app.llm_turn` fallback, deterministic FSRS spaced review (`fsrs.py`), per-objective learner model & prerequisite DAG (`learner.py`), STEM worked examples & `scene.py` diagrams (`visuals.py`), and Universal Timeline; `tools/academy-book.py` runs batch builds from the Mac), `photos`, `cashu`, `vibecoder`, `youtube`, `viewshot`, `demo`, `music`: the user's own songs from `/mnt/us/rossini/music/library/`, `studio`: Settings › Studio, the Studio's queue, load, memory and heat from its `GET /system/overview`, asked on open and on Refresh only). |
| `vibe/` | Included starter vibe-coded apps (`quizme`, `blockclock`, `eyeball`). |
| `examples/` | Vibe Store gallery (`hangman`, `dario`, `nsa-press`, `eyeball`, `blockclock`, `life-left`, `phone-pics`: pictures from a phone by `app.localsend`). |
| `device/` | Device scripts, fonts, dictionary, icons, conversational skill prompts, Piggyback web page, SSH server scripts/sources (`sshd/`), White Noise bridge (`whitenoise/`), and Library scriptlet (`scriptlets/ssh.sh`). |
| `tools/` | Build scripts (`build-rossini.sh`, `build-texd.sh` (TeX → SVG: MathJax 4 in QuickJS-ng, `src/helpers/texd/`), `build-vault.sh`, `build-sshd.sh`, `build-python.sh`, `build-hostapd.sh`, `build-kmod.sh`), `init-ssh.sh`, `kssh`, `deploy-rossini.sh`, `check.sh`, host preview (`drive.py`, `shots-rossini.sh`, `guide.py`), site builder (`build-site.py`), Academy lesson compiler & evals (`academy-book.py`, `academy-judge.py`, `academy-eval.py`, `kindle_llm.py`, `bookmaker-test.py`, `academy-remote-test.py`), Math's `math-test.py` (every skill 1,000 times), Logic's `logic-test.py` (its engine against every world and every row, every skill 1,000 times with its answer decided again the slow way, the explanations and lessons on the board, the app by taps), `math-lessons.py [APP]` (the lesson cards: Math's, or `logic`'s) and `math-ask-try.py` (Ask by a real model; a fourth argument `logic`: Logic's), Debate's `spectrum-try.py` (a whole game of Spectrum Street Epistemology by real models, a scripted user in the user's seat), `debate-eval.py` (15-scenario adversarial live-LLM benchmark across Oral Exam, Street Epistemology & Job Interview), `debate-pedagogy-test.py` (unit + structured end-to-end tap tests), `studio-test.py` (Settings › Studio against a local server shaped like the Studio's `/system/overview`), `debate-scenarios-test.py` (Scenarios & Takes, offline Walk recorder, NREMT critical-fail checklist, Studio room-scene sync & Ask Socrates tap tests), `spectrum-test.py`, `exam-test.py`, `interview-test.py` (the spoken modes by taps, every model call answered by `fake_spectrum.py`, `fake_exam.py`, `fake_interview.py`), `pray-test.py` (Pray unit + end-to-end tap & screenshot suite, answered by `fake_pray.py`), and tap test suite (`*-test.py`; LocalSend, `src/system/localsend.c` (the card any app opens, the app in Settings) and `localsend_serve.c` (its receiver, a helper child): `localsend-test.py` (the receiver's protocol), `localsend-ui-test.py` (the card, the app and a Python app's `app.localsend` by taps); `images-received-test.py`: Images' Received album and a local picture's Use; `sketch-narrate-test.py`: unit & state-machine tests for Images' voice-narrated sketch correlator (`pyapps/photos/sketch_narrate.py`) and auto-saving `SketchScreen`; `bt-pair-test.py`: Bluetooth pairing flow with 4+ paired devices; `control-center-test.py`: Control Center Bluetooth audio group layout, visibility, and shrink behavior; `ourside-test.py`: CyberSlate-only boot hook, boot-once failsafe, heartbeat watchdog, Settings › Start up toggle, on-demand Settings › Kindle launch & reclaim, and pure-Linux `rossini-netd` boot/restore; `evdev-test.py`: direct framebuffer + Linux evdev MT Protocol B touch & direct `/dev/fb0` dark-mode tests (`src/system/evdev_input.c`); `powerd-test.py`: standalone static-musl `rossini-powerd` daemon (`src/helpers/rossini_powerd.c`) & live `rossini-host` UNIX socket integration tests; `netd-test.py`: standalone static-musl `rossini-netd` Wi-Fi/DHCP/NTP daemon (`src/helpers/rossini_netd.c`), `dhcp.sh`, `netd-migrate.sh`, and live `rossini-host` UNIX socket integration tests). |
| `agent-skills/` | Agent skills for BYOK setup (`cyberslate-setup`), SSH bringup (`kindle-ssh`), and porting (`cyberslate-porting`). |
| `docs/` | User guide (`docs/guide/`), app developer contracts (`writing-an-app.md`, `writing-a-python-app.md`), hardware/firmware docs, and porting reference (`porting-other-kindles.md`). |
| `site/` | Static GitHub Pages showcase (`index.html`, `style.css`, `app.js`, `slate3d.js`; `data/showcase.json` and `assets/{img,demo}` are written by `tools/build-site.py`; `assets/fonts` are the slate's own typefaces as web fonts): one CSS-3D slate that flies from one of the demo's chapters to the next as the scroll settles on each, plays that chapter's screens with the tap, swipe or button that leads to the next (a tap on its screen does it now), and then takes taps for the app walkthroughs. The page itself is drawn as an e-ink panel: the system's light or dark mode, a grain, and a front light that warms toward the bottom (`--warm`). No library, nothing loaded from another site. |

---

## Local Host Preview (No Kindle Required)

Try CyberSlate right on macOS or Linux without touching a Kindle:

```sh
tools/build-rossini.sh --host .build/rossini
tools/check.sh --quick
```

This builds `.build/rossini/rossini-host`, validates all device shell scripts, and renders 152 screenshots to `.build/rossini/shots-now/`.

## License

Original source code is MIT-licensed ([LICENSE](LICENSE)). Third-party libraries and fonts retain their upstream licenses ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
