/*
 * cyberslate.h — CyberSlate internal interfaces shared across src/.
 */
#ifndef CYBERSLATE_H
#define CYBERSLATE_H
#include <time.h>

#include "apps.h"
#include "os.h"
#include "pyapp.h"

/* datepick.c */
void date_label(const char *ymd, char *o, size_t n);
void date_pick(char *ymd, int allow_none);
void date_pick_years(char *ymd, int allow_none);
void time_pick(int *min, int start, const char *title);
void icon_todo(double cx, double cy, double s, int g);

/* calsync.c: sync arrows in headers and control center */
void sync_icon(double cx, double cy, int step, int result);   /* step >= 0: spinning; result 1 ok, 0 err, -1 plain */
void calsync_setup(void), calsync_tick(void), calsync_repaint(void);

/* Journal (pyapps/journal) bridges */
void journal_voice_press(void);
int journal_image_path(char *p, size_t n);
void journal_quick_note_image(const char *path);
void icon_journal(double cx, double cy, double s, int g), icon_dreamcatcher(double cx, double cy, double s, int g);

/* tiles.c: shared app tile icons and dark-mode tile wrappers */
void icon_bitcoin_b(double cx, double cy, double s, int g);
void icon_utilities(double cx, double cy, double s, int g), icon_experiments(double cx, double cy, double s, int g);
void icon_wifi_tile(double cx, double cy, double s, int g);
void icon_battery_tile(double cx, double cy, double s, int g);
void dotted_frame(double cx, double cy, double s, double out);
void tile_dark_begin(void);
void tile_dark_end(double cx, double cy, double s, int dots);
extern int sleep_form;               /* C screen drawn as sleep screen, not opened interactively */

/* app_whitenoise.c: White Noise, one of Messages' protocols (through wnkit: device/whitenoise/wnkit.sh): the key from
 * a scribble, its QR, the chats, a chat */
extern Screen whitenoise_screen, whitenoise_chat_screen;
/* app_messages.c: Messages, one tile for White Noise and Bitchat: the first open's cards (nothing connects
 * until one is chosen), then the chosen one's screen, whose title (a pill) opens messages_menu, the popover to switch */
extern Screen messages_pick_screen, messages_menu_screen;
int messages_bitchat_on(void);   /* Bitchat turned on (the header's ✦ in Messages); off by default */
void messages_set_bitchat(int on);
const char *messages_proto(void);   /* the chosen protocol ("whitenoise", "bitchat"), "" before one is chosen */
void messages_menu(void);           /* the popover under the protocol's title */
void wn_bech32(const char *hrp, const unsigned char *data, size_t len, char *out);   /* (exposed for tests) */

/* app_papers.c: Papers (arXiv: the newest papers in the user's topics, read in the Reader, summarized and discussed
 * with the Agent), from Apps */
extern Screen papers_screen, papers_topics_screen, paper_screen;
/* papers_topics.c: the arXiv topics Papers follows (config/papers-topics.txt) */
#define FOLLOW_MAX 24   /* the topic menu's rows; past 12 it lays them two across */
int papers_followed(char out[][24], int max);   /* the ids followed, in the order chosen (the default eight if none set) */
const char *papers_cat_name(const char *id);    /* its name ("Machine learning"); NULL: not an arXiv category */
extern int papers_topics_rev;                   /* +1 at each change */
extern Screen papers_choose_screen;
/* the defaults set on Apps' app pages (hold an app) */
int storytime_minutes(void);
void storytime_set_minutes(int n);
void icon_quizme(double cx, double cy, double s, int g);

/* app_apps.c: Apps, what the swipe up opens (`cyberslate apps`): top bar (clock, wordmark, status slot),
 * 4-across paged grid (first-party apps ending with Settings, then Vibe code and vibe-coded apps) */
int apps_info(const char *id);   /* push app ID's Settings page (deep link apps:info:ID) */
extern Screen about_screen;   /* app_about.c: Settings › About, this build and this slate */
extern Screen providers_screen, providers_models_screen;   /* app_providers.c: Settings › Providers, the AI server */
void icon_providers(double cx, double cy, double s, int g);
void agent_default_model_open(void);   /* the Default model screen: the Studio's models; a tap sets every chat's (models.c) */
void icon_about(double cx, double cy, double s, int g);
extern Screen wordmark_screen;   /* app_apps.c: Settings › Wordmark, CYBERSLATE's face picked from a list */
void icon_wordmark(double cx, double cy, double s, int g);
void apps_wordmark_next(int draw);   /* cycle CYBERSLATE wordmark font; DRAW refreshes bar now */
int cyberslate_awake(void);             /* 0 from sleep power 1 until wake repaint */
void apps_page_head(const char *id, int hot_open);   /* (app_apps.c) the top row of app ID's page: tile, name, a small Open (for a page a Python app draws) */
extern Screen apps_screen, settings_screen, experiments_screen, app_info_screen;   /* (app_info_screen: an app's Settings, from holding it) */
/* The table of apps (app_apps.c APPS_). id: what `cyberslate ID`, cyberslate_open(ID) and `kobo-startup.sh app ID` take; name, what, icon:
 * its tile; util: 0 on Apps' grid, 1 in the Settings folder, 2 in the Beta folder, -1 no tile; screen: its first
 * screen (NULL: opened by code of its own: cyberslate_open, Apps); net: opening it turns Wi-Fi on if it's off; tick:
 * called each second whatever is in front (work that outlives its screens); online: called when Wi-Fi connects or drops
 * (both NULL for most) */
