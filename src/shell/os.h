/*
 * os.h — Narrow OS service boundary exposed to C applications (src/apps/).
 *
 * Applications talk to hardware, orientation, the mic light, the audio and its volume, media buttons, sleep, Wi-Fi,
 * Bluetooth, a phone's files, transcripts, the models, slow work in a child and other apps strictly through these typed
 * OS services — never raw daemon command strings or /sys/.
 */
#ifndef CYBERSLATE_OS_H
#define CYBERSLATE_OS_H
#include <stddef.h>

#include "helper.h"
#include "ui.h"

/* ---- Display & Orientation (src/toolkit/ui.c) ---- */
enum {
	OS_ORIENT_LANDSCAPE   = 0,   /* buttons on bottom edge (1680x1264, primary OS mode) */
	OS_ORIENT_PORTRAIT_RH = 1,   /* buttons on right edge (1264x1680) */
	OS_ORIENT_PORTRAIT_LH = 3,   /* buttons on left edge (1264x1680) */
};
int os_display_orient(void);
int os_display_set_orient(int orient);

/* ---- Mic light (src/boot/light.c) ---- */
void os_mic_sync(void);
/* The night's hours have begun or ended, as Night Shift decides them. What the light does in them (never under 1,
 * the night's own warmth: WARMTH 0…, or < 0 for the day's) is the power daemon's. */
void os_light_night(int on, int warmth);

/* ---- The Light card (src/shell/player_ui.c) ---- */
/* No app sets the light: its level is the owner's. An app with a Light button (Books) shows the system's card, − level +
 * and Dark mode, in an overlay Screen of its own, its top at Y; what a finger on it does is the system's. _open in the
 * Screen's enter; _event: 0 a tap outside it (the app pops), 1 its own, or nothing. */
void os_light_card_open(void);
Rect os_light_card_area(double y);
void os_light_card_draw(double y);
int os_light_card_event(const Ev *e);

/* ---- Sleep (src/shell/power_state.c, src/boot/awake.c) ---- */
/* 0 from a sleep's beginning to its wake. Bluetooth is up for a while yet as a sleep begins: a player does nothing with a
 * button it hears then */
int os_awake(void);
/* The owner's sleep timer has run out in the player WHO, and what it played has stopped: the slate sleeps. The owner
 * asked for this sleep, on the player's Sleep timer card; it is the only one an app brings about. WHY: what ran out,
 * for the log ("the sleep timer") */
void os_sleep_timer_over(const char *who, const char *why);

/* ---- Accelerometer (KX122 / Linux input sysfs, screen frame) ---- */
/* Reads 3-axis acceleration in g:
 *   gx: +right / -left along screen width
 *   gy: +down  / -up   along screen height
 *   gz: perpendicular  (-1.0 g when lying flat face-up)
 * Returns 0 on success, -1 when no accelerometer is available. */
int os_accel_read(double *gx, double *gy, double *gz);

/* ---- Media Session (src/shell/media_session.c) ---- */
enum {
	OS_MEDIA_TOGGLE    = 0,   /* AVRCP single-button toggle */
	OS_MEDIA_PAUSE     = 1,   /* idempotent Pause (paused stays paused) */
	OS_MEDIA_STOP      = 2,   /* Stop / Pause */
	OS_MEDIA_SKIP_FWD  = 3,   /* AVRCP Next / >> */
	OS_MEDIA_SKIP_BACK = 4,   /* AVRCP Prev / << */
	OS_MEDIA_PLAY      = 5,   /* idempotent Play (playing stays playing) */
	OS_MEDIA_SEEK_FWD  = 6,   /* >> time skip forward (never changes tracks) */
	OS_MEDIA_SEEK_BACK = 7,   /* << time skip back (never changes tracks) */
};
int os_media_is_playing(void);
/* One player sounds at a time. A player asks for the audio before it starts or plays on, as PLAYER, its own row
 * (os_player, below): every other one, a C app's or a Python app's, stops. WHO: its name, for the log. There is nothing
 * to give back: a player that has stopped has let go. */
typedef struct OsPlayer OsPlayer;
void os_audio_claim(const char *who, const OsPlayer *player);
/* The helper program cyberslate-NAME of the slate's own (NULL: this slate has none); ENV: the variable that names another
 * in its place, for the tests (NULL: none does) */
