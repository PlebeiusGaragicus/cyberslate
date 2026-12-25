"""
store.py — Multi-notebook, multi-page vector storage for Scratch.

Layout under app.data/notebooks/:
  index.json:
    {"current_nb": "nb-...", "notebooks": [{"id", "title", "template", "pages": ["p-..."], "page_idx": 0, "updated": ...,
                                              "quick": true (the one quick notes go to)}]}
  <nb_id>/<page_id>.json:
    {"template": "dot", "strokes": [{"t": "fountain", "c": [r,g,b], "m": 0|1, "p": [x,y,w,...], "b": [x0,y0,x1,y1]}]}
"""
import json
import os
import time


TEMPLATES = ("blank", "dot", "grid", "lined", "cornell", "iso", "music", "daily")


def _atomic_write_json(path: str, obj) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, separators=(",", ":"))
    os.replace(tmp, path)


def _read_json(path: str, default):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


class ScratchStore:
    def __init__(self, data_dir: str) -> None:
        self.root = os.path.join(data_dir, "notebooks")
        self.index_path = os.path.join(self.root, "index.json")
        os.makedirs(self.root, exist_ok=True)
        self.index = self._load_index()

    def _new_id(self, prefix: str) -> str:
        return "%s-%x" % (prefix, int(time.time() * 1000) & 0xFFFFFFFFF)

    def _load_index(self) -> dict:
        idx = _read_json(self.index_path, None)
        if isinstance(idx, dict) and isinstance(idx.get("notebooks"), list) and idx["notebooks"]:
            cur = idx.get("current_nb")
            if not any(nb.get("id") == cur for nb in idx["notebooks"]):
                idx["current_nb"] = idx["notebooks"][0]["id"]
            return idx
        nb_id = self._new_id("nb")
        pg_id = self._new_id("p")
        idx = {
            "current_nb": nb_id,
            "notebooks": [{
                "id": nb_id,
                "title": "Scratchpad",
                "template": "dot",
                "pages": [pg_id],
                "page_idx": 0,
                "updated": int(time.time()),
            }],
        }
        self.index = idx
        _atomic_write_json(self.index_path, idx)
        self.save_page(nb_id, pg_id, {"template": "dot", "strokes": []})
        return idx

    def save_index(self) -> None:
        _atomic_write_json(self.index_path, self.index)

    def prefs(self) -> dict:
        p = self.index.get("prefs")
        return p if isinstance(p, dict) else {}

    def save_prefs(self, **kw) -> None:
        p = dict(self.prefs())
        p.update(kw)
        self.index["prefs"] = p
        self.save_index()

    def notebooks(self) -> list:
        return self.index["notebooks"]

    def current_nb(self) -> dict:
        cid = self.index.get("current_nb")
        for nb in self.index["notebooks"]:
            if nb.get("id") == cid:
                return nb
        return self.index["notebooks"][0]

    def select_nb(self, nb_id: str) -> dict:
        for nb in self.index["notebooks"]:
            if nb.get("id") == nb_id:
                self.index["current_nb"] = nb_id
                self.save_index()
                return nb
        return self.current_nb()

    def create_nb(self, title: str = "", template: str = "dot") -> dict:
        title = (title or "").strip() or ("Notebook %d" % (len(self.index["notebooks"]) + 1))
        if template not in TEMPLATES:
            template = "dot"
        nb_id = self._new_id("nb")
        pg_id = self._new_id("p")
        nb = {
            "id": nb_id,
            "title": title[:40],
            "template": template,
            "pages": [pg_id],
            "page_idx": 0,
            "updated": int(time.time()),
        }
        self.index["notebooks"].insert(0, nb)
        self.index["current_nb"] = nb_id
        self.save_page(nb_id, pg_id, {"template": template, "strokes": []})
        self.save_index()
        return nb

    def quick_nb(self) -> dict:
        """The notebook quick notes are kept in (made the first time one is taken, the last of the list; known by its
        mark, not its title, which is the owner's to change). It is not made the current one: a quick note is laid
        over what was open and leaves that as it was."""
        for nb in self.index["notebooks"]:
            if nb.get("quick"):
                return nb
        cur = self.index.get("current_nb")
        nb = self.create_nb("Quick notes", "dot")
        nb["quick"] = True
        self.index["notebooks"].remove(nb)
        self.index["notebooks"].append(nb)
        self.index["current_nb"] = cur
        self.save_index()
        return nb

    def rename_nb(self, nb_id: str, title: str) -> None:
        title = (title or "").strip()[:40]
        if not title:
            return
        for nb in self.index["notebooks"]:
            if nb.get("id") == nb_id:
                nb["title"] = title
                nb["updated"] = int(time.time())
                self.save_index()
                return

    def delete_nb(self, nb_id: str) -> None:
        nb_dir = os.path.join(self.root, nb_id)
        try:
            for fn in os.listdir(nb_dir):
                os.unlink(os.path.join(nb_dir, fn))
            os.rmdir(nb_dir)
        except OSError:
            pass
        self.index["notebooks"] = [nb for nb in self.index["notebooks"] if nb.get("id") != nb_id]
        if not self.index["notebooks"]:
            self.create_nb("Scratchpad", "dot")
            return
        if self.index.get("current_nb") == nb_id:
            self.index["current_nb"] = self.index["notebooks"][0]["id"]
        self.save_index()

    def page_path(self, nb_id: str, page_id: str) -> str:
        return os.path.join(self.root, nb_id, "%s.json" % page_id)

    def load_page(self, nb_id: str, page_id: str, default_tpl: str = "dot") -> dict:
        p = _read_json(self.page_path(nb_id, page_id), None)
        if not isinstance(p, dict):
            p = {"template": default_tpl, "strokes": []}
        if p.get("template") not in TEMPLATES:
            p["template"] = default_tpl if default_tpl in TEMPLATES else "dot"
        if not isinstance(p.get("strokes"), list):
            p["strokes"] = []
        return p

    def save_page(self, nb_id: str, page_id: str, page: dict) -> None:
        _atomic_write_json(self.page_path(nb_id, page_id), page)
        for nb in self.index["notebooks"]:
            if nb.get("id") == nb_id:
                nb["updated"] = int(time.time())
                break
        self.save_index()

    def add_page(self, nb: dict, after_idx: int = -1) -> int:
        pg_id = self._new_id("p")
        tpl = nb.get("template", "dot")
        if after_idx < 0 or after_idx >= len(nb["pages"]):
            nb["pages"].append(pg_id)
            new_idx = len(nb["pages"]) - 1
        else:
            nb["pages"].insert(after_idx + 1, pg_id)
            new_idx = after_idx + 1
        nb["page_idx"] = new_idx
        nb["updated"] = int(time.time())
        self.save_page(nb["id"], pg_id, {"template": tpl, "strokes": []})
        return new_idx

    def delete_page(self, nb: dict, idx: int) -> int:
        if len(nb["pages"]) <= 1:
            pg_id = nb["pages"][0]
            self.save_page(nb["id"], pg_id, {"template": nb.get("template", "dot"), "strokes": []})
            return 0
        pg_id = nb["pages"].pop(idx)
        try:
            os.unlink(self.page_path(nb["id"], pg_id))
        except OSError:
            pass
        new_idx = min(idx, len(nb["pages"]) - 1)
        nb["page_idx"] = new_idx
        nb["updated"] = int(time.time())
        self.save_index()
        return new_idx
