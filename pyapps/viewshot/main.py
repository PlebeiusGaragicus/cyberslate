"""
View shot — one of the Agent's views drawn with no screen. The Agent's own chat and Voice mode are C
screens; a view is drawn by views.py. So cyberslate/src/apps/bot/agenttools.c runs this app as a check
(`rossini app-check viewshot`: no window, an empty data folder) with the view's program in CYBERSLATE_VIEW_SRC and its width
in CYBERSLATE_VIEW_W, and keeps the top of its one frame as a picture (CYBERSLATE_VIEW_PNG, pyapp.c's check_look).
Written into its data folder: `shot` ("X W H": the part of the frame that is the view, design units) and `out.json`
({"ok": 1 if something was drawn, "errors": what was left out, "language": what a model is told about views}).
"""
import json
import os

import slate
import views
from slate import DW, MARGIN, WHITE, Draw


class Shot(slate.Screen):
    name = "viewshot"

    def draw(self, d: Draw) -> None:
        a = self.app
        src = os.environ.get("CYBERSLATE_VIEW_SRC", "")
        try: w = float(os.environ.get("CYBERSLATE_VIEW_W", "") or DW - 2 * MARGIN)
        except ValueError: w = DW - 2 * MARGIN
        out = {"ok": 0, "errors": "", "language": views.language()}
        d.fill_rect(0, 0, DW, slate.DH, WHITE)
        page = views.parse(src) if src.strip() else None
        if page is not None:
            out["errors"] = "; ".join(page.errors)
            if page.root is not None:
                h = min(page.height(a, w - 4), slate.DH - 8.0)
                page.draw(d, MARGIN + 2, 4, w - 4, 1000)
                out["ok"] = 1
                with open(os.path.join(a.data, "shot"), "w") as f: f.write("%g %g %g\n" % (MARGIN, w, h + 8))
        with open(os.path.join(a.data, "out.json"), "w") as f: json.dump(out, f)


app = slate.App("viewshot", Shot)
