#!/usr/bin/env python3
"""shots-seed-gen.py — the generated part of tools/shots-seed/ (2026-11-12, docs/plan-cleanup.md step 5).

tools/shots-seed/ is what tools/shots-rossini.sh copies into the home before it draws: invented sample data, so the
lists are full. Typed by hand there (not touched here): calendar/ (Calendar's data folder: calendars.json and feeds/,
the calendars as fetched; todo.jsonl, the To-do's list), journal/journal.jsonl, quizme/decks/ (the first deck the AI made on the Kindle, 2026-11-12, as it
came). Everything else is written by this script, because it is binary (EPUBs, MP3s,
JPEGs), carries ids hashed from its content (podcasts, audiobooks, the Reader's cache), or is long JSON (the chats):

  media/books/*.epub        the Reader's library (KAPPS_BOOKS): one real little book and 21 one-page ones
  cache/books/SHA/          that book as the Reader ingests it (made by `rossini-host reader-ingest`: --host), index.tsv
  books/                    the Reader's place in it, reader.conf
  media/audiobooks/         Audiobooks' folders (AUDIOBOOKS_DIR): MP3s of two silent frames, the length in the Xing
                            header, ID3v2 tags; audiobooks/ID.state their places
  podcasts/, media/podcasts shows, episodes, notes, places, artwork; the "downloaded" episodes' files (PODCASTS_DIR)
  chats/                    the Bot: the chat open now (about the book), 13 filed away
  cache/papers/, papers/    Papers: a page of arXiv's Atom as it caches it, the reading list; three of them opened
                            (cache/books/arxiv-ID/: meta kind=paper, paper.md: the Agent's Book chat › Papers)
  tidewater/                a site app's kept articles (kit.Library: library.json, articles/): The Tidewater Review,
                            invented (the Agent's Book chat › Articles)
  storytime/                the shelf: 7 stories (their EPUBs), one being written, one waiting
  photos/                   albums and their pictures
  wnkit/                    White Noise's account and chat list as wnkit leaves them (WNKIT_RUN)
  memos/                    Voice Memo: three memos (WAV headers only, the length in them), two transcripts
  blockclock/cache/         Bitcoin (a Python app: its data folder): its last height and price, four years of daily
                            closes (a seeded walk)
  ID/.pyapp                 the mark of a Python app's data folder (pyapp.c's pa_data_ok): journal, photos, quizme,
                            calendar, blockclock
  config/                   bitchat.conf, llm.env (an endpoint that isn't one: the Bot's screens as when set up)
  MTIMES                    the files whose time is not MTIME ("YYYYMMDDhhmm path" lines, Pacific time: shots-rossini.sh
                            touches them so): the library's books (it sorts by them), the Reader's place

Nothing here is real: the people, shows, books, papers and addresses are made up (hosts end in .invalid).
A path in a text file that must be absolute says @HOME@: shots-rossini.sh puts the home's path there.
MTIME below is the time shots-rossini.sh gives every file not in MTIMES (the Reader's index goes by sizes and times):
keep the two the same.

  .build/venv/bin/python3 tools/shots-seed-gen.py [--host BUILD_DIR/rossini-host]     (Pillow: for the JPEGs)

The output is the same bytes on every run (fixed zip dates, a seeded random); --host only for cache/books/SHA/, which is
left as it is without it.
"""
import hashlib, io, json, os, random, shutil, struct, subprocess, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SEED = os.path.join(ROOT, 'tools', 'shots-seed')
NOW = 1794508200      # shots-rossini.sh's SHOT_NOW: 2026-11-12 10:30 Pacific
MTIME = 1794502800    # … and the time it gives every file: 2026-11-12 09:00 Pacific (touch -t 202611120900)
DAY = 86400
rnd = random.Random(20261112)


def put(rel, data):
    p = os.path.join(SEED, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data if isinstance(data, bytes) else data.encode())


mtimes = []   # (epoch, path): MTIMES


def at(rel, t):
    mtimes.append((t, rel))
    return t


def stamp(t):   # touch -t's, in Pacific time (shots-rossini.sh's TZ)
    from datetime import datetime
    from zoneinfo import ZoneInfo
    return datetime.fromtimestamp(t, ZoneInfo('America/Los_Angeles')).strftime('%Y%m%d%H%M')


def clear(*rels):
    for r in rels:
        shutil.rmtree(os.path.join(SEED, r), ignore_errors=True)


def tsv(rows):
    return ''.join('\t'.join(str(c) for c in r) + '\n' for r in rows)