const char *os_program(const char *name, const char *env);
/* The volume of what a player plays, 0–100. It is the headset's own when it reports one (the level its buttons change;
 * src/shell/headset.c), with the player's gain at full; else OWN, the player's own level, squared.
 *   os_vol_now    the level its pill shows
 *   os_vol_gain   the gain its program gets
 *   os_vol_step   a tap on − or + (DIR): 1 *OWN changed (the player sends its gain and saves it); 0 the headset's did */
int os_vol_now(int own);
float os_vol_gain(int own);
int os_vol_step(int *own, int dir);
/* A sound of the slate's own in the headset, over whatever plays or by itself: a page turned by a front button, a
 * screenshot taken. Nothing without a headset, and nothing while a microphone session has its link (that has cues of
 * its own). */
enum { OS_CLICK_PAGE, OS_CLICK_SHOT };
void os_click(int kind);
/* One of the slate's own front buttons, for whichever player has the audio (OS_MEDIA_…; 1: a player took it). The
 * player answers with its click, as it does a tap on its own screen, when the press changed something (not Play while
 * it plays), so that it is heard to have taken effect (the headset's buttons make their own sound): its button
 * handler reads os_media_by_hand. */
int os_media_press(int avrcp_code);
extern int os_media_by_hand;

/* ---- Wi-Fi Network & Radio Policy (src/boot/{daemon_cli,wifi,wifi_need,radio}.c) ---- */
int os_net_available(void);
int os_net_status(int *radio_out);
int os_net_online(void);
int os_net_ip(char *out, size_t n);
void os_net_auto_on(void);
void os_net_need(const char *who, double ms, int user);
const char *os_net_mode_held(void);
int os_net_held(void);                               /* the owner switched Wi-Fi off: nothing turns it on by itself */
/* What to say where the network was wanted and is not there: "MODE: Wi-Fi is off" under a radio mode, else OTHERWISE */
const char *os_net_off_say(const char *otherwise);
void os_net_reached(void);                           /* an app just reached the internet itself: the icon need not check */
void os_net_check(void);                             /* an app could not reach what it needs: the internet is checked now */
/* Settings › Wi-Fi's own, the system's page: the radio off; a network being joined by hand (nothing else asks for one
 * meanwhile); the owner's own switch, on or off, told to what needs the network */
void os_net_off(const char *why);
void os_net_joining(int active);
void os_net_user_switch(int on);
int os_net_on(void);
int os_net_ensure(void);
/* A scan asked of the radio: of every channel, or of FREQS only ("2437,5180", MHz). 0: asked; 1: one is running, so
 * not; -1: there is no radio to ask (off, or coming on) */
int os_net_scan(const char *freqs);
int os_net_join(int netid);
int os_net_reconnect(int netid);
int os_net_forget(int netid);
int os_net_add_file(const char *path, char *reply, size_t n);
int os_net_dump(char *out, size_t n);
/* What the radio hears, for an app that measures it (Hotspot Hunt). An access point: its address, its name (none:
 * hidden), its channel (MHz), its level (dBm), the seconds since it was heard, and TSF, its own clock at the beacon
 * the level was read from: the same TSF is the same reading. os_net_heard: every one the radio has, up to MAX of them
 * (how many; -1: nothing answers); with N > 0 (32 at the most), the first N of B read again, each by its bssid (how
 * many answered). os_net_ssid: the network joined, by name (0: none). */
typedef struct { char bssid[18], ssid[33], tsf[24]; int freq, level, age; } OsNetBss;
int os_net_heard(OsNetBss *b, int n, int max);
int os_net_ssid(char *out, size_t n);
/* A sync of everything (src/shell/statusrow.c), which turns Wi-Fi on for itself, if the last is 6 h old or more; nothing
 * while the owner holds Wi-Fi off */
void os_sync_if_stale(void);
/* The slate's own network (src/runtime/ownnet.c), for a screen whose page a phone opens where there is no Wi-Fi: ON for
 * WHO ("audiobooks") from the screen's opening to its close. Its state: -1 failed (WHY), 0 off, 1 starting, 2 up, with
 * its name, its password and the slate's address on it */
typedef struct { int state; char ssid[64], psk[32], ip[64], why[200]; } OsOwnNet;
void os_ownnet(int on, const char *who);
const OsOwnNet *os_ownnet_state(void);

int os_radio_mode(void);
long os_radio_mode_since(void);
void os_radio_mode_set(int mode, const char *who);

