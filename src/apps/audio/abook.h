/*
 * abook.h — Audiobooks' books (abook.c): what is in AUDIOBOOKS_DIR (/mnt/us/audiobooks), named, timed and with covers.
 * The slow part (tags, durations, covers) is `abook-index`, run in a child; abook_load reads what it wrote, and each
 * book's place.
 */
#ifndef CYBERSLATE_ABOOK_H
#define CYBERSLATE_ABOOK_H

#include <stddef.h>

typedef struct { char *path, *name; double ms, start; } AbFile;   /* a chapter: a file, or a part of one from START (an M4B's) */
typedef struct { char *name; double ms; } AbChap;   /* a chapter marked inside a one-file book (a podcast's ID3 CHAP or a single M4A's chapters): its start */
typedef struct {
	char id[17];      /* its files' names and sizes, hashed: a moved or renamed folder keeps its place */
	char *dir, *title, *author, *cover;   /* cover: a picture's path ("" none) */
	AbFile *f;
	int nf;
	double ms;        /* the whole book */
	int file, finished;   /* the place (CYBERSLATE_HOME/audiobooks/<id>.state): file, ms in it */
	double at;
	long when;        /* last played (0: never) */
	AbChap *ch;       /* chapters inside its one file (Podcasts, single M4As), by start; NULL/0: none */
	int nch;
} AbBook;

const char *abook_root(void);          /* AUDIOBOOKS_DIR, else /mnt/us/audiobooks */
int abook_load(AbBook **out);          /* the indexed books, most recently played first (-1: no index yet) */
int abook_stale(void);                 /* the folder doesn't match the index: run abook-index */
void abook_free(AbBook *b, int n);
int id3_chapters(const char *path, AbChap **out);   /* an MP3's ID3v2 CHAP frames, by start (0: none); free with abook_chaps_free */
void abook_chaps_free(AbChap *c, int n);
void abook_save_place(const AbBook *b);
double abook_elapsed(const AbBook *b); /* the place, in ms from the book's start */
int abook_ext_ok(const char *path);    /* a file Audiobooks plays */
int abook_index_main(int argc, char **argv);   /* `abook-index`: (re)build the index */
int abook_serve_main(int argc, char **argv);   /* `abook-serve ROOT CODE [PORT]`: Add audiobooks' uploads (abook_serve.c) */

/* Audiobooks' player (app_audiobooks.c) for another app: Podcasts (app_podcasts.c) plays an episode as a book of one
 * file. The host keeps the places and says what plays next; the player offers Smart Speed and Voice Boost (Effects) and
 * the host's Notes. */
