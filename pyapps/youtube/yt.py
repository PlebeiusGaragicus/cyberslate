"""
yt.py — YouTube without an account, NewPipe's way: its own app's API ("innertube"), asked as the apps ask it, no
JavaScript (docs/proposal-youtube-audio.md). Only the requests and what is read from the answers: main.py sends them
through app.https (the Kindle's Python has no ssl) and tools/youtube-test.py with urllib.

    search_request(query)            → a Request; parse_search(answer) → (videos, visitor id)
    player_request(video, visitor)   → a Request; parse_player(answer) → Audio (its address, size, title…) or why not
    watch_request(video)             → the watch page; page_visitor(html) → a visitor id (when no search gave one)
    chapters(description, secs)      → [(ms, title)] from the description's timestamps ("0:00 Intro")
    video_id(text)                   → the id in a link or a bare id, else ""

YouTube changes what it answers every few months; yt-dlp follows it. When downloads stop working, see what yt-dlp asks
now (`yt-dlp -v --print-traffic -F URL` on the Mac, with no JS runtime) and change CLIENT below to match. Checked
2026-12-03 against yt-dlp 2026.11.23: the VISIONOS client with a visitor id gives whole audio files (IOS gives the
first MB then 403; without a visitor id: "Sign in to confirm you're not a bot").
"""
import json
import os
import re
from typing import Any, NamedTuple, TypedDict

# the client the audio's address is asked as (yt-dlp's "visionos": its addresses need no JavaScript)
CLIENT = {
    "clientName": "VISIONOS", "clientVersion": "1.02", "deviceMake": "Apple", "deviceModel": "RealityDevice17,1",
    "userAgent": "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15",
    "osName": "visionOS", "osVersion": "26.5.23O471",
}
CLIENT_ID = "101"   # (its X-Youtube-Client-Name)
# the client a search is asked as (the website's)
WEB = {"clientName": "WEB", "clientVersion": "2.20251201.01.00"}
BROWSER_UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/157.0.0.0 Safari/537.36"
SITE = os.environ.get("ROSSINI_YT_SITE", "https://www.youtube.com")    # (tests: tools/youtube-test.py's own server)
THUMBS = os.environ.get("ROSSINI_YT_THUMBS", "https://i.ytimg.com")
API = SITE + "/youtubei/v1/"
VIDEOS_ONLY = "EgIQAQ%3D%3D"   # (a search's filter: videos, no channels, playlists or shorts' shelves)
AUDIO_ITAGS = (140,)           # AAC-LC 129 kb/s in an m4a: what rossini-play decodes (FAAD2)
CHUNK = int(os.environ.get("ROSSINI_YT_CHUNK", 6 << 20))   # a download's piece: googlevideo slows one long request to a crawl


class Request(NamedTuple):
    method: str
    url: str
    headers: dict
    body: "dict | None"


class Video(TypedDict):
    id: str
    title: str
    channel: str
    secs: int        # its length (0: a live stream, or not said)
    when: str        # "2 days ago"
    views: str       # "606,680 views"


class Audio(TypedDict):
    id: str
    title: str
    channel: str
    secs: int
    url: str         # the audio file's address (for some hours)
    size: int        # its bytes
    itag: int
    description: str


def _ctx(client: dict) -> dict:
    return {"client": dict(client, hl="en", gl="US", timeZone="UTC", utcOffsetMinutes=0)}


def search_request(query: str) -> Request:
    return Request("POST", API + "search?prettyPrint=false",
                   {"Content-Type": "application/json", "User-Agent": BROWSER_UA, "Origin": "https://www.youtube.com"},
                   {"context": _ctx(WEB), "query": query, "params": VIDEOS_ONLY})


def player_request(video: str, visitor: str) -> Request:
    h = {"Content-Type": "application/json", "User-Agent": CLIENT["userAgent"], "X-Youtube-Client-Name": CLIENT_ID,
         "X-Youtube-Client-Version": CLIENT["clientVersion"], "Origin": "https://www.youtube.com"}
    if visitor: h["X-Goog-Visitor-Id"] = visitor
    return Request("POST", API + "player?prettyPrint=false", h,
                   {"context": _ctx(CLIENT), "videoId": video, "contentCheckOk": True, "racyCheckOk": True})


def watch_request(video: str) -> Request:
    return Request("GET", SITE + "/watch?v=%s&bpctr=9999999999&has_verified=1" % video,
                   {"User-Agent": BROWSER_UA, "Accept-Language": "en-us,en;q=0.5", "Cookie": "PREF=hl=en&tz=UTC; SOCS=CAI"}, None)


def piece_headers(start: int, end: int) -> dict:
    """A download's piece: bytes START…END (inclusive) of the audio's address."""
    return {"User-Agent": BROWSER_UA, "Range": "bytes=%d-%d" % (start, end)}


def thumb_url(video: str, big: bool = False) -> str:
    """Its picture: 320x180 (mqdefault) for a list; BIG: 1280x720 (hq720, not every video has one: then mqdefault)."""
    return "%s/vi/%s/%s.jpg" % (THUMBS, video, "hq720" if big else "mqdefault")


# ---- what is read from the answers ----------------------------------------------------------------------------------------
def _text(o: Any) -> str:
    if not isinstance(o, dict): return ""
    if "simpleText" in o: return str(o["simpleText"])
    return "".join(str(r.get("text", "")) for r in o.get("runs", []) if isinstance(r, dict))


def secs_of(clock: str) -> int:
    """"3:40:02" → 13202; "" or anything else → 0."""
    parts = clock.strip().split(":")
    if not parts or not all(p.isdigit() for p in parts) or len(parts) > 3: return 0
    s = 0
    for p in parts: s = s * 60 + int(p)
    return s