typedef struct {
	const char *id, *name, *what;
	void (*icon)(double cx, double cy, double s, int g);
	int util;
	Screen *screen;
	int net;
	void (*tick)(void), (*online)(void);
	/* its page of settings (the header's ✦ in it), under the tile and the name: SETTINGS draws its rows from Y with
	 * toolkit/settings.h's and returns the next y; SETTINGS_TAP takes a tap on one of them (1: it was its own).
	 * Both NULL: the page has only Open. Each app's are in its own file (docs/writing-an-app.md) */
	double (*settings)(double y);
	int (*settings_tap)(const Ev *e);
	const char *py_settings;   /* Python app settings screen deep link */
	int py;                    /* row built from app.json */
	const char *icon_ops;      /* … its own glyph as shapes (rapp_icon draws it); NULL with no ICON: its initial */
	int vibe;                  /* a vibe-coded app: on Apps' pages after the first-party ones, behind the Vibe code app, its tile an outline (app_apps.c) */
	const char *icon_svg;      /* … its own glyph as an SVG file (toolkit/svg.c draws it) */
	double making;             /* (a Python app) being written by the Vibe code app: how far, 0–1; a C row: 0, and never read */
	int unmade;                /* … with no code yet: a tap opens the Vibe code app on it */
} RApp;
void rapp_icon(const RApp *a, double cx, double cy, double s, int g);   /* its glyph, S across at (CX, CY), in G */
double messages_settings(double y), papers_settings(double y);
double audio_settings(double y), audiobooks_settings(double y), podcasts_settings(double y);
double reader_settings(double y), storytime_settings(double y);
int messages_settings_tap(const Ev *e), papers_settings_tap(const Ev *e);
int audio_settings_tap(const Ev *e), audiobooks_settings_tap(const Ev *e), podcasts_settings_tap(const Ev *e);
int reader_settings_tap(const Ev *e), storytime_settings_tap(const Ev *e);
const RApp *rapp(const char *id);   /* ID's row ("todo:3" is todo's), NULL if there is none */
void rapps_tick(void);               /* every row's tick (shell.c's, each second) */
void rapps_online(void);             /* every row's online (Wi-Fi connected or dropped) */
int rapp_list(char *out, size_t n);   /* the ids that open from the command line, "a|b|c" (the usage text) */
int rapps_n(void);                    /* the table's rows (app_apps.c) */
const RApp *rapp_at(int i);           /* row I */
/* app_hidden.c: Settings › Hidden apps, per slate (config/hidden.conf), and Cashu's tile glyph */
int app_hidden(const char *id);       /* 1: no tile, no tick or online (app_apps.c) */
int app_hideable(const char *id);     /* 0: the Kobo tile, Settings, Hidden apps */
void app_set_hidden(const char *id, int h);
extern Screen hidden_screen;
void icon_hidden(double cx, double cy, double s, int g), icon_cashu_tile(double cx, double cy, double s, int g);
extern Screen *wifi_app_screen;   /* (status.c: what its Wi-Fi row opens; the CyberSlate: wifinets_screen) */
extern Screen wifinet_screen;     /* (app_wifinets.c: a saved network's page) */
extern Screen wifinets_screen;    /* (app_wifinets.c: the CyberSlate's Wi-Fi, saved networks) */
extern int apps_depth;   /* Apps' place on the stack (0: not open): its apps' ✕ come back to it */
void icon_robot(double cx, double cy, double s, int g), icon_whitenoise(double cx, double cy, double s, int g);
void icon_bitchat(double cx, double cy, double s, int g), icon_messages(double cx, double cy, double s, int g);

/* statusrow.c: Apps' sync (the calendars and White Noise) and the front light, for status.c's panel */
void srow_enter(void);             /* Apps opened: the light read, a sync if the last is a day old */
void srow_resume(void);            /* Apps in front again: the same */
void srow_sync_now(void);          /* (the panel's Sync row) */
void srow_sync_tick(void);         /* (cyberslate.c's tick: the sync goes on while an app is in front) */
int srow_syncing(void), srow_sync_result(void), srow_sync_look(void);   /* result 1 ✓, 0 !, -1 none; look: a change = draw */
time_t srow_synced_at(void);       /* the last sync's time (0: none) */
void srow_on_sync_changed(void (*f)(void));
void light_read(void), light_set(int n);
int light_recall(void);                        /* the level as last known, without asking powerd (light.c) */
void light_read_bg(void (*changed)(void));     /* powerd asked in the background; CHANGED if it differs */
int light_level(void), light_max(void);
void light_icon(double cx, double cy, double s);   /* the level as a sun whose rays light up; off: a grey moon */
/* frontlight warmth (light.c, through cyberslate-powerd): -1 when the hardware has no warm channel */
int warmth_read(void), warmth_level(void), warmth_max(void), warmth_is_ref(void);
void warmth_set(int n), warmth_ref(int on, const char *who);
int wn_unread_count(void);         /* White Noise's unread messages, -1 if it isn't set up */
void icon_moon(double cx, double cy, double r, int g, int bg);   /* a crescent (BG: the colour around it) */

