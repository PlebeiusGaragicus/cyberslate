---
name: reading
description: An app for reading long text: a website's articles (a blog, news, press releases, essays), chapters, an AI's long answer. Read this when the app shows text longer than one screen to be read, or reads a site's articles.
---
# Reading: `kit.Library`, `kit.ArticleScreen`, `web.article`

Never write your own pager, text layout or HTML-to-text parser for articles. The slate has them, the same in every
app, so every reading app looks and works alike.

## A website's articles: `kit.Library`

```python
import kit

class Home(kit.Library):
    title = "Dario Amodei"                 # the header
    site = "https://darioamodei.com"       # the site's address (its home page, or its feed's)

class Dario(kit.App):
    id = "dario"
    home = Home

app = Dario()
```

That is a whole app (app.json needs `"net": 1`). It finds the site's articles (`web.posts`: the RSS or Atom feed the
page names, else the sitemap, else the page's links to them), keeps the newest to read offline, lists them newest
first (the title bold until it is opened, a dot on new ones, the date, the minutes of reading, "Page 3 of 9" or
"Finished") and opens one in `kit.ArticleScreen`. Links in an article to the site's other articles open those.

Change only what the site needs (each is a class attribute or a method of your `Home`):
- `root = "article .post-body"`: where the article is in its page, when the guess takes too much or too little
  (a tag, `.class`, `#id`, `tag.class`, parts inside each other). Look at the page with `web_fetch` (`html: true`).
- `paid = "ask"`: a site that refuses programs (web_fetch says "refuses apps") is read through the search service,
  once the user says yes (skill "web").
- `def find(self, done)`: the site lists its articles in a way the feed and the sitemap don't give (a JSON API):
  call `done({"ok": True, "posts": [{"url": …, "title": …, "date": "2024-10-11", "summary": "", "html": ""}, …],
  "how": "api", "site": "", "error": ""})`, newest first.
- `def follows(self, url) -> bool`: which links open inside the app (the site's own articles, by default).
- `def tidy(self, art, post) -> dict`: change an article before it is kept (`art["md"]`, `art["title"]`): take out a
  site's leftovers ("Subscribe", a repeated byline); `post["title"]` is the feed's title for it.
- `keep_ahead = 0`: nothing fetched before it is tapped (a site read through the paid search service).
Don't add a kind or a category to the rows ("Post", "Essay"): the title, date and length are what every site has.

## One article: `web.article`

```python
import web
web.article(self.app, url, self.got)            # self.got(art) later
# art["ok"], art["title"], art["md"] (Markdown, without the title), art["date"] ("2024-10-11"), art["author"],
# art["minutes"], art["error"]
```
`web.html_to_md(html, base_url, root="")` does the same with a page already fetched.

## Reading a text: `kit.ArticleScreen`

```python
self.app.push(kit.ArticleScreen, md, title, key)             # key: what its place is kept under (its address)
self.app.push(kit.ArticleScreen, md, title, key, self.follow)  # links tappable: self.follow(url)
st = kit.ArticleScreen.progress(self.app, key)               # st["started"], st["page"], st["pages"], st["done"]
```
Pages turned by a tap on the right or left half (or a swipe), the title faint above the text, the foot's "N of M"
opening the contents (headings, Go to page), and in the header: **read aloud** (the speaking head: the Kindle's
voice reads from this page, the sentence being said underlined, its ▾ the speed and the voice), **Aa** (size, bold,
font, spacing, margins, align: the same sheet as the Reader's) and **Ask** (the Agent opens about the text: the whole
of it goes with every question). It keeps the reader's place and which articles were finished.

- The text is **Markdown**: `## Heading`, paragraphs separated by a blank line, `- items`, `> quotes`, `**bold**`,
  `[words](address)`. Keep it in `self.app.data`, so the app reads it again with no internet.
- With `follow`, every link left in the Markdown is underlined and tappable, so first keep only the ones the app
  opens itself: `md = kit.keep_links(md, lambda u: "/Press-Release-View/" in u)`.
- Don't put the title inside `md` again if you pass it as `title`.
- **Ask** about any text an app shows, without a reader: `kit.ask_about(self.app, title, md, key)`.