def _renderers(o: Any, out: list) -> None:
    if isinstance(o, dict):
        if "videoRenderer" in o:
            out.append(o["videoRenderer"])
            return
        for v in o.values(): _renderers(v, out)
    elif isinstance(o, list):
        for v in o: _renderers(v, out)


def parse_search(answer: Any) -> "tuple[list[Video], str]":
    """A search's videos, in YouTube's order (live streams and premieres left out: they have no file yet), and the
    visitor id it gave (the player's request wants one)."""
    if not isinstance(answer, dict): return [], ""
    rs: list = []
    _renderers(answer.get("contents"), rs)
    out: "list[Video]" = []
    seen = set()
    for r in rs:
        vid = r.get("videoId")
        if not isinstance(vid, str) or not re.fullmatch(r"[A-Za-z0-9_-]{11}", vid) or vid in seen: continue
        secs = secs_of(_text(r.get("lengthText")))
        if not secs: continue   # (live now, or upcoming)
        seen.add(vid)
        out.append(Video(id=vid, title=_text(r.get("title")).strip() or vid, channel=_text(r.get("ownerText")).strip(),
                         secs=secs, when=_text(r.get("publishedTimeText")), views=_text(r.get("viewCountText"))))
    return out, str((answer.get("responseContext") or {}).get("visitorData") or "")


def parse_player(answer: Any) -> "tuple[Audio | None, str]":
    """(the audio, "") or (None, why not, a sentence for the screen)."""
    if not isinstance(answer, dict): return None, "YouTube's answer wasn't readable."
    st = answer.get("playabilityStatus") or {}
    if st.get("status") != "OK":
        why = str(st.get("reason") or st.get("status") or "it can't be played")
        return None, "YouTube says: %s" % why
    d = answer.get("videoDetails") or {}
    if d.get("isLive") or d.get("isLiveContent") and not (answer.get("streamingData") or {}).get("adaptiveFormats"):
        return None, "A live stream can't be downloaded."
    best = None
    for f in (answer.get("streamingData") or {}).get("adaptiveFormats") or []:
        if not isinstance(f, dict) or f.get("itag") not in AUDIO_ITAGS or "url" not in f: continue
        tr = f.get("audioTrack") or {}
        if tr and not tr.get("audioIsDefault"): continue   # (a dubbed language: the original is the default)
        if f.get("isDrc"): continue                         # (its loudness evened out: the plain one is kept)
        try: size = int(f.get("contentLength") or 0)
        except ValueError: size = 0
        if size <= 0: continue
        best = (f, size)
        break
    if not best: return None, "YouTube gave no audio file this Kindle can play."
    f, size = best
    try: secs = int(d.get("lengthSeconds") or 0)
    except ValueError: secs = 0
    return Audio(id=str(d.get("videoId") or ""), title=str(d.get("title") or "").strip(), channel=str(d.get("author") or "").strip(),
                 secs=secs, url=str(f["url"]), size=size, itag=int(f["itag"]),
                 description=str(d.get("shortDescription") or "")), ""


def page_visitor(html: str) -> str:
    m = re.search(r'"VISITOR_DATA"\s*:\s*"([^"]+)"', html) or re.search(r'"visitorData"\s*:\s*"([^"]+)"', html)
    return m.group(1) if m else ""


_STAMP = re.compile(r"^\W{0,3}\(?\[?((?:\d{1,2}:)?\d{1,2}:\d{2})\]?\)?\s*[-–—:|.)]?\s*(.+?)\s*$")


def chapters(description: str, secs: int) -> "list[tuple[float, str]]":
    """The chapters a description lists as YouTube reads them: lines starting with a time, the first at 0:00, at
    least three, each later than the last and within the video. [(ms, title)], or [] when it lists none."""
    out: "list[tuple[float, str]]" = []
    for line in description.splitlines():
        m = _STAMP.match(line.strip())
        if not m: continue
        t = secs_of(m.group(1))
        title = m.group(2).strip(" -–—|:")[:200]
        if not title: continue
        if out and t <= out[-1][0] / 1000: continue
        if secs and t >= secs: break
        if not out and t != 0: continue   # (a list of times that doesn't start at 0:00 isn't chapters)
        out.append((t * 1000.0, title))
    return out if len(out) >= 3 else []


def video_id(text: str) -> str:
    """The video a pasted link names (youtube.com/watch?v=, youtu.be/, /shorts/, /live/, /embed/), or a bare id."""
    s = text.strip()
    m = re.search(r"(?:v=|youtu\.be/|/shorts/|/live/|/embed/|/v/)([A-Za-z0-9_-]{11})(?![A-Za-z0-9_-])", s)
    if m and ("youtu" in s.lower()): return m.group(1)
    return s if re.fullmatch(r"[A-Za-z0-9_-]{11}", s) and any(c.isdigit() or c in "_-" or c.isupper() for c in s) else ""


def clock(secs: int) -> str:
    """13202 → "3:40:02", 75 → "1:15"."""
    h, m, s = secs // 3600, secs // 60 % 60, secs % 60
    return "%d:%02d:%02d" % (h, m, s) if h else "%d:%02d" % (m, s)


def safe_name(title: str, limit: int = 80) -> str:
    """A title as a file's name: no slashes or controls, not hidden, not too long."""
    s = re.sub(r"[\x00-\x1f/\\:*?\"<>|]+", " ", title)
    s = re.sub(r"\s+", " ", s).strip().lstrip(".").strip()
    return (s[:limit].rstrip() or "YouTube audio")


def dumps(r: Request) -> str:   # (tests: a request as one line)
    return json.dumps(r._asdict())
