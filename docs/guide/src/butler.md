# Butler

Talk with Claude through your headphones, the way you would on a phone call: you speak, it answers aloud, and you can
talk over it whenever you like. No buttons while you talk.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

> app butler
> wait 1
> shot call

## A call

Tap the round **Call** button. A beep in your headphones says the call has begun, and Butler greets you. Then just
talk. The line under the button says what it is doing:

- **Listening**: say something whenever you like.
- **Hearing you**: it hears you talking; when you pause, it takes that as the end of what you said.
- **Thinking**: Claude is writing its answer.
- **Speaking: talk to cut in**: it is answering. Start talking and it stops at once and listens to you; what it hadn't
  said yet is dropped, and Claude knows you cut in.

What you said and what it answered appear below as they happen. Tap the button again (now black) to end the call; two
beeps say it has ended. Leaving the screen ends the call too.

## How it works, and its limits

- Claude hears and speaks through other services: what you say goes to ABVStudio to be written out, Claude answers in
  text, and ABVStudio's voice speaks each sentence as soon as Claude has written it. Claude's own service has no voice
  of its own to use. Expect a pause of a few seconds between the end of what you say and the start of the answer.
- The sound is phone-call quality, both ways.
- It needs Wi-Fi, the headset mic (hold **Bluetooth** in Utilities: **Headset mic**), headphones connected for calls, a Claude
  key (`claude.env`, as for the Bot) and ABVStudio's key (the Bot's `llm.env`).
- A call is only kept while it lasts: Butler starts fresh each time.
- Claude's use is billed to the account of the Claude key.

## The app's page

> app apps:info:butler
> wait 1
> shot settings

A call runs on **the Studio's default model** (Qwen4 MoE, on your own server) unless you pick another for that chat:
nothing is sent to a paid or third-party model unless you choose it.
