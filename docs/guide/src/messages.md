# Messages

Two ways to write to people, behind one tile in [Apps](apps.md). **White Noise**: private chats with friends anywhere,
over the internet. **Bitchat**: a chat with people nearby, over Bluetooth, with no internet. One is in use at a time,
and nothing connects until you've chosen.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`). A Mac has
no relays and no Bluetooth, so the chats themselves are described in words.*

## Choosing a protocol

> app messages
> shot choose

The first time you open Messages it asks **How should this CyberSlate talk?**, with a card for each protocol.

- Nothing is started on this screen: no Wi-Fi, no relays, no Bluetooth.
- Tap a card to choose it. It opens, and from then on the Messages tile opens it straight away.
- Only White Noise has a card until you turn Bitchat on.

## Turning Bitchat on

> app apps KAPPS_BC_DEMO=1
> hold 466 150
> wait 1
> tap 680 370
> wait 1
> shot switch

Bitchat is off until you turn it on. In Apps, hold the Messages tile: its page has one switch, **Bitchat**.

- Off: Bitchat has no card and no place in the list of protocols, and nothing of it runs.
- On: it's one of Messages' protocols, to choose like White Noise.
- The page says why it's a switch: Bitchat's security on the CyberSlate isn't proven. Turn it on only when you mean to
  use it.
- Turn it off while Bitchat is the protocol in use and nothing is chosen any more: Messages asks again.
- **Open** opens Messages.

## White Noise

> tap 379 940
> wait 1
> tap 379 430
> wait 2
> shot chats

Chats with people who use White Noise on their phones, one person or a group. The messages are encrypted (MLS) and
travel over Nostr relays, so White Noise needs Wi-Fi.

### Setting it up, once

The first time, White Noise makes this Kindle's key from a scribble. Nothing is typed: no name, no password.

- **Make this Kindle's key**: scribble in the box with a finger until the bar under it is full, then lift. The key is
  made from your strokes, their timing and the Kindle's own randomness.
- **Setting up White Noise…** follows while the key is published to the relays. It says **Waiting for Wi-Fi…** until
  there's a connection.
- **That didn't work** shows the reason and **Try again**.
- The key stays on this Kindle. Others see the Kindle as **Kindle**.
- You can't bring a key you already have, or change the name, from the Kindle.

### The chats

- A row for each chat: its name, the last message and who wrote it, when (a time today, then **Yesterday**, then the
  date) and a black count of what you haven't read.
- Your own last message starts **You:** with a mark: a clock while it's still going out, a tick once it's sent.
  **Not sent:** with a **!** means it failed: open the chat to send it again.
- **Invitation: tap to open**: someone has invited you to a chat. Tapping it accepts.
- With more than nine chats the list turns into pages, eight a page: swipe, or tap either side of the page mark at
  the bottom. It holds sixty chats.
- **No chats yet** comes with a **Show my code** button.
- A black note at the bottom says when White Noise isn't connected: **Starting White Noise…**, **Connecting to
  relays…** or **Offline · sends when connected**. Nothing waits for it: the list is the one last seen, and you can
  open a chat and write.

### My code

> tap 488 44
> wait 1
> shot code
> tap 44 44
> wait 1

**My code** shows this Kindle's code. A chat starts from a phone: in White Noise there, New chat › Scan QR Code, and
scan this. Under the code is the Kindle's public key (npub).

There's no New chat on the Kindle: you can't start a chat or invite anyone from it.

### A chat

Tap a chat to open it.

- Your messages are in dotted bubbles on the right. The others' are plain text on the left, under the sender's name
  and the time, with their Markdown formatting (bold, lists).
- A line marks each new day (**Today**, **Yesterday**, a weekday, a date). **New messages** sits above the first one
  you haven't read, and the chat opens there. Opening a chat marks it read.
- A reply shows the message it answers as a grey line above it. A changed message says **edited**.
- Under each of yours: the time and a tick once a relay has it. Until then **Sending…**, or **Waiting for
  connection** while no relay is connected.
- **Not sent · tap to retry**: tap it and it's sent again, never twice. **Not sent · tap to edit** (rare): tap it and
  the text is back in the box.
