# CyberSlate

A Kobo Libra Colour made into a quiet e-ink companion: capture, an inbox, an Assistant you talk to through a
Bluetooth headset, and Blank Slate, which knows nothing of you. It draws straight to `/dev/fb0` with its own power,
Wi-Fi and Bluetooth daemons and none of the stock Kobo UI underneath; **Settings › Kobo** goes back to stock at any
time. Source only, built with `zig cc`. The Kindle version is branch `kindle`.

## Quickstart

```sh
git clone https://github.com/PlebeiusGaragicus/cyberslate.git && cd cyberslate
tools/build.sh --host .build/cyberslate     # the Mac/Linux build
tools/check.sh --quick                      # tests and every screen
tools/shots.sh .build/shots apps            # one screen, drawn to .build/shots/apps.png
```

To put it on a Kobo, open the repo in a coding agent and follow `INSTALL.md`. Before changing anything: `AGENTS.md`.

## Layout

| Path | What |
|---|---|
| `src/` | The C shell, apps, toolkit, daemons, audio helpers, vault and kernel module |
| `py/` | The Python SDK for apps (`slate.py`, `kit.py`, `agentkit.py`, `web.py`…) |
| `pyapps/` | Built-in Python apps, one folder each |
| `vibe/` | Apps made by the Vibe app; shipped as starters |
| `examples/` | The Vibe Store: finished apps with `what`, `by`, `shows` and a `shot.png` |
| `device/` | Scripts, fonts and data installed on the device (`kobo-startup.sh`) |
| `tools/` | Build, check, deploy and model-trial scripts |
| `tests/` | Host tests and stand-ins, run by `tools/check.sh` |
| `docs/` | Developer docs (`writing-an-app.md`, `writing-a-python-app.md`, `own-stack.md`), the user guide (`guide/`), the Kindle's (`kindle/`) |
| `site/` | The GitHub Pages showcase |

## License

MIT ([LICENSE](LICENSE)); third-party code and fonts keep their licenses ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