/* app_screensaver.c: Screensaver (Apps › Settings): Today, the Block Clock, an app's face, a photo, or the screen it slept on */
extern Screen screensaver_screen;
/* the power button, the CyberSlate's all the time (powermenu.c) */
extern Screen power_opts_screen, power_going_screen;   /* the power pop-up; the screen a restart or a power-off leaves */
/* Apps › Settings › Button (app_button.c): the hardware page-turn buttons' gestures */
/* the two front buttons (buttons.c) */
void pagebtn_event(int btn, int down);   /* btn: 0 left, 1 right; down: 1, then 0 */
int pagebtn_timeout(void);
void pagebtn_tick(void);
void pagebtn_reset(void);                /* a button that is down: its press is dropped (the state it was pressed in is over) */
int pagebtn_swapped(void);               /* the one setting: the left one turns to the next page, the right one back */
void pagebtn_swap(int on);
extern Screen button_screen;
void icon_button(double cx, double cy, double s, int g);
/* the power button's screenshot (screenshot.c): the screen copied, then what to do with it; Markup draws on it */
void screenshot_stage(void);
void screenshot_discard(void);
int screenshot_take(void);
extern Screen screenshot_screen, markup_screen;
void power_tap(void);            /* a tap (prog_powerkey): awake to standby, standby to awake (docs/device-contract.md) */
void power_held(void);           /* the button held: the power pop-up */
void power_released(void);       /* … and let go */
void power_glyph(double cx, double cy, double s, int g);   /* ⏻, S across */
int power_cards_away(const char *who);   /* WHO opens a screen: the control center, the power pop-up and a screenshot's card closed first (0: asleep, locked, turning off) */
void power_go_home(void);        /* return straight to Apps Home */
void power_take_screenshot(void);/* what is on the screen, taken at once, with its sound (both front buttons held) */
int screenshot_keep(void);       /* … in standby: taken and kept in Images' screenshots, no card (0: kept) */
void standby_say(const char *s); /* a line in the dock's place on standby's face for a few seconds */
void quick_note_press(void);    /* awake, the right front button held: a quick note over what is in front, or put away */
void standby_handled(const char *what);   /* in standby the slate was moved, touched or a front button pressed: the light is asked for */
void power_sleep_now(const char *why);   /* sleep directly (page-turn gesture) */
void power_sleeping(void);       /* (prog_sleeping) */
void power_woke(void);           /* (prog_woke) */
void power_menu_close(void);     /* (powermenu.c) the shortcuts and the screenshot closed */
/* standby.c: standby as the shell sees it. The state is cyberslate-powerd's: these ask it and hear from it. */
void standby_ask(const char *why);       /* awake → standby (a tap of the power button; the time untouched) */
void standby_wake(const char *why);      /* standby → awake, done by the time it returns */
void standby_began(const char *why);     /* (watchers.c) the daemon: `standby WHY` */
void standby_ended(const char *why);     /* (watchers.c) the daemon: `awake WHY` */
void standby_sleeping(void);             /* (power_state.c) a sleep is coming: the face goes before the sleep face is drawn */
void standby_lower(void), standby_raise(void);   /* around opening a screen in standby: it goes under the face */
enum { BTN_TAP, BTN_TWICE, BTN_HOLD };   /* how a front button is pressed: once, twice quickly, held (buttons.c) */
int standby_button_has(int w, int how);  /* (buttons.c) the dock has something for front button W pressed so, now */
void standby_button(int w, int how);     /* … and it is done */
void dock_fill(int w, double f);         /* … its hold's place on the dock drawn F full (0: let go), awake or in standby */
int dock_awake_has(int w, int how);      /* awake: the dock of the screen in front has a place for it (-1: that screen drew no dock) */
void dock_forget(Screen *s);             /* ui.c, before S is drawn: the dock it drew last goes */
int dock_pager(int page, int pages);     /* ui.c's pager at a screen's foot, drawn as the dock (1: the left one turns back) */
int dock_awake_live(int w, int how);     /* … and that place is not grey: pressed so, something comes of it */
int dock_awake_plays(void);              /* … and is a player's */
int dock_awake_key(int w, int how);      /* … its place names a key of the screen's own: sent, 1 */
void pagebtn_do(int w, int how);         /* a finger on a place of the awake dock: what the button does pressed so */
void standby_tick(void);                 /* (prog_tick) the face back when a voice session shown in standby has closed */
void standby_init(void);                 /* as the shell starts: a slate already in standby shows its face */
void standby_daemon_back(const char *st);   /* (power_state.c) the power daemon is there again after going, in the state ST */
void power_daemon_back(void);            /* (watchers.c) … its state, asleep, awake or standby, is taken for the shell's */
void display_conf_apply(void);           /* (app_display.c) config/display.conf's tap and flash settings, to the toolkit */
extern Screen standby_screen;
extern const StandbyFace ab_standby_face, reader_standby_face, pinknoise_standby_face;   /* the players' (each its own file) */
int awake_stays_text(char (*o)[120], int max);   /* (awake.c) what keeps a standby from sleeping, a line each */
/* awake.c: who keeps the slate awake, and the one owner of its sleeping by itself.
 * apps.txt: "hold: NAME on/off (why)", "awake: N min untouched, nothing playing: held by …/sleeps in M min",
 * "wake: by WHAT (raw)"; battery.tsv's BT LIGHT IDLE_s HOLD (battlog_more) through /tmp/cyberslate/awake */
int awake_sleep_min(void);         /* the one setting: minutes untouched before standby (5, 10, 15, 30) */
void awake_set_sleep_min(int m);
int awake_limit_s(void);           /* … in seconds (CYBERSLATE_IDLE_SLEEP_S in tests) */
int awake_holds_text(char (*o)[120], int max);   /* what keeps it awake now, a line each (Settings › Display) */
double awake_idle_left(void);      /* seconds until it sleeps by the setting alone, whatever holds it; ≤ 0: due */
void awake_init(void);       /* (prog_init, every process: battlog's columns, the wake's hooks) */
extern void (*awake_charger_hook)(int plugged);   /* the charger came (1) or went (0), seen awake (awake.c) */
void awake_charger(int on);   /* (watchers.c) the power daemon's word: on the charger (1), off it (0); -1: it is not heard */
void srow_sync_charger(void);   /* a sync of everything now, not the user's (statusrow.c: the charger's) */
void awake_tick(void);       /* (prog_tick, once a second) */
void awake_sleeping(void);   /* (prog_sleeping, `power 1`) */
void awake_woke(void);       /* (prog_woke, `power 0`) */
const char *awake_ssh_pidfile(void);   /* sshd's pid file (/var/run/kssh.pid; CYBERSLATE_SSH_PID in tests) */
const char *screensaver_mode_name(void);   /* the chosen sleep screen's name ("Today", "Block Clock", …) */
const char *screensaver_mode(void);   /* "today" (the default), "blockclock", "book" or "photo" (config/screensaver.conf) */
int screensaver_updates(void);        /* Updates while asleep: wakes a day, 0 (Off), 1 (midnight) or 4 (config: update=) */
void screensaver_set(const char *id);
void screensaver_photo_path(char *p, size_t n);   /* the Photo mode's picture: config/sleep-photo.jpg */
extern Screen sleepphoto_screen;      /* `cyberslate sleepscreen photo`: that picture filling the screen (cropped, no bars) */
extern Screen sleepblur_screen;       /* `cyberslate sleepscreen none`: the screen it went to sleep on, blurred (sleep_under) */
extern int screensaver_cols;          /* the cards across (3 on CyberSlate) */
double screensaver_updates_draw(double y);   /* Updates while asleep from Y (design units, MARGIN to MARGIN): where it ends */
int screensaver_updates_event(const Ev *e);  /* a tap on it: 1 (handled, redrawn) */
/* app_sync.c: Sync (Apps › Settings): Updates while asleep */
extern Screen sync_screen;
extern Screen display_screen;   /* (app_display.c) Settings › Display */
void icon_display(double cx, double cy, double s, int g);
void icon_sync(double cx, double cy, double s, int g);
void icon_screensaver(double cx, double cy, double s, int g);
/* startup.c: Start up (Apps › Settings): Kobo, or CyberSlate only (boot straight into CyberSlate with the stock UI
 * held back, the boot-once failsafe, and Settings › Kobo on demand) */
