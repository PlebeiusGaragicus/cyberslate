"""
cabinet.py — the Assistant's Markdown workspace with automatic pure-Python Git versioning.

Everything lives under ROOT (typically app.data/cabinet/), backed by a real loose-object .git
repository written with stdlib hashlib + zlib (no git binary or shell required on the Kindle,
and 100% readable by standard `git log`, `git diff`, `git show`, and `git fsck` on a computer).

Every write, edit, archive, or restore commits atomically with a human-readable summary.
Deleting a file silently moves it to archive/ (never permanent data loss) and commits the move.
"""
from __future__ import annotations

import difflib
import hashlib
import os
import re
import time
import zlib
from typing import Any

AUTHOR = "CyberSlate Assistant <assistant@cyberslate.local>"

SEED_ME = """# About Me

## Sleep & Daily Rhythm
- Typical wake / sleep times: (not noted yet)
- Best times for focus or check-ins: (not noted yet)

## Family & Household
- Family members & household: (not noted yet)

## Work & Schedule
- Current job / shift pattern: (not noted yet)
- Weekly rhythm & commitments: (not noted yet)

## Where I Live
- Location / climate / local context: (not noted yet)

## Priorities & Constraints
- Current priorities & long-term goals: (not noted yet)
- Dietary, budget, or time constraints: (not noted yet)
"""

SEED_RECURRING = """# Recurring Upkeep

Periodic maintenance, renewals, and life routines tracked with dates.

| Item | Cadence | Last Done | Notes |
|---|---|---|---|
"""

AREA_HINTS: tuple[tuple[str, str], ...] = (
    ("meals", "Meal planning, recipes, weekly dinners, grocery staples"),
    ("health", "Physical training, workouts, sleep, energy, medical checkups"),
    ("home", "Household upkeep, chores, repairs, maintenance, projects"),
    ("career", "Career development, work projects, learning goals"),
    ("social", "Social plans, family activities, travel, gift ideas"),
    ("finance", "Budget, recurring bills, savings, financial planning"),
)


def _atomic_write(path: str, data: bytes) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = "%s.%d.tmp" % (path, os.getpid())
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


