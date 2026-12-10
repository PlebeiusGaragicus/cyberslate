"""
builder.py — On-device v2 book/dossier lesson compiler & '+' library import UI for the Academy (2026-12-09).

Drives bookmaker.CompilerJob asynchronously inside CyberSlate's event loop via app.llm_turn (one request at a time
to protect modest local inference servers' KV cache). Every stage checkpoints to app.data/builds/<slug>/ so runs
survive sleep, Wi-Fi drops, or app restarts and resume at the exact unfinished chunk or unit.

Screens:
  AddScreen         Opened by '+' in the Bookshelf header: Build from a Kindle book, Send from phone (LocalSend),
                    or Ask Plato anything.
  BookPickScreen    Lists DRM-free .epub/.txt/.md files from app.device_books(); copies only the chosen file into
                    app.data/imports/ via app.import_book() without opening the mount jail.
  BuildScreen       Shows live progress for a build, pauses/resumes cleanly, and displays the approved Course
                    Blueprint with "Build Lesson 1 first" and "Build all lessons" actions.
"""
import json
import os
import shutil
import time
from typing import Any

import kit
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, LEFT, LIGHT, MARGIN, RD_FAST, RD_FLASH, RIGHT, SANS, SEMI,
    WHITE, Draw, Ev,
)

import bookmaker as bm

W = DW - 2 * MARGIN

HOT_PICK_BOOK = 10
HOT_LOCALSEND = 11
HOT_ASK_PLATO = 12
HOT_BUILD_ONE = 20
HOT_BUILD_ALL = 21
HOT_PAUSE_RUN = 22
HOT_RESUME_RUN = 23
HOT_PREV_P = 24
HOT_NEXT_P = 25
HOT_DEL_BUILD = 26
HOT_BOOK0 = 100