extern Screen startup_screen;
extern int startup_stay;        /* always 1: CyberSlate stays alive through sleep */
void startup_leave(void);
void startup_entered(void);
void startup_open_kobo(void);   /* Settings › Kobo: exit to stock Kobo Nickel UI */
int startup_power(int off);        /* the power pop-up's Restart / Power off, asked of the power daemon (1), or done here with none (0) */
void startup_power_self(int off);  /* … done here: runs kobo-startup.sh reboot|poweroff, and the shell ends */
void startup_note_frame(void);  /* boot-once failsafe: first live frame presented */
void startup_note_input(void);  /* boot-once failsafe: first real user touch/key/button handled */
void startup_heartbeat(unsigned beat); /* runtime watchdog: update /tmp/cyberslate/heartbeat while awake */
int startup_splash_run(const char *subtitle, const char *fifo_path, int timeout_s,
		       const char *const *lines, int nlines, const char *png_path);
void apps_wordmark_load(void);  /* load remembered CYBERSLATE wordmark font into CYBER */
/* The slate's own network, as its host tells the control center's Wi-Fi tile (status.c): WHO hosts it and what the tile
 * SAYS in the width it has (a name: "Web Config"; "Web Config…" while it comes up). A tap on the tile's switch opens
 * SCREEN, where the host's own Stop is (Piggyback); a host with none is asked about in a card, and END ends its
 * network: the host's screen says so */
typedef struct { const char *who, *says; Screen *screen; void (*end)(void); } WifiOwn;
/* app_webconfig.c, webconfig.c: Web Config (Settings): the settings from the phone's browser */
extern Screen webconfig_screen;
void icon_webconfig(double cx, double cy, double s, int g);
int webconfig_hosted(WifiOwn *o);   /* 1 and *O: it is on a network of the slate's own (Connect directly), up or coming up */
/* piggyback.c, piggyback_serve.c: Piggyback (Settings): a phone's mobile data carries the slate's requests,
 * through a page the phone opens on the slate's own network */
extern Screen piggyback_screen;
void icon_piggyback(double cx, double cy, double s, int g);
void piggyback_tick(void);
int piggyback_up(void);       /* its network is up, or coming up */
/* ownnet.c: the slate's own network for a screen's page (Audiobooks › + › Over the slate's own network, Cashu receive) */
struct AbNet;
void ownnet_onoff(int on);
void ownnet_onoff_for(int on, const char *who);
const struct AbNet *ownnet_state(void);
int ownnet_hosted(WifiOwn *o);   /* 1 and *O: its network is up, or coming up */
Screen *piggyback_status(const char **says);   /* up: its screen, and *SAYS what it is doing (the control center's Wi-Fi tile); NULL: off */
int piggyback_linked(void);   /* an allowed phone's page is polling: a request can go through it */
int piggyback_post_file(const char *url, const char *key, const char *file, const char *fields,
			void (*done)(int status, const char *out, void *ctx), void *ctx);   /* FILE posted to URL (multipart: `file`,
	and FIELDS "k=v&k=v") with KEY as its Bearer, by the phone: 1 = on its way, DONE(0, the answer | 1, why) later; 0: not linked */
int piggyback_serve_main(int argc, char **argv);
/* localsend_serve.c: the LocalSend receiver, a helper child */
int localsend_serve_main(int argc, char **argv);
enum { LS_BOOK = 1, LS_AUDIO = 2, LS_IMAGE = 4, LS_TEXT = 8, LS_ANY = 16 };   /* the kinds a receive asks for, or'ed */
int localsend_kind(const char *name);        /* a file's, by its name: LS_BOOK, LS_AUDIO, LS_IMAGE, or 0 (something else) */
int localsend_kinds(const char *list);       /* "audio,image" → LS_AUDIO | LS_IMAGE; "", "any", a word unknown: LS_ANY */
int localsend_looks(int kind, const char *name, const unsigned char *first, size_t n);   /* its first bytes (68 are enough) are of KIND */
/* localsend.c: the card any screen opens to be sent files from a phone's LocalSend app, and the LocalSend app (Settings) */
typedef struct {
	const char *who;       /* who asks, as the card says it: "Audiobooks" ("Audiobooks wants audio files"); NULL: no one by name */
	const char *kinds;     /* "audio", "book,image", "text", "any" (NULL: any): only files of these are taken */
	int max_files;         /* a send's files, at most (0: any number) */
	long long max_bytes;   /* a send's bytes, at most (0: any) */
	int auto_close;        /* 1: close automatically as soon as one text arrives (input-box paste) */
} LsAsk;
typedef struct {
	const char *path;      /* in the system's spool: to be moved (localsend_move); a text (LS_TEXT): the file that holds it */
	int kind;              /* LS_BOOK, LS_AUDIO, LS_IMAGE (its name and its first bytes agree), LS_TEXT, 0: something else */
	const char *from;      /* the sender's name for itself */
} LsItem;
/* the card closed: N things came. WHY "done" (something came) | "cancel" | "timeout". Called as the card leaves:
 * file what is wanted and ask for a redraw, never push or pop. What isn't moved out of the spool is deleted after. */
typedef void (*ls_done_fn)(const LsItem *items, int n, const char *why, void *ctx);
int localsend_receive(const LsAsk *ask, ls_done_fn done, void *ctx);   /* the card over the top screen; 0: one is up already */
int localsend_move(const char *src, const char *dir, char *dst, size_t n);   /* SRC into DIR (made if missing) under its own
	name, never over a file ("name (2).ext"); 0: moved, DST where; -1 */
void localsend_route(const LsItem *items, int n);   /* a DONE's whole work where things go to their usual places (and the app's list) */
void localsend_audiobooks(void);   /* the card for Audiobooks: audio files, filed as books (Audiobooks' + › LocalSend) */
void localsend_books(void);        /* … for Books: books, to the Reader's folder (its +) */
extern Screen localsend_screen, localsend_ask, localsend_app_screen;
int web_config_main(int argc, char **argv);

/* xfbink.c / host_stubs.c: direct /dev/fb0 dark mode (CYBERSLATE_EVDEV=1 / CYBERSLATE_NOWINDOW=1) */
int rb_dark_get(void);
int rb_dark_set(int on);

/* daemon_cli.c: the daemons' socket clients (-1 when a daemon's socket isn't there): cyberslate-powerd */
int powerd_active(void);
int powerd_cmd(const char *cmd, char *reply, size_t n);
int powerd_state(char *out, size_t n);
int powerd_charger(void);   /* its status's word: on the charger (1), off it (0); -1: it says none */
int powerd_subscribe_shell_fd(void);

/* … cyberslate-netd */
int netd_active(void);
int netd_cmd(const char *cmd, char *reply, size_t n);
int netd_status(int *radio, char *state, size_t sn, int *sig, char *ssid, size_t ssidn, char *ip, size_t ipn);
int netd_dump(char *out, size_t n);
int netd_heard(const char *bssids, char *out, size_t n);   /* "heard"'s lines: every access point, or those ("MAC MAC …") */
int netd_subscribe_fd(void);

