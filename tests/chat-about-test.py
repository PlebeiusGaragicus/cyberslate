#!/usr/bin/env python3
"""
tests/chat-about-test.py — Blank Slate on a chat about a thing the user has (pyapps/blankslate, sessionkit's "open"
items, the runtime's app.about / about_tool: bookctx.c), on the Mac by taps, against tests/fake_llm.py, typed:
  a book handed over (an item in its inbox, the app opened at "open"): its title under the header with Read ›; the
    model is told it is a reading companion with the book's chapters listed, and gets the book's four tools and none
    of the web's; a tool it calls runs on the book (a child: `cyberslate book-tool`) and its result goes back;
  the chat is kept under the book's key (chats.tsv), and asked for again it comes back instead of a new one;
  an article: its whole text in the instructions, no tools;
  a recording's transcript: a time in an answer is a link, and its tap asks for the recording there;
  without the grant (books=1) nothing of the book is told.
Usage: python3 -I tests/chat-about-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, json, os, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:700]))
tmp = tempfile.mkdtemp(); sec = f"{tmp}/sec"
os.makedirs(sec + "/grants")
srv = fake_llm.start()
a, b = srv.env_lines()
open(f"{sec}/llm.env", "w").write(a); open(f"{sec}/claude.env", "w").write(b)
BOOK = [n for n in os.listdir(f"{ROOT}/tools/shots-seed/cache/books") if len(n) == 64][0]
def thing(home, name, kind, text):   # an article or a transcript in the Reader's cache, as chatdoor.c and transcript.c leave them
    d = f"{home}/cache/books/{name}"; os.makedirs(d)
    open(d + "/meta", "w").write("title=%s\nauthor=A. Writer\nlang=en\ningest=1\nchapters=0\nwords=9\nsource=https://example.invalid/x\nkind=%s\napp=podcasts\nkey=podcast:none\n" % (name, kind))
    open(d + "/paper.md", "w").write(text)
    if kind == "transcript": open(d + "/status", "w").write("done\n")
def start(item, grant=True, prep=None):
    seed = f"{tmp}/seed"; shutil.rmtree(seed, ignore_errors=True)
    shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
    shutil.rmtree(seed + "/blankslate"); os.makedirs(seed + "/blankslate/inbox")
    open(seed + "/blankslate/.pyapp", "w").close()
    if prep: prep(seed)
    json.dump(item, open(seed + "/blankslate/inbox/0000000000001-0001.json", "w"))
    if grant: open(sec + "/grants/blankslate", "w").write("books=1\n")
    elif os.path.exists(sec + "/grants/blankslate"): os.unlink(sec + "/grants/blankslate")
    return Slate("blankslate:open", host=host, seed=seed, env=dict(CYBERSLATE_SECRETS=sec, CYBERSLATE_WIFI_IF="lo0", CYBERSLATE_FAKE_IP="10.0.0.5"))
def wait_for(fn, secs=10.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.2)
    return fn()
def ask(s, text):
    s.tap(276, 962, 0.8); s.type(text); time.sleep(0.4)
    s.tap(595, 549, 0.5)   # Send, the keyboard up
def turns(s):
    try: return [(t.get("role"), t.get("text", "")) for t in json.load(open(f"{s.home}/blankslate/held.json")).get("turns", [])]
    except (OSError, ValueError): return []
def system(rq): return (rq.get("messages") or [{}])[0].get("content", "")
def names(rq): return sorted(t["function"]["name"] for t in rq.get("tools", []))
book = {"kind": "open", "key": "about:" + BOOK, "about": BOOK, "title": "The Lantern Keeper", "last": "1"}
s = None
try:
    s = start(book)
    n0 = len(srv.requests)
    ask(s, "Who keeps the light")
    check("a question about the book is answered", wait_for(lambda: ("assistant", "You said: Who keeps the light") in turns(s)), turns(s))
    rq = srv.requests[n0]["body"] if len(srv.requests) > n0 else {}
    check("the model is told of the book: a reading companion, its chapters listed, where the user is", "reading companion" in system(rq)
          and "The Lantern Keeper" in system(rq) and "## Book inventory" in system(rq) and "ch/" in system(rq), system(rq)[:500])
    check("its tools are the book's four, none of the web's", names(rq) == ["grep", "ls", "read", "search"], names(rq))
    ask(s, "use tool: ls {}")
    check("a book tool the model calls runs on the book, and its result goes back",
          wait_for(lambda: any(r == "assistant" and "The tool said:" in x and "ch/" in x for r, x in turns(s))), turns(s)[-2:])
    tsv = open(f"{s.home}/blankslate/chats.tsv").read()
    check("the chat is listed under the book's key, with the book's title", "held\t" in tsv and "about:" + BOOK in tsv and "The Lantern Keeper" in tsv, tsv)
    held = f"{s.home}/blankslate/held.json"
    kept = json.load(open(held))
    s.close(); s = None
    def again(seed):   # (the chat as it was left, in the next run's home)
        json.dump(kept, open(seed + "/blankslate/held.json", "w"))
    s = start(book, prep=again)
    check("asked for again, the book's chat comes back, not a new one", wait_for(lambda: s.logged("first frame")) and ("user", "Who keeps the light") in turns(s)
          and not glob.glob(f"{s.home}/blankslate/sessions/*.json"), turns(s)[:2])
    s.close(); s = None
    s = start(dict(book, fresh="1", last=""), prep=again)
    time.sleep(1.0)
    check("fresh: a new chat about it, the earlier one kept", len(glob.glob(f"{s.home}/blankslate/sessions/*.json")) == 1 and not turns(s), turns(s))
    s.close(); s = None

    art = {"kind": "open", "key": "about:article-1", "about": "article-1", "title": "On Moss", "fresh": "1"}
    s = start(art, prep=lambda seed: thing(seed, "article-1", "article", "# On Moss\n\nMoss has no roots, only rhizoids.\n"))
    n0 = len(srv.requests)
    ask(s, "Does moss have roots")
    wait_for(lambda: len(turns(s)) >= 2)
    rq = srv.requests[n0]["body"] if len(srv.requests) > n0 else {}
    check("an article: its whole text in the instructions, no tools", "only rhizoids" in system(rq) and "<article>" in system(rq) and not names(rq), (system(rq)[-300:], names(rq)))
    s.close(); s = None

    rec = {"kind": "open", "key": "about:rec-1", "about": "rec-1", "title": "Tide Talk", "fresh": "1"}
    s = start(rec, prep=lambda seed: thing(seed, "rec-1", "transcript", "[0:05] Welcome to the show.\n\n[1:15] The tide turns at noon.\n"))
    n0 = len(srv.requests)
    ask(s, "When does [1:15] say the tide turns")
    wait_for(lambda: len(turns(s)) >= 2)
    rq = srv.requests[n0]["body"] if len(srv.requests) > n0 else {}
    check("a recording: its transcript in the instructions", "<transcript>" in system(rq) and "tide turns at noon" in system(rq), system(rq)[-300:])
    for x in range(60, 700, 24):   # (the answer's first line holds "[1:15]": tapped along until the link is hit)
        s.tap(x, 262, 0.15)
        if s.logged("about_open: rec-1"): break
    check("a time in an answer is a link: its tap asks for the recording there", s.logged("about_open: rec-1"), turns(s))
    s.close(); s = None

    s = start(book, grant=False)
    n0 = len(srv.requests)
    ask(s, "Who keeps the light")
    wait_for(lambda: len(turns(s)) >= 2)
    rq = srv.requests[n0]["body"] if len(srv.requests) > n0 else {}
    check("without the grant nothing of the book is told, and the model is told the text is gone",
          "Book inventory" not in system(rq) and "no longer on the slate" in system(rq) and s.logged("about: refused"), system(rq)[-200:])
    check("nothing crashed", not s.logged("CRASH") and "Traceback" not in open(f"{s.home}/logs/pyapp-blankslate.txt").read())
finally:
    if s: s.close()
    srv.stop(); shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
