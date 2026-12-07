# Bot

Ask anything, or talk about a book or a paper. Bot is the CyberSlate's AI chat: answers stream in as they're
written, in Markdown, on the e-ink screen. It needs Wi-Fi (Send greys out without it) and the AI key set up over SSH or
Web Config.

*Every screenshot here was taken on a Kindle Basic 2024 in demo mode.*

## Starting

<img src="img/bot-home.png" width="268" align="right">

Bot opens on its home:

- **New chat**: just ask.
- **Book chat**: about a book or a paper (below).
- **Recent chats**: the last three; **Recent chats ›** shows them all.

Leaving a chat (‹) files it away; it's in Recent chats from then on. **+** in a chat's header files it away too and
starts a new one.

<br clear="right">

## Asking

<img src="img/bot-new-chat.png" width="268"> <img src="img/bot-typing.png" width="268">

Tap the box and type. The keyboard has autocorrect, suggestions and swipe typing. The box grows to four lines as you
write (a longer message scrolls inside it); the round button sends it.

<img src="img/bot-streaming.png" width="268"> <img src="img/bot-answer.png" width="268">

Your question sits at the top while the answer streams in below it, so you can start reading at once. While it's
coming, Send turns into **Stop** (what came so far is kept). The **↓** jumps to the end and then follows the answer.
Drag to scroll, or hold the bar along the right edge to jump. A sideways swipe jumps between your questions.

## Skills

<img src="img/bot-skill.png" width="268"> <img src="img/bot-skill-answer.png" width="268">

A new chat offers skills: **Explain simply**, **Wikipedia article**, **Story**, **Lecture notes**, **Evidence check**
and **Steelman**. Tap one, then type the subject. The skill shows as a chip above the box, with the thinking and length
it uses; the × takes it off. Explain simply answers as for a curious 12-year-old, then goes "one level deeper".

## Books

<img src="img/bot-choose-book.png" width="268"> <img src="img/bot-book-start.png" width="268">

**Book chat** asks which book or paper to talk about: your EPUBs and documents, the papers you've opened in Papers
first. A new book chat offers questions to start with (**This chapter**, **The story so far**, **Who's who?**,
**Themes**), or ask your own. Until the first question the book bar at the top changes the book (**Change ›**); once
the chat has begun it opens the book in Read Along (**Read ›**).

<img src="img/bot-book-reading.png" width="268"> <img src="img/bot-book-answer.png" width="268">

Two ways to read a book (Chat settings › Books):

- **Whole book**: the whole text goes with every question. The first answer takes a while ("Reading… 35%"), later ones
  are quick while the server keeps it. Best for questions about the whole story: here, the Cheshire Cat, with Gemma
  and thinking on. A book too long for the model is searched instead.
- **Search the book**: the model looks things up as it needs them (search, grep, read: the chapters it read show under
  its lines). Quicker to start with a long book, but it can miss things.

## Papers

<img src="img/bot-paper-start.png" width="268"> <img src="img/bot-paper-summary.png" width="268">

From a paper in **Papers**, **Chat** opens one of its chats: Bot gets the whole paper with every question (arXiv's
HTML version, made into a book on the Kindle). Its starters: **Summarize**, **What's new?**, **The method, simply**,
**The results**, **Limitations**, **Key terms**. Here, a summary of *Attention Is All You Need*.

## Chat settings

<img src="img/bot-settings.png" width="268" align="right">

The **…** in the header:

- **Thinking**: Off, or how much the model reasons first (On / Off with models that have only that). Slower, often
  better.
- **Short replies**: concise answers.
- **Books**: Search the book or Whole book (above). A paper always goes whole.
- **Model**: the models your AI endpoint offers, and Claude's when a Claude key is set up (below). The list is the
  server's own, asked for again whenever you open the Bot, Storytime's New story or this screen, so it changes as the
  server's models do. The one marked **default** is the server's choice: it follows the server when that changes. A model you
  chose that the server no longer has goes back to the default, and a line at the bottom of the screen says so.
- **Delete chat**: two taps; it's gone, not in Recent chats.

The line under the box always says which model, thinking and book mode the next answer uses.

<br clear="right">

## Claude

With a key from Anthropic's Console in `claude.env` on the Kindle (`ANTHROPIC_API_KEY=…`, over SSH in
`/var/local/rossini/`), **Model** also lists **Claude Opus 5.5**, **Claude Sonnet 5.5**, **Claude Haiku 5.5** and
**Claude Fable 5.2**. Pick one and every chat, book chat and paper chat uses it:

- **Books** always go **whole**, whatever the Books setting: Claude reads a million tokens, more than any novel. The
  first question about a book reads all of it; the next ones within a few minutes reuse it from Claude's cache at a small part of the price.
- **Papers** go whole too, never cut.
- **Thinking** sets how hard Claude thinks (Low, Medium, High, Xhigh, Max; Off means Low: Claude always thinks a
  little). What it thinks shows as it goes, as with other models.
- Claude's usage is billed to the Console account the key belongs to (on a Max plan, its monthly API credits).
  Opus and Fable cost the most, Haiku the least.

## Read aloud

<img src="img/bot-voice.png" width="268" align="right">

The speaking head beside the title reads each answer aloud as it arrives (it turns black while on). Its **▾** sets the
reading speed and the voice (the same voices as Read Along).

<br clear="right">

## Editing and history

<img src="img/bot-edit.png" width="268"> <img src="img/bot-recent.png" width="268">

Hold one of your questions: **Edit** puts it back in the box to change and ask again (the old version stays: ‹ › under
the question switch between them); **Delete** (two taps) removes it and its answer.

**Recent chats** lists every chat, newest first: **All**, **Chats** or **Book chats**. Tap one to carry on with it;
hold one to delete it (it asks first). A message you haven't sent stays in the box, even after a restart.

## In Apps

<img src="img/bot-app-page.png" width="268" align="right">

Hold the Agent's tile in Apps for its page: **Default model** (your server's models only: every new chat, call and
app starts on it, Quizme's decks too) and **Chat settings ›**, the defaults a new chat starts with (Thinking, high
unless you change it; Terse replies, off; Books). What you choose under a new chat's starters (a model, Thinking, a
conversational style, tools) is that chat's alone: the next new chat starts on the defaults again. The box always
says **Ask anything**.

<br clear="right">