/* … cyberslate-btd */
typedef struct {
	char addr[20], pin[20], name[64];
	int connected, a2dp, hfp, vol, batt, chg;
} BtdSlot;
int btd_active(void);
int btd_cmd(const char *cmd, char *reply, size_t n);
int btd_status(int *radio, int *btstate, int *nconn, char *route, size_t rn, int *sco_slot);
int btd_dump(char *out, size_t n);
int btd_read_slots(BtdSlot out[2], int *route_out, int *sco_out);
int btd_subscribe_fd(void);

/* shell.c: TEXT as a QR code, centred on CX, in a BOX-high square whose top is Y (Add audiobooks, Web Config) */
void qr_draw(const char *text, double cx, double y, double box);

/* status.c: SRC (the panel's size in greys, rows SSTRIDE apart; SRC_INV: 0 is white) blurred as the quick-settings
 * panel's backdrop is (8×8 blocks scaled back up), washed toward white by FADE (0–255): W × H fb bytes, malloc'd */
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade);

/* lockscreen.c: what a wake asks for in Apps mode: none (default), a 3 × 3 pattern, or a PIN (Settings › Unlock;
 * config/startup.conf lock=none|pattern|pin); back to sleep if not unlocked in 10 s */
extern Screen lock_screen, unlock_screen, unlock_set_screen, unlock_check_screen;
int lock_wanted(void);          /* a mode other than none */
extern int lock_pin;            /* PIN among Unlock's modes (set by prog_init) */
void lock_arm(void);            /* power 1: on top, for the wake */
void lock_woke(void);           /* power 0 (or started locked): the 10 s start */
int lock_showing(void);         /* the lock is on the stack: nothing may open over it (the headphones' Play) */
int lock_left_shown(void);      /* (as the shell starts) the shell before this one went while its lock was up */
void icon_unlock(double cx, double cy, double s, int g);
/* app_nightshift.c: Settings › Night Shift, dark mode by itself (sunset to sunrise, or set times) */
extern Screen nightshift_screen;
void nightshift_tick(void), nightshift_tick_now(void), icon_nightshift(double cx, double cy, double s, int g);
/* app_tickets.c: Tickets, notes for the agent that builds the CyberSlate (tools/vibecode.sh) */
extern Screen tickets_screen, ticket_screen, ticket_more_screen, tickets_new_screen, tickets_filed_screen;
/* status.c's control center, as the program wants it; its Sync row: statusrow.c's (srow_status_sync, cyberslate.c),
 * NULL none */
typedef struct {
	void (*now)(void);
	int (*busy)(void), (*result)(void), (*look)(void);   /* (srow_syncing, srow_sync_result, srow_sync_look) */
	time_t (*at)(void);
	void (*on_changed)(void (*f)(void));
	void (*icon)(double cx, double cy, int step, int result);
} StatusSync;
extern const StatusSync *status_sync, srow_status_sync;
/* optional two half-height buttons under the tiles, a third and two thirds wide (either alone: the row);
 * NAME NULL: no button */
typedef struct { const char *name, *sub; void (*act)(void); void (*icon)(double cx, double cy, double s, int g); } StatusBtn;
extern StatusBtn status_btn_third, status_btn_wide;
extern int (*wifi_own_net)(void);   /* wifi.c: the header's arcs stay still while the slate's own network is up */
extern int (*status_wifi_own)(WifiOwn *o);   /* status.c: the Wi-Fi tile while the slate hosts a network of its own: 1 and *O; 0: none */
extern int status_bt_first;        /* status.c: the tiles Bluetooth · Wi-Fi · SSH (the CyberSlate) */
extern int (*status_bt_linked)(void);   /* status.c: a device is connected that btfd doesn't count (the CyberSlate: a headset
                                    * our own stack has for calls, headset_linked); NULL: btfd's word alone */
void status_slot_now(void);        /* status.c: the header's slot repainted now if what it shows changed */
/* status.c: the third column's mode (the CyberSlate's Boondocking): NAME set: two half tiles, the mode over SSH; the
 * tiles a radio mode holds go grey, read its name, and a tap opens OPEN (Settings › Power). NAME NULL: SSH
 * full height */
typedef struct {
	const char *name;
	int (*on)(void);                                     /* the mode is on */
	void (*tap)(void);                                   /* its switch */
	void (*open)(void);                                  /* its page */
	void (*icon)(double cx, double cy, double s, int g);
} StatusMode;
extern StatusMode status_mode;
extern int status_batt_first;      /* status.c: (sync) | Battery right under the tiles (the CyberSlate) */
extern StatusBtn status_beside_batt;   /* status.c: a third beside (sync) | Battery, under SSH (the CyberSlate: Tickets) */
extern StatusBtn status_row2[3];        /* second row of control center buttons */
extern double status_row2_share[3];     /* width shares (0: equal; CyberSlate: 1, 1, 2) */
/* the control center's play row, at its foot (STATE NULL: no row): STATE says the
 * last played (TITLE, SUB) and returns 0 nothing yet, 1 playing, 2 not; TOGGLE its ⏯ (playing on in place, or the app
 * opened playing: then the panel is gone); OPEN the rest of the row (the panel closed first) */
typedef struct {
	int (*state)(char *title, size_t tn, char *sub, size_t sn);
	void (*toggle)(void), (*open)(void);
} StatusPlay;
extern StatusPlay status_play;
/* the control center's headset row (status_head; shown NULL: none): the program's (the CyberSlate: headset.c's
 * headset_row). draw: inside X, Y, W × H, its hotspots HOT0 (down), HOT0 + 1 (up), HOT0 + 2 (the rest of the row: a
 * tap there does nothing), and HOT0 + 3..5 (Noise Cancellation | Transparency | Off when supported); tap: K = hot - HOT0 */