class BuildManager:
    """Manages resumable on-device compiler builds under app.data/builds/<slug>/."""

    def __init__(self, app) -> None:
        self.app = app
        self.root = os.path.join(app.data, "builds")
        os.makedirs(self.root, exist_ok=True)
        self.active_slug = ""
        self.job_id: "int | None" = None
        self._gen = 0

    def bdir(self, slug: str) -> str:
        return os.path.join(self.root, slug)

    def load_meta(self, slug: str) -> "dict | None":
        p = os.path.join(self.bdir(slug), "meta.json")
        try:
            with open(p, encoding="utf-8") as f: return json.load(f)
        except (OSError, ValueError):
            return None

    def save_meta(self, slug: str, meta: dict) -> None:
        d = self.bdir(slug)
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, "meta.json")
        with open(p + ".tmp", "w", encoding="utf-8") as f:
            json.dump(meta, f, ensure_ascii=False, indent=1)
        os.replace(p + ".tmp", p)

    def load_stage(self, slug: str, key: str):
        p = os.path.join(self.bdir(slug), key + ".json")
        if not os.path.exists(p): return None
        try:
            with open(p, encoding="utf-8") as f: return json.load(f)
        except (OSError, ValueError):
            return None

    def save_stage(self, slug: str, key: str, val: Any) -> None:
        p = os.path.join(self.bdir(slug), key + ".json")
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".tmp", "w", encoding="utf-8") as f:
            json.dump(val, f, ensure_ascii=False, indent=1)
        os.replace(p + ".tmp", p)

    def list_builds(self) -> "list[dict]":
        """All incomplete or plan-ready builds (finished ones appear as books on the shelf directly)."""
        out = []
        if not os.path.isdir(self.root): return out
        for name in sorted(os.listdir(self.root)):
            m = self.load_meta(name)
            if m and m.get("status") != "done":
                out.append(m)
        out.sort(key=lambda x: -float(x.get("updated", 0)))
        return out

    def start_source(self, src_path: str, title: str = "", kind: str = "book", mode: str = "understand",
                     auto_build_first: bool = False) -> "tuple[str, str]":
        """Parse & index SRC_PATH (inside app.data), create build folder, and kick off Stage 1 -> Stage 2."""
        try:
            book = bm.read_source(src_path)
        except bm.NotABook as e:
            return "", str(e)
        if title: book["title"] = title
        index = bm.BookIndex(book)
        slug = bm.slug(book["title"], 28)
        cov_path = bm.extract_epub_cover(src_path, os.path.join(self.app.data, "covers"), slug)
        meta = {
            "slug": slug,
            "title": book["title"],
            "by": book.get("by", ""),
            "source_path": src_path,
            "cover": cov_path,
            "kind": kind,
            "mode": mode,
            "status": "cards",
            "total_cards": len(index.chunks),
            "done_cards": 0,
            "total_units": 0,
            "done_units": 0,
            "target_units": [0] if auto_build_first else [],
            "note": "Indexed into %d chunks (%d words)" % (len(index.chunks), bm.words(book)),
            "error": "",
            "updated": time.time(),
        }
        self.save_meta(slug, meta)
        self.save_stage(slug, "index", {
            "title": book["title"], "by": book["by"], "year": book["year"], "file": book["file"],
            "chunks": index.chunks,
        })
        self.resume(slug)
        return slug, ""

    def stop_active(self) -> None:
        self._gen += 1
        if self.job_id is not None:
            try: self.app.cancel(self.job_id)
            except Exception: pass
            self.job_id = None
        if self.active_slug:
            m = self.load_meta(self.active_slug)
            if m and m.get("status") in ("cards", "blueprint", "building"):
                m["status"] = "paused"
                m["note"] = "Paused — tap Resume to continue"
                m["updated"] = time.time()
                self.save_meta(self.active_slug, m)
        self.active_slug = ""
        self._notify()

    def delete_build(self, slug: str) -> None:
        if self.active_slug == slug:
            self.stop_active()
        d = self.bdir(slug)
        if os.path.isdir(d):
            try: shutil.rmtree(d)
            except OSError: pass
        self._notify()

    def build_units(self, slug: str, indices: "list[int]") -> None:
        m = self.load_meta(slug)
        if not m: return
        m["target_units"] = list(dict.fromkeys(indices))
        m["status"] = "building"
        m["error"] = ""
        m["updated"] = time.time()
        self.save_meta(slug, m)
        self.resume(slug)

    def resume(self, slug: str) -> None:
        if self.active_slug and self.active_slug != slug:
            self.stop_active()
        m = self.load_meta(slug)
        if not m: return
        try:
            book = bm.read_source(m["source_path"])
            if m.get("title"): book["title"] = m["title"]
            index = bm.BookIndex(book)
        except bm.NotABook as e:
            m["status"], m["error"] = "error", str(e)
            self.save_meta(slug, m); self._notify(); return

        self._gen += 1
        gen = self._gen
        self.active_slug = slug
        m["error"] = ""
        self.save_meta(slug, m)
        self._run_next(gen, slug, book, index)

    def _notify(self) -> None:
        try: self.app.redraw(RD_FAST)
        except Exception: pass

    def _run_next(self, gen: int, slug: str, book: bm.Book, index: bm.BookIndex) -> None:
        if gen != self._gen: return
        m = self.load_meta(slug)
        if not m: return

        # Stage 1: Check which Reading Cards remain
        cards = []
        missing_cid = ""
        for c in index.chunks:
            card = self.load_stage(slug, "cards/%s" % c["id"])
            if card is None:
                if not missing_cid: missing_cid = c["id"]
            else:
                cards.append(card)
        m["done_cards"], m["total_cards"] = len(cards), len(index.chunks)

        model = self.app.settings.model or ""
        job = bm.CompilerJob(
            book, index, rounds=2, reviews=1,
            note=lambda msg: self._note(slug, msg),
            load=lambda k: self.load_stage(slug, k),
            save=lambda k, v: self.save_stage(slug, k, v),
            model=model or "default",
        )

        if missing_cid:
            m["status"] = "cards"
            m["note"] = "Reading chunk %d of %d (%s)…" % (len(cards) + 1, len(index.chunks), missing_cid)
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()
            self._drive(gen, slug, job.extract_chunk(missing_cid),
                        lambda res: self._after_step(gen, slug, book, index, res is not None, "card " + missing_cid))
            return

        # Stage 2: Course Blueprint
        bp = self.load_stage(slug, "blueprint")
        if bp is None:
            m["status"] = "blueprint"
            m["note"] = "Designing course blueprint & objectives…"
            m["updated"] = time.time()
            self.save_meta(slug, m); self._notify()
            self._drive(gen, slug, job.blueprint(cards),
                        lambda res: self._after_step(gen, slug, book, index, res is not None, "blueprint"))
            return

        m["total_units"] = len(bp["units"])
        targets = m.get("target_units") or []
        if not targets:
            m["status"] = "plan_ready"
            m["note"] = "Course plan ready (%d lessons) — tap to approve" % len(bp["units"])
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug, m); self._notify()
            return

        # Stage 3 & 4: Compile next pending target unit
        art_dir = os.path.join(self.app.data, "artifacts")
        os.makedirs(art_dir, exist_ok=True)
        done_u = 0
        next_k = None
        for k in targets:
            if k < 0 or k >= len(bp["units"]): continue
            marker = self.load_stage(slug, "unit-%02d/artifact_id" % (k + 1))
            if marker and os.path.exists(os.path.join(art_dir, marker["id"] + ".json")):
                done_u += 1
            elif next_k is None:
                next_k = k
        m["done_units"] = done_u

        if next_k is None:
            m["status"] = "done" if done_u >= len(bp["units"]) else "plan_ready"
            m["target_units"] = []
            m["note"] = "%d of %d lessons ready on your bookshelf" % (done_u, len(bp["units"]))
            m["updated"] = time.time()
            self.active_slug = ""
            self.save_meta(slug, m)
            self.app.reload_arts()
            self._notify()
            return

        u = bp["units"][next_k]
        m["status"] = "building"
        m["note"] = "Building Lesson %d: %s…" % (next_k + 1, u["title"])
        m["updated"] = time.time()
        self.save_meta(slug, m); self._notify()

        def on_unit(art):
            if gen != self._gen: return
            if art is None:
                self._fail(slug, "Could not compile Lesson %d" % (next_k + 1))
                return
            out_path = os.path.join(art_dir, art["id"] + ".json")
            with open(out_path + ".tmp", "w", encoding="utf-8") as f:
                json.dump(art, f, ensure_ascii=False, indent=1)
            os.replace(out_path + ".tmp", out_path)
            cov = m.get("cover") or ""
            ser = (art.get("series") or "").strip()
            if cov and ser and os.path.isfile(cov):
                ext = os.path.splitext(cov)[1]
                scov = os.path.join(self.app.data, "covers", ser + ext)
                if os.path.abspath(cov) != os.path.abspath(scov):
                    try:
                        os.makedirs(os.path.dirname(scov), exist_ok=True)
                        shutil.copy2(cov, scov)
                    except OSError:
                        pass
            self.save_stage(slug, "unit-%02d/artifact_id" % (next_k + 1), {"id": art["id"]})
            self.app.reload_arts()
            self.app.toast("Ready: %s" % art["title"])
            self._run_next(gen, slug, book, index)

        self._drive(gen, slug, job.compile_unit(bp, next_k, cards), on_unit)

    def _after_step(self, gen: int, slug: str, book: bm.Book, index: bm.BookIndex, ok: bool, label: str) -> None:
        if gen != self._gen: return
        if not ok:
            self._fail(slug, "Failed during %s (tap Resume to retry)" % label)
            return
        self._run_next(gen, slug, book, index)

    def _fail(self, slug: str, msg: str) -> None:
        self.active_slug = ""
        m = self.load_meta(slug)
        if m:
            m["status"], m["error"], m["note"] = "error", msg, msg
            m["updated"] = time.time()
            self.save_meta(slug, m)
        self._notify()

    def _note(self, slug: str, msg: str) -> None:
        self.app.logm("build %s: %s" % (slug, msg))
        m = self.load_meta(slug)
        if m:
            m["note"] = msg[:120]
            m["updated"] = time.time()
            self.save_meta(slug, m)
            self._notify()

    def _drive(self, gen: int, slug: str, gen_obj, done_cb) -> None:
        """Pump a CompilerJob generator asynchronously using app.llm_turn."""
        def step(send_val=None, first=False):
            if gen != self._gen: return
            try:
                q = next(gen_obj) if first else gen_obj.send(send_val)
            except StopIteration as e:
                done_cb(e.value)
                return

            buf: "list[str]" = []
            meta_ans: "dict[str, Any]" = {"s": 0.0}
            t0 = time.monotonic()

            def on(what, v):
                if gen != self._gen: return
                if what == "text": buf.append(str(v or ""))
                elif what in ("message", "usage", "done", "err"): meta_ans[what] = v
                if what in ("done", "err", "stopped"):
                    self.job_id = None
                    meta_ans["text"] = "".join(buf)
                    meta_ans["s"] = round(time.monotonic() - t0, 1)
                    if what == "stopped": meta_ans["err"] = "stopped"
                    step(meta_ans, first=False)

            req = {
                "model": self.app.settings.model or "",
                "system": q["system"],
                "messages": q["messages"],
                "max_tokens": q["max_tokens"],
                "effort": "medium",
                "think": True,
                "cache": True,
            }
            self.job_id = self.app.llm_turn(req, on)

        step(first=True)


