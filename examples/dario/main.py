"""Dario — Dario Amodei's essays and posts from darioamodei.com, kept to read offline, paged like a book.

The SDK does all of it (2026-12-03): kit.Library lists the site's articles (it has no feed: web.posts reads its
sitemap and titles each post from the home page's links), keeps them for reading with no internet, and opens one in
kit.ArticleScreen; web.article finds each post's text in its page. Links to his other posts open inside the app."""
import kit


class Home(kit.Library):
    title = "Dario Amodei"
    site = "https://darioamodei.com"


class Dario(kit.App):
    id = "dario"
    home = Home


app = Dario()
