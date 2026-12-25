"""
topics.py — Canonical 149-category arXiv taxonomy, followed topics storage (app.data/topics.txt),
Papers Settings page (apps:info:papers), and Choose Topics screen (papers_choose).
"""
from __future__ import annotations

import os
import time

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, PAGE_TOP, HOT_BACK,
    RD_FAST, pager_event,
)

FOLLOW_MAX = 24
DEFAULT_TOPICS = ["cs.AI", "cs.LG", "cs.IR", "cs.RO", "cs.MA", "cs.CR", "cs.HC", "cs.SI"]

GROUPS = (
    "Computer science",
    "Economics",
    "Electrical engineering and systems science",
    "Mathematics",
    "Physics",
    "Quantitative biology",
    "Quantitative finance",
    "Statistics",
)

ARXIV: list[tuple[str, str, int]] = [
    ("cs.AI", "Artificial intelligence", 0), ("cs.AR", "Hardware architecture", 0),
    ("cs.CC", "Computational complexity", 0), ("cs.CE", "Computational engineering, finance, and science", 0),
    ("cs.CG", "Computational geometry", 0), ("cs.CL", "Computation and language", 0),
    ("cs.CR", "Cryptography and security", 0), ("cs.CV", "Computer vision and pattern recognition", 0),
    ("cs.CY", "Computers and society", 0), ("cs.DB", "Databases", 0),
    ("cs.DC", "Distributed, parallel, and cluster computing", 0), ("cs.DL", "Digital libraries", 0),
    ("cs.DM", "Discrete mathematics", 0), ("cs.DS", "Data structures and algorithms", 0),
    ("cs.ET", "Emerging technologies", 0), ("cs.FL", "Formal languages and automata theory", 0),
    ("cs.GL", "General literature", 0), ("cs.GR", "Graphics", 0),
    ("cs.GT", "Computer science and game theory", 0), ("cs.HC", "Human\u2013computer interaction", 0),
    ("cs.IR", "Information retrieval", 0), ("cs.IT", "Information theory", 0),
    ("cs.LG", "Machine learning", 0), ("cs.LO", "Logic in computer science", 0),
    ("cs.MA", "Multiagent systems", 0), ("cs.MM", "Multimedia", 0),
    ("cs.MS", "Mathematical software", 0), ("cs.NE", "Neural and evolutionary computing", 0),
    ("cs.NI", "Networking and internet architecture", 0), ("cs.OH", "Other computer science", 0),
    ("cs.OS", "Operating systems", 0), ("cs.PF", "Performance", 0),
    ("cs.PL", "Programming languages", 0), ("cs.RO", "Robotics", 0),
    ("cs.SC", "Symbolic computation", 0), ("cs.SD", "Sound", 0),
    ("cs.SE", "Software engineering", 0), ("cs.SI", "Social and information networks", 0),
    ("econ.EM", "Econometrics", 1), ("econ.GN", "General economics", 1), ("econ.TH", "Theoretical economics", 1),
    ("eess.AS", "Audio and speech processing", 2), ("eess.IV", "Image and video processing", 2),
    ("eess.SP", "Signal processing", 2), ("eess.SY", "Systems and control", 2),
    ("math.AC", "Commutative algebra", 3), ("math.AG", "Algebraic geometry", 3), ("math.AP", "Analysis of PDEs", 3),
    ("math.AT", "Algebraic topology", 3), ("math.CA", "Classical analysis and ODEs", 3), ("math.CO", "Combinatorics", 3),
    ("math.CT", "Category theory", 3), ("math.CV", "Complex variables", 3), ("math.DG", "Differential geometry", 3),
    ("math.DS", "Dynamical systems", 3), ("math.FA", "Functional analysis", 3), ("math.GM", "General mathematics", 3),
    ("math.GN", "General topology", 3), ("math.GR", "Group theory", 3), ("math.GT", "Geometric topology", 3),
    ("math.HO", "History and overview", 3), ("math.KT", "K-theory and homology", 3), ("math.LO", "Logic", 3),
    ("math.MG", "Metric geometry", 3), ("math.NA", "Numerical analysis", 3), ("math.NT", "Number theory", 3),
    ("math.OA", "Operator algebras", 3), ("math.OC", "Optimization and control", 3), ("math.PR", "Probability", 3),
    ("math.QA", "Quantum algebra", 3), ("math.RA", "Rings and algebras", 3), ("math.RT", "Representation theory", 3),
    ("math.SG", "Symplectic geometry", 3), ("math.SP", "Spectral theory", 3), ("math.ST", "Statistics theory", 3),
    ("astro-ph.CO", "Cosmology and nongalactic astrophysics", 4), ("astro-ph.EP", "Earth and planetary astrophysics", 4),
    ("astro-ph.GA", "Astrophysics of galaxies", 4), ("astro-ph.HE", "High energy astrophysical phenomena", 4),
    ("astro-ph.IM", "Instrumentation and methods for astrophysics", 4), ("astro-ph.SR", "Solar and stellar astrophysics", 4),
    ("cond-mat.dis-nn", "Disordered systems and neural networks", 4), ("cond-mat.mes-hall", "Mesoscale and nanoscale physics", 4),
    ("cond-mat.mtrl-sci", "Materials science", 4), ("cond-mat.other", "Other condensed matter", 4),
    ("cond-mat.quant-gas", "Quantum gases", 4), ("cond-mat.soft", "Soft condensed matter", 4),
    ("cond-mat.stat-mech", "Statistical mechanics", 4), ("cond-mat.str-el", "Strongly correlated electrons", 4),
    ("cond-mat.supr-con", "Superconductivity", 4), ("gr-qc", "General relativity and quantum cosmology", 4),
    ("hep-ex", "High energy physics: experiment", 4), ("hep-lat", "High energy physics: lattice", 4),
    ("hep-ph", "High energy physics: phenomenology", 4), ("hep-th", "High energy physics: theory", 4),
    ("math-ph", "Mathematical physics", 4), ("nlin.AO", "Adaptation and self-organizing systems", 4),
    ("nlin.CD", "Chaotic dynamics", 4), ("nlin.CG", "Cellular automata and lattice gases", 4),
    ("nlin.PS", "Pattern formation and solitons", 4), ("nlin.SI", "Exactly solvable and integrable systems", 4),
    ("nucl-ex", "Nuclear experiment", 4), ("nucl-th", "Nuclear theory", 4),
    ("physics.acc-ph", "Accelerator physics", 4), ("physics.ao-ph", "Atmospheric and oceanic physics", 4),
    ("physics.app-ph", "Applied physics", 4), ("physics.atm-clus", "Atomic and molecular clusters", 4),
    ("physics.atom-ph", "Atomic physics", 4), ("physics.bio-ph", "Biological physics", 4),
    ("physics.chem-ph", "Chemical physics", 4), ("physics.class-ph", "Classical physics", 4),
    ("physics.comp-ph", "Computational physics", 4), ("physics.data-an", "Data analysis, statistics and probability", 4),
    ("physics.ed-ph", "Physics education", 4), ("physics.flu-dyn", "Fluid dynamics", 4),
    ("physics.gen-ph", "General physics", 4), ("physics.geo-ph", "Geophysics", 4),
    ("physics.hist-ph", "History and philosophy of physics", 4), ("physics.ins-det", "Instrumentation and detectors", 4),
    ("physics.med-ph", "Medical physics", 4), ("physics.optics", "Optics", 4),
    ("physics.plasm-ph", "Plasma physics", 4), ("physics.pop-ph", "Popular physics", 4),
    ("physics.soc-ph", "Physics and society", 4), ("physics.space-ph", "Space physics", 4),
    ("quant-ph", "Quantum physics", 4),
    ("q-bio.BM", "Biomolecules", 5), ("q-bio.CB", "Cell behavior", 5), ("q-bio.GN", "Genomics", 5),
    ("q-bio.MN", "Molecular networks", 5), ("q-bio.NC", "Neurons and cognition", 5), ("q-bio.OT", "Other quantitative biology", 5),
    ("q-bio.PE", "Populations and evolution", 5), ("q-bio.QM", "Quantitative methods", 5),
    ("q-bio.SC", "Subcellular processes", 5), ("q-bio.TO", "Tissues and organs", 5),
    ("q-fin.CP", "Computational finance", 6), ("q-fin.GN", "General finance", 6), ("q-fin.MF", "Mathematical finance", 6),
    ("q-fin.PM", "Portfolio management", 6), ("q-fin.PR", "Pricing of securities", 6), ("q-fin.RM", "Risk management", 6),
    ("q-fin.ST", "Statistical finance", 6), ("q-fin.TR", "Trading and market microstructure", 6),
    ("stat.AP", "Applications", 7), ("stat.CO", "Computation", 7), ("stat.ME", "Methodology", 7),
    ("stat.ML", "Machine learning", 7), ("stat.OT", "Other statistics", 7),
]
CAT_NAME = {cid: name for cid, name, _ in ARXIV}
CAT_SET = set(CAT_NAME)