- There's no "delivered" and no "read": White Noise has no such marks.
- Type in **Message** at the bottom; the round arrow sends. The box grows to four lines. Sending works offline: the
  message is kept and goes when the connection is back.
- Drag to scroll. A round **↓** comes back to the newest. At the top, **Earlier messages…** brings older ones, up to
  the 200 newest of the chat.
- Tap the messages to put the keyboard away. What you typed and didn't send is still in the box when you come back
  to the chat; only the chat you were in last keeps one.

### What it does by itself, and what it can't

- White Noise needs Wi-Fi: opening it turns Wi-Fi on when it can. Without it, White Noise shows what it last had.
- Closing it with **✕** stops White Noise. Messages still going out are sent first.
- While it's closed, messages arrive only with a sync (**Sync** in the control center). The Messages tile then shows
  how many are unread, invitations included. There are no alerts and no sounds.
- Text only, 4,000 bytes a message. From the Kindle you can't send pictures, answer one message in particular, react,
  change or delete what you sent, or leave a chat.

## Changing the protocol

> tap 200 44
> wait 1
> shot menu

The protocol's name at the top is a button. Tap it for **Messaging protocol**: the protocols, the one in use ticked.

- Tap the other one: this one closes and that one opens in its place. Messages opens that one from now on.
- Closing White Noise this way stops it; closing Bitchat leaves the mesh and forgets its messages.
- A tap outside the list, or on the ticked one, just closes it.
- With Bitchat off the list has White Noise alone.

## Bitchat

> tap 379 326
> wait 2

The bitchat phone app's Bluetooth chat: who's near, one public chat with all of them, and private chats with each. No
internet, no account, no Wi-Fi. The Kindle links to one phone running bitchat within reach and talks to everyone else
through it, so at least one such phone has to be near.

The line under the header says where things are:

- **Looking for bitchat phones nearby…**, **Connecting to a phone…**, then **Connected · 4 people nearby**.
- **The phone went away · looking again…** when the link is lost.
- **Bluetooth didn't answer · tap to try again** and **Bitchat stopped · tap to start it again**: tap the line.
- **You:** and your name, at the right. Tap it to change the name.

The names under it are the people within reach. Tap one for a private chat.

- The phone the Kindle is linked to comes first, in a thicker outline.
- A padlock: your private chat with them is encrypted. A dot: a private message you haven't read.
- Grey: gone out of reach, with a private chat still here.
- Two people with the same name get **#** and the start of their ID.
- **No one nearby yet** until someone is. The names take two rows at most.

The public chat:

- What you write in **Message everyone nearby** goes to everyone near who runs bitchat. It isn't private.
- **unverified** beside a name: that person's key isn't proven yet. **disputed**: two keys claim to be them.
- Under yours: **Sends when a phone is near** when you wrote it before a link, **Sending…**, then the time alone once
  it's out. **Not sent** if it couldn't go.
- 1,000 bytes a message.

### A private chat

- The line under the name says **Encrypted**, with a padlock and the start of the other side's key fingerprint, once
  a message has gone or come. Before that: **Not encrypted yet · it will be once a message goes**. Also **Securing
  the chat…** and **Not nearby right now**.
- Under yours: **Sending…**, then **Delivered**, then **Read**. **Not delivered** if it failed.
- Opening the chat tells the other side you've read their messages.
- 240 bytes a message.

### Your name

> tap 640 106
> wait 1
> shot name
> tap 44 44
> wait 1

What bitchat phones nearby show for this Kindle: up to 29 letters, then **Save**. It's "kindle" until you set one.

### Wipe everything

Tap three times quickly on the empty part of the header beside **Bitchat** (in a private chat: on the name).
**Wipe everything?** asks first.

- **Wipe** removes every message, the people seen, what you were typing, your name and this Kindle's Bitchat
  identity. Phones nearby then see a new peer, named anon and four digits.
- **Cancel**, or a tap anywhere else, keeps everything.

### What it does by itself, and what it can't

- Messages live in memory only. Closing Bitchat with **✕**, or changing to White Noise, forgets them all. Your name
  and the Kindle's identity stay.
- Closing Bitchat says goodbye to the mesh and drops the link.
- It keeps 300 messages (the oldest make room) and 64 people at a time.
- Text only. No channels, no pictures, no files.
