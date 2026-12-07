"""
assets.py — the files an app is built with that its agent fetched from the web (2026-12-01).

The user: "we aren't able to pull down real image assets from online.. I'd really like this capability... I do think
that a coding agent should be able to do this. Images would be fine. I understand [not] pulling down and installing
python packages, etc.. but images and data would help."

The agent's tool `download` puts pictures and data files into the app's own folder (/app/assets/…), where the app
finds them at `self.app.folder`. What it may keep:
  a picture   JPEG, PNG or GIF. rossini decodes it in a process of its own, makes it grey, shrinks it to the size the
              agent says it will be drawn at, and writes a JPEG (web.keep): the server's bytes are never kept, and a
              78-card deck is a few MB, not a few hundred.
  data        a UTF-8 text file with a data file's name (.json .txt .csv .tsv .md), 2 MB at most, as it came.
Never code: nothing fetched is saved as .py, as app.json or as an .svg, and nothing fetched is run. (The agent can
read a page with web_fetch and write code of its own from it, as it writes any code.)
Every file's address is written to /app/SOURCES.txt with the credit the agent gave it.
"""
import os
import shutil
from typing import Any, Callable

import agentkit
import web

import tools

PX_PER_UNIT: float = 1.5        # pixels kept for each screen unit a picture is drawn at (the Basic's panel: 1.41)
MAX_CALL: int = 100             # files in one call
MAX_FILES: int = 250            # … in one build
MAX_APP_BYTES: int = 24 << 20   # what an app's fetched files may weigh in all
DATA_EXT = (".json", ".txt", ".csv", ".tsv", ".md")
SHEETS: int = 6                 # sheets of small pictures a build shows its model
AT_ONCE: int = 2                # fetched at a time (a catalogue asked for many files at once answers "too many requests")