def cat_name(cid: str) -> str:
    return CAT_NAME.get(cid, cid)


class TopicsStore:
    def __init__(self, app: App):
        self.app = app
        self.rev = 0

    def path(self) -> str:
        return os.path.join(self.app.data, "topics.txt")

    def followed(self) -> list[str]:
        out: list[str] = []
        try:
            with open(self.path(), encoding="utf-8") as f:
                for line in f:
                    cid = line.strip()
                    if cid in CAT_SET and cid not in out and len(out) < FOLLOW_MAX:
                        out.append(cid)
        except OSError:
            pass
        return out if out else list(DEFAULT_TOPICS)

    def _save(self, fol: list[str]) -> None:
        tmp = self.path() + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            for cid in fol:
                f.write(cid + "\n")
        os.replace(tmp, self.path())
        # Clear cached "all" pages since the union query changed
        cdir = os.path.join(self.app.data, "cache")
        for k in range(100):
            p = os.path.join(cdir, "all.%d.xml" % k)
            if os.path.exists(p):
                try: os.unlink(p)
                except OSError: pass
            else:
                break
        self.rev += 1

    def toggle(self, cid: str) -> str:
        fol = self.followed()
        if cid in fol:
            if len(fol) == 1:
                return "Papers needs at least one topic: follow another first."
            fol.remove(cid)
            self._save(fol)
            self.app.logm("papers: no longer following %s" % cid)
            return ""
        if len(fol) >= FOLLOW_MAX:
            return "24 topics at most: turn one off first."
        fol.append(cid)
        self._save(fol)
        self.app.logm("papers: following %s" % cid)
        return ""