typedef struct {
	int (*shown)(void);
	double (*height)(void);
	void (*draw)(double x, double y, double w, double h, int hot0);
	int (*tap)(int k);
	int (*look)(void);
} StatusHead;
extern StatusHead status_head;
/* (headset.c, the CyberSlate's) the headset as our Bluetooth stack tells it */
extern const StatusHead headset_row;
int headset_volume(void);            /* its own volume for music, 0–100; -1: it doesn't tell (or our stack isn't up) */
void headset_volume_step(int dir);   /* a step up or down of sixteen, sent to it */
int headset_anc(void);               /* Apple/Beats AAP listening mode: -1 unsupported, 1 Off, 2 ANC, 3 Transparency */
void headset_anc_set(int mode);      /* set listening mode (1..3) via cyberslate-hfp.cmd */
int headset_battery(void);           /* 0–100 (1% over AAP / HFP BIEV, tens over HFP XAPL); -1 not told */
int headset_battery_charging(void);  /* 1 charging (AAP), 0 otherwise */
int headset_calls(void);             /* connected for calls: its microphone can be used */
int headset_mic(void);               /* there is a microphone: a headset connected for calls (the slate has none of its own) */
int headset_look(void);              /* all of it as one number: a change means redraw */
void headset_event(int what);        /* (the shell's `headset N`: 1 something changed, 2 its voice-assistant press) */
extern void (*headset_voice)(void);  /* … what that press does (cyberslate.c) */
int headset_linked(void);           /* a headset is connected for calls, as last told (no file read: its events keep it) */
int headset_calls_now(void);        /* … queried directly from cyberslate-btd */
extern void (*headset_changed)(void);   /* … and what a change does when the control center isn't up (the players' pill) */
extern Screen *screensaver_photos;      /* app_screensaver.c: Photos, to pick the photo (NULL: none) */
void tickets_from_panel(void), icon_tickets(double cx, double cy, double s, int g);
/* a new ticket with that picture, and its marks (markup.c's strokes: NP points; 0 none) */
void tickets_from_pixels(const unsigned char *px, int w, int h, int stride, const float *pts, int np);
/* markup.c: drawn on with a finger, a marker's strokes (points in the picture's px, x MARKUP_UP a pen-up) */
#define MARKUP_MAX 30000
#define MARKUP_UP (-1e9f)
void markup_open(const unsigned char *gray, int w, int h, int stride, float *pts, int *np, int max, void (*done)(void));
int markup_png(const char *path, const unsigned char *gray, int w, int h, int stride, const float *pts, int np);   /* 0 written */
void markup_gray(unsigned char *dst, const unsigned char *gray, int w, int h, int stride, const float *pts, int np);
int markup_save(const char *path, const float *pts, int np);
int markup_load(const char *path, float *pts, int max);
/* an app's crash, filed as a ticket by itself (the screen with it if SHOT): its number; 0 when the same crash's ticket
 * is still open, -1 when it couldn't be written */
int tickets_crash(const char *app, const char *err, const char *where, const char *ev, const char *tb, int shot);
/* plain-text ticket created by a granted app (never edits/overwrites existing tickets): number, or -1 on error */
int tickets_create_text(const char *from, const char *text, char *id_out, size_t id_n);
/* read-only JSON array of tickets appended to *O; status_filter: ""/"all"/"open"/"done"/"ignored", limit <= 0 for all */
void tickets_json(char **o, size_t *ol, size_t *oc, const char *status_filter, int limit);
/* app_apps.c: one line typed in (field_screen), DONE called with it on Save */
void apps_field(const char *title, const char *hint, const char *text, void (*done)(const char *));
void apps_note_field(const char *title, const char *hint, const char *text, void (*done)(const char *));   /* (the same, for words: suggestions) */
void icon_startup(double cx, double cy, double s, int g);
/* cover.c: magnetic sleep cover runtime (Settings › Display, config/startup.conf cover=on|off; off: the magnet
 * sensor off, so a pocket can't wake the slate) */
int cover_on(void);
void cover_set(int on);
void cover_apply(const char *why);   /* the sensor as the choice says (the watcher's start, the choice) */
void cover_woke(int src);            /* power 0: SRC, powerd's outOfScreenSaver number (6: the cover) */
/* sleepscreen.c: sleep frame capture/saving, RTC wake schedule, SSH wake resume, and sleep-wake Wi-Fi helpers */
extern const char *sleep_wake_modes;   /* the sleep screens a wake updates, by id ("today") */
extern int (*sleep_has_data)(const char *mode);     /* MODE has cached data (0: fetch before draw) */
extern int (*sleep_mode_syncs)(const char *mode);   /* MODE wakes to sync even if not in sleep_wake_modes */
extern int (*screensaver_faces)(const char **ids, const char **names, int max);   /* Python apps' sleep faces */
extern int (*sleep_ssh_may_start)(void);   /* the program's: SSH may come back at a wake (NULL: always; CyberSlate:
					    * not while the user holds Wi-Fi off, wifi_need.c) */
extern void (*screensaver_chosen)(const char *id);   /* app_screensaver.c: the program's, as a sleep screen is chosen */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride);   /* save frame → run_path("last-sleep.png") */
void sleepscreen_unsave(void);
int sleep_mode_wakes(const char *mode);   /* 1: MODE has scheduled RTC wakes enabled (and Wi-Fi not held off by mode) */
int sleep_next_wake_s(void);              /* seconds to next scheduled RTC wake slot (0: none) */
void sleep_ssh_resume_on_wake(void);      /* restart SSH on wake if Stay on or kssh.resume is present */
/* the screen at the sleep, for "None": "RSU1" + w, h, stride, rotate (int32) + h rows in RAM */
#define SLEEP_UNDER run_path("sleep-under")
#define LOCK_SHOWN run_path("lock-shown")   /* the app's pid while its lock shows after a wake (lockscreen.c) */
int sleep_grab(const char *path);   /* /dev/fb0 → PATH: 0 = saved */
int sleep_grab_fb(const char *path, const unsigned char *px, int w, int h, int stride, int rot);
const char *sleep_under_path(void);  /* app_screensaver.c: the grab None draws (SLEEP_UNDER; CYBERSLATE_SLEEP_UNDER: tests) */

/* app_bluetooth.c: Bluetooth: on/off, the connection, paired devices (Connect/Disconnect), through acsbtfd;
 * its state for Apps' row */