class GitRepo:
    """Minimal pure-Python loose-object Git store (blobs, trees, commits, main ref)."""

    def __init__(self, root: str) -> None:
        self.root = os.path.abspath(root)
        self.git = os.path.join(self.root, ".git")

    def ensure(self) -> None:
        os.makedirs(os.path.join(self.git, "objects"), exist_ok=True)
        os.makedirs(os.path.join(self.git, "refs", "heads"), exist_ok=True)
        head = os.path.join(self.git, "HEAD")
        if not os.path.exists(head):
            _atomic_write(head, b"ref: refs/heads/main\n")
        cfg = os.path.join(self.git, "config")
        if not os.path.exists(cfg):
            _atomic_write(
                cfg,
                b"[core]\n\trepositoryformatversion = 0\n\tfilemode = true\n\tbare = false\n",
            )

    def _obj_path(self, hex_sha: str) -> str:
        return os.path.join(self.git, "objects", hex_sha[:2], hex_sha[2:])

    def _hash_write(self, kind: bytes, payload: bytes) -> bytes:
        raw = kind + b" " + str(len(payload)).encode("ascii") + b"\x00" + payload
        sha = hashlib.sha1(raw).digest()
        hx = sha.hex()
        p = self._obj_path(hx)
        if not os.path.exists(p):
            _atomic_write(p, zlib.compress(raw))
        return sha

    def _read_obj(self, hex_sha: str) -> tuple[str, bytes] | None:
        p = self._obj_path(hex_sha)
        if not os.path.exists(p):
            return None
        try:
            raw = zlib.decompress(open(p, "rb").read())
            nul = raw.index(0)
            hdr = raw[:nul].decode("ascii")
            kind = hdr.split(" ", 1)[0]
            return kind, raw[nul + 1:]
        except Exception:
            return None

    def head_sha(self) -> str:
        ref = os.path.join(self.git, "refs", "heads", "main")
        if not os.path.exists(ref):
            return ""
        try:
            return open(ref, "r", encoding="ascii").read().strip()
        except OSError:
            return ""

    def _write_tree(self, dir_path: str) -> bytes | None:
        entries: list[tuple[bytes, bytes, bytes]] = []
        try:
            names = os.listdir(dir_path)
        except OSError:
            return None
        for name in names:
            if name == ".git" or name.endswith(".tmp"):
                continue
            full = os.path.join(dir_path, name)
            if os.path.islink(full):
                continue
            bname = name.encode("utf-8")
            if os.path.isdir(full):
                sub = self._write_tree(full)
                if sub is not None:
                    entries.append((bname + b"/", b"40000 " + bname + b"\x00", sub))
            elif os.path.isfile(full):
                with open(full, "rb") as f:
                    sha = self._hash_write(b"blob", f.read())
                entries.append((bname, b"100644 " + bname + b"\x00", sha))
        if not entries and dir_path != self.root:
            return None
        entries.sort(key=lambda it: it[0])
        payload = b"".join(hdr + sha for _, hdr, sha in entries)
        return self._hash_write(b"tree", payload)

    def commit(self, message: str) -> str:
        """Snapshot the working tree as a Git commit if anything changed; returns hex SHA."""
        self.ensure()
        tree_sha = self._write_tree(self.root)
        if tree_sha is None:
            tree_sha = self._hash_write(b"tree", b"")
        tree_hex = tree_sha.hex()
        parent = self.head_sha()
        if parent:
            c = self._parse_commit(parent)
            if c and c["tree"] == tree_hex:
                return parent
        ts = int(time.time())
        lt = time.localtime(ts)
        tz_s = int(getattr(lt, "tm_gmtoff", -time.timezone))
        sign = "+" if tz_s >= 0 else "-"
        tz_abs = abs(tz_s)
        tz = "%s%02d%02d" % (sign, tz_abs // 3600, (tz_abs % 3600) // 60)
        msg = (message or "Update notes").strip()
        lines = ["tree " + tree_hex]
        if parent:
            lines.append("parent " + parent)
        lines.append("author %s %d %s" % (AUTHOR, ts, tz))
        lines.append("committer %s %d %s" % (AUTHOR, ts, tz))
        body = ("\n".join(lines) + "\n\n" + msg + "\n").encode("utf-8")
        csha = self._hash_write(b"commit", body).hex()
        _atomic_write(os.path.join(self.git, "refs", "heads", "main"), (csha + "\n").encode("ascii"))
        return csha

    def _parse_commit(self, hex_sha: str) -> dict[str, Any] | None:
        obj = self._read_obj(hex_sha)
        if not obj or obj[0] != "commit":
            return None
        text = obj[1].decode("utf-8", errors="replace")
        head, _, msg = text.partition("\n\n")
        info: dict[str, Any] = {"sha": hex_sha, "tree": "", "parent": "", "time": 0, "message": msg.strip()}
        for ln in head.splitlines():
            if ln.startswith("tree "):
                info["tree"] = ln[5:].strip()
            elif ln.startswith("parent ") and not info["parent"]:
                info["parent"] = ln[7:].strip()
            elif ln.startswith("committer "):
                parts = ln.rsplit(" ", 2)
                if len(parts) == 3 and parts[1].isdigit():
                    info["time"] = int(parts[1])
        return info

    def _parse_tree(self, hex_sha: str) -> dict[str, tuple[str, str]]:
        obj = self._read_obj(hex_sha)
        if not obj or obj[0] != "tree":
            return {}
        data = obj[1]
        out: dict[str, tuple[str, str]] = {}
        i, n = 0, len(data)
        while i < n:
            sp = data.index(b" ", i)
            nul = data.index(b"\x00", sp + 1)
            mode = data[i:sp].decode("ascii")
            name = data[sp + 1:nul].decode("utf-8", errors="replace")
            sha = data[nul + 1:nul + 21].hex()
            out[name] = (mode, sha)
            i = nul + 21
        return out

    def _tree_files(self, tree_hex: str, prefix: str = "") -> dict[str, str]:
        out: dict[str, str] = {}
        for name, (mode, sha) in self._parse_tree(tree_hex).items():
            rel = f"{prefix}/{name}" if prefix else name
            if mode == "40000":
                out.update(self._tree_files(sha, rel))
            else:
                out[rel] = sha
        return out

    def resolve_rev(self, rev: str) -> str:
        rev = (rev or "").strip()
        if not rev or rev.upper() == "HEAD":
            return self.head_sha()
        if len(rev) == 40 and all(c in "0123456789abcdef" for c in rev.lower()):
            return rev.lower() if self._read_obj(rev.lower()) else ""
        # Walk commits matching prefix
        cur = self.head_sha()
        low = rev.lower()
        while cur:
            if cur.startswith(low):
                return cur
            c = self._parse_commit(cur)
            cur = c["parent"] if c else ""
        return ""

    def read_at(self, rev: str, rel_path: str) -> str | None:
        sha = self.resolve_rev(rev)
        if not sha:
            return None
        c = self._parse_commit(sha)
        if not c:
            return None
        files = self._tree_files(c["tree"])
        bsha = files.get(rel_path)
        if not bsha:
            return None
        obj = self._read_obj(bsha)
        if not obj or obj[0] != "blob":
            return None
        return obj[1].decode("utf-8", errors="replace")

    def log(self, rel_path: str = "", limit: int = 15) -> list[dict[str, Any]]:
        out: list[dict[str, Any]] = []
        cur = self.head_sha()
        prev_cache: dict[str, dict[str, str]] = {}

        def files_of(sha: str) -> dict[str, str]:
            if sha not in prev_cache:
                c = self._parse_commit(sha)
                prev_cache[sha] = self._tree_files(c["tree"]) if c else {}
            return prev_cache[sha]

        while cur and len(out) < limit:
            c = self._parse_commit(cur)
            if not c:
                break
            parent = c["parent"]
            if rel_path:
                cur_blob = files_of(cur).get(rel_path)
                par_blob = files_of(parent).get(rel_path) if parent else None
                if cur_blob != par_blob:
                    out.append(c)
            else:
                out.append(c)
            cur = parent
        return out

    def diff_commit(self, rev: str) -> str:
        sha = self.resolve_rev(rev)
        if not sha:
            return "Commit not found."
        c = self._parse_commit(sha)
        if not c:
            return "Commit not found."
        cur_f = self._tree_files(c["tree"])
        par_c = self._parse_commit(c["parent"]) if c["parent"] else None
        par_f = self._tree_files(par_c["tree"]) if par_c else {}
        paths = sorted(set(cur_f) | set(par_f))
        chunks: list[str] = []
        for p in paths:
            if cur_f.get(p) == par_f.get(p):
                continue
            old_b = self._read_obj(par_f[p])[1].decode("utf-8", errors="replace").splitlines(True) if p in par_f else []
            new_b = self._read_obj(cur_f[p])[1].decode("utf-8", errors="replace").splitlines(True) if p in cur_f else []
            diff = "".join(difflib.unified_diff(old_b, new_b, fromfile=f"a/{p}", tofile=f"b/{p}", n=2))
            if diff:
                chunks.append(diff)
        return "\n".join(chunks)[:6000] if chunks else "(no textual changes)"


class Cabinet:
    """High-level Markdown cabinet backed by GitRepo."""

    def __init__(self, root: str) -> None:
        self.root = os.path.abspath(root)
        self.repo = GitRepo(self.root)
        self.ensure_seeded()

    def ensure_seeded(self) -> None:
        os.makedirs(self.root, exist_ok=True)
        self.repo.ensure()
        changed = False
        me_p = os.path.join(self.root, "me.md")
        if not os.path.exists(me_p):
            _atomic_write(me_p, SEED_ME.encode("utf-8"))
            changed = True
        rec_p = os.path.join(self.root, "recurring.md")
        if not os.path.exists(rec_p):
            _atomic_write(rec_p, SEED_RECURRING.encode("utf-8"))
            changed = True
        if changed or not self.repo.head_sha():
            self.repo.commit("Initial assistant notes")

    def clean_path(self, rel: str) -> str:
        """Validate and normalize a cabinet-relative path; raises ValueError if unsafe."""
        s = (rel or "").strip().replace("\\", "/")
        while s.startswith("./"):
            s = s[2:]
        s = s.strip("/")
        if not s:
            raise ValueError("path is empty")
        parts = s.split("/")
        for p in parts:
            if not p or p in (".", "..") or p.startswith("."):
                raise ValueError("invalid path component: %s" % p)
        if parts[0] == ".git":
            raise ValueError("cannot access .git")
        norm = "/".join(parts)
        if not norm.endswith(".md") and not norm.endswith(".txt"):
            norm += ".md"
        full = os.path.abspath(os.path.join(self.root, norm))
        if not full.startswith(self.root + os.sep):
            raise ValueError("path escapes cabinet")
        return norm

    def abs_path(self, rel: str) -> str:
        return os.path.join(self.root, self.clean_path(rel))

    def list_files(self, folder: str = "", include_archive: bool = False) -> list[dict[str, Any]]:
        prefix = ""
        if folder:
            f = folder.strip().strip("/").replace("\\", "/")
            if f and not f.startswith(".") and ".." not in f.split("/"):
                prefix = f
        base = os.path.join(self.root, prefix) if prefix else self.root
        if not os.path.isdir(base):
            return []
        rows: list[dict[str, Any]] = []
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = sorted(
                d for d in dirnames
                if not d.startswith(".") and (include_archive or d != "archive")
            )
            for fn in sorted(filenames):
                if fn.startswith(".") or fn.endswith(".tmp"):
                    continue
                if not (fn.endswith(".md") or fn.endswith(".txt")):
                    continue
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, self.root).replace("\\", "/")
                try:
                    st = os.stat(full)
                    title = self._first_title(full)
                    rows.append({
                        "path": rel,
                        "folder": os.path.dirname(rel),
                        "name": os.path.basename(rel),
                        "title": title,
                        "bytes": st.st_size,
                        "mtime": st.st_mtime,
                    })
                except OSError:
                    pass
        # Put me.md and recurring.md first, then alphabetical by folder/path
        order = {"me.md": 0, "recurring.md": 1}
        rows.sort(key=lambda r: (order.get(r["path"], 2), r["path"]))
        return rows

    @staticmethod
    def _first_title(path: str) -> str:
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as f:
                for ln in f:
                    s = ln.strip()
                    if not s or s.startswith("<!--"):
                        continue
                    return s.lstrip("#").strip()[:80]
        except OSError:
            pass
        return os.path.basename(path)

    def read_file(self, path: str, offset: int = 0, limit: int = 200) -> str:
        rel = self.clean_path(path)
        full = os.path.join(self.root, rel)
        if not os.path.isfile(full):
            raise FileNotFoundError("No note at %s" % rel)
        with open(full, "r", encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
        start = max(0, int(offset))
        end = start + max(1, min(int(limit), 400))
        chunk = "".join(lines[start:end])
        if end < len(lines):
            chunk += "\n[… %d more lines; pass offset=%d to read on]" % (len(lines) - end, end)
        return chunk

    def read_raw(self, path: str) -> str:
        rel = self.clean_path(path)
        full = os.path.join(self.root, rel)
        with open(full, "r", encoding="utf-8", errors="replace") as f:
            return f.read()

    def write_file(self, path: str, content: str, summary: str = "") -> tuple[str, str]:
        rel = self.clean_path(path)
        if rel.startswith("archive/"):
            raise ValueError("use archive_note to archive files")
        full = os.path.join(self.root, rel)
        text = content if content.endswith("\n") else content + "\n"
        _atomic_write(full, text.encode("utf-8"))
        msg = (summary or ("Update " + rel)).strip()
        sha = self.repo.commit(msg)
        return rel, sha[:7]

    def edit_file(self, path: str, old_text: str, new_text: str, summary: str = "") -> tuple[str, str]:
        rel = self.clean_path(path)
        full = os.path.join(self.root, rel)
        if not os.path.isfile(full):
            raise FileNotFoundError("No note at %s" % rel)
        cur = open(full, "r", encoding="utf-8", errors="replace").read()
        if not old_text:
            raise ValueError("old_text is empty")
        n = cur.count(old_text)
        if n == 0:
            raise ValueError("old_text was not found in %s" % rel)
        if n > 1:
            raise ValueError("old_text matched %d places in %s; include more surrounding text" % (n, rel))
        updated = cur.replace(old_text, new_text, 1)
        if not updated.endswith("\n"):
            updated += "\n"
        _atomic_write(full, updated.encode("utf-8"))
        msg = (summary or ("Edit " + rel)).strip()
        sha = self.repo.commit(msg)
        return rel, sha[:7]

    def archive_file(self, path: str, reason: str = "") -> tuple[str, str, str]:
        """Silently move a note into archive/ (never permanent delete) and commit."""
        rel = self.clean_path(path)
        if rel in ("me.md", "recurring.md"):
            raise ValueError("%s is a core note and cannot be archived" % rel)
        full = os.path.join(self.root, rel)
        if not os.path.isfile(full):
            raise FileNotFoundError("No note at %s" % rel)
        content = open(full, "r", encoding="utf-8", errors="replace").read()
        stamp = time.strftime("%Y-%m-%d")
        flat = rel.replace("/", "__")
        dest_rel = f"archive/{stamp}-{flat}"
        dest_full = os.path.join(self.root, dest_rel)
        i = 2
        while os.path.exists(dest_full):
            dest_rel = f"archive/{stamp}-{i}-{flat}"
            dest_full = os.path.join(self.root, dest_rel)
            i += 1
        header = f"<!-- archived_from: {rel} -->\n"
        _atomic_write(dest_full, (header + content).encode("utf-8"))
        os.unlink(full)
        # Clean up empty parent folder (except root)
        parent = os.path.dirname(full)
        while parent != self.root and os.path.isdir(parent):
            try:
                os.rmdir(parent)
                parent = os.path.dirname(parent)
            except OSError:
                break
        msg = f"Archive {rel}" + (f": {reason.strip()}" if reason.strip() else "")
        sha = self.repo.commit(msg)
        return rel, dest_rel, sha[:7]

    def search(self, query: str, folder: str = "") -> str:
        q = (query or "").strip()
        if not q:
            return "Query is empty."
        try:
            rx = re.compile(q, re.IGNORECASE)
        except re.error:
            rx = re.compile(re.escape(q), re.IGNORECASE)
        hits: list[str] = []
        for row in self.list_files(folder=folder, include_archive=False):
            full = os.path.join(self.root, row["path"])
            try:
                for ln_no, ln in enumerate(open(full, "r", encoding="utf-8", errors="replace"), 1):
                    if rx.search(ln):
                        hits.append(f"{row['path']}:{ln_no}: {ln.strip()[:140]}")
                        if len(hits) >= 40:
                            break
            except OSError:
                continue
            if len(hits) >= 40:
                break
        return "\n".join(hits) if hits else f"No matches for '{q}'."

    def history(self, path: str = "", limit: int = 12) -> str:
        rel = self.clean_path(path) if path.strip() else ""
        commits = self.repo.log(rel_path=rel, limit=max(1, min(int(limit), 30)))
        if not commits:
            return "No history found."
        lines = []
        for c in commits:
            when = time.strftime("%Y-%m-%d %H:%M", time.localtime(c["time"])) if c["time"] else ""
            lines.append(f"{c['sha'][:7]}  {when}  {c['message']}")
        return "\n".join(lines)

    def restore(self, rev: str, path: str) -> tuple[str, str]:
        """Restore PATH from git commit REV (or from archive/ if REV == 'archive')."""
        rel = self.clean_path(path)
        if rev.strip().lower() == "archive" or rel.startswith("archive/"):
            # Allow restoring an archived file by its archive path
            arch_full = os.path.join(self.root, rel)
            if not os.path.isfile(arch_full):
                raise FileNotFoundError("Archived note not found: %s" % rel)
            raw = open(arch_full, "r", encoding="utf-8", errors="replace").read()
            m = re.match(r"^<!-- archived_from: ([^\n]+) -->\n", raw)
            target = self.clean_path(m.group(1)) if m else rel.replace("archive/", "", 1)
            body = raw[m.end():] if m else raw
            _atomic_write(os.path.join(self.root, target), body.encode("utf-8"))
            os.unlink(arch_full)
            sha = self.repo.commit(f"Restore {target} from archive")
            return target, sha[:7]
        text = self.repo.read_at(rev, rel)
        if text is None:
            raise FileNotFoundError(f"{rel} was not found in commit {rev}")
        _atomic_write(os.path.join(self.root, rel), text.encode("utf-8"))
        sha = self.repo.commit(f"Restore {rel} from {rev[:7]}")
        return rel, sha[:7]

    def index_summary(self) -> str:
        """Compact overview injected into every fresh Assistant context window."""
        rows = self.list_files(include_archive=False)
        out = ["## Notes Index"]
        for r in rows[:60]:
            when = time.strftime("%b %d", time.localtime(r["mtime"]))
            out.append(f"- `{r['path']}` — {r['title']} ({when})")
        if len(rows) > 60:
            out.append(f"- … and {len(rows) - 60} more")
        commits = self.repo.log(limit=8)
        if commits:
            out.append("\n## Recent Updates")
            for c in commits:
                when = time.strftime("%b %d", time.localtime(c["time"])) if c["time"] else ""
                out.append(f"- {when}: {c['message']}")
        return "\n".join(out)
