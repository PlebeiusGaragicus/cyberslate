"""NSA Press — the NSA's press releases and statements, newest first, read in the slate's reader and kept offline.

On kit.Library (2026-12-03). The list comes from the NSA's own RSS feed, which answers programs and costs nothing.
www.nsa.gov refuses programs for the releases themselves, so a release is read through the search service (Tavily)
once the user says yes for that site (asked once, kept), and only when it is tapped: nothing is fetched ahead, since
each one costs credits. Links to other releases open inside the app; any other link reads as words."""
import re

import kit

FEED = "https://www.nsa.gov/DesktopModules/ArticleCS/RSS.ashx?ContentType=2&Site=1282&max=40"
JUNK = ("official websites use .gov", "secure .gov websites use https", "an official website of the united states government",
        "here's how you know", "here’s how you know", "skip to main content", "toggle navigation", "previous next slideshow")


def clean(text: str, title: str) -> str:
    """A release's own lines out of the page's Markdown: the site's banner and menus before its title, its footer
    after, and pictures, left out."""
    lines = text.replace("\r", "").split("\n")
    start, key = 0, " ".join(title.lower().split())[:30]
    for i, l in enumerate(lines):
        if key and " ".join(l.strip().lstrip("#").strip().lower().split()).startswith(key): start = i + 1
    out = []
    for l in lines[start:]:
        s = l.strip()
        if s in ("\\###", "###") or s.startswith("##### ") or "Hosted by WEB.mil" in s: break
        if s.lower() in JUNK or re.fullmatch(r"(\[\]\([^)]*\)\s*)+", s) or s.startswith("!["): continue
        out.append(re.sub(r"!\[[^\]]*\]\([^)]*\)", "", s).strip())
    return re.sub(r"\n{3,}", "\n\n", "\n".join(out)).strip()


class Home(kit.Library):
    title = "NSA Press"
    site = FEED
    paid = "ask"        # (www.nsa.gov answers programs with 403: read through the search service, if the user says yes)
    keep_ahead = 0      # (each release costs credits: fetched when tapped)

    def follows(self, url: str) -> bool:
        return "/Press-Release-View/Article/" in url

    def tidy(self, art: dict, post: kit.LibraryPost) -> dict:
        art["title"] = post.get("title") or art["title"].split(" > ")[0].strip()
        body = clean(art["md"], art["title"])
        if len(body) > 80: art["md"], art["minutes"] = body, max(1, round(len(body.split()) / 230))
        art["date"] = art.get("date") or post.get("date", "")
        art["author"] = "National Security Agency"
        return art


class NsaPress(kit.App):
    id = "nsa-press"
    home = Home


app = NsaPress()