/* ---- Bluetooth Service (src/boot/daemon_cli.c) ---- */
int os_bt_available(void);
const char *os_bt_mode_held(void);
int os_bt_set_radio(int on);
int os_bt_scan(int secs);
int os_bt_scan_stop(void);
int os_bt_pair(const char *addr);
int os_bt_connect(const char *addr, int slot);   /* slot <= 0: auto */
int os_bt_disconnect(const char *addr);
int os_bt_forget(const char *addr);
int os_bt_route(const char *mode);               /* "both" | "1" | "2" */
int os_bt_swap(void);
int os_bt_pin(int slot, const char *addr_or_none);
int os_bt_dump(char *out, size_t n);

/* ---- Standby (src/shell/standby.c; docs/device-contract.md) ---- */
int slate_standby(void);                 /* 1 while the slate is in standby: a face is up, a finger does nothing */
/* The face of the app in front (a player, a timer), in place of the system's: used while ON() says so. DRAW fills the
 * screen down to standby_face_h() (under it is the front buttons' dock, the system's); LOOK changes when it should
 * be drawn again. Given once, as the app is set up. */
typedef struct {
	int (*on)(void);
	void (*draw)(void);
	long (*look)(void);
	void (*skips)(int *back_s, int *fwd_s);   /* a player's: the seconds a front button pressed twice skips (NULL: no skips) */
} StandbyFace;
void standby_face(const StandbyFace *f);
double standby_face_h(void);
/* Work that goes on with nobody touching (a download, an upload, a relay): said while it runs, at least every 30 s, it
 * stays a standby from sleeping for as long as it runs (src/boot/awake.c: a job). Not for a screen that is only open. */
void awake_working(const char *why);
/* ---- The dock (src/shell/standby.c): what the two front buttons do on this screen, drawn over them ----
 * A screen whose pages or player the front buttons work draws the dock as the last thing of its draw. Over each
 * button, from the middle out: a press, two quick presses (one pill), and at the edge a hold (a pill of its own). Left
 * held is the system's everywhere, a voice memo: HOLD names it on this screen ("Record" if NULL; "+ New" in Journal,
 * where it makes an entry). It comes in two sizes:
 *   whole   a player's and a screen's own places: the dock standby shows, in the same place, so going to standby and
 *           back moves nothing of it; awake a place also answers a finger. The screen is laid out above dock_top().
 *   marks   a screen that turns pages (a list, a book's page): the same places at half the size, low on the edge,
 *           saying what the buttons do and answering no finger. The screen is laid out above dock_marks_top().
 * Upright, where the buttons are at the screen's side, there are no places: only where a screen is in its pages. */
double dock_top(void);
double dock_marks_top(void);
/* marks: ‹ Page · the page of how many · Page ›. PAGES 0: pages without end (a calendar's weeks): no place is said.
 * PAGE < 0: a page that is read: where it is is not said here, and the marks are grey */
void dock_pages(int page, int pages, const char *hold);
void dock_player(int playing, int back_s, int fwd_s, const char *hold); /* whole: Pause, Play; pressed twice, the skips (0: none) */
/* … or whole, place by place ([left | right][press | two presses | hold]; no label: no place). KEY: the place is the screen's
 * own, and the button pressed so sends it that key (NULL: what the button does everywhere: a page, the player's
 * pause and play, the system's holds). ICON: r record · p pause · t play · b f skips · < > a page · u send · x end ·
 * + new · 0 none. NOW: 0 grey, not at the moment · 1 · 2 the press expected next. BETWEEN: "2/7", the page. */
typedef struct { const char *label; char icon, now; const char *key; } DockSpec;
void dock_cells(const DockSpec cells[2][3], const char *between);
/* A voice session shown in standby draws the system's dock at the foot of its screen (the lowest 86 units): what the two
 * front buttons do now. TURN: "rec" (the microphone is open), "muted" (shut in the middle of the owner's turn), "ans"
 * (the agent is answering), "idle" (the owner's turn, nothing said yet); ACT: one word for what the right button's
 * press does with what was said ("Save", "Send"), or "" when there is nothing to do it with. The holds are the
 * system's: left a new recording, right the exchange put away. A quick note's page draws it too (TURN "note"): the
 * presses turn its pages (ACT: which has a page to turn to, "<" one before and ">" one after; the other is grey),
 * and the right button held saves it. */
void standby_dock(const char *turn, const char *act);

