"""
tools.py — the file tools the coding agent works with.

The six tools (`read`, `write`, `edit`, `ls`, `grep`, `find`) follow the `pi` coding-agent harness
(github.com/badlogic/pi-mono, packages/coding-agent/src/core/tools) because open models are trained on its names,
parameters, limits, and notices ("[Showing lines 1-2000 of 2400. Use offset=2001 to continue.]"); their descriptions
match pi's semantics in our own words. There is no bash tool: the agent can read and write one app's files, and
nothing else. `check` is ours (builder.py adds it).

What the agent sees is a small tree of its own (Space), not the Kindle's:

    /app/        the app being written: the only folder it can write; relative paths are in it
    /examples/   finished apps' folders, to read: the store's (CYBERSLATE_DIR/examples) and the other vibe-coded apps installed
    /sdk/        slate.py, kit.py, agentkit.py: the SDK's source
    /docs/       slate.md, kit.md, agentkit.md: the SDK's classes and calls with their docstrings, no code (made from
                 /sdk as it is now, so they are never out of date)
    /skills/     how-tos (SKILL.md each); the system prompt lists them

Every path is resolved inside its folder, with no "..", no symlink out, no dotfile and no __pycache__.
"""
import ast
import fnmatch
import json
import os
import re
from typing import Any, Callable

MAX_LINES: int = 2000          # read: lines shown at most (pi's DEFAULT_MAX_LINES)
MAX_BYTES: int = 50 * 1024     # read, ls, grep, find: bytes shown at most (pi's DEFAULT_MAX_BYTES)
GREP_LINE_MAX: int = 500       # grep: a line longer than this is cut
MAX_WRITE: int = 256 * 1024    # write: a file's longest (an app's code, never data)


class ToolError(Exception):
    """A tool refuses or fails: its message is what the model reads."""


class Mount:
    """One folder of the Space. It may be several folders on disk shown as one (/examples: the store's apps and the
    installed ones): each name at its top is the first of them that has it."""
    name: str                # its first path part: "app"
    roots: list[str]         # the folder(s) on disk
    write: bool              # the agent may write here (one folder only)
    hide: set[str]           # names at its top that aren't shown (/examples: the app being written)

    def __init__(self, name: str, real: "str | list[str]", write: bool = False, hide: "set[str] | None" = None) -> None:
        self.name, self.roots, self.write, self.hide = name, [real] if isinstance(real, str) else list(real), write, hide or set()

    def root(self, first: str = "") -> str:
        """The folder on disk that holds the top-level name FIRST (the first root that has it; else the first root)."""
        for r in self.roots:
            if first and os.path.lexists(os.path.join(r, first)): return r
        return self.roots[0]

    def tops(self) -> list[str]:
        """The names at its top, from every root (a name in two: the first root's)."""
        seen: dict[str, str] = {}
        for r in self.roots:
            try: ns = os.listdir(r)
            except OSError: continue
            for n in ns: seen.setdefault(n, r)
        return [n + "/" if os.path.isdir(os.path.join(r, n)) else n for n, r in seen.items()
                if not (n.startswith(".") or n == "__pycache__" or n in self.hide or os.path.islink(os.path.join(r, n)))]