# ---- pictures (grey JPEGs, small: the screens scale them to fit) ---------------------------------------------------
def jpeg(w, h, kind, label='', q=45):
    from PIL import Image, ImageDraw
    r = random.Random(f'{kind}/{label}/{w}x{h}')
    im = Image.new('L', (w, h), 255)
    d = ImageDraw.Draw(im)
    top, bot = r.randrange(120, 250), r.randrange(30, 140)
    for y in range(h):
        d.line([(0, y), (w, y)], fill=top + (bot - top) * y // max(1, h - 1))
    if kind == 'hills':
        for k in range(3):
            base = h * (0.45 + 0.18 * k)
            pts = [(0, h)] + [(x, base + r.uniform(-h * 0.08, h * 0.08)) for x in range(0, w + 16, 16)] + [(w, h)]
            d.polygon(pts, fill=200 - 70 * k)
        d.ellipse([w * 0.68, h * 0.1, w * 0.68 + h * 0.2, h * 0.3], fill=250)
    elif kind == 'rings':
        cx, cy = w * r.uniform(0.3, 0.7), h * r.uniform(0.3, 0.7)
        for k in range(6, 0, -1):
            rad = k * min(w, h) / 9
            d.ellipse([cx - rad, cy - rad, cx + rad, cy + rad], fill=40 if k % 2 else 230)
    elif kind == 'blocks':
        for k in range(7):
            x, y = r.randrange(w), r.randrange(h)
            d.rectangle([x, y, x + r.randrange(w // 6, w // 2), y + r.randrange(h // 6, h // 2)], fill=r.randrange(20, 240))
    elif kind == 'tower':   # a lighthouse
        d.polygon([(w * 0.42, h * 0.9), (w * 0.47, h * 0.3), (w * 0.57, h * 0.3), (w * 0.62, h * 0.9)], fill=245)
        d.rectangle([w * 0.44, h * 0.22, w * 0.6, h * 0.3], fill=20)
        d.polygon([(w * 0.52, h * 0.26), (w, h * 0.12), (w, h * 0.34)], fill=255)
        d.rectangle([0, h * 0.9, w, h], fill=30)
    elif kind == 'cover':   # a printed jacket: a frame, bars where the lettering goes
        d.rectangle([0, 0, w - 1, h - 1], fill=r.choice([35, 70, 215, 235]))
        ink = 240 if im.getpixel((2, 2)) < 128 else 25
        d.rectangle([w * 0.08, h * 0.06, w * 0.92, h * 0.94], outline=ink, width=max(1, w // 60))
        for k in range(r.randrange(2, 4)):
            d.rectangle([w * 0.18, h * (0.16 + 0.1 * k), w * r.uniform(0.6, 0.82), h * (0.16 + 0.1 * k) + h * 0.045], fill=ink)
        d.ellipse([w * 0.34, h * 0.56, w * 0.66, h * 0.56 + w * 0.32], outline=ink, width=max(2, w // 40))
    b = io.BytesIO()
    im.save(b, 'JPEG', quality=q, optimize=True)
    return b.getvalue()


# ---- EPUBs ----------------------------------------------------------------------------------------------------------
def esc(s):
    return s.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def xhtml(title, body):
    return ('<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title></head>'
            '<body>\n%s\n</body></html>\n' % (esc(title), body))


def epub(title, author, docs, nav=None, pics=(), cover=None, ident=None):
    """docs: [(file, title, body)]; nav: [(level, href, title)] (default: one entry a doc); pics: [(file, bytes)]"""
    ident = ident or 'urn:seed:' + hashlib.sha1(title.encode()).hexdigest()[:16]
    nav = nav or [(0, f, t) for f, t, _ in docs]
    man = ''.join('<item id="d%d" href="%s" media-type="application/xhtml+xml"/>' % (i, f) for i, (f, _, _) in enumerate(docs))
    man += ''.join('<item id="p%d" href="%s" media-type="image/jpeg"%s/>' % (i, f, ' properties="cover-image"' if f == cover else '')
                   for i, (f, _) in enumerate(pics))
    spine = ''.join('<itemref idref="d%d"/>' % i for i in range(len(docs)))
    opf = ('<?xml version="1.0" encoding="utf-8"?>\n<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">'
           '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">%s</dc:identifier><dc:title>%s</dc:title>'
           '<dc:creator>%s</dc:creator><dc:language>en</dc:language>%s</metadata>\n<manifest><item id="nav" href="nav.xhtml" '
           'media-type="application/xhtml+xml" properties="nav"/>%s</manifest>\n<spine>%s</spine></package>\n'
           % (ident, esc(title), esc(author), '<meta name="cover" content="p0"/>' if cover else '', man, spine))
    out, depth = [], -1
    for level, href, t in nav:   # nested <ol>s
        while depth < level:
            out.append('<ol>')
            depth += 1
            if depth < level:
                out.append('<li><span>-</span>')
        while depth > level:
            out.append('</li></ol>')
            depth -= 1
        if out[-1] != '<ol>':
            out.append('</li>')
        out.append('<li><a href="%s">%s</a>' % (href, esc(t)))
    while depth >= 0:
        out.append('</li></ol>')
        depth -= 1
    navx = xhtml(title, '<nav xmlns:epub="http://www.idpf.org/2007/ops" epub:type="toc"><h1>Contents</h1>%s</nav>' % ''.join(out))
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w') as z:
        def add(name, data, comp=zipfile.ZIP_DEFLATED):
            zi = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            zi.compress_type, zi.external_attr = comp, 0o644 << 16
            z.writestr(zi, data)
        add('mimetype', 'application/epub+zip', zipfile.ZIP_STORED)
        add('META-INF/container.xml', '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
            '<rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        add('content.opf', opf)
        add('nav.xhtml', navx)
        for f, t, body in docs:
            add(f, xhtml(t, body))
        for f, data in pics:
            add(f, data, zipfile.ZIP_STORED)
    return b.getvalue()


# the Reader's book: prose from a few hand-written paragraphs and a sentence mill (nothing copied from anywhere)
WHO = ['Ines', 'the harbour master', 'old Bertram', 'the ferryman', 'Tomas', 'the cartographer', 'Widow Aske', 'the boy from the cannery']
PLACE = ['the lamp room', 'the lower gallery', 'the oil store', 'pier four', 'the salt marsh', 'the chart house', 'Cape Marrow',
         'the breakwater', 'the cannery steps', 'the long stair']
THING = ['the brass lens', 'a coil of tarred rope', 'the tide tables', 'the logbook', 'a lantern with a cracked pane', 'the signal flags',
         'a tin of sardines', 'the wrong key', 'a letter with no stamp', 'the spare wick']
VERB = ['carried', 'counted', 'mended', 'hid', 'weighed', 'polished', 'forgot', 'returned', 'measured', 'borrowed']
SKY = ['The fog came in at four', 'By noon the wind had turned', 'Rain walked across the bay', 'The tide went out further than anyone remembered',
       'Gulls argued on the rail', 'The glass fell all afternoon', 'A grey swell leaned on the rocks', 'Frost held until ten']
TAIL = ['and nobody thought to ask why.', 'which was not like her at all.', 'as the log would later show.', 'though the light never faltered.',
        'and the kettle sang through all of it.', 'before the ferry had even left.', 'and that was the end of the matter, for a day.',
        'while the lens turned and turned.']


def sentence(r):
    k = r.randrange(5)
    if k == 0:
        return '%s, %s' % (r.choice(SKY), r.choice(TAIL))
    if k == 1:
        return '%s %s %s to %s %s' % (r.choice(WHO), r.choice(VERB), r.choice(THING), r.choice(PLACE), r.choice(TAIL))
    if k == 2:
        return 'In %s there was %s, and beside it %s.' % (r.choice(PLACE), r.choice(THING), r.choice(THING))
    if k == 3:
        return '“You %s it yourself,” said %s, “so do not look at me.”' % (r.choice(VERB), r.choice(WHO))
    return 'It took %s the better part of an hour to reach %s; %s had %s %s by then.' % (
        r.choice(WHO), r.choice(PLACE), r.choice(WHO), r.choice(VERB), r.choice(THING))


def cap(s):
    return s[0].upper() + s[1:]


def para(r, n):
    return '<p>%s</p>' % esc(' '.join(cap(sentence(r).strip()) for _ in range(n)))


CH1 = [
    ('p', 'The lamp at Cape Marrow had been lit every night for one hundred and eleven years, and Ines Varga did not intend to be the keeper who '
          'broke the run. She said so to the gulls, who were the only ones listening, and went down the long stair for the oil.'),
    ('p', 'There were two hundred and six steps. She knew because her grandmother had made her count them, once up and once down, on the day '
          'the key was handed over. <em>A keeper who does not know her own stair</em>, the old woman had said, <em>will one day meet a step '
          'that is not there.</em>'),
    ('h2', 'The harbour master calls'),
    ('p', 'He came on the morning ferry with a folder under his arm and salt on his boots. The harbour board, he explained, had been looking at '
          'the figures. Oil was dear. Ships had instruments now. A light that turned all night for the benefit of four fishing boats and a '
          'ferry was, he was sorry to say, a sentiment.'),
    ('quote', '“It is not a sentiment,” said Ines. “It is a promise. Those are different things, and the second one costs more.”'),
    ('p', 'He left the folder on the table, which she took for rudeness and he took for procedure. Inside were three pages of sums and a '
          'fourth page that was not a sum at all: a chart of the bay, drawn in a hand she almost knew, with a small cross where no rock had '
          'ever been.'),
    ('h2', 'What the chart showed'),
    ('p', 'She carried it up to the lamp room, because that was where the light was best, and laid it against the old survey. The coast '
          'agreed. The soundings agreed. Only the cross was new, a mile and a quarter off the breakwater, in water the tide tables called '
          '<strong>eleven fathoms and clean</strong>.'),
    ('p', 'Ines did what her grandmother would have done. She wrote the date in the log, wrote <em>chart received, one cross, unexplained</em> '
          'beneath it, and put the kettle on. Whatever was out there had waited this long. It could wait for tea.'),
]
PARTS = [
    ('Part One: The Light', ['A Promise, Not a Sentiment', 'Two Hundred and Six Steps', 'The Cross on the Chart', 'Old Bertram Remembers',
                             'Eleven Fathoms and Clean', 'What the Ferryman Would Not Say']),
    ('Part Two: The Fog', ['The Glass Falls', 'A Letter With No Stamp', 'The Cartographer of Pier Four', 'Low Water',
                           'The Wrong Key', 'A Light Where No Light Should Be']),
    ('Part Three: The Promise', ['The Night the Lamp Went Out', 'Counting Down the Stair', 'The Harbour Board Sits',
                                 'What Lay a Mile and a Quarter Off', 'One Hundred and Twelve Years', 'The Keeper of the Long Stair, Who Never Once Looked Away From the Water']),
]
BOOK_TITLE, BOOK_AUTHOR = 'The Lantern Keeper', 'Marit Oldenshaw'


def lantern_keeper():
    r = random.Random(1911)
    docs, nav, n = [], [], 0
    docs.append(('title.xhtml', BOOK_TITLE, '<h1>%s</h1><p>%s</p><p><img src="cover.jpg" alt="cover"/></p>' % (BOOK_TITLE, BOOK_AUTHOR)))
    for pi, (part, chs) in enumerate(PARTS):
        f = 'part%d.xhtml' % (pi + 1)
        docs.append((f, part, '<h1>%s</h1>' % esc(part)))
        nav.append((0, f, part))
        for t in chs:
            n += 1
            f = 'ch%02d.xhtml' % n
            body = ['<h1>%s</h1>' % esc(t)]
            if n == 1:
                sec = 0
                for kind, s in CH1:
                    if kind == 'h2':
                        sec += 1
                        body.append('<h2 id="s%d">%s</h2>' % (sec, s))
                    elif kind == 'quote':
                        body.append('<blockquote><p>%s</p></blockquote>' % s)
                    else:
                        body.append('<p>%s</p>' % s)
                body += [para(r, 5) for _ in range(5)]
            else:
                if n == 2:
                    body.append('<p><img src="stair.jpg" alt="The long stair"/></p>')
                body += [para(r, r.randrange(3, 6)) for _ in range(r.randrange(3, 6))]
            docs.append((f, t, '\n'.join(body)))
            nav.append((1, f, t))
            if n == 1:
                nav += [(2, f + '#s1', 'The harbour master calls'), (2, f + '#s2', 'What the chart showed')]
    return epub(BOOK_TITLE, BOOK_AUTHOR, docs, nav, pics=[('cover.jpg', jpeg(150, 220, 'tower', 'lantern')), ('stair.jpg', jpeg(200, 130, 'rings', 'stair'))],
                cover='cover.jpg', ident='urn:seed:the-lantern-keeper')


SHELF = [   # the Reader's other books: (file name = the title the library shows, author)
    ('A Field Guide to Imaginary Mosses', 'Perpetua Lindqvist'), ('Salt', 'Jonas Abernathy-Okafor'),
    ('The Cartographer of Pier Four and Other Stories of the Northern Harbours', 'Marit Oldenshaw'),
    ('Tide Tables for the Year of the Comet', 'The Marrow Harbour Board'), ('Kettle Logic', 'Bram Tolliver'),
    ('How to Mend Almost Anything', 'Odile Ferrant'), ('Nine Ways to Cross a River', 'Hesper Quill'),
    ('The Slow Machines', 'Ansel Brightwater'), ('Letters From a Greenhouse', 'Wilhelmina Sorrel'),
    ('An Atlas of Small Islands That Do Not Exist', 'Corvin Ashdown'), ('Bread, Mostly', 'Tamsin Rook'),
    ('The Night Train to Verity', 'Leopold Marsh'), ('Glaze', 'Ottoline Grey'), ('The Unimpressed Swan', 'Fenwick Dale'),
    ('Notes Toward a History of Fog', 'Isolde Penhallow'), ('Spare Socks: A Memoir', 'Rufus Calloway'),
    ('The Second Verse', 'Dorothea Lark'), ('Quinces', 'Anselm Pike'), ('The Clockmaker’s Apprentice', 'Sunniva Holt'),
    ('Rain Barrel Economics', 'Petra Vance'), ('Zero Fathoms', 'Caspian Wray'),
]


def small_epub(title, author, text=None):
    r = random.Random(title)
    body = '<h1>%s</h1><p>%s</p>%s' % (esc(title), esc(author), text or ''.join(para(r, 3) for _ in range(2)))
    return epub(title, author, [('c.xhtml', title, body)])


def books(host):
    clear('media/books', 'books')
    lk = lantern_keeper()
    sha = hashlib.sha256(lk).hexdigest()
    path = 'media/books/%s.epub' % BOOK_TITLE
    put(path, lk)
    lk_time = at(path, MTIME - 20 * DAY)
    for i, (t, a) in enumerate(SHELF):   # (put on the Kindle a day apart: the library's Recent order is theirs)
        put('media/books/%s.epub' % t, small_epub(t, a))
        at('media/books/%s.epub' % t, MTIME - (i + 1) * DAY - i * 660)
    cache = os.path.join(SEED, 'cache', 'books')
    if host:   # the Reader's own ingest, kept
        shutil.rmtree(cache, ignore_errors=True)
        os.makedirs(cache)
        subprocess.run([host, 'reader-ingest', os.path.join(SEED, path), cache], check=True, stdout=subprocess.DEVNULL,
                       env=dict(os.environ, KAPPS_HOME=SEED, KAPPS_DIR=SEED))
        for name in ('meta', 'ingest.log'):   # (they name the file by its path here)
            f = os.path.join(cache, sha, name)
            s = open(f).read().replace(SEED, '@HOME@')
            open(f, 'w').write(s)
    elif not os.path.exists(os.path.join(cache, sha, 'meta')):
        print('cache/books/%s is missing: run again with --host BUILD_DIR/rossini-host' % sha, file=sys.stderr)
    # the Reader's index of ingested files (size, mtime, sha, path), its place in the book (chapter 4's first page:
    # CHAPTER PAGE PT FIRST_BLOCK LAST_BLOCK PERCENT + Listen's place) and its settings as it saves them
    put('cache/books/index.tsv', '%d\t%d\t%s\t@HOME@/%s\n' % (len(lk), lk_time, sha, path))
    at('books/%s.state' % sha, NOW - 5400 + 1800)   # (read half an hour after MTIME: the last opened, so the first)
    put('books/%s.state' % sha, '2\t1\t10.50\t-1\t-1\t4\t-1\t-1\t-1\n')
    put('books/%s.marks' % sha, '2\t7\t0\t%d\tThe coast agreed. The soundings agreed.\n4\t1\t0\t%d\tA grey swell leaned on the rocks\n' % (NOW - 2 * DAY, NOW - 3600))
    return sha


# ---- MP3s: an ID3v2.3 tag, a Xing frame that says how many frames, one silent frame ----------------------------------
def id3(frames, raw=()):
    body = b''
    for fid, text in frames:
        data = b'\x00' + text.encode('latin-1')
        body += fid.encode() + struct.pack('>I', len(data)) + b'\x00\x00' + data
    for fid, data in raw:
        body += fid.encode() + struct.pack('>I', len(data)) + b'\x00\x00' + data
    n = len(body)
    return b'ID3\x03\x00\x00' + bytes([(n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127]) + body


def chap(i, start_ms, end_ms, title):   # an ID3v2 CHAP frame's body: its id, the times, no byte offsets, its TIT2
    t = b'\x00' + title.encode('latin-1')
    return (b'ch%d\x00' % i + struct.pack('>IIII', int(start_ms), int(end_ms), 0xFFFFFFFF, 0xFFFFFFFF) +
            b'TIT2' + struct.pack('>I', len(t)) + b'\x00\x00' + t)


def mp3(minutes, chapters=(), **tags):
    head = b'\xff\xfb\x10\xc4'   # MPEG-1 layer III, 32 kbit/s, 44.1 kHz, mono: 104 bytes and 1152 samples a frame
    nframes = int(minutes * 60 * 44100 / 1152)
    xing = head + bytes(17) + b'Xing' + struct.pack('>II', 1, nframes)
    xing += bytes(104 - len(xing))
    names = {'album': 'TALB', 'artist': 'TPE1', 'title': 'TIT2', 'track': 'TRCK'}
    return id3([(names[k], str(v)) for k, v in tags.items()], [('CHAP', c) for c in chapters]) + xing + head + bytes(100)


def fnv(data, h=14695981039346656037):
    for c in data:
        h = ((h ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


AUDIOBOOKS = [   # (folder, album tag, author tag, [(file stem, title tag, minutes)], cover, place: (file, ms, days ago, finished))
    ('The Lantern Keeper', 'The Lantern Keeper', 'Marit Oldenshaw',
     [('%02d %s' % (i + 1, t), t, 18 + (i * 7) % 23) for i, t in enumerate(c for _, cs in PARTS for c in cs)], 'tower', (4, 412000, 0.05, 0)),
    ('Marrow Harbour Board/Tide Tables for the Year of the Comet', None, None,
     [('Track %02d' % (i + 1), None, 31) for i in range(4)], None, (1, 95000, 1, 0)),
    ('02 Kettle Logic', 'Kettle Logic', 'Bram Tolliver', [('Kettle Logic - Part %d' % (i + 1), 'Part %d' % (i + 1), 47 + i) for i in range(3)], 'cover', (2, 2790000, 3, 1)),
    ('Nine Ways to Cross a River', 'Nine Ways to Cross a River', 'Hesper Quill',
     [('%d - %s' % (i + 1, t), t, 22) for i, t in enumerate(['The Ford', 'The Ferry', 'The Bridge of Boats', 'Ice', 'A Rope', 'Stilts', 'The Tunnel', 'Wings', 'Patience'])],
     None, (0, 660000, 6, 0)),
    ('An Atlas of Small Islands That Do Not Exist', 'An Atlas of Small Islands That Do Not Exist', 'Corvin Ashdown',
     [('Disc 1/%02d' % (i + 1), 'Island %d' % (i + 1), 12) for i in range(3)] + [('Disc 2/%02d' % (i + 1), 'Island %d' % (i + 4), 12) for i in range(2)], 'hills', None),
    ('Bread, Mostly', 'Bread, Mostly', 'Tamsin Rook', [('Bread, Mostly', 'Bread, Mostly', 204)], None, None),
    ('Notes Toward a History of Fog', 'Notes Toward a History of Fog', 'Isolde Penhallow', [('fog %d' % (i + 1), None, 55) for i in range(2)], None, (0, 30000, 12, 0)),
    ('The Second Verse.mp3', 'The Second Verse', 'Dorothea Lark', None, None, None),   # a loose file: a book of one
]


def audiobooks():
    clear('media/audiobooks', 'audiobooks')
    for folder, album, author, files, cover, place in AUDIOBOOKS:
        if files is None:
            put('media/audiobooks/' + folder, mp3(38, album=album, artist=author, title=album))
            continue
        made = []
        for i, (stem, title, minutes) in enumerate(files):
            tags = {k: v for k, v in (('album', album), ('artist', author), ('title', title), ('track', i + 1)) if v}
            data = mp3(minutes, **tags)
            put('media/audiobooks/%s/%s.mp3' % (folder, stem), data)
            made.append((os.path.basename(stem) + '.mp3', len(data)))
        if cover:
            put('media/audiobooks/%s/cover.jpg' % folder, jpeg(160, 160, cover, folder))
        if place:   # abook.c's id: its files' names and sizes, FNV-1a, in the order it plays them
            h = 14695981039346656037
            for name, size in made:
                h = fnv(struct.pack('<q', size), fnv(name.encode(), h))
            f, ms, days, fin = place
            put('audiobooks/%016x.state' % h, '%d %d %d %d\n' % (f, ms, NOW - int(days * DAY), fin))


# ---- Podcasts ----------------------------------------------------------------------------------------------------------
def pod_id(s):
    return '%016x' % fnv(s.encode(), 1469598103934665603)   # (pod.c's own starting value)


SHOWS = [   # (title, author, feed, artwork kind, [episode titles, newest first])
    ('The Tidewater Hour', 'Marrow Community Radio', 'https://feeds.radio-marrow.invalid/tidewater.xml', 'hills',
     ['What the Storm Left on Pier Four', 'A Short History of the Foghorn', 'The Woman Who Counts Herons, and Why She Has Not Stopped in Thirty-One Years',
      'Eels', 'Low Water at the Cannery', 'How to Read a Tide Table', 'The Ferryman Retires (Again)', 'Salt Marsh at Night', 'Listeners’ Letters: November',
      'The Bell Buoy', 'Kelp, a Defence', 'The Lamp Room', 'Who Named the Rocks?', 'Smoke on the Water (Herring)', 'Episode 100: The Long Stair']),
    ('Slow Machines', 'Ansel Brightwater & Odile Ferrant', 'https://slowmachines.invalid/feed', 'blocks',
     ['The Typewriter That Would Not Die', 'In Praise of the Hand Crank', 'A Loom, a Lathe and a Bicycle', 'Clocks, Part Two', 'Clocks, Part One',
      'The Mechanical Tide Predictor', 'Listener Repairs', 'Why Hinges Squeak']),
    ('Mosses & Lichens Weekly', 'Perpetua Lindqvist', 'https://mosses.invalid/weekly/rss', 'rings',
     ['The North Wall', 'Is It Moss?', 'A Walk With a Hand Lens', 'Lichens of the Churchyard', 'What Grows on Roofs', 'Peat']),
    ('Bread, Mostly', 'Tamsin Rook', 'https://bread-mostly.invalid/podcast.xml', None,
     ['Caraway', 'The Starter Is Fine, Stop Worrying', 'Ovens I Have Known', 'Rye', 'A Loaf for the Reading Group']),
    ('Notes From the Kiln', 'The Old Mill Pottery', 'https://oldmill.invalid/kiln/feed.xml', 'cover',
     ['Glazing Week', 'The Jug With No Handle', 'Deep Blue', 'Bisque']),
    ('Ferry Tales', 'Hesper Quill', 'https://ferrytales.invalid/rss', None,
     ['The 9:10 From Pier Four', 'Crossings', 'A Dog Called Bosun']),
    ('A History of Small Things', 'Corvin Ashdown', 'https://smallthings.invalid/feed.rss', 'tower',
     ['The Paperclip', 'Buttons', 'The Teaspoon', 'String']),
]
NOTES = ('After the storm of the ninth, the harbour crew spent three days clearing pier four. We walked it with them.\x1e'
         'In this episode: a net float from a boat nobody recognises; the cannery’s lost sign, found a mile up the marsh; and why the bell buoy '
         'now rings a semitone flat.\x1e'
         'Chapters\x1e00:00 The morning after\x1e04:10 What the tide brought\x1e12:45 The sign\x1e21:30 The bell buoy\x1e33:05 Letters\x1e'
         'Thanks to the harbour crew, to Widow Aske for the tea, and to everyone who wrote in about the foghorn episode. '
         'The heron count this week stands at fourteen.\x1e'
         'Music: “Low Water” and “Two Hundred and Six Steps”, played on the community hall piano, which was tuned for the occasion.\x1e'
         'Write to us: the tidewater hour, care of the radio hut at the end of the breakwater. Letters are read on the last Thursday of the month, '
         'and the best one wins a jar of the cheese woman’s quince paste.\x1e'
         'Next week: a short history of the foghorn, a longer history of the people who complained about it, and the night it sounded for nine hours '
         'because nobody could find the key to the hut.\x1e'
         'The Tidewater Hour is made by volunteers at Marrow Community Radio. If you would like to help, come to the hut on a Tuesday; '
         'bring biscuits. Transcripts are pinned to the board outside the chandlery, weather permitting.')


CHAPTERS = ['The morning after', 'What the tide brought', 'A net float nobody knows', 'The cannery sign', 'Up the marsh', 'Tea with Widow Aske',
            'The bell buoy', 'A semitone flat', 'The heron count', 'Letters', 'Next week', 'Credits']


def podcasts():
    clear('podcasts', 'media/podcasts')
    shows, state = [], []
    for si, (title, author, feed, art, eps) in enumerate(SHOWS):
        sid = pod_id(feed)
        arturl = 'https://%s/art.jpg' % feed.split('/')[2] if art else ''
        rows, notes = [], []
        for k, et in enumerate(eps):
            guid = '%s#%d' % (feed, len(eps) - k)
            eid = pod_id(guid)
            pub = NOW - 3600 * 3 - (k * 7 + si) * DAY - si * 5000
            ms = (18 + (k * 13 + si * 7) % 70) * 60000 + 30000
            size = int(ms / 1000 * 16000)
            url = 'https://%s/media/%d.%s' % (feed.split('/')[2], len(eps) - k, 'm4a' if si == 2 else 'mp3')
            rows.append((eid, pub, ms, size, url, et))
            notes.append((eid, NOTES if (si, k) == (0, 0) else 'Notes for “%s”.\x1e%s' % (et, sentence(rnd))))
        put('podcasts/%s.eps' % sid, tsv(rows))
        put('podcasts/%s.notes' % sid, tsv(notes))
        put('podcasts/%s.info' % sid, tsv([(title, author, arturl)]))
        if art:
            put('podcasts/%s.jpg' % sid, jpeg(144, 144, art, title))
        shows.append((sid, NOW - (40 + si * 30) * DAY, NOW - 900 - si * 60, rows[0][1], feed, arturl, title, author))
        # Episodes: the newest one or two of each show (downloaded, but two), a place in some, one played
        for k in range(2 if si < 4 else 1):
            eid, _, ms, size, url, _ = rows[k]
            at = {(0, 0): 754000, (1, 1): 1980000}.get((si, k), 0)
            when = {(0, 0): NOW - 1800, (1, 1): NOW - DAY}.get((si, k), 0)
            state.append((sid, eid, 0, at, when, NOW - 3600 * (si * 2 + k + 1)))
            ext = 'm4a' if url.endswith('m4a') else 'mp3'
            if (si, k) == (0, 1):
                put('media/podcasts/%s/%s.%s.part' % (sid, eid, ext), bytes(4096))   # (half here)
            elif (si, k) != (3, 1) and si != 5:
                chs = [chap(i, ms * i / len(CHAPTERS), ms * (i + 1) / len(CHAPTERS), c) for i, c in enumerate(CHAPTERS)] if (si, k) == (0, 0) else ()
                put('media/podcasts/%s/%s.%s' % (sid, eid, ext), mp3(ms / 60000, chs, title=rows[k][5]))
        for k in (2, 3):
            if k < len(rows) - 1:
                state.append((sid, rows[k][0], 1, 0, NOW - (k + si) * DAY, 0))   # (played)
    put('podcasts/shows.tsv', tsv(shows))
    # bookmarks (the player's files; Podcasts' Bookmarks tab lists them all): one with a note on an episode that is here,
    # one whose episode was played and deleted (its clip is what's left), one from before a line had more than its place
    put('podcasts/a077cf9a85bb64cc.marks', '0\t1421000\t%d\tThe bit about the gulls reading the tide. Find the book she mentions.'
        '\tMosses & Lichens Weekly \u2014 Is It Moss?\t\n' % (NOW - DAY))
    put('podcasts/a077d09a85bb667f.marks', '0\t600000\t%d\t\tMosses & Lichens Weekly \u2014 A Walk With a Hand Lens\ta077d09a85bb667f-600000.wav\n' % (NOW - 9 * DAY))
    n = 11025   # (half a second of silence, 22.05 kHz mono: `rossini-play clip`'s shape)
    put('podcasts/clips/a077d09a85bb667f-600000.wav', b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' +
        struct.pack('<IHHIIHH', 16, 1, 1, 22050, 44100, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))
    put('podcasts/0c6634e745c4dfb8.marks', '0\t95000\t%d\n' % (NOW - 3 * DAY))
    put('podcasts/state.tsv', tsv(state))
    put('podcasts/saved.txt', '5460000\n')
    # Add a podcast's last search (Apple's answer, as it keeps it: KAPPS_POD_SEARCH=tide shows it): two subscribed
    hits = [{'collectionName': t, 'artistName': a, 'feedUrl': f, 'artworkUrl100': '', 'artworkUrl600': ''} for t, a, f, _, _ in SHOWS[:2]]
    hits += [{'collectionName': t, 'artistName': a, 'feedUrl': 'https://%s.invalid/feed' % t.lower().replace(' ', '-').replace(',', ''),
              'artworkUrl100': '', 'artworkUrl600': ''}
             for t, a in [('Tide and Time', 'The Marrow Harbour Board'), ('High Tide, Low Budget', 'Fenwick Dale'), ('The Tidal Zone: Conversations at the Edge of the Water With People Who Stayed Too Long', 'Isolde Penhallow'),
                          ('Tidewrack', 'Petra Vance'), ('Neap', 'Caspian Wray'), ('Spring Tides for Beginners', 'Dorothea Lark'), ('Tidy', 'Rufus Calloway'),
                          ('Riptide Radio', 'Sunniva Holt'), ('Betide', 'Anselm Pike')]]
    put('podcasts/search/results.json', json.dumps({'resultCount': len(hits), 'results': hits}, indent=1) + '\n')


# ---- the Bot's chats ---------------------------------------------------------------------------------------------------
def chat(*turns):
    out = []
    for i, t in enumerate(turns):
        if isinstance(t, dict):
            out.append(t)
        else:
            out.append({'role': 'assistant' if i % 2 else 'user', 'content': t})
    return ''.join(json.dumps(m, ensure_ascii=False, separators=(',', ':')) + '\n' for m in out)


def call(name, **args):
    return {'role': 'assistant', 'content': '', 'tool_calls': [{'id': 'call_%s' % name, 'type': 'function',
                                                                'function': {'name': name, 'arguments': json.dumps(args)}}]}


def result(name, text):
    return {'role': 'tool', 'tool_call_id': 'call_%s' % name, 'content': text}


FILED = [   # (date-time, about the book?, first question, answer)
    ('2026-11-12-081530', 0, 'What is a good way to remember the difference between a spring tide and a neap tide?',
     'Think of **spring** as the tide *springing up*: it has nothing to do with the season.\n\n- **Spring tides**: sun and moon pull in line (new and full moon). Highest highs, lowest lows.\n- **Neap tides**: sun and moon pull at right angles (the quarter moons). The range is smallest.\n\nA rhyme that works: *"Full or new, the sea goes through; half a moon, it turns back soon."*'),
    ('2026-11-11-214210', 1, 'Who drew the cross on the chart?', 'Up to where you are, the book has not said. It does drop two hints: the hand is one Ines "almost knew", and the cartographer of pier four has not yet appeared.'),
    ('2026-11-11-073355', 0, 'Give me a sourdough timetable that fits around a nine-to-five', 'Here is one that only needs you at the ends of the day.\n\n1. **Evening, day 1**: feed the starter.\n2. **Morning, day 2**: mix and leave it somewhere cool.\n3. **Evening, day 2**: shape, then into the fridge.\n4. **Morning, day 3**: bake from cold.'),
    ('2026-11-10-190102', 0, 'Explain how a Fresnel lens works, as if to a ten-year-old who has just climbed a lighthouse and is slightly out of breath and would like to sit down first',
     'Sit down first. Good.\n\nA normal magnifying glass that big would weigh as much as a cow. A Fresnel lens keeps only the *curved skin* of that glass and throws the thick middle away, in rings. Each ring bends the lamp\'s light the same way the fat lens would, so all of it leaves as one flat beam.'),
    ('2026-11-09-121744', 1, 'Summarize the chapter I\'m reading.', 'Ines, the keeper of the Cape Marrow light, is told by the harbour master that the board wants the lamp put out to save oil.'),
    ('2026-11-08-164500', 0, 'How many herons make a siege?', 'Any number more than one: *a siege of herons* is just the collective noun.'),
    ('2026-11-07-203015', 0, 'A present for an aunt who likes mosses', 'A hand lens (10×) on a cord, and a pocket guide to go with it.'),
    ('2026-11-06-070940', 0, 'Why do hinges squeak?', 'Metal rubbing on metal with nothing between: the pin sticks, then slips, many times a second, and that stutter is the squeak.'),
    ('2026-11-05-221133', 1, 'Who\'s who?', 'So far: **Ines Varga**, the keeper; her grandmother, the keeper before her; and the harbour master.'),
    ('2026-11-04-134800', 0, 'Is 200 litres a sensible size for a rain barrel?', 'For a small greenhouse, yes.'),
    ('2026-11-03-091215', 0, 'What rhymes with shanty?', 'Scanty, ante, and, with a little goodwill, "auntie".'),
    ('2026-11-02-182640', 0, 'Convert eleven fathoms to metres', 'Eleven fathoms is **20.1 m** (a fathom is 6 feet, 1.8288 m).'),
    ('2025-12-31-235500', 0, 'A toast for midnight, short', '"To the light we kept, and the one we will."'),
]


def chats(sha):
    clear('chats')
    book = '@HOME@/cache/books/%s\t%s\n' % (sha, BOOK_TITLE)
    put('chats/current.book', book)
    put('chats/current.jsonl', chat(
        'Summarize the chapter I\'m reading.',
        call('read', path='ch/0004.blk'), result('read', '(the chapter)'),
        {'role': 'assistant', 'content':
            'You are at the start of **A Promise, Not a Sentiment**. So far:\n\n'
            '- **Ines Varga** keeps the light at Cape Marrow, lit every night for 111 years.\n'
            '- The **harbour master** arrives on the morning ferry: the board thinks the lamp is "a sentiment" and wants to save the oil.\n'
            '- He leaves a folder. Three pages are sums; the fourth is a chart of the bay with a small cross where no rock has ever been.\n\n'
            'She logs it (*chart received, one cross, unexplained*) and puts the kettle on.'},
        'Where exactly is the cross?',
        call('grep', pattern='cross', path='ch/0004.blk'), result('grep', '(3 lines)'),
        {'role': 'assistant', 'content':
            'A mile and a quarter off the breakwater, in water the tide tables give as **eleven fathoms and clean**, so about 20 m deep with a '
            'bottom free of rocks or wrecks.\n\nThe old survey agrees with the new chart everywhere else: coast, soundings, all of it. '
            'Only the cross is new.'},
        'How many steps does the stair have, and why does she know?',
        'Two hundred and six.\n\nHer grandmother made her count them, once up and once down, on the day she was handed the key:\n\n'
        '> A keeper who does not know her own stair will one day meet a step that is not there.\n\n'
        'It reads as a small thing now, but the book keeps coming back to counting, so I would keep it in mind.',
        'What would you ask the harbour master, if you were her?',
        'Three things, in this order:\n\n'
        '1. **Who drew the fourth page?** It is not a sum, so it did not come from the board\'s clerk.\n'
        '2. **Why bring it at all?** If he wants the light out, a chart with a new hazard on it argues the other way.\n'
        '3. **Did he look inside the folder** before he left it on the table?\n\n'
        'My guess, with nothing from later chapters: he did not, and the chart was put there by someone who wanted the keeper to see it '
        'before the board did.\n\n`chart received, one cross, unexplained` is a very keeper-like way to log all of that.',
        'Is "eleven fathoms and clean" a real phrase?',
        'Close to one. Old charts and pilot books describe the bottom as well as the depth, because an anchor cares about both: '
        '*"12 fathoms, sand and shells"*, *"foul ground"*, *"clean"*. "Clean" means nothing down there to snag on.\n\n'
        'So the sentence tells a sailor two things at once, which is why the cross is alarming: it marks something in a place the tables '
        'promise is empty.'))
    for stamp, about, q, a in FILED:
        put('chats/%s.jsonl' % stamp, chat(q, a, *(['And one more thing: thank you.', 'Any time.'] if len(q) % 2 else [])))
        put('chats/%s.book' % stamp, book if about else '\t\n')


# ---- Papers ------------------------------------------------------------------------------------------------------------
PAPERS = [   # (id, primary, other cats, title, authors, comment)
    ('2611.90412v1', 'cs.IR', 'cs.LG', 'Ranking Tide Tables: Learned Sparse Retrieval for Almanacs', 'Perpetua Lindqvist, Jonas Abernathy-Okafor, Tamsin Rook', '12 pages, 4 figures'),
    ('2611.90398v2', 'cs.RO', '', 'A Lighthouse-Keeping Robot That Climbs $206$ Steps With $O(n \\log n)$ Planning and Never Once Spills the Oil: Lessons From Eighteen Months of Deployment on an Exposed Headland',
     'Ansel Brightwater, Odile Ferrant, Hesper Quill, Corvin Ashdown, Wilhelmina Sorrel, Leopold Marsh, Ottoline Grey', 'Accepted at the Workshop on Stairs'),
    ('2611.90377v1', 'cs.MA', 'cs.AI cs.GT', 'Do Herons Negotiate? Emergent Turn-Taking in Multiagent Foraging', 'Fenwick Dale, Isolde Penhallow', ''),
    ('2611.90350v1', 'cs.CR', '', 'Signal Flags as a Side Channel', 'Rufus Calloway', '9 pages'),
    ('2611.90341v3', 'cs.LG', 'stat.ML', 'Forecasting Fog With $\\alpha$-Stable Noise', 'Dorothea Lark, Anselm Pike, Sunniva Holt', ''),
    ('2611.90320v1', 'cs.HC', '', 'Reading by Lamplight: E-Ink Interfaces for Keepers of Remote Lights', 'Petra Vance, Caspian Wray', 'CHI-style, 14 pages'),
    ('2611.90297v1', 'cs.AI', 'cs.CL', 'Kettle Logic: When Language Models Give Three Excuses at Once', 'Bram Tolliver, Marit Oldenshaw', ''),
    ('2611.90288v1', 'cs.SI', 'physics.soc-ph', 'The Reading Group Graph: Who Lends Books to Whom in a Town of 4,000', 'Tamsin Rook, Perpetua Lindqvist', 'Data available on request'),
    ('2611.90254v2', 'cs.IR', '', 'Dense Retrieval Over Ships’ Logs, 1815–1926', 'Jonas Abernathy-Okafor', ''),
    ('2611.90231v1', 'cs.RO', 'cs.CV', 'Grasping Wet Rope', 'Odile Ferrant, Ansel Brightwater', 'Video in the supplement'),
    ('2611.90207v1', 'cs.LG', '', 'Sourdough Starters as Reservoir Computers', 'Tamsin Rook, Hesper Quill, Corvin Ashdown', 'Half serious'),
    ('2611.90188v1', 'cs.CR', 'cs.NI', 'A Mesh of Lanterns: Noise-Encrypted Messaging Over Optical Line of Sight', 'Leopold Marsh, Ottoline Grey', ''),
    ('2611.90153v1', 'cs.MA', '', 'Ferry Scheduling as a Cooperative Game', 'Hesper Quill', ''),
    ('2611.90120v1', 'cs.HC', 'cs.CY', 'Counting Stairs: A Longitudinal Study of One Participant', 'Wilhelmina Sorrel, Fenwick Dale', ''),
    ('2611.90101v1', 'cs.AI', '', 'Unexplained Crosses: Anomaly Detection on Nautical Charts', 'Isolde Penhallow, Rufus Calloway, Dorothea Lark', '8 pages, 3 figures'),
    ('2611.90077v1', 'cs.SI', '', 'Rumour Spreads at the Speed of the 9:10 Ferry', 'Anselm Pike', ''),
]
ABSTRACT = ('We study the problem named in the title on a new collection gathered over eighteen months on an exposed headland. A simple '
            'baseline is hard to beat; our method beats it by $4.2$ points while using a tenth of the oil. We release the data, the code '
            'and the tide tables. Limitations are discussed at length, because there are many.')


def papers():
    clear('cache/papers', 'papers')
    def entry(i, p):
        pid, prim, cats, title, authors, comment = p
        t = NOW - 2 * 3600 - i * 9500
        import time
        pub = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t))
        return ('<entry><id>http://arxiv.org/abs/%s</id><updated>%s</updated><published>%s</published><title>%s</title>'
                '<summary>%s</summary>%s%s<arxiv:primary_category xmlns:arxiv="http://arxiv.org/schemas/atom" term="%s"/>%s</entry>\n'
                % (pid, pub, pub, esc(title), esc(ABSTRACT), ''.join('<author><name>%s</name></author>' % a for a in authors.split(', ')),
                   '<arxiv:comment xmlns:arxiv="http://arxiv.org/schemas/atom">%s</arxiv:comment>' % esc(comment) if comment else '',
                   prim, ''.join('<category term="%s"/>' % c for c in [prim] + cats.split())), pub)
    es = [entry(i, p) for i, p in enumerate(PAPERS)]
    put('cache/papers/all.0.xml', '<?xml version="1.0" encoding="UTF-8"?>\n<feed xmlns="http://www.w3.org/2005/Atom">\n'
        '<title>arXiv Query (the seed\'s)</title><id>http://arxiv.org/api/seed</id>'
        '<opensearch:totalResults xmlns:opensearch="http://a9.com/-/spec/opensearch/1.1/">%d</opensearch:totalResults>\n%s</feed>\n'
        % (len(PAPERS), ''.join(e for e, _ in es)))
    put('cache/papers/html.tsv', tsv((p[0], 0 if i % 5 == 3 else 1) for i, p in enumerate(PAPERS)))
    put('papers/seen', 'all %d\n' % (NOW - 2 * 3600 - 3 * 9500 - 1))   # (the three newest are new)
    put('papers/saved.tsv', tsv((p[0], NOW - (9 - i) * DAY, es[i][1], p[1], ' '.join([p[1]] + p[2].split()), p[3], p[4], p[5], ABSTRACT)
                                for i, p in ((k, PAPERS[k]) for k in (7, 1, 4))))


def papers_opened():   # (as Papers leaves a paper it opened: the Reader's cache of it, with its text as Markdown)
    for k in (7, 1, 4):
        pid, prim, cats, title, authors, comment = PAPERS[k]
        d = 'cache/books/arxiv-%s' % pid
        put(d + '/meta', 'title=%s\nauthor=%s\nlang=en\ningest=1\nchapters=3\nwords=%d\nsource=arXiv:%s\nkind=paper\nid=%s\nhtml=1\n'
            % (title, authors, 180, pid, pid))
        put(d + '/paper.md', '# %s\n\n%s\n\n## Abstract\n\n%s\n' % (title, authors, ABSTRACT))
        at(d + '/meta', NOW - (9 - k) * DAY)


# ---- a site app's kept articles (kit.Library) ----------------------------------------------------------------------------
TIDEWATER = [   # (slug, title, author, date, minutes, kept)
    ('on-mending-nets', 'On Mending Nets in the Off Season', 'Odile Ferrant', '2026-11-10', 9, 1),
    ('the-fog-index', 'The Fog Index, and Why We Stopped Trusting It', 'Dorothea Lark', '2026-11-03', 14, 1),
    ('a-short-history-of-the-bell-buoy', 'A Short History of the Bell Buoy', 'Corvin Ashdown', '2026-10-21', 22, 1),
    ('letters-to-the-keeper', 'Letters to the Keeper', 'Petra Vance', '2026-10-02', 6, 1),
    ('tide-tables-by-hand', 'Tide Tables by Hand', 'Jonas Abernathy-Okafor', '2026-09-15', 11, 0),
]


def tidewater():
    clear('tidewater')
    site = 'https://tidewater.invalid'
    posts = []
    for i, (slug, title, author, date, minutes, kept) in enumerate(TIDEWATER):
        url = '%s/%s/' % (site, slug)
        name = 'articles/%s.json' % hashlib.sha1(url.encode()).hexdigest()[:16] if kept else ''
        if kept:
            md = '\n\n'.join(para(random.Random(slug), 5) for _ in range(6))
            put('tidewater/' + name, json.dumps({'ok': True, 'url': url, 'title': title, 'md': md, 'date': date, 'author': author,
                                                 'site': 'The Tidewater Review', 'words': minutes * 230, 'minutes': minutes, 'error': '', 'via': ''}))
        posts.append({'url': url, 'title': title, 'date': date, 'author': author if kept else '', 'minutes': minutes if kept else 0,
                      'kept': name, 'new': i == 0, 'order': i, 'summary': ''})
    put('tidewater/library.json', json.dumps({'posts': posts, 'when': NOW - 3600, 'site': 'The Tidewater Review'}))


# ---- Storytime -----------------------------------------------------------------------------------------------------------
STORIES = [   # (id, title, after book, its author, minutes, teaser, days ago, cover, opened)
    ('st01', 'The Keeper’s Apprentice', BOOK_TITLE, BOOK_AUTHOR, 30, 'A boy from the cannery is sent up the long stair with a message, and stays for forty years.', 0.2, 'tower', 0),
    ('st02', 'What the Bell Buoy Heard', BOOK_TITLE, BOOK_AUTHOR, 60, 'The buoy off pier four has rung for every ship since 1911. Tonight it rings for one that is not there.', 1, None, 0),
    ('st03', 'A Field Guide to the Mosses of an Imaginary and Extremely Damp Country House', 'A Field Guide to Imaginary Mosses', 'Perpetua Lindqvist', 90,
     'The north wall has been green for three hundred years. The new owner would like it not to be.', 2, 'rings', 1),
    ('st04', 'Rye', 'Bread, Mostly', 'Tamsin Rook', 30, 'A baker inherits a starter older than the town.', 4, None, 1),
    ('st05', 'The Tenth Way', 'Nine Ways to Cross a River', 'Hesper Quill', 60, 'There was always a tenth way. Nobody who took it came back to say.', 6, 'hills', 1),
    ('st06', 'Slow Machines Dream of Oil', 'The Slow Machines', 'Ansel Brightwater', 30, 'A lathe, a loom and a bicycle wait out the winter in a shed.', 9, None, 1),
    ('st07', 'Spare Socks', 'Spare Socks: A Memoir', 'Rufus Calloway', 30, 'An expedition is saved by its least glamorous supplies.', 15, 'blocks', 1),
]


def storytime():
    clear('storytime')
    def row(sid, status, stage, progress, bt, au, minutes, title, teaser, created, finished, error='-', kind='-'):
        return (sid, status, stage, progress, 'b-' + sid, bt, au, minutes, 'open-model-large', title, teaser, minutes * 150, created, finished,
                error, '-', finished or created, 'staged', kind, 0, '-')
    for sid, title, bt, au, minutes, teaser, days, cover, opened in STORIES:
        fin = NOW - int(days * DAY)
        put('storytime/books/%s.epub' % title, small_epub(title, 'Storytime, after ' + bt, '<p>%s</p>%s' % (esc(teaser), ''.join(para(random.Random(sid), 4) for _ in range(4)))))
        put('storytime/stories/%s.tsv' % sid, tsv([row(sid, 'done', 'Done', 100, bt, au, minutes, title, teaser, fin - 5000, fin, kind='A quiet mystery')]) +
            '@HOME@/storytime/books/%s.epub\n' % title)
        if cover:
            put('storytime/covers/%s.jpg' % sid, jpeg(150, 220, cover, sid))
        if opened:
            put('storytime/opened/%s' % sid, '')
    put('storytime/server.tsv', tsv([row(s[0], 'done', 'Done', 100, s[2], s[3], s[4], s[1], s[5], NOW - int(s[6] * DAY) - 5000, NOW - int(s[6] * DAY)) for s in STORIES] +
                                    [row('st08', 'running', 'Writing scene 7 of 12', 58, 'Kettle Logic', 'Bram Tolliver', 60, '-', '-', NOW - 2400, 0),
                                     row('st09', 'failed', '-', 20, 'Salt', 'Jonas Abernathy-Okafor', 90, '-', '-', NOW - 3 * DAY, 0, error='The model stopped answering')]))
    put('storytime/requests/st08.sent', 'id=st08\nbook=b-st08\ndir=@HOME@/cache/books/none\nminutes=60\nmodel=open-model-large\nbook_title=Kettle Logic\nauthor=Bram Tolliver\ncreated=%d\n' % (NOW - 2400))
    put('storytime/requests/st10.req', 'id=st10\nbook=b-st10\ndir=@HOME@/cache/books/none\nminutes=30\nmodel=open-model-small\nbook_title=Zero Fathoms\nauthor=Caspian Wray\ncreated=%d\n' % (NOW - 300))
    put('storytime/model', 'open-model-large\n')
    # (the Bot's and Storytime's models: `bookchat-models`' lines, ID NAME CONTEXT EFFORTS DEFAULT)
    put('cache/models.txt', tsv([('open-model-large', 'Open Model Large', 200000, 'low,medium,high', 'medium'),
                                 ('open-model-small', 'Open Model Small', 128000, '-', ''), ('open-model-tiny', 'Open Model Tiny', 32000, '-', '')]))


# ---- Photos --------------------------------------------------------------------------------------------------------------
def photos():
    clear('photos')
    kinds = ['hills', 'rings', 'blocks', 'tower', 'cover']
    shapes = [(1072, 1448), (1448, 1072), (1200, 1200), (1448, 816), (900, 1448)]
    names = ['lantern-a', 'fog-study', 'north wall', 'pier four at low water, the long exposure set', 'kiln', 'herons', 'stair', 'quinces']
    first, albums = [], []
    for k in range(14):   # the first album's pictures: here but one (a grey box); the other albums' covers are among them
        pid = 'ph%03d' % (k + 1)
        w, h = shapes[k % len(shapes)]
        if k != 11:
            put('photos/grid/%s.jpg' % pid, jpeg(w // 8, h // 8, kinds[(k * 3) % len(kinds)], pid, q=40))
        first.append((pid, w, h, NOW - k * 600, 'Study %d: %s' % (k + 1, sentence(random.Random(pid)).rstrip('.')) if k % 3 else '-',
                      [0, 1, 0, -1, 0][k % 5], 'ink wash · engine-b · seed %d · 41 s' % (1001 + k),
                      'A lighthouse on a headland at dusk, ink wash, heavy paper grain\\nno text, no border'))
    for a in range(34):
        aid = 'alb%02d' % (a + 1)
        lab = a % 6 != 5
        title = ('Storytime lab · ' if lab else '') + names[a % 8] + ('-%d' % (a // 8 + 1) if a >= 8 else '')
        rows = first if a == 0 else [(first[(a * 5 + k) % 11][:3] + (NOW - a * DAY - k * 600, '-', 0, '-', '-')) for k in range(3 + a % 4)]
        put('photos/albums/%s/photos.tsv' % aid, tsv(rows))
        albums.append((aid, title, 'lab' if lab else 'canvas', len(rows), NOW - a * DAY, rows[0][0], rows[0][1], rows[0][2]))
    put('photos/albums.tsv', tsv(albums))
    put('photos/full/ph001.jpg', jpeg(536, 724, 'hills', 'ph001-full', q=40))
    put('photos/votes/ph003', '1')
    put('photos/tab', '0')


# ---- White Noise: wnkit's files (WNKIT_RUN), as a run of it leaves them ------------------------------------------------
def whitenoise():
    clear('wnkit')
    npub = 'npub1' + ('seed' * 15)[:58]   # (the right shape, nobody's key)
    put('wnkit/account', npub + '\n')
    put('wnkit/status', 'ready %s\n' % npub)
    put('wnkit/net', '1 3 4 1\n')
    put('wnkit/seq', '41\n')
    put('wnkit/sends', '')
    # GROUP UNREAD PENDING TITLE SENDER TEXT TIME STATE (the last message; - not ours, P pending, S sent, F failed)
    rows = [('Reading group', 3, 0, 'Wren', 'Has anyone got past chapter six? No spoilers, but: the chart!', 600, '-'),
            ('Odalys', 0, 0, '', 'Stacked layout it is. Friday.', 2400, 'S'),
            ('Garden club committee and friends of the north wall', 12, 0, 'Perpetua', 'The moss talk is moved to Greenhouse 3 because of the frost', 5400, '-'),
            ('Pilar', 0, 0, '', 'Bringing quince paste on the 21st', 9000, 'P'),
            ('Ferry watchers', 1, 0, 'Hesper', 'The 9:10 left at 9:25 again', DAY, '-'),
            ('Tomas', 0, 1, 'Tomas', '', DAY + 3000, '-'),   # (an invitation)
            ('Kiln room', 0, 0, '', 'Who has the deep blue?', 2 * DAY, 'F'),
            ('Aunt Marigold', 0, 0, 'Marigold', 'Thank you for the hand lens, dear. I can see the capsules.', 5 * DAY, '-'),
            ('Harbour office', 0, 0, 'Clerk', 'Received, with initials. Blue ink noted.', 9 * DAY, '-')]
    put('wnkit/chats', tsv((hashlib.sha1(t.encode()).hexdigest(), u, pend, t, snd, text, NOW - ago, st) for t, u, pend, snd, text, ago, st in rows))


# ---- Voice Memo (2026-11-28): three memos, two transcribed. Each WAV is its 44-byte header only, its length in the
# header's data size (what the app reads): nothing plays in a picture ------------------------------------------------
def memos():
    for name, secs, text in (('20261112.0830', 34, 'Remember to pick up oat milk, coffee filters and a birthday card for Sam '
                              'on the way home. Also call the garage about the brakes before Thursday.'),
                             ('20261111.1912', 112, 'Idea for the garden: move the tomatoes to the south fence next spring, '
                              'they never got enough sun by the shed. Try the striped ones again, and plant basil between them.'),
                             ('20261110.0718', 12, '')):
        n = secs * 16000 * 2
        put('memos/%s.wav' % name, b'RIFF' + struct.pack('<I', 36 + n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16)
            + b'data' + struct.pack('<I', n))
        if text: put('memos/%s.txt' % name, text + '\n')


# ---- the Block Clock (Bitcoin): its last numbers and four years of daily closes, invented (a seeded random walk) ----------
def blockclock():
    clear('blockclock/cache')
    r = random.Random(21000000)
    put('blockclock/cache/stats', '%d %.2f %d\n' % (923456, 83210.0, NOW - 1800))   # (fetched 10:00: fresh, no fetch due)
    days, v, out = 4 * 365 + 1, 31000.0, []
    t0 = (NOW // DAY - days) * DAY
    for i in range(days):
        v *= 1 + r.gauss(0.0009, 0.028)
        v = min(max(v, 15000.0), 120000.0)
        out.append('%d %.2f\n' % (t0 + i * DAY, v))
    put('blockclock/cache/prices.txt', ''.join(out))


# ---- small settings ----------------------------------------------------------------------------------------------------
def settings():
    put('config/bitchat.conf', 'nick=lampkeeper\n')
    put('config/llm.env', '# the seed\'s: no such endpoint, no such key\nLLM_URL=https://llm.invalid/v1\nAPI_KEY=seed-not-a-key\nMODEL=open-model-large\n')


if __name__ == '__main__':
    host = sys.argv[sys.argv.index('--host') + 1] if '--host' in sys.argv else None
    sha = books(host)
    audiobooks()
    podcasts()
    chats(sha)
    papers()
    papers_opened()
    tidewater()
    storytime()
    photos()
    whitenoise()
    memos()
    blockclock()
    for a in ('blockclock', 'journal', 'photos', 'quizme', 'calendar', 'tidewater'): put(a + '/.pyapp', '')   # (an app's data folder: marked)
    settings()
    put('MTIMES', ''.join('%s %s\n' % (stamp(t), rel) for t, rel in sorted(mtimes, key=lambda x: x[1])))
    total = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(SEED) for f in fs)
    print('tools/shots-seed: %d files, %d KB; the book: cache/books/%s' % (sum(len(fs) for _, _, fs in os.walk(SEED)), total // 1024, sha))