# ---- UI: '+' Add Screen, Kindle Book Picker, and Live Build / Blueprint Approval Screen ----

class AddScreen(kit.KitScreen):
    """Opened by '+' in the Bookshelf header: build from a Kindle book, send from phone, or Ask Plato anything."""
    name = "plato_add"

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Add to Academy")
        y = HEADER_H + 28
        cards = [
            (HOT_PICK_BOOK, "Build from a Kindle book",
             "Pick any DRM-free EPUB, Markdown, or text file already on your CyberSlate and turn it into a lesson series."),
            (HOT_LOCALSEND, "Send a book from your phone",
             "Send an EPUB over Wi-Fi with LocalSend. It is also added to your CyberSlate book library for Read Along."),
            (HOT_ASK_PLATO, "Ask Plato anything",
             "Talk out loud with Plato to align on your curiosity, then ground a tailored lesson in open academic sources."),
        ]
        for hot, title, desc in cards:
            h = 204.0
            d.round_rect(MARGIN, y, W, h, 24, WHITE)
            d.round_frame(MARGIN, y, W, h, 24, 3, BLACK)
            d.text_box(BOLD, 14, MARGIN + 26, y + 24, W - 52, 42, LEFT, BLACK, title)
            d.text_wrap(SANS, 10, MARGIN + 26, y + 76, W - 52, 3, 0, LEFT, DARK, desc)
            d.hot_shape(hot, MARGIN, y, W, h, MARGIN, y, W, h, 24)
            y += h + 22

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PICK_BOOK:
            self.app.push(BookPickScreen); return
        if hot == HOT_LOCALSEND:
            self.app.localsend(kinds=["book"], max_files=1); return
        if hot == HOT_ASK_PLATO:
            import ask
            self.app.push(ask.AskScreen); return

    def other(self, e: Ev) -> None:
        if e.type != "localsend": return
        res = getattr(e, "data", None) or {}
        if res.get("why") != "done": return
        files = res.get("files") or []
        texts = res.get("texts") or []
        imp = os.path.join(self.app.data, "imports")
        os.makedirs(imp, exist_ok=True)
        src = ""
        if files:
            orig = os.path.join(self.app.inbox_dir(), "localsend", files[0])
            dst = os.path.join(imp, files[0])
            try:
                shutil.move(orig, dst)
                src = dst
            except OSError:
                self.app.toast("Could not save received file"); return
        elif texts:
            dst = os.path.join(imp, "note-%d.md" % int(time.time()))
            with open(dst, "w", encoding="utf-8") as f: f.write("\n\n".join(texts))
            src = dst
        if src:
            slug, err = self.app.builder.start_source(src)
            if err: self.app.toast(err)
            else:
                self.app.pop()
                self.app.push(BuildScreen, slug)


