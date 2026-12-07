# Providers

Where the CyberSlate's AI comes from, to read at a glance. Every AI feature (the Agent, voice memos' words and
briefs, read-aloud voices, Storytime, Photos, the apps you build) uses **your own server**: an ABVStudio you run on
your own computer. Nothing here is typed: the address and keys are set in **Web Config**.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

<img src="img/providers-where.png" width="268">

Apps › Settings › **Providers**.

## The screen

<img src="img/providers-providers.png" width="268">

The values in this picture are samples. **‹** goes back.

YOUR AI SERVER · ABVSTUDIO, marked **Self-hosted**:

- **Address**: the server the Kindle talks to.
- **Key**: the last four characters of its key, or **Not set**.
- **Status**: whether it answers, and how many of its model servers are up. It is asked each time the screen opens,
  over Wi-Fi, without the key; **No Wi-Fi** when there is none.
- **Default model**: the model every new chat, call and app starts on. A tap opens the list of your server's models
  to choose another; that choice stays until you change it (it is the Agent's **Default model** too).
- **Models**: how many models your server offers. A tap lists them, by name, with the default marked.

WHAT IT ANSWERS: the Agent and apps, **Transcription** (a voice memo's words), **Voices** (reading aloud) and
**Storytime, Photos**. Each says **This server**, or another address if it was set to one; transcription and voices
add **ready** or **not running** from the server's own answer.

OTHER PROVIDERS:

- **Anthropic**: its key's last four characters, if there is one. Claude answers only a chat (or a build in Vibe
  code) you pick a Claude model for; the next new chat is back on your server's default.
- **Web search**: the search service the Agent's web tool uses, and whether its key is set.

Providers of other kinds (transcription, voices or pictures from another service) aren't offered yet.

## Its models

<img src="img/providers-models.png" width="268">

Your server's models as it lists them: each name, its id under it, **default** beside the one new chats start on.