/* ---- Speech, the way to a chat, and the parts the players share (src/runtime/speak.c, chatdoor.c,
 *      src/shell/player_ui.c): each service's own header ---- */
#include "chatdoor.h"
#include "player_ui.h"
#include "speak.h"
/* ---- A player (src/shell/media_session.c) ----
 * What an app that plays is to the system: one row, given once as the app is set up. The headset's buttons and the
 * slate's own, standby, a screenshot's Bookmark, the control center's play row, the sync and what keeps the slate awake
 * all ask the rows, and none of them knows the app. From FACE on a field may be NULL: it has none. */
struct OsPlayer {
	const char *name;                    /* what sounds, as the log says it ("Pink Noise") */
	int (*state)(void);                  /* 1 it sounds, 2 it is paused, 0 neither */
	void (*release)(void);               /* another takes the headphones: it stops, its place kept, and its program ends */
	int (*button)(int b);                /* OS_MEDIA_…, the headset's or a front button: 1 it took it */
	int (*runs)(void);                   /* its program runs, sounding or not: it has the headphones */
	const StandbyFace *face;             /* standby's while it is in front (standby_face) */
	int (*bookmark)(int dry);            /* a bookmark where it is now: 1 made, 0 nothing is in it; DRY: only whether there is */
	const char *(*fetching)(void);       /* its app fetches from the network, open or closed: said so ("… is fetching"); NULL: not */
	void (*sync)(void);                  /* the owner's sync of everything: what its app has to fetch too */
	void (*again)(const char *screen);   /* the shell has started again (a deploy) and SCREEN was in front: shown, if it is its */
	void (*quit)(void);                  /* the shell ends */
	/* The last played (player_now_playing), which the headset's Play and the control center's play row go on with. An app
	 * whose recordings play in it has these five, but for SHOW */
	const char *(*plays)(const char *app);   /* the name of the app APP, if its recordings play here; NULL: they don't */
	int (*holds)(const char *id);        /* the recording ID is in it now */
	void (*toggle)(void);                /* … paused, or played on */
	void (*show)(void);                  /* … and its screen comes to the front */
	/* L (its app, its id) put in it, that app opened: at its place, sounding if PLAY, or sounding from S seconds of the
	 * whole (< 0: its place). NULL: done; else why not */
	const char *(*open)(const PlayerLast *l, int play, double s);
};
void os_player(const OsPlayer *p);
/* A recording and the Agent (src/shell/cyberslate.c). One app at a time: each closes the one in front.
 *   os_chat_recording  Blank Slate about the recording TITLE, whose transcript's folder is DIR (begun if there is none):
 *                      CHAT NULL a new chat, "" the one in front, else the kept one with that id
 *   os_listen_at       the recording of the transcript DIR in its player, from S seconds of the whole (< 0: its place) */
void os_chat_recording(const char *dir, const char *title, const char *chat);
void os_listen_at(const char *dir, double s);

/* ---- Where books and audiobooks are kept, and the voices they are read in (src/runtime/bookdirs.c, voices.c;
 *      src/shell/voicepick.c): each service's own header ---- */
#include "bookdirs.h"
#include "voices.h"

/* ---- Files from a phone (src/runtime/localsend.c) ---- */
enum { LS_BOOK = 1, LS_AUDIO = 2, LS_IMAGE = 4, LS_TEXT = 8, LS_ANY = 16 };   /* the kinds a receive asks for, or'ed */
typedef struct {
	const char *who;       /* who asks, as the card says it: "Audiobooks" ("Audiobooks wants audio files"); NULL: no one by name */
	const char *kinds;     /* "audio", "book,image", "text", "any" (NULL: any): only files of these are taken */
	int max_files;         /* a send's files, at most (0: any number) */
	long long max_bytes;   /* a send's bytes, at most (0: any) */
	int auto_close;        /* 1: close automatically as soon as one text arrives (input-box paste) */
} LsAsk;
typedef struct {
	const char *path;      /* in the system's spool: to be moved (os_receive_move); a text (LS_TEXT): the file that holds it */
	int kind;              /* LS_BOOK, LS_AUDIO, LS_IMAGE (its name and its first bytes agree), LS_TEXT, 0: something else */
	const char *from;      /* the sender's name for itself */
} LsItem;
/* the card closed: N things came. WHY "done" (something came) | "cancel" | "timeout". Called as the card leaves:
 * file what is wanted and ask for a redraw, never push or pop. What isn't moved out of the spool is deleted after. */