class BookPickScreen(kit.KitScreen):
    """Lists DRM-free .epub / .txt / .md files on the Kindle via app.device_books()."""
    name = "plato_pick_book"
    PER_PAGE = 7

    def __init__(self, app) -> None:
        super().__init__(app)
        self.books = app.device_books()
        self.page = 0

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Pick a book")
        if not self.books:
            d.text_box(BOLD, 13, MARGIN, 360, W, 44, CENTRE, BLACK, "No DRM-free books found")
            d.text_wrap(SANS, 10, MARGIN + 24, 420, W - 48, 0, 0, CENTRE, DARK,
                        "Put DRM-free .epub, .md, or .txt files in your Kindle's documents folder, or use 'Send from your phone'.")
            return
        np = max(1, (len(self.books) + self.PER_PAGE - 1) // self.PER_PAGE)
        self.page = max(0, min(self.page, np - 1))
        lo = self.page * self.PER_PAGE
        hi = min(len(self.books), lo + self.PER_PAGE)
        y = HEADER_H + 20
        rh = 104.0
        for idx in range(lo, hi):
            rel, sz = self.books[idx]
            name = os.path.basename(rel)
            stem, ext = os.path.splitext(name)
            d.round_rect(MARGIN, y, W, rh - 14, 18, WHITE)
            d.round_frame(MARGIN, y, W, rh - 14, 18, 2.5, BLACK)
            d.text_box(BOLD, 11.5, MARGIN + 20, y + 14, W - 110, 36, LEFT, BLACK, stem)
            mb = "%.1f MB" % (sz / 1e6) if sz >= 100000 else "%d KB" % max(1, sz // 1024)
            d.text_box(SANS, 8.5, MARGIN + 20, y + 52, W - 40, 26, LEFT, GRAY, "%s · %s" % (ext.lstrip(".").upper(), mb))
            d.hot_shape(HOT_BOOK0 + idx, MARGIN, y, W, rh - 14, MARGIN, y, W, rh - 14, 18)
            y += rh
        if np > 1:
            py = DH - 74
            d.text_box(SANS, 9.5, MARGIN, py + 8, W, 36, CENTRE, DARK, "Page %d of %d" % (self.page + 1, np))
            if self.page > 0: d.small_button(HOT_PREV_P, MARGIN, py, 120, 52, "‹ Prev")
            if self.page + 1 < np: d.small_button(HOT_NEXT_P, DW - MARGIN - 120, py, 120, 52, "Next ›")

    def tap(self, hot: int, e: Ev) -> None:
        if hot == HOT_PREV_P and self.page > 0: self.page -= 1; self.app.redraw(RD_FLASH); return
        if hot == HOT_NEXT_P: self.page += 1; self.app.redraw(RD_FLASH); return
        if hot >= HOT_BOOK0:
            idx = hot - HOT_BOOK0
            if 0 <= idx < len(self.books):
                rel, _ = self.books[idx]
                imported = self.app.import_book(rel)
                if not imported:
                    self.app.toast("Could not copy that book"); return
                full = os.path.join(self.app.data, imported)
                slug, err = self.app.builder.start_source(full)
                if err:
                    self.app.toast(err); return
                self.app.pop()
                self.app.pop()
                self.app.push(BuildScreen, slug)


class BuildScreen(kit.KitScreen):
    """Live progress & Course Blueprint approval screen for an on-device book or Ask-Plato build."""
    name = "plato_build"

    def __init__(self, app, slug: str) -> None:
        super().__init__(app)
        self.slug = slug

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        bmgr = self.app.builder
        m = bmgr.load_meta(self.slug) or {}
        d.header(m.get("title", "Building course"))
        y = HEADER_H + 22
        st = m.get("status", "paused")
        d.text_box(SEMI, 10, MARGIN, y, W, 32, LEFT, BLACK, m.get("note", "Working…"))
        y += 40
        tot = max(1, int(m.get("total_cards") or 1))
        done = int(m.get("done_cards") or 0)
        frac = done / tot if st == "cards" else (0.9 if st == "blueprint" else 1.0)
        if st == "building" and m.get("total_units"):
            frac = int(m.get("done_units") or 0) / max(1, len(m.get("target_units") or []) or int(m["total_units"]))
        d.progress_bar(MARGIN, y, W, 14, min(1.0, frac))
        y += 28

        if m.get("error"):
            d.text_wrap(SANS, 9.5, MARGIN, y, W, 3, 0, LEFT, DARK, "Error: " + m["error"])
            y += 74

        bp = bmgr.load_stage(self.slug, "blueprint")
        if bp and isinstance(bp.get("units"), list):
            d.text_box(SEMI, 9.5, MARGIN, y, W, 28, LEFT, GRAY,
                       "Proposed course plan (%d lessons)" % len(bp["units"]))
            y += 34
            for i, u in enumerate(bp["units"]):
                if y + 78 > DH - 190: break
                d.text_box(BOLD, 10.5, MARGIN, y, W, 28, LEFT, BLACK, "%d. %s" % (i + 1, u["title"]))
                d.text_wrap(SANS, 9, MARGIN + 22, y + 28, W - 22, 2, 0, LEFT, DARK, u["question"])
                y += 74
            by = DH - 176
            tw = kit.TRASH_W
            bw = W - tw - 16
            if st in ("plan_ready", "paused", "error"):
                d.button(HOT_BUILD_ONE, MARGIN, by, W, 74, "Build Lesson 1 first", 1)
                d.small_button(HOT_BUILD_ALL, MARGIN, by + 88, bw, 68, "Build all %d lessons" % len(bp["units"]))
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, by + 88 + (68 - kit.TRASH_H) / 2.0)
            elif st in ("cards", "blueprint", "building"):
                d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw, 74, "Pause build")
                kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)
        else:
            d.text_wrap(SANS, 10, MARGIN, y + 20, W, 0, 0, LEFT, DARK,
                        "Your model is reading the source in small chunks so it stays accurate and light on memory. "
                        "Every step is saved on disk — you can leave this screen and come back anytime.")
            tw = kit.TRASH_W
            bw = W - tw - 16
            if st in ("cards", "blueprint", "building"):
                d.small_button(HOT_PAUSE_RUN, MARGIN, DH - 104, bw, 74, "Pause build")
            else:
                d.button(HOT_RESUME_RUN, MARGIN, DH - 104, bw, 74, "Resume build", 1)
            kit.trash_button(d, HOT_DEL_BUILD, DW - MARGIN - tw, DH - 104 + (74 - kit.TRASH_H) / 2.0)

    def do_delete(self) -> None:
        self.app.builder.delete_build(self.slug)
        self.app.toast("Build removed")
        self.app.pop()

    def tap(self, hot: int, e: Ev) -> None:
        bmgr = self.app.builder
        bp = bmgr.load_stage(self.slug, "blueprint")
        if hot == HOT_DEL_BUILD:
            kit.Confirm.ask(self.app, e, "Delete this build?", "Its unfinished build data will be removed.", self.do_delete)
            return
        if hot == HOT_PAUSE_RUN:
            bmgr.stop_active(); self.app.redraw(RD_FAST); return
        if hot == HOT_RESUME_RUN:
            bmgr.resume(self.slug); self.app.redraw(RD_FAST); return
        if hot == HOT_BUILD_ONE and bp:
            bmgr.build_units(self.slug, [0]); self.app.redraw(RD_FAST); return
        if hot == HOT_BUILD_ALL and bp:
            bmgr.build_units(self.slug, list(range(len(bp["units"])))); self.app.redraw(RD_FAST); return