SWITCH_W, SWITCH_H = 88.0, 44.0


def _draw_switch(d: Draw, sx: float, sy: float, on: bool) -> None:
    r = SWITCH_H / 2.0
    if on:
        d.round_rect(sx, sy, SWITCH_W, SWITCH_H, r, BLACK)
        d.disc(sx + SWITCH_W - r, sy + r, r - 6.0, WHITE)
    else:
        d.round_frame(sx, sy, SWITCH_W, SWITCH_H, r, 2.8, BLACK)
        d.disc(sx + r, sy + r, r - 6.0, BLACK)


class ChooseTopicsScreen(Screen):
    name = "papers_choose"
    HOT_ROW0 = 100
    ROW = 74.0
    PER = 8
    GROW = 62.0

    def __init__(self, app: App):
        super().__init__(app)
        self.grp = -1
        self.pg = 0
        self.ingrp: list[tuple[str, str, int]] = []
        self.note = ""
        self.note_until = 0.0

    def enter(self) -> None:
        self.grp = -1
        self.pg = 0
        self.note = ""

    def _pages(self) -> int:
        return 1 if self.grp < 0 else max(1, (len(self.ingrp) + self.PER - 1) // self.PER)

    def draw(self, d: Draw) -> None:
        store: TopicsStore = self.app.topics_store
        fol = store.followed()
        fol_set = set(fol)
        d.clear(WHITE)
        d.header("Topics" if self.grp < 0 else GROUPS[self.grp])
        y = HEADER_H + 4.0
        w = DW - 2 * MARGIN

        if self.grp < 0:
            d.text_box(SANS, 9, MARGIN, y + 6, w, 46, LEFT, DARK,
                       "Following %d of %d at most. Every arXiv category, by group:" % (len(fol), FOLLOW_MAX))
            y += 56.0
            for g, gname in enumerate(GROUPS):
                cnt = sum(1 for cid, _, cg in ARXIV if cg == g and cid in fol_set)
                d.text_box(SEMI if cnt else SANS, 10.5, MARGIN, y, w - (200 if cnt else 40), self.GROW, LEFT, BLACK, gname)
                if cnt:
                    d.text_box(SANS, 9, DW - MARGIN - 210, y, 180, self.GROW, RIGHT, DARK, "%d followed" % cnt)
                d.text_box(SEMI, 12, DW - MARGIN - 26, y, 26, self.GROW, RIGHT, BLACK, "\u203a")
                d.hot(self.HOT_ROW0 + g, MARGIN - 12, y + 3, w + 24, self.GROW - 6, 14)
                d.hline(MARGIN, DW - MARGIN, y + self.GROW, 1.5, LIGHT)
                y += self.GROW
            d.text_wrap(SANS, 8.5, MARGIN, y + 10, w, 3, 0, LEFT, GRAY, "Now: " + ", ".join(fol))
        else:
            np = self._pages()
            if self.pg >= np:
                self.pg = np - 1
            for k in range(self.pg * self.PER, min(len(self.ingrp), (self.pg + 1) * self.PER)):
                cid, cname, _ = self.ingrp[k]
                on = cid in fol_set
                tw = w - SWITCH_W - 20.0
                d.text_box(SEMI if on else SANS, 10.5, MARGIN, y + 4, tw, 38, LEFT, BLACK,
                           self.app.fit_text(cname, SEMI, 10.5, tw))
                d.text_box(SANS, 8.5, MARGIN, y + 38, tw, 30, LEFT, GRAY, cid)
                sx, sy = DW - MARGIN - SWITCH_W, y + (self.ROW - SWITCH_H) / 2.0
                _draw_switch(d, sx, sy, on)
                d.hot_shape(self.HOT_ROW0 + k, sx - 8, sy - 6, SWITCH_W + 16, SWITCH_H + 12,
                            sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2.0)
                d.hline(MARGIN, DW - MARGIN, y + self.ROW, 1.5, LIGHT)
                y += self.ROW
            d.pager(DH - 72.0, self.pg, np)
            d.dock_pages(self.pg, np)

        if self.note and time.monotonic() < self.note_until:
            ny = DH - 76.0 - 86.0
            d.round_rect(MARGIN, ny, w, 72, 16, BLACK)
            d.text_box(SEMI, 9.5, MARGIN + 16, ny, w - 32, 72, CENTRE, WHITE, self.note)

    def event(self, e: Ev) -> None:
        if self.grp >= 0:
            res = pager_event(e, self.pg, self._pages(), 0)
            if res is not None:
                self.pg = res
                self.app.redraw(RD_FAST)
                return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            if self.grp >= 0:
                self.grp = -1
                self.pg = 0
                self.note = ""
                self.app.redraw(RD_FAST)
            else:
                self.app.pop()
            return
        k = e.hot - self.HOT_ROW0
        if self.grp < 0 and 0 <= k < len(GROUPS):
            self.grp = k
            self.pg = 0
            self.note = ""
            self.ingrp = [c for c in ARXIV if c[2] == k]
            self.app.redraw(RD_FAST)
        elif self.grp >= 0 and 0 <= k < len(self.ingrp):
            why = self.app.topics_store.toggle(self.ingrp[k][0])
            self.note = why
            self.note_until = (time.monotonic() + 4.0) if why else 0.0
            self.app.redraw(RD_FAST)


class SettingsScreen(Screen):
    name = "papers_settings"
    HOT_OPEN = 10
    HOT_TOPICS = 11

    def draw(self, d: Draw) -> None:
        fol = self.app.topics_store.followed()
        d.clear(WHITE)
        d.header("Papers")
        d.app_head(self.HOT_OPEN)
        y = PAGE_TOP + 10.0
        d.text_box(SEMI, 8.8, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "TOPICS")
        d.hline(MARGIN, DW - MARGIN, y + 36, 1.5, LIGHT)
        y += 40.0
        rh = 84.0
        d.text_box(SEMI, 10.5, MARGIN, y + 6, DW - 2 * MARGIN - 44, 38, LEFT, BLACK, "Topics")
        d.text_box(SANS, 9.0, MARGIN, y + 44, DW - 2 * MARGIN - 44, 32, LEFT, DARK, "%d followed" % len(fol))
        d.text_box(SEMI, 12.0, DW - MARGIN - 36, y, 36, rh, CENTRE, GRAY, "\u203a")
        d.hline(MARGIN, DW - MARGIN, y + rh - 2, 1.5, LIGHT)
        d.hot(self.HOT_TOPICS, MARGIN - 10, y + 2, DW - 2 * MARGIN + 20, rh - 6, 12)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == self.HOT_OPEN:
            self.app.open_home()
        elif e.hot == self.HOT_TOPICS:
            self.app.push(ChooseTopicsScreen)