typedef void (*ls_done_fn)(const LsItem *items, int n, const char *why, void *ctx);
/* The LocalSend card over the screen in front, for ASK; what came goes to DONE. 0: one is up already */
int os_receive(const LsAsk *ask, ls_done_fn done, void *ctx);
/* In DONE: SRC (an item's path) into DIR (made if missing) under its own name, never over a file ("name (2).ext").
 * 0: moved, DST where; -1 */
int os_receive_move(const char *src, const char *dir, char *dst, size_t n);
void os_receive_books(void);   /* the card for Books: what comes is filed in the library's folder by the system */
void os_receive_audiobooks(void);   /* … for Audiobooks: audio, filed as books */

/* ---- A recording's transcript (src/runtime/transcript.c) ----
 * Made by ABVStudio, one at a time, and kept in a folder of the recording's own (DIR): sentences.tsv, paper.md (its
 * paragraphs, each led by its time). KEY: the recording, as its app names it ("podcast:ID"). */
typedef struct { const char *path; double start_s; } TrFile;   /* a file of the recording, and where it starts in the whole */
enum { TR_NONE, TR_RUNNING, TR_DONE, TR_FAILED };
enum { TR_START_BUSY = -1, TR_START_NOKEY = -2, TR_START_FAILED = -3 };
void os_transcript_dir(const char *key, char *dir, size_t n);   /* KEY's folder (made by os_transcript_prepare) */
int os_transcript_prepare(const char *key, const char *title, const char *author, const char *app, const char *url,
			  const TrFile *f, int nf, double seconds, char *dir, size_t dn);   /* its meta and files; DIR its folder */
/* TR_…; running: PCT and what it does ("Sending") in WHY; failed: WHY (PCT, WHY: NULL if not wanted) */
int os_transcript_state(const char *dir, int *pct, char *why, size_t wn);
int os_transcript_start(const char *dir);        /* 0: begun (or running); TR_START_… */
int os_transcript_busy(void);                    /* one is being made, whichever recording's */
double os_transcript_time(const char *s);        /* a paragraph's time in seconds ("2:03…" is 123); -1 not a time */

/* ---- The models the slate asks (src/runtime/models.c, llm_core.c) ---- */
/* The Studio's models, from the list the slate keeps of them, up to MAX: how many. An app that shows them asks for the
 * list again as it opens (os_models_refresh: in the background, once in ten minutes at most; here by the next look). */
typedef struct { char id[80], name[80]; } OsModel;
int os_models(OsModel *o, int max);
void os_models_refresh(void);
void os_model_name(const char *id, char *o, size_t n);   /* a model's name; its id when the list has none for it */
/* The default model, which every chat starts on: its name (0: no model is set up), and the system's screen that chooses it */
int os_model_default(char *name, size_t n);
void os_model_default_open(void);

/* ---- A Python app (src/runtime/pyapp_catalog.c) ---- */
const char *os_app_name(const char *id);         /* its name; NULL: not installed */
/* Python app ID over the screen in front, which its close comes back to, at its own screen AT ("settings"; "": its first;
 * os_open goes to an app by itself). 0: not installed */
int os_app_open(const char *id, const char *at);

/* ---- The shell's own subcommands (src/shell/cyberslate.c: `cyberslate NAME …`) ----
 * Work too slow for the loop that this program does itself, in a child: a book read in, a feed parsed, an index built.
 * AV: the subcommand's name and its arguments, up to a NULL, as they are (they are quoted here).
 *   os_sub        its end told to FN, as spawn's (ui.h). PRE: shell words run before it in the same child, quoted by the
 *                 caller (NULL: none); where they fail it doesn't run, and FN gets their status
 *   os_sub_start  one that is spoken with, line by line, as helper_start's (helper.h): 1 = started */
pid_t os_sub(const char *pre, const char *const av[], job_fn fn, void *ctx);
int os_sub_start(Helper *h, const char *const av[]);

/* ---- The clock (src/runtime/ical.c) ---- */
long long os_day_start(long long t, int ndays);   /* the midnight, here, T's day began at (an epoch), NDAYS later */

/* ---- Navigation (src/shell/cyberslate.c, app_info.c) ---- */
void os_open(const char *target);
/* The app in front goes by the name ID in the battery's log: for an app of several (Messages' protocols) */
void os_front(const char *id);
int os_settings_page_up(void);   /* an app's page of settings (the header's ✦) is the screen in front */

#endif