extern Screen bluetooth_screen;
extern int bt_keyboards;   /* Pair a device offers Keyboard (1, default); 0 where there's no HID host to pair one with */
void icon_bluetooth(double cx, double cy, double s, int g);
void bt_tick(int every_ms);
extern int bt_events;           /* shell.c's radio watcher is up: btfd's changes come to bt_changed */
void bt_changed(int state);     /* btfd's BTstateChanged */
extern int wifi_events;         /* … wifid's and cmd's to wifi_event */
void wifi_event(int kind, int v);   /* 1 wirelessEnable, 2 signal of 5, 3 cmState code */
void wifi_gave_up(void);            /* the daemon's `gaveup`: 15 minutes with no network joined, the radio off */
void wifi_retry(const char *why);   /* … on again, if that is why it is off (the charger, a wake, back to awake) */
void wifi_auth_failed(const char *why);   /* app_wifinets.c: netd reported auth/assoc failure while joining */
int wifi_cm_code(const char *s);
void wifi_ask_now(void);   /* ask acsbtfd if it's been EVERY_MS (in the background) */
int bt_state(void);           /* -1 not known yet, 0 off, 1 on, 2 connected, 3 turning on, 4 turning off */
int bt_connected_count(void); /* number of connected audio headsets (0, 1, or 2) */
const char *bt_name(void);    /* the connected device's name ("" if none) */
int bt_look(void);            /* everything shown, as one number: a change means redraw */
void bt_listen_open(void);    /* (Listen's No-headphones card) this screen, closed by itself once headphones connect */
const char *bt_last_name(void);   /* the headphones last connected, else the first paired ("" none) */
void bt_connect_last(void);   /* Bluetooth on if off, then Connect those (in the background) */
void bt_set(int on);          /* Bluetooth on or off (BTenable; the panel's tile) */

/* hwkbd.c: Bluetooth keyboard and hardware page-turn buttons (polled directly in ui_loop()) */
void uhid_allow(void);
int hwkbd_present(void);
int hwkbd_has_pagekeys(void);
int hwkbd_ctx_open(void);
int hwkbd_ctx_pk_fd(void);
int hwkbd_ctx_kbd_fd(void);
int hwkbd_ctx_poll_hotplug(void);
void hwkbd_ctx_step_pk(void);
int hwkbd_ctx_step_kbd(void);
void hwkbd_ctx_close(void);

/* evdev_input.c: direct non-blocking evdev touch reader (polled directly in ui_loop()) */
int evdev_touch_open(int scr_w, int scr_h);
int evdev_touch_fd(void);
int evdev_touch_step(void);
void evdev_touch_close(void);
int evdev_touch_is_eof_exit(void);
int evdev_touch_is_chr(void);

/* cyberslate.c / shell.c: opening and closing apps (Apps opens what's tapped); watch.c: the gesture that opens Apps */
void cyberslate_open(const char *app);   /* chat, calendar, day, tomorrow, todo, todo:N, journal, blockclock, ssh, wifi,
				       * screensaver, reader (Books), eyeball, whitenoise, papers, news, bluetooth, storytime: here */
void cyberslate_front(const char *app);   /* the app in front is now APP (the battery's log; Messages' protocols) */
void cyberslate_close_app(void);   /* an app's ✕: back to Apps (opened on its own: Apps takes its place) */
void cyberslate_app_closed(void);  /* (cyberslate.c: what closing an app does: the Agent's answer stops) */
int watch_main(int argc, char **argv);

/* wifi.c: the header's Wi-Fi icon; Wi-Fi on for the whole session (the process: on as it starts, if off; off as it
 * ends, if we turned it on) */
void wifi_icon_setup(void), wifi_icon_tick(void);
extern void (*wifi_changed)(void);   /* the icon changed (connected, or not) */
int wifi_online(void);               /* wlan0 has an address now */
void wifi_auto_on(void);             /* on, if it's off */
extern int wifi_off_keeps_bt;        /* (wifi.c) the CyberSlate: Wi-Fi off in one tap, Bluetooth on again */
void wifi_off(const char *why);       /* airplane mode; Bluetooth on again after, if it was on */
extern void (*wifi_auto_on_hook)(void);   /* (wifi.c) the CyberSlate: wifi_need.c's, for wifi_auto_on */
extern void (*wifi_user_switch)(int on);  /* (wifi.c) the user's own switch, on or off: the CyberSlate's needs hear it */
int wifi_radio(void);                     /* wirelessEnable: 1, 0, -1 not known yet */
void wifi_on_if_off(const char *why);     /* on, if it's off; if on and disconnected, nudge reconnect */
void wifi_ensure(const char *why);        /* radio is on but disconnected: nudge cmd ensureConnection wifi */
void wifi_sleeping(void), wifi_woke(void); /* power 1 / power 0: pause retries asleep, refresh on wake */
void wifi_note_joining(int active);       /* app_wifinets.c is joining a specific netid (pause generic ensure) */
int wifi_connecting(void);                /* 1 while actively connecting (animating arcs), 0 otherwise */
/* wifi_need.c (the CyberSlate): Wi-Fi on only while something needs it */
void wifi_need_init(void), wifi_need_tick(void);
void wifi_need_on(const char *who, int user, double linger_ms);   /* needed until wifi_need_off, then LINGER more */
void wifi_need_off(const char *who);
void wifi_need_for(const char *who, double ms, int user);         /* needed for MS from now */
int wifi_held(void);                      /* the user turned it off: nothing automatic turns it on */
int srow_sync_if_stale(void);             /* (statusrow.c) a sync of everything if the last is 6+ h old (not while held) */
const char *cyberslate_front_now(void);      /* (shell.c) the app in front: "apps" while Apps is on top */
void wifi_off_later(void);           /* off, 2 s after we close, if we turned it on (not if SSH or another of ours is up) */
int wifi_state(void);                /* 0 off, 1 on (no address, or not checked yet), 2 connected, 3 no internet */
int wifi_look(void);                 /* everything its drawing depends on (state, the connecting frame, bars): changed = draw */
void wifi_note_online(void);         /* an app just reached the internet itself (counts as the icon's check) */
void wifi_tap(void);                 /* the icon's tap: on if off, "no internet": check again (status.c's card) */
void wifi_arcs(double x, double y, double w, double h);   /* the arcs, for status.c's slot (what's shown: wifi_look) */
extern void (*wifi_repaint)(void);   /* set (status.c): the icon changed, repaint the slot it's in */

/* status.c: the header's top right on every screen: the Wi-Fi arcs above the battery; a tap
 * opens the quick-settings panel (Wi-Fi, Bluetooth and SSH tiles, the light, Dark mode, Battery ›, Sync now) */