class Assets:
    """One build's downloads. `build` is the Build (its space resolves /app paths; its owner is the Vibe code app)."""
    build: Any
    files: int                  # kept so far in this build
    sheets_left: int
    calls: int

    def __init__(self, build: Any) -> None:
        self.build, self.files, self.sheets_left, self.calls = build, 0, SHEETS, 0

    def tmp(self) -> str: return os.path.join(self.build.owner.data, ".fetch", self.build.s["id"])

    def weight(self) -> int:
        """The bytes of everything in the app's folder that isn't its code."""
        total = 0
        for root, dirs, names in os.walk(self.build.code()):
            dirs[:] = [d for d in dirs if not d.startswith(".") and d != "__pycache__"]
            for n in names:
                if not n.startswith(".") and not n.endswith(".py"):
                    try: total += os.path.getsize(os.path.join(root, n))
                    except OSError: pass
        return total

    def spec(self) -> dict[str, Any]:
        return {"description": "Fetch files from the web into the app's own folder, to be part of the app: pictures (JPEG, PNG, GIF) and data files "
                               "(.json .txt .csv .tsv .md, UTF-8, 2 MB at most). A picture is made grey, shrunk to the size you say it will be "
                               "drawn at, and saved as a JPEG: its saved name always ends .jpg. Up to %d files a call, fetched together: put a "
                               "whole set (a deck of cards, an alphabet) in ONE call. The result lists each file as saved (its size) or why it "
                               "failed; a model that can see also gets the saved pictures as numbered sheets, to check each is what was meant. "
                               "The app draws a saved picture with d.image(os.path.join(self.app.folder, \"assets\", \"name.jpg\"), x, y, w, h). "
                               "Use addresses from web_search or web_fetch: never guess one." % MAX_CALL,
                "input_schema": {"type": "object", "properties": {"files": {
                    "type": "array", "description": "The files to fetch",
                    "items": {"type": "object", "properties": {
                        "url": {"type": "string", "description": "The file's own https:// address (a picture's \"picture:\" address from web_search)"},
                        "save": {"type": "string", "description": "Where in /app to save it: \"assets/fool.jpg\", \"assets/words.json\""},
                        "width": {"type": "number", "description": "A picture: the widest it will be drawn, in screen units (the screen is 758 wide). Default: the whole screen"},
                        "height": {"type": "number", "description": "A picture: the tallest it will be drawn, in screen units (the screen is 1024 high)"},
                        "credit": {"type": "string", "description": "Its licence and maker as the search said them (\"Public domain, Pamela Colman Smith\"): kept in /app/SOURCES.txt"}},
                        "required": ["url", "save"]}}}, "required": ["files"]}}

    def download(self, inp: dict[str, Any]) -> Any:
        b, sp = self.build, self.build.space
        want = inp.get("files")
        if isinstance(want, dict): want = [want]
        if not isinstance(want, list) or not want: raise tools.ToolError('files is a list like [{"url": "https://…", "save": "assets/name.jpg"}]')
        if len(want) > MAX_CALL: raise tools.ToolError("At most %d files a call (%d were asked for): call download again for the rest." % (MAX_CALL, len(want)))
        if self.files + len(want) > MAX_FILES: raise tools.ToolError("A build keeps %d files at most; %d are kept already." % (MAX_FILES, self.files))
        jobs: list[dict[str, Any]] = []
        seen: set[str] = set()
        for i, f in enumerate(want):
            if not isinstance(f, dict): raise tools.ToolError("files[%d] is not an object with url and save" % i)
            url, save = str(f.get("url") or "").strip(), str(f.get("save") or "").strip()
            if not url.startswith("https://"): raise tools.ToolError("files[%d]: url must be a whole https:// address (%r is not)" % (i, url[:80]))
            real, shown = sp.real(save, write=True)
            stem, ext = os.path.splitext(shown)
            ext = ext.lower()
            if len(shown.split("/")) < 3 or not os.path.basename(stem): raise tools.ToolError("files[%d]: save needs a file's name, like assets/name.jpg" % i)
            if ext in (".py", ".svg", ".pyc") or shown in ("/app/app.json", "/app/SOURCES.txt"):
                raise tools.ToolError("files[%d]: %s can't come from the web. A fetched file is a picture (.jpg) or data (%s); code and the icon you write yourself." % (i, shown, " ".join(DATA_EXT)))
            w, h = f.get("width") or 758, f.get("height") or 1024
            if not all(isinstance(v, (int, float)) and not isinstance(v, bool) and 8 <= v <= 2048 for v in (w, h)):
                raise tools.ToolError("files[%d]: width and height are screen units, 8 to 2048" % i)
            pic = stem + ".jpg"   # (where it goes if it turns out to be a picture)
            for name in {shown, pic}:
                if name in seen: raise tools.ToolError("files[%d]: two files would be saved as %s" % (i, name))
            seen.update({shown, pic})
            jobs.append({"i": i, "url": url, "shown": shown, "ext": ext, "pic": pic, "box": (int(w * PX_PER_UNIT + 0.5), int(h * PX_PER_UNIT + 0.5)),
                         "credit": " ".join(str(f.get("credit") or "").split())[:200], "line": "", "kept": ""})
        self.calls += 1
        call, tmp = self.calls, self.tmp()
        b.step("tool", "download %d file%s" % (len(jobs), "" if len(jobs) == 1 else "s"))

        def start(done: Callable[..., None]) -> None:
            left = [len(jobs)]

            def finish() -> None:
                good = [j for j in jobs if j["kept"]]
                sp.changed = sp.changed or bool(good)
                self.files += len(good)
                if good: self.sources(good)
                text = "%d of %d saved.\n" % (len(good), len(jobs)) + "\n".join(j["line"] for j in jobs)
                pics = [j for j in good if j["kept"].endswith(".jpg") and os.path.exists(j["tmp"])]
                b.step("note" if good else "error", "%d of %d files saved" % (len(good), len(jobs)))
                if not pics or not b.owner.looks() or self.sheets_left <= 0: self.clean(jobs); done(text, not good); return
                groups = [pics[k:k + 48] for k in range(0, len(pics), 48)][:self.sheets_left]
                self.sheets_left -= len(groups)
                out: list[Any] = [{"type": "text", "text": text}]
                todo = [len(groups)]
                made: dict[int, str] = {}

                def sheeted(g: int, path: str) -> None:
                    made[g] = path
                    todo[0] -= 1
                    if todo[0]: return
                    n = 1
                    for g2, group in enumerate(groups):
                        if made.get(g2):
                            out.append({"type": "text", "text": "The saved pictures %d to %d, small, each with its number:\n%s"
                                        % (n, n + len(group) - 1, "\n".join("%d. %s" % (n + k, j["kept"]) for k, j in enumerate(group)))})
                            try: out.append(agentkit.picture(made[g2], "image/jpeg"))
                            except OSError: out.pop()
                        n += len(group)
                    self.clean(jobs)
                    done(out if len(out) > 1 else text)
                n = 1
                for g, group in enumerate(groups):
                    web.sheet(b.owner, [j["tmp"] for j in group], os.path.join(tmp, "sheet-%d-%d.jpg" % (call, g)), lambda p, g=g: sheeted(g, p), first=n)
                    n += len(group)

            def one(k: int) -> None:
                j = jobs[k]
                j["tmp"] = os.path.join(tmp, "%d-%d.jpg" % (call, j["i"]))

                def got(kept: "web.Kept") -> None:
                    if not b.running(): return
                    if not kept.get("ok"): j["line"] = "FAILED %s: %s (%s)" % (j["shown"], kept.get("error", "failed"), j["url"][:120])
                    else:
                        picture = kept.get("kind") == "picture"
                        shown = j["pic"] if picture else j["shown"]
                        if not picture and j["ext"] not in DATA_EXT:
                            j["line"] = "FAILED %s: it is not a picture but text, and a text file is saved only as %s" % (j["shown"], " ".join(DATA_EXT))
                        elif self.weight() + kept.get("bytes", 0) > MAX_APP_BYTES:
                            j["line"] = "FAILED %s: the app's files would weigh over %d MB. Ask for smaller pictures (width, height) or fewer." % (shown, MAX_APP_BYTES >> 20)
                        else:
                            try:
                                real, _ = sp.real(shown, write=True)
                                os.makedirs(os.path.dirname(real), exist_ok=True)
                                shutil.copyfile(j["tmp"], real)
                                j["kept"] = shown
                                j["line"] = ("saved %s: %d x %d pixels (it came as %d x %d), %d KB" % (shown, kept["w"], kept["h"], kept["from_w"], kept["from_h"], max(1, kept["bytes"] // 1024))
                                             if picture else "saved %s: text, %d KB" % (shown, max(1, kept["bytes"] // 1024)))
                                if picture and shown != j["shown"]: j["line"] += " (a picture is always saved as .jpg: not as %s)" % j["shown"]
                            except (OSError, tools.ToolError) as e: j["line"] = "FAILED %s: %s" % (shown, e)
                    left[0] -= 1
                    if k + AT_ONCE < len(jobs): one(k + AT_ONCE)
                    if left[0] == 0: finish()
                web.keep(b.owner, j["url"], j["tmp"], got, box=j["box"])
            for k in range(min(AT_ONCE, len(jobs))): one(k)
        return agentkit.Later(start)

    def sources(self, good: list[dict[str, Any]]) -> None:
        """/app/SOURCES.txt: where each fetched file came from, a line each (a file fetched again: its line replaced)."""
        p = self.build.code("SOURCES.txt")
        rows: dict[str, str] = {}
        try:
            with open(p, encoding="utf-8") as f:
                for line in f:
                    if "\t" in line: rows[line.split("\t")[0]] = line.rstrip("\n")
        except OSError: pass
        for j in good: rows[j["kept"][len("/app/"):]] = "%s\t%s\t%s" % (j["kept"][len("/app/"):], j["url"], j["credit"] or "credit not said")
        with open(p, "w", encoding="utf-8") as f:
            f.write("# The files this app was built with that came from the web: file, address, licence and maker as the catalogue said.\n")
            f.write("\n".join(rows[k] for k in sorted(rows)) + "\n")

    def clean(self, jobs: "list[dict[str, Any]] | None" = None) -> None:
        """The working copies gone (a call's, or with None the build's)."""
        if jobs is None: shutil.rmtree(self.tmp(), ignore_errors=True); return
        for j in jobs:
            for p in (j.get("tmp", ""), j.get("tmp", "") + ".raw"):
                try: p and os.unlink(p)
                except OSError: pass