class Space:
    """The agent's file tree: mounts by name, and files that are made when read (the docs)."""
    mounts: dict[str, Mount]
    made: dict[str, Callable[[], str]]   # "/docs/slate.md" → its text, made when asked
    changed: bool                        # something was written since the app was last checked

    def __init__(self, mounts: list[Mount], made: "dict[str, Callable[[], str]] | None" = None) -> None:
        self.mounts = {m.name: m for m in mounts}
        self.made = made or {}
        self.kept: dict[str, str] = {}
        self.changed = False

    # ---- paths ----
    def norm(self, path: str) -> list[str]:
        """PATH as parts from the tree's top: "main.py" → ["app", "main.py"] (relative: in /app)."""
        if not isinstance(path, str) or "\0" in path: raise ToolError("Not a path")
        path = path.strip() or "."
        parts: list[str] = [] if path.startswith("/") else ["app"]
        for p in path.split("/"):
            if p in ("", "."): continue
            if p == "..":
                if parts: parts.pop()
                continue
            parts.append(p)
        return parts

    def real(self, path: str, write: bool = False) -> tuple[str, str]:
        """(the file's real path, its path in the tree) for PATH; refuses what is outside the tree, hidden, or (WRITE)
        not in /app."""
        parts = self.norm(path)
        shown = "/" + "/".join(parts)
        if not parts: raise ToolError("/ is the top folder: it holds %s" % ", ".join("/" + n for n in self.tops()))
        m = self.mounts.get(parts[0])
        if not m: raise ToolError("No such path: %s (the top folders are %s)" % (shown, ", ".join("/" + n for n in self.tops())))
        if write and not m.write: raise ToolError("%s is read-only: only /app, the app you are writing, can be written" % shown)
        for p in parts[1:]:
            if p.startswith(".") or p == "__pycache__": raise ToolError("No such path: %s" % shown)
        if len(parts) > 1 and parts[1] in m.hide: raise ToolError("No such path: %s" % shown)
        base = m.root(parts[1] if len(parts) > 1 else "")
        real = os.path.join(base, *parts[1:])
        root = os.path.realpath(base)
        inside = os.path.realpath(real if os.path.lexists(real) else os.path.dirname(real))
        if (inside != root and not inside.startswith(root + os.sep)) or os.path.islink(real): raise ToolError("No such path: %s" % shown)
        return real, shown

    def tops(self) -> list[str]:
        return sorted(set(self.mounts) | {k.split("/")[1] for k in self.made})

    def names(self, parts: list[str]) -> "list[str] | None":
        """The entries of the folder PARTS (a "/" after a folder's name), sorted; None: not a folder."""
        if not parts: return [n + "/" for n in self.tops()]
        shown = "/" + "/".join(parts)
        made = sorted(k[len(shown) + 1:] for k in self.made if k.startswith(shown + "/"))
        if parts[0] not in self.mounts: return made or None
        if len(parts) == 1: return sorted(self.mounts[parts[0]].tops() + made, key=str.lower)
        real, _ = self.real(shown)
        if not os.path.isdir(real): return None
        m, out = self.mounts[parts[0]], []
        for n in os.listdir(real):
            if n.startswith(".") or n == "__pycache__" or (len(parts) == 1 and n in m.hide) or os.path.islink(os.path.join(real, n)): continue
            out.append(n + "/" if os.path.isdir(os.path.join(real, n)) else n)
        return sorted(out + made, key=str.lower)

    def walk(self, parts: list[str]) -> list[str]:
        """Every file under the folder PARTS, as tree paths, sorted (a file: itself)."""
        shown = "/" + "/".join(parts)
        if shown in self.made: return [shown]
        ns = self.names(parts)
        if ns is None:
            self.text(shown)   # (raises if it isn't a file either)
            return [shown]
        out: list[str] = []
        for n in ns:
            if n.endswith("/"): out += self.walk(parts + [n[:-1]])
            else: out.append((shown if parts else "") + "/" + n)
        return out

    def text(self, path: str) -> str:
        """The file's text (a made one: made now)."""
        shown = "/" + "/".join(self.norm(path))
        if shown in self.made:   # (made once a Space: 0.6 s for slate's on the Kindle)
            if shown not in self.kept: self.kept[shown] = self.made[shown]()
            return self.kept[shown]
        real, shown = self.real(path)
        if os.path.isdir(real): raise ToolError("%s is a folder: use ls" % shown)
        if not os.path.isfile(real): raise ToolError("No such file: %s" % shown)
        with open(real, "rb") as f: b = f.read()
        if b"\0" in b[:4096]: raise ToolError("%s isn't a text file" % shown)
        return b.decode("utf-8", "replace")

    # ---- the tools (each takes the model's input dict and returns the result's text) ----
    def read(self, inp: dict[str, Any]) -> str:
        text = self.text(str(inp.get("path", "")))
        lines = text.split("\n")
        if lines and lines[-1] == "": lines.pop()
        total = len(lines)
        off = int(inp.get("offset") or 1)
        if off < 1: off = 1
        if off > max(total, 1): raise ToolError("Offset %d is beyond end of file (%d lines total)" % (off, total))
        want = inp.get("limit")
        n = min(int(want), MAX_LINES) if want else MAX_LINES
        out, size, by_bytes = [], 0, False
        for line in lines[off - 1:off - 1 + n]:
            size += len(line.encode("utf-8")) + 1
            if size > MAX_BYTES: by_bytes = True; break
            out.append(line)
        end = off - 1 + len(out)
        s = "\n".join(out)
        if by_bytes: s += "\n\n[Showing lines %d-%d of %d (50KB limit). Use offset=%d to continue.]" % (off, end, total, end + 1)
        elif end < total and want and len(out) == int(want): s += "\n\n[%d more lines in file. Use offset=%d to continue.]" % (total - end, end + 1)
        elif end < total: s += "\n\n[Showing lines %d-%d of %d. Use offset=%d to continue.]" % (off, end, total, end + 1)
        return s

    def put(self, path: str, content: str) -> str:
        """CONTENT written as the file PATH (in /app), whole; its tree path."""
        real, shown = self.real(path, write=True)
        if len(self.norm(path)) < 2 or os.path.isdir(real): raise ToolError("%s is a folder" % shown)
        if not isinstance(content, str): raise ToolError("content must be text")
        if len(content.encode("utf-8")) > MAX_WRITE: raise ToolError("Too long: a file here is %d KB at most" % (MAX_WRITE // 1024))
        os.makedirs(os.path.dirname(real), exist_ok=True)
        with open(real + ".tmp", "w", encoding="utf-8") as f: f.write(content)
        os.replace(real + ".tmp", real)
        self.changed = True
        return shown

    def write(self, inp: dict[str, Any]) -> str:
        content = inp.get("content")
        shown = self.put(str(inp.get("path", "")), content if isinstance(content, str) else "")
        return "Successfully wrote to %s" % shown + flaw(shown, content or "")

    def edit(self, inp: dict[str, Any]) -> str:
        path = str(inp.get("path", ""))
        edits = inp.get("edits")
        if isinstance(edits, str):   # (pi takes these three shapes too)
            try: edits = json.loads(edits)
            except ValueError: edits = None
        if isinstance(edits, dict): edits = [edits]
        if not edits and "oldText" in inp: edits = [{"oldText": inp.get("oldText"), "newText": inp.get("newText", "")}]
        if not isinstance(edits, list) or not edits: raise ToolError("Edit tool input is invalid. edits must contain at least one replacement.")
        self.real(path, write=True)
        text = self.text(path)
        spans: list[tuple[int, int, str]] = []
        for k, e in enumerate(edits):
            old, new = (e or {}).get("oldText"), (e or {}).get("newText")
            if not isinstance(old, str) or not old or not isinstance(new, str): raise ToolError("edits[%d] needs oldText (not empty) and newText" % k)
            n = text.count(old)
            if n == 0: raise ToolError("Could not find edits[%d].oldText in %s. It must match the file exactly, including spaces and line breaks: read the file again." % (k, path))
            if n > 1: raise ToolError("edits[%d].oldText occurs %d times in %s. Add more of the surrounding lines so that it is unique." % (k, n, path))
            at = text.index(old)
            spans.append((at, at + len(old), new))
        spans.sort()
        for a, b in zip(spans, spans[1:]):
            if a[1] > b[0]: raise ToolError("Two edits overlap. Merge them into one edit.")
        out, at = [], 0
        for a, b, new in spans:
            out.append(text[at:a]); out.append(new); at = b
        out.append(text[at:])
        new_text = "".join(out)
        shown = self.put(path, new_text)
        return "Successfully replaced %d block(s) in %s." % (len(spans), shown) + flaw(shown, new_text)

    def ls(self, inp: dict[str, Any]) -> str:
        parts = self.norm(str(inp.get("path") or "."))
        ns = self.names(parts)
        if ns is None: raise ToolError("Not a folder: /%s" % "/".join(parts))
        limit = max(1, int(inp.get("limit") or 500))
        if not ns: return "(empty directory)"
        return capped(ns, limit, "entries")

    def find(self, inp: dict[str, Any]) -> str:
        pat = str(inp.get("pattern", ""))
        if not pat: raise ToolError("pattern is required")
        parts = self.norm(str(inp.get("path") or "."))
        base = "/" + "/".join(parts)
        limit = max(1, int(inp.get("limit") or 1000))
        out = [rel for rel in (p[len(base):].lstrip("/") if base != "/" else p[1:] for p in self.walk(parts)) if glob_match(rel, pat)]
        if not out: return "No files found matching pattern"
        return capped(out, limit, "results", ", or refine pattern")

    def grep(self, inp: dict[str, Any]) -> str:
        pat = str(inp.get("pattern", ""))
        if not pat: raise ToolError("pattern is required")
        try: rx = re.compile(re.escape(pat) if inp.get("literal") else pat, re.IGNORECASE if inp.get("ignoreCase") else 0)
        except re.error as e: raise ToolError("Not a valid pattern: %s" % e)
        parts = self.norm(str(inp.get("path") or "."))
        base = "/" + "/".join(parts)
        glob, ctx, limit = inp.get("glob"), max(0, int(inp.get("context") or 0)), max(1, int(inp.get("limit") or 100))
        out, hits, cut, size = [], 0, False, 0
        for p in self.walk(parts):
            rel = p[len(base):].lstrip("/") if base != "/" else p[1:]
            if glob and not glob_match(rel, str(glob)): continue
            try: lines = self.text(p).split("\n")
            except ToolError: continue
            shown: set[int] = set()
            for i, line in enumerate(lines):
                if not rx.search(line): continue
                hits += 1
                if hits > limit: break
                for j in range(max(0, i - ctx), min(len(lines), i + ctx + 1)):
                    if j in shown: continue
                    shown.add(j)
                    t = lines[j]
                    if len(t) > GREP_LINE_MAX: t, cut = t[:GREP_LINE_MAX] + "... [truncated]", True
                    row = "%s%s%d%s %s" % (rel or p.rsplit("/", 1)[-1], ":" if j == i else "-", j + 1, ":" if j == i else "-", t)
                    size += len(row.encode("utf-8")) + 1
                    if size <= MAX_BYTES: out.append(row)
            if hits > limit: break
        if not out: return "No matches found"
        notes = []
        if hits > limit: notes.append("%d matches limit reached. Use limit=%d for more, or refine pattern" % (limit, 2 * limit))
        if size > MAX_BYTES: notes.append("50KB limit reached")
        if cut: notes.append("Some lines truncated to 500 chars. Use read tool to see full lines")
        return "\n".join(out) + ("\n\n[%s]" % ". ".join(notes) if notes else "")


def capped(rows: list[str], limit: int, what: str, more: str = "") -> str:
    """ROWS a line each, LIMIT of them and 50 KB at most, with pi's notices."""
    out, size, notes = [], 0, []
    for r in rows[:limit]:
        size += len(r.encode("utf-8")) + 1
        if size > MAX_BYTES: notes.append("50KB limit reached"); break
        out.append(r)
    if len(rows) > limit: notes.append("%d %s limit reached. Use limit=%d for more%s" % (limit, what, 2 * limit, more))
    return "\n".join(out) + ("\n\n[%s]" % ". ".join(notes) if notes else "")


def glob_match(rel: str, pat: str) -> bool:
    """REL (a path under the searched folder) matches the glob PAT; a pattern with no "/" matches the file's name at
    any depth, as pi's."""
    pat = pat.lstrip("/")
    if "/" not in pat: return fnmatch.fnmatchcase(rel.rsplit("/", 1)[-1], pat)
    return fnmatch.fnmatchcase(rel, pat) or fnmatch.fnmatchcase(rel, pat.replace("**/", ""))


def flaw(shown: str, text: str) -> str:
    """What is plainly wrong with a file just written ("" nothing): a Python file that doesn't compile, a JSON that
    doesn't parse. Said with the write's own answer, so the model needn't ask."""
    try:
        if shown.endswith(".py"): compile(text, shown, "exec")
        elif shown.endswith(".json"): json.loads(text)
    except SyntaxError as e:
        return "\n\nBut it has a syntax error and will not run: line %s: %s\n    %s\nFix it." % (e.lineno, e.msg, (e.text or "").rstrip())
    except ValueError as e:
        return "\n\nBut it is not valid JSON: %s\nFix it." % e
    return ""


# ---- the SDK as documentation: every class and function with its docstring, no code ---------------------------------
def api_doc(path: str) -> str:
    """The Python file PATH as a reference: its module docstring, its constants, each class (its attributes with their
    comments, its methods' signatures and docstrings) and each function. Follows sibling `<stem>_*.py` re-exports and
    inlines private `_...Mixin` base classes so split SDK modules produce one complete reference. Names that begin with
    "_" are left out."""
    try:
        with open(path, encoding="utf-8") as f: src = f.read()
        tree = ast.parse(src)
    except (OSError, SyntaxError) as e:
        return "(%s can't be read: %s)" % (os.path.basename(path), e)
    lines = src.split("\n")
    name = os.path.basename(path)
    stem, ddir = os.path.splitext(name)[0], os.path.dirname(path)
    out = ["# %s" % name, "", "Made from /sdk/%s as it is now: every public class and function with its docstring. Read the source for the code itself." % name, ""]
    doc = ast.get_docstring(tree)
    if doc: out += [doc, ""]

    def seg(node: ast.AST, ls: list[str]) -> str:   # the source of a one-line statement, with its comment
        return " ".join(l.strip() for l in ls[node.lineno - 1:(node.end_lineno or node.lineno)])

    def sig(fn: "ast.FunctionDef | ast.AsyncFunctionDef", ls: list[str]) -> str:   # "def name(args) -> ret"
        last = fn.body[0].lineno - 1 if fn.body else fn.lineno
        head = " ".join(l.strip() for l in ls[fn.lineno - 1:max(fn.lineno, last)])
        m = re.match(r"(def \w+\(.*?\)(?:\s*->\s*[^:]+)?):", head)
        return m.group(1) if m else head.split(":")[0]

    def put_fn(fn: Any, ls: list[str], pad: str) -> None:
        if fn.name.startswith("_") and fn.name != "__init__": return
        d = ast.get_docstring(fn)
        if fn.name == "__init__" and not d: return
        out.append("%s%s" % (pad, sig(fn, ls)))
        if d: out.extend("%s    %s" % (pad, l) for l in d.split("\n"))

    def assign_names(node: ast.AST) -> list[str]:
        if isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
            return [node.target.id]
        if isinstance(node, ast.Assign):
            ns: list[str] = []
            for t in node.targets:
                if isinstance(t, ast.Name): ns.append(t.id)
                elif isinstance(t, (ast.Tuple, ast.List)):
                    ns.extend(e.id for e in t.elts if isinstance(e, ast.Name))
            return ns
        return []

    # Collect sibling `<stem>_*.py` ASTs referenced by top-level `from <stem>_* import ...` statements
    sib_cache: dict[str, "tuple[ast.Module, list[str]] | None"] = {}
    mixins: dict[str, tuple[ast.ClassDef, list[str]]] = {}

    def load_sib(mod: str) -> "tuple[ast.Module, list[str]] | None":
        if mod in sib_cache: return sib_cache[mod]
        sp = os.path.join(ddir, mod + ".py")
        if not os.path.isfile(sp):
            sib_cache[mod] = None
            return None
        try:
            with open(sp, encoding="utf-8") as sf: ssrc = sf.read()
            st = ast.parse(ssrc)
        except (OSError, SyntaxError):
            sib_cache[mod] = None
            return None
        sib_cache[mod] = (st, ssrc.split("\n"))
        for sn in st.body:
            if isinstance(sn, ast.ClassDef) and sn.name.startswith("_"):
                mixins[sn.name] = (sn, sib_cache[mod][1])
        return sib_cache[mod]

    def expand(body: list[ast.stmt], ls: list[str]) -> list[tuple[ast.stmt, list[str]]]:
        items: list[tuple[ast.stmt, list[str]]] = []
        seen_nodes: set[int] = set()
        for node in body:
            if isinstance(node, ast.ImportFrom) and node.module and (
                node.module.startswith(stem + "_") or (stem.endswith("kit") and node.module.startswith(stem[:-3] + "_"))
            ):
                sib = load_sib(node.module)
                if not sib: continue
                st, sls = sib
                wanted = {a.name for a in node.names}
                want_all = "*" in wanted
                for sn in st.body:
                    if id(sn) in seen_nodes: continue
                    if isinstance(sn, (ast.Assign, ast.AnnAssign)) and sn.col_offset == 0:
                        ns = [n for n in assign_names(sn) if not n.startswith("_")]
                        if ns and (want_all or any(n in wanted for n in ns)):
                            seen_nodes.add(id(sn)); items.append((sn, sls))
                    elif isinstance(sn, (ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)) and not sn.name.startswith("_"):
                        if want_all or sn.name in wanted:
                            seen_nodes.add(id(sn)); items.append((sn, sls))
            else:
                if isinstance(node, ast.ClassDef) and node.name.startswith("_"):
                    mixins[node.name] = (node, ls)
                items.append((node, ls))
        return items

    def emit_class_members(cls: ast.ClassDef, ls: list[str], seen_members: set[str]) -> None:
        for b in cls.body:
            if isinstance(b, (ast.Assign, ast.AnnAssign)):
                t = seg(b, ls)
                if not t.startswith("_"):
                    key = t.split("=")[0].split(":")[0].strip()
                    if key not in seen_members:
                        seen_members.add(key); out.append(t)
            elif isinstance(b, (ast.FunctionDef, ast.AsyncFunctionDef)):
                if b.name not in seen_members:
                    seen_members.add(b.name); put_fn(b, ls, "")
        for base in cls.bases:
            bname = ast.unparse(base)
            if bname.startswith("_") and bname in mixins:
                mcls, mls = mixins[bname]
                emit_class_members(mcls, mls, seen_members)

    consts: list[str] = []
    for node, ls in expand(tree.body, lines):
        if isinstance(node, (ast.Assign, ast.AnnAssign)) and node.col_offset == 0:
            t = seg(node, ls)
            if not t.startswith("_"): consts.append(t)
        elif isinstance(node, ast.ClassDef) and not node.name.startswith("_"):
            if consts: out += ["```python"] + consts + ["```", ""]; consts = []
            bases = ", ".join(b for b in (ast.unparse(x) for x in node.bases) if not b.startswith("_"))
            out.append("## class %s%s" % (node.name, "(%s)" % bases if bases else ""))
            d = ast.get_docstring(node)
            if d: out += ["", d]
            out += ["", "```python"]
            emit_class_members(node, ls, set())
            out += ["```", ""]
        elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) and not node.name.startswith("_"):
            if consts: out += ["```python"] + consts + ["```", ""]; consts = []
            out.append("```python")
            put_fn(node, ls, "")
            out += ["```", ""]
    if consts: out += ["```python"] + consts + ["```", ""]
    return "\n".join(out)


# ---- the tools' definitions, as the model is given them (pi's names, parameters and words) ----------------------------
def specs() -> dict[str, dict[str, Any]]:
    s, n, b = {"type": "string"}, {"type": "number"}, {"type": "boolean"}
    def d(t: dict, text: str) -> dict: return dict(t, description=text)
    def obj(props: dict, req: list[str]) -> dict: return {"type": "object", "properties": props, "required": req}
    return {
        "read": {"description": "Read the contents of a file. Output is truncated to 2000 lines or 50KB (whichever is hit first). Use offset/limit for "
                                "large files. When you need the full file, continue with offset until complete.",
                 "input_schema": obj({"path": d(s, "Path to the file to read (relative or absolute)"),
                                      "offset": d(n, "Line number to start reading from (1-indexed)"),
                                      "limit": d(n, "Maximum number of lines to read")}, ["path"])},
        "write": {"description": "Write content to a file. Creates the file if it doesn't exist, overwrites if it does. Automatically creates parent "
                                 "directories. Only files in /app can be written.",
                  "input_schema": obj({"path": d(s, "Path to the file to write (relative or absolute)"), "content": d(s, "Content to write to the file")},
                                      ["path", "content"])},
        "edit": {"description": "Edit a single file using exact text replacement. Every edits[].oldText must match a unique, non-overlapping region "
                                "of the original file. If two changes affect the same block or nearby lines, merge them into one edit instead of "
                                "emitting overlapping edits. Do not include large unchanged regions just to connect distant changes.",
                 "input_schema": obj({"path": d(s, "Path to the file to edit (relative or absolute)"),
                                      "edits": {"type": "array", "description": "One or more targeted replacements. Each edit is matched against the "
                                                "original file, not incrementally. Do not include overlapping or nested edits.",
                                                "items": obj({"oldText": d(s, "Exact text for one targeted replacement. It must be unique in the original "
                                                                              "file and must not overlap with any other edits[].oldText in the same call."),
                                                              "newText": d(s, "Replacement text for this targeted edit.")}, ["oldText", "newText"])}},
                                     ["path", "edits"])},
        "ls": {"description": "List directory contents. Returns entries sorted alphabetically, with '/' suffix for directories. Output is truncated to "
                              "500 entries or 50KB (whichever is hit first).",
               "input_schema": obj({"path": d(s, "Directory to list (default: current directory)"),
                                    "limit": d(n, "Maximum number of entries to return (default: 500)")}, [])},
        "grep": {"description": "Search file contents for a pattern. Returns matching lines with file paths and line numbers. Output is truncated to "
                                "100 matches or 50KB (whichever is hit first). Long lines are truncated to 500 chars.",
                 "input_schema": obj({"pattern": d(s, "Search pattern (regex or literal string)"),
                                      "path": d(s, "Directory or file to search (default: current directory)"),
                                      "glob": d(s, "Filter files by glob pattern, e.g. '*.py' or '**/main.py'"),
                                      "ignoreCase": d(b, "Case-insensitive search (default: false)"),
                                      "literal": d(b, "Treat pattern as literal string instead of regex (default: false)"),
                                      "context": d(n, "Number of lines to show before and after each match (default: 0)"),
                                      "limit": d(n, "Maximum number of matches to return (default: 100)")}, ["pattern"])},
        "find": {"description": "Search for files by glob pattern. Returns matching file paths relative to the search directory. Output is truncated "
                                "to 1000 results or 50KB (whichever is hit first).",
                 "input_schema": obj({"pattern": d(s, "Glob pattern to match files, e.g. '*.py', '**/*.json', or 'skills/**/SKILL.md'"),
                                      "path": d(s, "Directory to search in (default: current directory)"),
                                      "limit": d(n, "Maximum number of results (default: 1000)")}, ["pattern"])},
    }
