/*
 * call.h — a spoken call through the headset, for whoever starts one (call.c).
 * One call at a time on the slate. With Claude: the caller says who Claude is and what the call is for (prompt),
 * what it can do (tools) and gets every line of the call back; cyberslate-butler does the audio, the ears, the voice and
 * the turns. With one of ABVStudio's voices (`contact`): a full-duplex
 * speech model answers, listening and talking at once; cyberslate-duplex carries the sound both ways. No prompt, no
 * tools, nothing typed: the Studio knows the contact.
 */
#ifndef CALL_H
#define CALL_H
#include <stddef.h>

/* WHAT, V: "state" listening|hearing|thinking|speaking (a Studio voice: ringing|listening|speaking) · "you" TEXT (heard, or the `first` handed) · "typed" TEXT
 * (call_say's) · "heard" TEXT (a held phrase written out, after call_pause: kept for call_send) · "agent" TEXT (a sentence as it starts to be said) · "cut" (you cut in: what was being said stops) ·
 * "tool" `ID NAME JSON` (Claude called one of the caller's tools: do it, answer with call_tool_result) · "err" TEXT ·
 * "ending" (hanging up) · "ended" (over: the last line, always) · "wave" `L B0 … B19` (asked for with CallOpts.wave:
 * what the microphone hears, every 0.18 s all the call: vglyph.h draws it) · "unheard" (push to talk: a phrase sent held
 * no voice) */
typedef void (*CallLine)(const char *what, const char *v, void *ctx);
typedef struct {
	const char *owner;    /* who starts it, for the log and the refusals ("Voice mode", a Python app's name) */
	const char *model;    /* claude-…, or one of the Studio's (llm.env's endpoint: its tools given as Claude's all the
				 same, turned into chat completions' here); NULL: call_defaults' */
	const char *voice;    /* one of the Studio's voice ids; NULL: call_defaults' */
	double speed;         /* 0.5–2; 0: call_defaults' */
	const char *prompt;   /* the caller's instructions, after the medium's rules (NULL: none) */
	const char *history;  /* optional JSONL of prior {"role","content"} turns to seed the call (NULL: fresh) */
	const char *tools;    /* a JSON array of Claude tools (NULL: none) */
	int can_end;          /* Claude may hang up itself (end_call) */
	int wave;             /* "wave" lines wanted (the caller shows the voice's glyph) */
	int ptt;              /* push to talk from the start (call_ptt: the caller's toggle) */
	int long_replies;     /* full, detailed answers (said and shown) instead of a phone call's short turns */
	const char *first;    /* the call's first turn, as if said (shown as yours); NULL: it starts by listening */
	const char *open;     /* … or a stage direction, not shown: Claude speaks first */
	const char *contact;  /* one of ABVStudio's voices instead of Claude: a contact's id in its Phone (the rest above unused) */
	const char *engine;   /* … answered by this model (haru, personaplex, moshi); NULL: the contact's own */
	const char *save_dir; /* durable folder for offline/untranscribed WAVs (never deleted on call exit); NULL: /var/tmp */
} CallOpts;
int call_reads_ahead(void);                            /* the Studio's model is given a turn's words as they are said */
void call_read_ahead(int on);                          /* … switched (Settings › Providers) */
int call_start(const CallOpts *o, CallLine cb, void *ctx, char *why, size_t n);   /* 0: refused, WHY a sentence to show */
void call_end(void);                                   /* hang up: "ending", then "ended" */
void call_end_sent(void);                              /* hand over: "sent" chime, keep SCO link for next opener */
void call_tick(void);                                  /* (cyberslate's tick) a helper that won't end is stopped */
void call_say(const char *text);                       /* a typed turn: answered aloud as speech is */
void call_speed(double f);                             /* from the next sentence on */
int call_voice(const char *id);                        /* switch Studio TTS voice live; 1 if sent to active call */
int call_sample(const char *text);                     /* play a short preview over the active SCO link (not in transcript) */
void call_vol_pip(int vol127);                         /* soft volume-change pip over SCO, only when call is silent */
void call_mute(int on);                                /* a Studio voice's call: silence is sent instead of the mic */
void call_ptt(int on);                                 /* push to talk on (the voice alone starts no turn) or off */
void call_continuous(int on);                          /* continuous explicit-send mode (enables 3-word barge-in) */
void call_talk(void);                                  /* … a phrase begins now (an answer being said stops) */
void call_cut(void);                                   /* stop an active reply back to listening (without opening mic) */
void call_pause(void);                                 /* … and ends, written out (`heard`), not answered: say more */
void call_send(void);                                  /* … and what was said is answered (a phrase being heard ends) */
void call_retry(void);                                 /* retry any locally saved audio chunks right away */
void call_play_wav(const char *path);                  /* play a 16 kHz mono WAV over the active SCO link */
void call_play_wav_stop(void);                         /* stop active SCO WAV playback */
void call_context(const char *text);                   /* silent screen-state note folded into the next user turn */
void call_reset(const char *prompt);                   /* clear conversation history in-session without dropping SCO */
int call_model_ok(const char *m);                      /* a model id the call takes (letters, digits, _ . : / -) */
void call_tool_result(const char *id, const char *text);
int call_busy(void);                                   /* a call is on, whoever's */
int call_mic_hot(void);                                /* a call is actively listening on the mic (unmuted) */
/* Borrow the active call's already-open SCO mic for keyboard dictation (dictate.c) without closing SCO or ending the
 * call. LINE carries the same payloads as cyberslate-mic ("rec", "wave …", "done S", "err TEXT"). */
typedef void (*CallDictLine)(const char *line);
int call_dictate_start(const char *wav, int max_s, CallDictLine cb);   /* 1: borrowed; 0: no active call */
void call_dictate_stop(void);
void call_dictate_cancel(void);
void call_defaults(char *model, size_t mn, char *voice, size_t vn, double *speed);   /* a call's defaults: the default model, the read-aloud voice and speed (butler.conf) */
extern const char *call_cmd;                           /* cyberslate-butler (set by cyberslate); NULL: none here */
extern const char *talk_cmd;                           /* cyberslate-duplex, a Studio voice's call; NULL: none here */
#endif