typedef struct {
	const char *name;                 /* the player's header ("Podcasts") */
	const char *conf;                 /* its settings: CYBERSLATE_HOME/config/CONF.conf (speed, volume, light, effects) */
	const char *dir;                  /* its bookmarks: CYBERSLATE_HOME/DIR/ID.marks */
	int clips;                        /* a bookmark keeps the minute around it as a sound of its own (CYBERSLATE_HOME/DIR/clips/):
					   * Podcasts, whose episodes are deleted once played */
	void (*place)(const AbBook *b);   /* the place, kept: every 10 s and at every stop */
	void (*ended)(const AbBook *b);   /* B played to its end (from a tick): the host may ab_play another */
	void (*notes)(void);              /* the player's Notes (NULL: none) */
	void (*saved)(double ms);         /* Smart Speed left MS more out */
	double (*saved_all)(void);        /* … and in all (the Effects card) */
	void (*tick)(void);               /* each tick of the player's screens (the host's downloads) */
	int (*busy)(void);                /* 1: no sleep when idle (a download) */
	/* the Add screen (ab_add_screen) for the host: `abook-serve DIR CODE PORT podcasts` (Podcasts' import page) */
	const char *add_title, *add_hint;
	void (*add_dir)(char *o, size_t n);      /* where the files go */
	const char *(*added)(const char *path);  /* a file came: what became of it (a line for the screen) */
	/* podcast sleep (ab_doze_screen; Audiobooks has it always): while it plays, the power button opens a screen of the
	 * artwork and three buttons instead of sleeping; again, back to the player. The host's `ended` sees ab_dozing() and
	 * lets the Kindle sleep */
	int doze;
	void (*doze_art)(const AbBook *b, char *o, size_t n);   /* the picture, as wide as the screen ("": the cover) */
	void (*url)(const AbBook *b, char *o, size_t n);        /* its address on the web ("" none: the AI button's transcript is
								 * then sent from here) */
} AbHost;
enum { AB_HOT_MINI = 60, AB_HOT_MINI_PLAY = 61 };   /* ab_draw_now's: the player, ⏯ */
void ab_use(const AbHost *h);         /* the app opening: its host (NULL: Audiobooks), its settings */
void ab_play(const AbBook *b);        /* B (copied) playing from its place */
void ab_cue(const AbBook *b);         /* B (copied) in the player, not playing: its pill offers ▶ */
void ab_play_at(const AbBook *b, int file, double ms);   /* jump to FILE at MS in B (e.g. bookmark/transcript), keeping return target */
int ab_dozing(void);                  /* the sleep screen (podcast sleep) is up */
void ab_power_key(void);              /* a tap of the power button (rossini): the sleep screen in, or out */
void ab_sleep_kindle(const char *why);   /* the Kindle sleeps (awake_sleep: "audiobooks: WHY: the Kindle sleeps") */
void ab_sleep_prep(void);                 /* (awake.c, before any sleep) the button given back, the sleep screen closed */
const AbBook *ab_now(void);           /* the book in the player (NULL: none) */
int ab_state(void);                   /* 0 stopped, 1 playing, 2 paused */
void ab_toggle_play(void);
void ab_toggle_play_tap(void);        /* toggle playback with tap click (header/mini-player ⏯) */
void ab_close(void);                  /* the app closing: the sound stops, the place kept, the player empty */
void ab_tick_all(void);               /* from the host's screens' ticks: the player's lines, the sleep timer */
int ab_ticking(void);                 /* the player runs */
int ab_media_button(int b);           /* route centralized AVRCP button 0..4 when active; 1 if handled */
int ab_tick_ms(void);                 /* a player screen's tick_ms now: 0 (1 s), 250 while something steps faster */
void ab_draw_now(const char *title);   /* after the header TITLE: the book in the player, centred in the header (clear of TITLE) */
void ab_cover_refresh(void);          /* drop cached player/pill/doze covers (e.g. after show artwork arrives) */
double ab_saved_now(void);            /* Smart Speed's ms left out of the book in the player since it opened */

/* Audiobooks › +: where books come from besides Wi-Fi, by hooks the system sets (NULL: not offered). The Kindle's own
 * network (ownnet.c): state -1 failed (why), 0 off, 1 starting, 2 up */
typedef struct AbNet { int state; char ssid[64], psk[32], ip[64], why[200]; } AbNet;
extern void (*audiobooks_youtube)(void);            /* YouTube's search (the Python app `youtube`) over the library */
extern void (*audiobooks_localsend)(void);          /* the LocalSend card, audio only (localsend.c): files from a phone's LocalSend app */
extern void (*audiobooks_ownnet)(int on);           /* the Kindle's own network: started (1), stopped (0) */
extern const AbNet *(*audiobooks_ownnet_state)(void);
void audiobooks_added(void);          /* (pyapp.c's add_audiobook) a book came in: the library looks again */
/* the AI button: opens the Agent about the recording in the player (DIR, transcript.c); CHAT_NAME NULL starts a new
 * chat (beginning transcription if needed), "" opens the current chat, or a filed name reopens that thread; NULL: no button */
extern void (*audiobooks_ai)(const char *dir, const char *title, const char *chat_name);
/* (apps.h's open-at, by time) book ID from S seconds of the whole; the player shown. NULL ok, else why not */
const char *audiobooks_open_at_s(const char *id, double s);
int ab_play_at_s(const AbBook *b, double s);   /* B from S seconds of the whole (its file found), the way back kept */
/* the Agent's picker, Listening: the recordings on the Kindle, and one's transcript folder made */
void audio_recordings(void (*add)(const char *key, const char *title, const char *sub, long when));
int audio_transcript_dir(const char *key, char *dir, size_t n);

#endif
