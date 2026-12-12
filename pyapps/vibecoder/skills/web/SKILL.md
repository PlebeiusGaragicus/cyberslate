---
name: web
description: Fetching something from the internet (a JSON API, a web page, a price, the weather). Read this when the app needs data from the network.
---
# The web

`self.app.https(url, done)` fetches a URL and calls `done(response)` later. It never blocks. There is no `requests`,
no `urllib` over https and no `ssl` module: this call is the only way.

```python
import kit
from slate import RD_FAST, Response

class Home(kit.KitScreen):
    name = "weather"
    ticks = True                      # tick() about once a second: used to wait for Wi-Fi

    def enter(self) -> None:
        self.temp, self.state, self.want = None, "Connecting…", True
        self.app.wifi_do("auto_on")   # turn Wi-Fi on if it is off

    def tick(self) -> None:
        if self.want and self.app.wifi()[1]:          # wifi() is (state, online, held): [1] is True when the internet is reachable
            self.want, self.state = False, "Loading…"
            self.app.https("https://api.open-meteo.com/v1/forecast?latitude=47.6&longitude=-122.3&current=temperature_2m", self.got, timeout=20)
            self.app.redraw(RD_FAST)

    def got(self, r: Response) -> None:
        if r.ok:                                       # a 2xx answer, whole
            try: self.temp, self.state = r.json()["current"]["temperature_2m"], ""
            except (ValueError, KeyError, TypeError): self.state = "The answer made no sense"
        else: self.state = "Couldn't load (%s)" % r.error
        self.app.redraw(RD_FAST)
```

- app.json needs `"net": 1` (opening the app then turns Wi-Fi on).
- `r.ok`, `r.status`, `r.text`, `r.json()`, `r.data` (bytes), `r.error` (why it failed).
- POST: `self.app.https(url, done, method="POST", body={"a": 1})` (a dict is sent as JSON); `headers={"Name": "value"}`.
- Always draw a state the user can read while it loads and when it fails, and keep the last good answer in a file in
  `self.app.data` so the app shows something with no network. When you have cached data to show, schedule the initial
  refresh with `self.app.after_frame(self.fetch)` in `enter()` so the first frame draws before any network call or
  module import (`import web`, `import urllib.parse`, `from html.parser import HTMLParser` inside the functions that use
  them, not at top level).
- Use only APIs that need no key. The app has no way to keep a secret, and you must not put one in the code.
- Don't fetch more often than the data changes (once when the app opens; again on a Refresh button).
- An app that reads a site's articles (a blog, news, press releases, essays) doesn't parse them itself: skill
  "reading" (`kit.Library` lists them and keeps them; `web.posts` finds them through the site's feed or sitemap;
  `web.article` gives one as Markdown with its title, date and author). Only another kind of page (a table of
  prices, a timetable) is parsed by the app, with the standard library's `html.parser`. Before writing that parser, look at the markup it will meet: `web_fetch` the page with `html: true`
  (scripts and styles left out, an element a line; `offset` for more) and match the tags and classes that are really
  there. Look at a site only through web_fetch: never through another site (a proxy). Prefer a feed or an API when the
  site has one (`/feed`, `/rss.xml`, a `sitemap.xml` lists every page).
- Some sites refuse programs (web_fetch says "refuses apps": a 403, a robot check). Then: web_fetch it with
  `paid: true` (the search service reads it for you; it costs the user's credits, so only for such a site) and see
  the Markdown it gives; in the app read it with `web.read(self.app, url, got, paid="ask")` (`import web`): the user
  is asked once for that site, and `page["text"]` is that same Markdown (`page["via"] == "tavily"`). Parse the
  Markdown: there is no HTML that way. Keep every page the app read in `self.app.data`, so it is paid for once.
- Before you write code for an API, look at what it really answers: `web_fetch` its address once and read the JSON.
  Write the code for those names, not for the ones you expect. Don't know which API has it: `web_search`.
- A picture from the web shown while the app runs: `import web`, then
  `web.keep(self.app, url, os.path.join(self.app.data, "today.jpg"), self.kept, box=(1100, 1500))` fetches it and makes
  it a grey JPEG of at most that many pixels; `self.kept(k)` comes later (`k["ok"]`, `k["error"]`); then
  `d.image(path, x, y, w, h)` draws it. Never `d.image` a file as a server sent it. (Pictures that are always the same
  are built into the app instead: skill "assets".)

A full example with retries and a kept answer: /examples/blockclock/main.py (class Data).