void status_setup(void), status_tick(void);
void status_slot(double x, double y, double w, double h);   /* drawn somewhere else than a header (Bitcoin's clock) */
void status_open(void);              /* the panel */
void status_open_soon(void);         /* the panel, once the screen in front has drawn the slot (`cyberslate apps:status`) */
int battery_now(int *cap, int *charging);   /* the gauge: 1 = read (charging: 1 charging, 2 full) */
void draw_battery_icon(double cx, double cy, double w, double h, int level, int charging);
extern Screen status_screen, battery_screen;
#define STATUS_W 154.0   /* status.c: single-row header pill (Light · BLE · Wi-Fi · Battery) */
extern Screen keyboard_screen;   /* app_keyboard.c: the on-screen keyboard's style and swipe typing; Apps › Settings */
void icon_keyboard_tile(double cx, double cy, double s, int g);

/* battlog.c: logs/battery.tsv (cyberslate-powerd writes a line a minute) read back */
typedef struct { long t; int cap, mah, ma; char st; char app[24]; int wifi, audio, asleep; } BattRow;
/* on the charger that minute: Charging, Full or Not charging (N), or next to nothing drawn from the battery
 * (a D with 0–1 mA is read as Not charging: gauge noise; on battery the slate draws ~15 mA and up even with the
 * sleep screen up) */
static inline int batt_plugged(const BattRow *r) { return r->st != 'D' || r->ma <= 2; }
int battlog_load(long since, BattRow **rows);   /* the rows since SINCE (epoch), oldest first; *rows malloc'd */
double battlog_hours_left(void);            /* screen-on hours at the recent screen-on rate (sleep left out); -1 not known */
void front_set(const char *app);            /* shell.c: our app in front, for the log (/tmp/cyberslate/front) */
void wifi_check_soon(void);          /* an app couldn't reach what it needs: check the internet now */
extern int (*wifi_icon_visible)(void);   /* the internet is checked only while this says the icon shows */
/* app_storytime.c: Storytime: new stories after a book on this slate, written on ABVStudio
 * (storytime-sync.sh in a child), read or heard in the Reader */
extern Screen storytime_screen, storytime_new_screen, storytime_pick_screen, storytime_story_screen;
extern Screen storytime_style_screen, storytime_view_screen;   /* Illustrated: Choose a style, the booklet viewer */
void storytime_show(const char *id, int read);   /* the story page's story, before storytime_story_screen is pushed (a
						 * deep link); READ: then Read it */
void icon_storytime(double cx, double cy, double s, int g);   /* (app_apps.c: pop-up castle book, dragon, moon, sparkles) */
/* Photos: ABVStudio's canvases as albums, their pictures full screen, 👍/👎 sent back (pyapps/photos:
 * its network over app.https with the keys the system grants it: SECRETS/grants/photos) */
void icon_socrates(double cx, double cy, double s, int g);   /* (app_apps.c: Debate's tile, the painting's Socrates) */
void icon_academy(double cx, double cy, double s, int g);   /* (app_apps.c: the Academy's tile, Raphael's Plato) */
void icon_aristotle(double cx, double cy, double s, int g);   /* (app_apps.c: Logic's tile, Raphael's Aristotle) */
void icon_photos(double cx, double cy, double s, int g);   /* (app_apps.c: a mountain and the sun in a print) */
/* app_pinknoise.c: Pink Noise: sounds made as they play (noise_synth.c, by cyberslate-noise), mixed, a sleep timer */
extern Screen pinknoise_screen, pn_mixes_screen, pn_timer_screen, pn_out_screen;
extern const char *pinknoise_cmd;            /* cyberslate-noise (set by cyberslate); NULL: nothing plays */
int pinknoise_hears_buttons(void);           /* its helper runs: the headphones' buttons are its own */
int pinknoise_media_button(int b);           /* route centralized AVRCP button 0..4 when active; 1 if handled */
void pinknoise_tick(void);                   /* (Apps' row: each second, whatever is in front) the sleep timer */
int pinknoise_playing(void);                 /* its sounds play now (awake.c: a hold) */
/* the headset's microphone (voice.c) */
extern const char *voice_mic_cmd, *voice_play_cmd;   /* cyberslate-mic, cyberslate-play (set by cyberslate); NULL: none */
extern const char *tone_cmd;   /* cyberslate-tone: the apps' instrument (pyapp.c's {"c":"tone"}); NULL: none */
int transcribe_endpoint(char *url, size_t un, char *key, size_t kn);   /* ABVStudio's transcription: its address and key; 0: no key */
#include "transcript.h"   /* (a recording made text: transcript.c) */
/* (dictate.c, the CyberSlate's) dictation into whatever text is being typed: the keyboard's microphone key */
int dictate_state(void);   /* -1 no headset mic; -2 disabled offline; 0 idle; 1 listening; 2 fetching */
void light_mic_pulse(int hot);
void light_said_again(void);  /* the power daemon is back after going: the LED and the warmth's reference are said to it again */
void light_night(int on, int warmth);   /* (os.h: os_light_night) */
void dictate_tap(void);    /* the key: start listening; again: stop, and the words go in where the cursor is */
void dictate_cancel(const char *why);   /* dictation, if any, ends now with nothing typed (the power button) */
double voice_settings(double y);             /* apps:info:bluetooth: headset mic stack switch */
int voice_settings_tap(const Ev *e);
int headset_stack(void);                     /* (headset.c) our Bluetooth stack is active */
void audiobooks_release(void);               /* (app_audiobooks.c) pause player and close audio stream */
void reader_release(void);                   /* (app_reader.c) stop Books Listen and close TTS helper */
void pinknoise_release(void);                /* (app_pinknoise.c) stop Pink Noise and close helper */
void audio_quiet(const char *who);           /* (cyberslate.c) stop all audio players before call/recording */
void audio_back(const char *who);            /* (cyberslate.c) resume player stopped by audio_quiet */
/* radio.c: Boondocking (Wi-Fi off no matter what) and No emissions (no radio at all), the CyberSlate's */
enum { RADIO_NORMAL, RADIO_BOONDOCKING, RADIO_NO_EMISSIONS };
int radio_mode(void);                         /* config/radio.conf's, read again when it changes */
long radio_mode_since(void);                  /* when the mode came on (an epoch; 0 none) */
void radio_mode_set(int m, const char *who);  /* the user's tap: M on (its radios off), or RADIO_NORMAL */
void radio_init(void);                        /* (prog_init) the hook every radio-on asks */
void radio_guard_look(const char *why);       /* enforce radio modes and idle Bluetooth auto-off */
int radio_look_main(int argc, char **argv);   /* `cyberslate radio-look SECONDS` */
void icon_pinknoise(double cx, double cy, double s, int g);   /* its tile: a moon and waves */
#endif
