#!/usr/bin/env python3
"""
tests/subcommand-test.py — the work the C apps give the shell's own program, in a child (src/shell/os.h: os_sub), each
by the taps that begin it: a podcast's feed and its artwork (fetched, read, the download gone; a feed that can't be
fetched says why and leaves nothing), a paper made into a book, a book read in, and Audiobooks'
index. The network is a curl of the test's own; no address is asked. Usage:
python3 -I tests/subcommand-test.py [BUILD_DIR/cyberslate-host]
"""
import glob, os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(name, good, why=""): ok.append(bool(good)); print(("ok   " if good else "FAIL ") + name + (f"  [{why}]" if why and not good else ""))

tmp = tempfile.mkdtemp(prefix="sub-")
os.mkdir(f"{tmp}/bin")
shutil.copy(f"{ROOT}/tools/shots-seed/podcasts/710f284893df44fd.jpg", f"{tmp}/art.jpg")
open(f"{tmp}/feed.xml", "w").write("""<?xml version="1.0"?><rss version="2.0"><channel><title>A Feed of One</title>
<item><title>Only this</title><guid>one</guid><pubDate>Thu, 12 Nov 2026 10:00:00 GMT</pubDate>
<enclosure url="https://one.invalid/1.mp3" length="9" type="audio/mpeg"/></item></channel></rss>""")
open(f"{tmp}/atom.xml", "w").write("""<?xml version="1.0"?><feed xmlns="http://www.w3.org/2005/Atom"><entry>
<id>http://arxiv.org/abs/2611.00001v1</id><published>2026-11-12T01:00:00Z</published><updated>2026-11-12T01:00:00Z</updated>
<title>On Subcommands</title><summary>A paper of one page.</summary><author><name>A. Writer</name></author>
<category term="cs.AI"/></entry></feed>""")
open(f"{tmp}/paper.html", "w").write("<html><body><article><h1>On Subcommands</h1><section><h2>1 Introduction</h2>"
                                     + "<p>A child does the work, and the loop goes on.</p>" * 40 + "</section></article></body></html>")
open(f"{tmp}/bin/curl", "w").write(f"""#!/bin/sh
out= url=
while [ $# -gt 0 ]; do case $1 in -o) out=$2; shift ;; https://*) url=$1 ;; esac; shift; done
case $url in
*slowmachines*) echo half > "$out"; echo "curl: (7) no such feed"; exit 7 ;;
*art.jpg) cp {tmp}/art.jpg "$out" ;;
*arxiv.org/html/*) cp {tmp}/paper.html "${{out:-/dev/null}}"; printf 200 ;;
*export.arxiv.org*) cp {tmp}/atom.xml "${{out:-/dev/null}}" ;;
*) cp {tmp}/feed.xml "${{out:-/dev/null}}" ;;
esac
""")
os.chmod(f"{tmp}/bin/curl", 0o755)
env = {"PATH": f"{tmp}/bin:{os.environ['PATH']}", "CYBERSLATE_FAKE_IP": "192.168.1.42"}
slates = []
def slate(app, **more):
    s = Slate(app, host=host, env=dict(env, **more), daemons={})
    slates.append(s)
    return s

try:
    s = slate("podcasts")
    s.press("Shows"); s.press("Refresh")
    check("a feed is fetched and read", s.wait_log(" episodes, ", 15), s.logtext()[-600:])
    check("one that can't be fetched says why", s.wait_log("the feed failed (7): curl: (7) no such feed", 15), s.logtext()[-600:])
    big = f"{s.home}/podcasts/*.big.jpg"
    check("artwork is made at the sleep screen's size", s.wait_for(lambda: glob.glob(big), 15))
    check("nothing downloaded is left", s.wait_for(lambda: not glob.glob(f"{s.home}/podcasts/*.rss") + glob.glob(f"{s.home}/podcasts/*.dl"), 15),
          str(os.listdir(f"{s.home}/podcasts")))
    s.close()

    s = slate("papers")
    check("the papers are listed", s.wait_sees("On Subcommands", 10), str(s.seen().words()))
    s.press("On Subcommands"); s.press("Read")
    check("a paper is made into a book", s.wait_log("papers: 2611.00001 ready (0)", 15) or s.logged("ready (0)"), s.logtext()[-600:])
    check("… and opens in the Reader", s.wait_for(lambda: s.seen().screen == "reader", 6), s.seen().screen)
    s.close()

    os.mkdir(f"{tmp}/books")   # (a name a shell would take apart: it is quoted)
    shutil.copy(f"{ROOT}/tools/shots-seed/media/books/Salt.epub", f"{tmp}/books/It's $HOME Salt.epub")
    s = slate("books", CYBERSLATE_BOOKS=f"{tmp}/books")
    s.wait_sees("Salt", 8); s.press("Salt"); s.press("Read")
    check("a book is read in and opens", s.wait_for(lambda: s.seen().screen == "reader", 15), s.seen().screen + s.logtext()[-600:])
    s.close()

    s = slate("audiobooks")
    check("Audiobooks' index is made", s.wait_log("audiobooks: index: ", 15) and not s.logged("(failed)"), s.logtext()[-600:])
    s.close()
finally:
    for s in slates: s.close()
    shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
