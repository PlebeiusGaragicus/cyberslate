/*
 * rossini.h — CyberSlate internal interfaces shared across rossini/src/.
 */
#ifndef ROSSINI_H
#define ROSSINI_H
#include <time.h>

#include "apps.h"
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
void journal_quick_note(void);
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

/* app_whitenoise.c: White Noise, one of Messages' protocols (through wnkit: /mnt/us/whitenoise/wnkit.sh): the key from
 * a scribble, its QR, the chats, a chat */
extern Screen whitenoise_screen, whitenoise_chat_screen;
/* app_messages.c (2026-11-11): Messages, one tile for White Noise and Bitchat: the first open's cards (nothing connects
 * until one is chosen), then the chosen one's screen, whose title (a pill) opens messages_menu, the popover to switch */
extern Screen messages_pick_screen, messages_menu_screen;
int messages_bitchat_on(void);   /* Bitchat turned on (Apps › hold Messages); off by default (2026-11-13) */
void messages_set_bitchat(int on);
const char *messages_proto(void);   /* the chosen protocol ("whitenoise", "bitchat"), "" before one is chosen */
void messages_menu(void);           /* the popover under the protocol's title */
void wn_bech32(const char *hrp, const unsigned char *data, size_t len, char *out);   /* (exposed for tests) */

/* app_papers.c: Papers (arXiv: the newest papers in the user's topics, read in the Reader, summarized and discussed
 * with the Agent), from Apps */
extern Screen papers_screen, papers_topics_screen, paper_screen;
/* papers_topics.c: the arXiv topics Papers follows (config/papers-topics.txt; ticket #12, 2026-11-14) */
#define FOLLOW_MAX 24   /* (12 till 2026-11-16, ticket #27 "Twelve topics at most.... why???": the topic menu's rows; past 12
			 * it lays them two across) */
int papers_followed(char out[][24], int max);   /* the ids followed, in the order chosen (the default eight if none set) */
const char *papers_cat_name(const char *id);    /* its name ("Machine learning"); NULL: not an arXiv category */
extern int papers_topics_rev;                   /* +1 at each change */
extern Screen papers_choose_screen;
/* the defaults set on Apps' app pages (hold an app; ticket #12, 2026-11-14) */
int storytime_minutes(void);
void storytime_set_minutes(int n);
void icon_quizme(double cx, double cy, double s, int g);

/* app_apps.c: Apps, what the swipe up opens (`rossini apps`, 2026-11-07): the row of switches on top (statusrow.c),
 * "Return to Kindle", every app 4 across, the Settings folder (Wi-Fi, SSH, Bluetooth, Screensaver); News (a stub) */
int apps_info(const char *id);   /* push app ID's Settings page (deep link apps:info:ID) */
extern Screen about_screen;   /* app_about.c: Utilities › About, this build and this Kindle (ticket #18) */
extern Screen providers_screen, providers_models_screen;   /* app_providers.c: Settings › Providers, the AI server (2026-12-05) */
void icon_providers(double cx, double cy, double s, int g);
void agent_default_model_open(void);   /* the Agent's Default model screen: the Studio's models; a tap sets every new chat's (app_bookchat.c) */
void icon_about(double cx, double cy, double s, int g);
extern Screen wordmark_screen;   /* app_apps.c: Utilities › Wordmark, CYBERSLATE's face picked from a list */
void icon_wordmark(double cx, double cy, double s, int g);
void apps_wordmark_next(int draw);   /* cycle CYBERSLATE wordmark font; DRAW refreshes bar now */
int rossini_awake(void);             /* 0 from sleep power 1 until wake repaint */
void apps_page_head(const char *id, int hot_open);   /* (app_apps.c) the top row of app ID's page: tile, name, a small Open (for a page a Python app draws) */
extern Screen apps_screen, settings_screen, experiments_screen, news_screen, app_info_screen;   /* (app_info_screen: an app's Settings, from holding it) */
/* THE table of apps (app_apps.c APPS_, 2026-11-12: until then main.c had its own list of names and screens, an if-chain
 * in rossini_open and a list of the ones that need Wi-Fi, and launch.sh a fourth list). id: what `rossini ID`,
 * rossini_open(ID) and launch.sh take; name, what, icon: its tile; util: 0 on Apps' grid, 1 in the Utilities folder, 2
 * in the Experiments folder, -1 no tile; screen: its first screen (NULL: opened by code of its own: rossini_open, Apps); net: opening it turns Wi-Fi
 * on if it's off; tick: called each second whatever is in front (work that outlives its screens); online: called when
 * Wi-Fi connects or drops (both NULL for most; until 2026-11-12 main.c named them one by one) */
typedef struct {
	const char *id, *name, *what;
	void (*icon)(double cx, double cy, double s, int g);
	int util;
	Screen *screen;
	int net;
	void (*tick)(void), (*online)(void);
	/* its page in Apps (hold its tile), under the tile and the name: SETTINGS draws its rows from Y with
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
double audiobooks_settings(double y), podcasts_settings(double y);
double storytime_settings(double y);
extern Screen example_screen;
void icon_example(double cx, double cy, double s, int g);
double example_settings(double y);
int example_settings_tap(const Ev *e);
int messages_settings_tap(const Ev *e), papers_settings_tap(const Ev *e);
int audiobooks_settings_tap(const Ev *e), podcasts_settings_tap(const Ev *e), storytime_settings_tap(const Ev *e);
const RApp *rapp(const char *id);   /* ID's row ("todo:3" is todo's), NULL if there is none */
void rapps_tick(void);               /* every row's tick (main.c's, each second) */
void rapps_online(void);             /* every row's online (Wi-Fi connected or dropped) */
int rapp_list(char *out, size_t n);   /* the ids that open from the command line, "a|b|c" (the usage text) */
int rapps_n(void);                    /* the table's rows (app_apps.c) */
const RApp *rapp_at(int i);           /* row I */
/* app_hidden.c (2026-11-14): Utilities › Hidden apps, per Kindle (config/hidden.conf); Cashu's stub tile, hidden by default */
int app_hidden(const char *id);       /* 1: no tile, no tick or online (app_apps.c) */
int app_hideable(const char *id);     /* 0: Kindle, Utilities, Hidden apps */
void app_set_hidden(const char *id, int h);
extern Screen hidden_screen, wallet_stub_screen;
void icon_hidden(double cx, double cy, double s, int g), icon_wallet_stub(double cx, double cy, double s, int g);
extern Screen *wifi_app_screen;   /* (status.c: what its Wi-Fi row opens; the CyberSlate: wifinets_screen) */
extern Screen wifinet_screen;     /* (app_wifinets.c: a saved network's page) */
extern Screen wifinets_screen;    /* (app_wifinets.c, 2026-11-14: the CyberSlate's Wi-Fi, saved networks) */
extern int apps_depth;   /* Apps' place on the stack (0: not open): its apps' ✕ come back to it */
void icon_robot(double cx, double cy, double s, int g), icon_whitenoise(double cx, double cy, double s, int g);
void icon_bitchat(double cx, double cy, double s, int g), icon_messages(double cx, double cy, double s, int g);

/* statusrow.c: Apps' sync (the calendars and White Noise) and the front light, for status.c's panel (until 2026-11-10
 * the row of switches along Apps' bottom) */
void srow_enter(void);             /* Apps opened: the light read, a sync if the last is a day old */
void srow_resume(void);            /* Apps in front again: the same */
void srow_sync_now(void);          /* (the panel's Sync row) */
void srow_sync_tick(void);         /* (main.c's tick: the sync goes on while an app is in front) */
int srow_syncing(void), srow_sync_result(void), srow_sync_look(void);   /* result 1 ✓, 0 !, -1 none; look: a change = draw */
time_t srow_synced_at(void);       /* the last sync's time (0: none) */
void srow_on_sync_changed(void (*f)(void));
void light_read(void), light_set(int n);
int light_recall(void);                        /* the level as last known, without asking powerd (light.c) */
void light_read_bg(void (*changed)(void));     /* powerd asked in the background; CHANGED if it differs */
/* light_mode, light_forget: player_ui.h */
int light_level(void), light_max(void);
void light_icon(double cx, double cy, double s);   /* the level as a sun whose rays light up; off: a grey moon */
int wn_unread_count(void);         /* White Noise's unread messages, -1 if it isn't set up */
void icon_moon(double cx, double cy, double r, int g, int bg);   /* a crescent (BG: the colour around it) */

/* app_screensaver.c: Screensaver (Apps › Utilities): Today, the Block Clock, Amazon's book cover, or a photo */
extern Screen screensaver_screen;
/* the power button, the CyberSlate's all the time (powermenu.c, 2026-11-16) */
extern Screen power_menu_screen, power_opts_screen;
/* Apps › Utilities › Button (app_button.c): what a press of the power button does */
enum { BUTTON_KINDLE, BUTTON_MENU };
int button_mode(void);
extern Screen button_screen;
void icon_button(double cx, double cy, double s, int g);
/* the power button's screenshot (screenshot.c): the screen copied, then what to do with it; Markup draws on it */
int screenshot_take(void);
extern Screen screenshot_screen, markup_screen;
void power_tap(void);            /* a tap (prog_powerkey): the menu; two: sleep */
void power_sleeping(void);       /* (prog_sleeping) */
void power_woke(void);           /* (prog_woke) */
void power_tick(void);           /* (prog_tick) the hold kept, the idle sleep */
void power_hold_sync(void);      /* held while awake and our window is seen, or a player wants it */
int power_player_wants(void);    /* (cyberslate.c) a player, Listen or Pink Noise wants the button: its sleep screen */
void power_player_tap(void);     /* (cyberslate.c) the tap theirs */
void power_menu_close(void);     /* (powermenu.c) the shortcuts and the screenshot closed */
/* awake.c: who keeps the Kindle awake, and the one owner of its sleeping by itself (docs/plan-power.md steps 1, 2).
 * apps.txt: "hold: NAME on/off (why)", "awake: N min untouched, nothing playing: held by …/sleeps in M min",
 * "wake: by WHAT (raw)"; battery.tsv's BT LIGHT IDLE_s HOLD (battlog_more) through /tmp/rossini-awake */
int awake_sleep_min(void);         /* the one setting: minutes untouched before it sleeps (2, 5, 10, 30) */
void awake_set_sleep_min(int m);
int awake_limit_s(void);           /* … in seconds (ROSSINI_IDLE_SLEEP_S in tests) */
int awake_holds_text(char (*o)[120], int max);   /* what keeps it awake now, a line each (Utilities › Power) */
double awake_idle_left(void);      /* seconds until it sleeps by the setting alone, whatever holds it; ≤ 0: due */
void awake_init(void);       /* (prog_init, every process: battlog's columns, the wake's hooks) */
extern void (*awake_charger_hook)(int plugged);   /* the charger came (1) or went (0), seen awake (awake.c) */
void srow_sync_charger(void);   /* a sync of everything now, not the user's (statusrow.c: the charger's) */
void awake_tick(void);       /* (prog_tick, once a second) */
void awake_sleeping(void);   /* (prog_sleeping, `power 1`) */
void awake_woke(void);       /* (prog_woke, `power 0`) */
const char *awake_ssh_pidfile(void);   /* sshd's pid file (/var/run/kssh.pid; ROSSINI_SSH_PID in tests) */
/* the sleep screens' cards in the power menu (powermenu.c): in that box, NCOLS across; a card's hot chooses it (1) */
void screensaver_cards_open(double x, double y, double w, double h, int ncols);
const char *screensaver_mode_name(void);   /* the chosen sleep screen's name ("Today", "Block Clock", …) */
void screensaver_cards_draw(void);
int screensaver_cards_tap(int hot);
void screensaver_cards_close(void);
const char *screensaver_mode(void);   /* "today" (the default), "blockclock", "book" or "photo" (config/screensaver.conf) */
int screensaver_updates(void);        /* Updates while asleep: wakes a day, 0 (Off), 1 (midnight) or 4 (config: update=) */
void screensaver_set(const char *id);
void screensaver_photo_path(char *p, size_t n);   /* the Photo mode's picture: config/sleep-photo.jpg */
extern Screen sleepphoto_screen;      /* `rossini sleepscreen photo`: that picture filling the screen (cropped, no bars) */
extern Screen sleepblur_screen;       /* `rossini sleepscreen none`: the screen it went to sleep on, blurred (sleep_under) */
extern int screensaver_cols;          /* the cards across (2; the CyberSlate: 3) */
extern int screensaver_updates_here;  /* Updates while asleep under the cards (1; the CyberSlate: 0, in Sync) */
double screensaver_updates_draw(double y);   /* that control from Y (design units, MARGIN to MARGIN): where it ends */
int screensaver_updates_event(const Ev *e);  /* a tap on it: 1 (handled, redrawn) */
/* app_sync.c: Sync (Apps › Utilities, 2026-11-15): Updates while asleep, and later more of the sleep's power */
extern Screen sync_screen;
extern Screen power_screen;   /* (app_power.c) Utilities › Power */
void icon_power(double cx, double cy, double s, int g);
void icon_tent(double cx, double cy, double s, int g);   /* Boondocking's */
void icon_sync(double cx, double cy, double s, int g);
void icon_screensaver(double cx, double cy, double s, int g);
/* ourside.c: Start up (Apps › Utilities): power on into Apps and stay there (config/startup.conf start=apps), or the
 * Kindle as before */
extern Screen startup_screen;
extern int ourside_stay;        /* this app process stays through sleep (Apps mode) */
int ourside_on(void);           /* config/startup.conf says start=apps */
void ourside_leave(void);       /* the app closes on purpose: Amazon's side until Apps opens (Apps mode) */
void ourside_entered(void);     /* one of our windowed apps opened */
void ourside_boot(void);        /* the watcher's start: Apps at power-on (Apps mode, once per boot) */
void ourside_wake(void);        /* the watcher at a wake: Apps again if ours died */
/* app_webconfig.c, webconfig.c: Web Config (Utilities, 2026-11-12): the settings from the phone's browser */
extern Screen webconfig_screen;
void icon_webconfig(double cx, double cy, double s, int g);
/* piggyback.c, piggyback_serve.c: Piggyback (Settings, 2026-12-02): a phone's mobile data carries the Kindle's requests,
 * through a page the phone opens on the Kindle's own network */
extern Screen piggyback_screen;
void icon_piggyback(double cx, double cy, double s, int g);
void piggyback_tick(void);
int piggyback_up(void);       /* its network is up, or coming up */
/* ownnet.c: the Kindle's own network for a screen's page (Audiobooks › + › Over the Kindle's own network, 2026-12-03) */
struct AbNet;
void ownnet_onoff(int on);
const struct AbNet *ownnet_state(void);
Screen *piggyback_status(const char **says);   /* up: its screen, and *SAYS what it is doing (the control center's Wi-Fi tile); NULL: off */
int piggyback_linked(void);   /* an allowed phone's page is polling: a request can go through it */
int piggyback_post_file(const char *url, const char *key, const char *file, const char *fields,
			void (*done)(int status, const char *out, void *ctx), void *ctx);   /* FILE posted to URL (multipart: `file`,
	and FIELDS "k=v&k=v") with KEY as its Bearer, by the phone: 1 = on its way, DONE(0, the answer | 1, why) later; 0: not linked */
int piggyback_serve_main(int argc, char **argv);
/* localsend_serve.c: the LocalSend receiver, a helper child (2026-12-08, docs/proposal-localsend.md of kindle-hacking) */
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
void localsend_books(void);        /* … for Read Along: books, to the Reader's folder (its +) */
extern Screen localsend_screen, localsend_ask, localsend_app_screen;
void icon_localsend(double cx, double cy, double s, int g);
int web_config_main(int argc, char **argv);

/* main.c: TEXT as a QR code, centred on CX, in a BOX-high square whose top is Y (Add audiobooks, Web Config) */
void qr_draw(const char *text, double cx, double y, double box);

/* status.c: SRC (the panel's size in greys, rows SSTRIDE apart; SRC_INV: 0 is white) blurred as the quick-settings
 * panel's backdrop is (8×8 blocks scaled back up), washed toward white by FADE (0–255): W × H fb bytes, malloc'd */
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade);

/* lockscreen.c: what a wake asks for (2026-11-12), Apps mode: none, slide or a 3 × 3 pattern (Utilities › Unlock;
 * config/startup.conf lock=none|slide|pattern); back to sleep if not unlocked in 10 s */
extern Screen lock_screen, unlock_screen, unlock_set_screen, unlock_check_screen;
int lock_wanted(void);          /* a mode other than none */
extern int lock_pin;            /* PIN among Unlock's modes (the CyberSlate's prog_init; Bitchit: 0) */
void lock_arm(void);            /* power 1: on top, for the wake */
void lock_woke(void);           /* power 0 (or started locked): the 10 s start */
int lock_open(const char *why); /* the lock, if it's up, opened without a slide (cover.c: the cover opened); 1 if it was */
int x_covered(void);           /* (shell.c) X says our window is covered entirely (the sleep screen, or a window over ours) */
int x_obscured(void);          /* (shell.c) X says our window is partly or fully covered (an Amazon modal dialog, or sleep) */
int lock_showing(void);         /* the lock is on the stack: nothing may open over it (the headphones' Play) */
void icon_unlock(double cx, double cy, double s, int g);
/* app_nightshift.c (2026-11-13): Utilities › Night Shift, dark mode by itself (sunset to sunrise, or set times) */
extern Screen nightshift_screen;
void nightshift_tick(void), nightshift_tick_now(void), icon_nightshift(double cx, double cy, double s, int g);
/* app_vibecode.c (2026-11-13): Vibe code, notes for the agent that builds the CyberSlate (tools/vibecode.sh) */
extern Screen tickets_screen, ticket_screen, ticket_more_screen, tickets_new_screen, tickets_filed_screen;
/* status.c's control center, as the program wants it (CyberSlate: all on; Bitchit: no Sync, no blur, no Vibe) */
/* the control center's Sync row: NULL (Bitchit) none; the CyberSlate's statusrow.c (srow_status_sync, cyberslate.c) */
typedef struct {
	void (*now)(void);
	int (*busy)(void), (*result)(void), (*look)(void);   /* (srow_syncing, srow_sync_result, srow_sync_look) */
	time_t (*at)(void);
	void (*on_changed)(void (*f)(void));
	void (*icon)(double cx, double cy, int step, int result);
} StatusSync;
extern const StatusSync *status_sync, srow_status_sync;
/* status_blank 1 (Bitchit): the screen behind the control center blank, "Tap to close" on it; 0: blurred */
extern int status_blank;
/* the control center's two half-height buttons under the tiles, a third and two thirds wide (either alone: the row);
 * NAME NULL: no button. The CyberSlate: Vibe code | Dream catcher (cyberslate.c prog_init) */
typedef struct { const char *name, *sub; void (*act)(void); void (*icon)(double cx, double cy, double s, int g); } StatusBtn;
extern StatusBtn status_btn_third, status_btn_wide;
extern int (*wifi_own_net)(void);   /* wifi.c: the header's arcs stay still while the Kindle's own network is up */
extern Screen *(*status_wifi_own)(const char **says);   /* status.c: the Wi-Fi tile while the Kindle's own network is up (Piggyback) */
extern int status_bt_first;        /* status.c: the tiles Bluetooth · Wi-Fi · SSH (the CyberSlate) */
extern int (*status_bt_linked)(void);   /* status.c: a device is connected that btfd doesn't count (the CyberSlate: a headset
                                    * our own stack has for calls, headset_linked); NULL: btfd's word alone */
void status_slot_now(void);        /* status.c: the header's slot repainted now if what it shows changed */
/* status.c: the third column's mode (the CyberSlate's Boondocking, 2026-11-21, the user: "Change shape of SSH button, make
 * it half tall and still as wide so boondock mode can sit above it"): NAME set: two half tiles, the mode over SSH; the
 * tiles a radio mode holds go grey, read its name, and a tap opens OPEN (Utilities › Power). NAME NULL (Bitchit): SSH
 * full height, as before */
typedef struct {
	const char *name;
	int (*on)(void);                                     /* the mode is on */
	void (*tap)(void);                                   /* its switch */
	void (*open)(void);                                  /* its page */
	void (*icon)(double cx, double cy, double s, int g);
} StatusMode;
extern StatusMode status_mode;
extern int status_batt_first;      /* status.c: (sync) | Battery right under the tiles (the CyberSlate) */
extern StatusBtn status_beside_batt;   /* status.c: a third beside (sync) | Battery, under SSH (the CyberSlate: Vibe code) */
extern StatusBtn status_row2[3];        /* second row of control center buttons */
extern double status_row2_share[3];     /* width shares (0: equal; CyberSlate: 1, 1, 2) */
/* the control center's play row, at its foot (2026-11-13, the CyberSlate's; STATE NULL: no row, Bitchit): STATE says the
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
void headset_anc_set(int mode);      /* set listening mode (1..3) via rossini-hfp.cmd */
int headset_battery(void);           /* 0–100 (1% over AAP / HFP BIEV, tens over HFP XAPL); -1 not told */
int headset_battery_charging(void);  /* 1 charging (AAP), 0 otherwise */
int headset_calls(void);             /* connected for calls: its microphone can be used */
int headset_look(void);              /* all of it as one number: a change means redraw */
void headset_event(int what);        /* (the shell's `headset N`: 1 something changed, 2 its voice-assistant press) */
extern void (*headset_voice)(void);  /* … what that press does (cyberslate.c) */
int headset_linked(void);           /* a headset is connected for calls, as last told (no file read: its events keep it) */
int headset_calls_now(void);        /* … as our stack's files say now (for a process that isn't the app: radio.c's guard) */
extern void (*headset_changed)(void);   /* … and what a change does when the control center isn't up (the players' pill) */
void headset_watch_main(void (*tell)(const char *what, int value));   /* the watcher child's body (shell.c's prog_watch_main) */
extern int lock_blur;              /* lockscreen.c: the sleep frame blurred behind the lock (Bitchit: the plain lock) */
extern const char *screensaver_only;    /* app_screensaver.c: the choices offered, by id, the first the default (NULL: all;
                                         * Bitchit: "blockclock book") */
extern Screen *screensaver_photos;      /* app_screensaver.c: Photos, to pick the photo (NULL: none) */
extern void (*watch_started)(const char *launch);   /* watch.c: the program's, as its watcher starts (NULL: none) */
extern int ourside_always;         /* ourside.c: stay through sleep whatever Start up says (Bitchit: 1) */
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
/* app_apps.c: one line typed in (field_screen), DONE called with it on Save */
void apps_field(const char *title, const char *hint, const char *text, void (*done)(const char *));
void apps_note_field(const char *title, const char *hint, const char *text, void (*done)(const char *));   /* (the same, for words: suggestions) */
void icon_startup(double cx, double cy, double s, int g);
/* cover.c (2026-11-29): Utilities › Cover, a sleep cover or none (config/startup.conf cover=on|off; off: the magnet
 * sensor off, so a pocket can't wake the Kindle) */
extern Screen cover_screen;
int cover_on(void);
void cover_apply(const char *why);   /* the sensor as the choice says (the watcher's start, the choice) */
void cover_woke(int src);            /* power 0: SRC, powerd's outOfScreenSaver number (6: the cover) */
void icon_cover(double cx, double cy, double s, int g);
/* sleepscreen.c: the sleep screen's daemon, a child of the gesture watcher */
void sleepd_start(const char *self);
extern const char *sleep_wake_modes;   /* the sleep screens a wake updates, by id ("today"; Bitchit: "blockclock mempool") */
extern int (*sleep_has_data)(const char *mode);     /* MODE has cached data (0: fetch before draw) */
extern int (*sleep_mode_syncs)(const char *mode);   /* MODE wakes to sync even if not in sleep_wake_modes */
extern int (*screensaver_faces)(const char **ids, const char **names, int max);   /* Python apps' sleep faces */
extern int (*sleep_ssh_may_start)(void);   /* the program's: SSH may come back at a wake (NULL: always; the CyberSlate:
					    * not while the user holds Wi-Fi off, wifi_need.c) */
extern void (*screensaver_chosen)(const char *id);   /* app_screensaver.c: the program's, as a sleep screen is chosen */
int sleep_wifi_up(int *was, char *seen, size_t n);   /* a sleep wake's Wi-Fi: on, connected (1), or not within 100 s */
void sleep_wifi_done(int was);                       /* off again if it was off */
int sleepscreen_save(const unsigned char *px, int w, int h, int stride);   /* the frame → Amazon's custom sleep images */
void sleepscreen_unsave(void);   /* those gone again (only if they're ours) */
/* the screen at the sleep, for "None" (2026-11-15, ticket #47): /dev/fb0 as it was, "RSU1" + w, h, stride, rotate (int32)
 * + h rows; in RAM, gone at the wake. SLEEP_UNDER is the one drawn; .app (the app's, before its lock lands in the fb)
 * and .watch (the daemon's) are the two grabs it is chosen from */
#define SLEEP_UNDER "/tmp/rossini-sleep-under"
#define HIBERNATED "/tmp/rossini-hibernated"   /* this sleep went to disk (sleepscreen.c, from its suspending to the next goingToScreenSaver; cover.c) */
#define LOCK_SHOWN "/tmp/rossini-lock-shown"   /* the app's pid while its lock shows after a wake (lockscreen.c; ticket #62):
						* a sleep then keeps the last frame, the screen being the lock */
int sleep_grab(const char *path);   /* /dev/fb0 → PATH: 0 = saved */
const char *sleep_under_path(void);  /* app_screensaver.c: the grab None draws (SLEEP_UNDER; ROSSINI_SLEEP_UNDER: tests) */

/* app_bluetooth.c: Bluetooth (2026-11-06): on/off, the connection, paired devices (Connect/Disconnect), through acsbtfd;
 * its state for Apps' row */
extern Screen bluetooth_screen;
extern int bt_keyboards;   /* Pair a device offers Keyboard (1, default); 0 where there's no HID host to pair one with (the
			    * Oasis 3: Amazon's BSA stack has none; the CyberSlate sets it from rossini-bt being there) */
void icon_bluetooth(double cx, double cy, double s, int g);
void bt_tick(int every_ms);
extern int bt_events;           /* main.c's radio watcher is up: btfd's changes come to bt_changed */
void bt_changed(int state);     /* btfd's BTstateChanged */
extern int wifi_events;         /* … wifid's and cmd's to wifi_event */
void wifi_event(int kind, int v);   /* 1 wirelessEnable, 2 signal of 5, 3 cmState code */
int wifi_cm_code(const char *s);
void wifi_ask_now(void);   /* ask acsbtfd if it's been EVERY_MS (in the background) */
int bt_state(void);           /* -1 not known yet, 0 off, 1 on, 2 connected, 3 turning on, 4 turning off */
const char *bt_name(void);    /* the connected device's name ("" if none) */
int bt_look(void);            /* everything shown, as one number: a change means redraw */
void bt_listen_open(void);    /* (Listen's No-headphones card) this screen, closed by itself once headphones connect */
const char *bt_last_name(void);   /* the headphones last connected, else the first paired ("" none) */
void bt_connect_last(void);   /* Bluetooth on if off, then Connect those (in the background) */
void bt_set(int on);          /* Bluetooth on or off (BTenable; the panel's tile) */

/* hwkbd.c: a Bluetooth keyboard (2026-11-08): its keys as the toolkit's lines, from a child of main.c */
void uhid_allow(void);        /* /dev/uhid root:bluetooth 0660, so btmanagerd can make the keyboard an input device */
int hwkbd_present(void);      /* one is connected now */
void hwkbd_run(int fifo_fd);  /* the child's loop: `kbd 1|0`, `type KEY`, `key pageup|pagedown` lines; never returns */

/* main.c: opening and closing apps (Apps opens what's tapped); watch.c: the gesture that opens Apps */
void rossini_open(const char *app);   /* chat, calendar, day, tomorrow, todo, todo:N, journal, blockclock, ssh, wifi,
				       * screensaver, reader (Books), eyeball, whitenoise, papers, news, bluetooth, storytime: here */
void rossini_front(const char *app);   /* the app in front is now APP (the battery's log; Messages' protocols) */
void rossini_close_app(void);   /* an app's ✕: back to Apps (opened on its own: Apps takes its place) */
void rossini_app_closed(void);  /* (main.c: what closing an app does: the Agent's answer stops) */
int watch_main(int argc, char **argv);

/* wifi.c: the header's Wi-Fi icon; Wi-Fi on for the whole session (the process: on as it starts, if off; off as it
 * ends, if we turned it on) */
void wifi_icon_setup(void), wifi_icon_tick(void);
extern void (*wifi_changed)(void);   /* the icon changed (connected, or not) */
int wifi_online(void);               /* wlan0 has an address now */
void wifi_auto_on(void);             /* on, if it's off */
extern int wifi_off_keeps_bt;        /* (wifi.c) the CyberSlate: Wi-Fi off in one tap, Bluetooth on again (2026-11-14) */
void wifi_off(const char *why);       /* airplane mode; Bluetooth on again after, if it was on */
extern void (*wifi_auto_on_hook)(void);   /* (wifi.c) the CyberSlate: wifi_need.c's, for wifi_auto_on */
extern void (*wifi_user_switch)(int on);  /* (wifi.c) the user's own switch, on or off: the CyberSlate's needs hear it */
int wifi_radio(void);                     /* wirelessEnable: 1, 0, -1 not known yet */
void wifi_on_if_off(const char *why);     /* on, if it's off */
/* wifi_need.c (the CyberSlate, 2026-11-14, docs/plan-smart-wifi.md): Wi-Fi on only while something needs it */
void wifi_need_init(void), wifi_need_tick(void);
void wifi_need_on(const char *who, int user, double linger_ms);   /* needed until wifi_need_off, then LINGER more */
void wifi_need_off(const char *who);
void wifi_need_for(const char *who, double ms, int user);         /* needed for MS from now */
int wifi_held(void);                      /* the user turned it off: nothing automatic turns it on */
int srow_sync_if_stale(void);             /* (statusrow.c) a sync of everything if the last is 6+ h old (not while held) */
const char *rossini_front_now(void);      /* (shell.c) the app in front: "apps" while Apps is on top */
void wifi_off_later(void);           /* off, 2 s after we close, if we turned it on (not if SSH or another of ours is up) */
void wifi_draw(double x, double y, double w, double h);   /* the header's Wi-Fi icon, anywhere */
int wifi_state(void);                /* 0 off, 1 on (no address, or not checked yet), 2 connected, 3 no internet */
int wifi_look(void);                 /* everything its drawing depends on (state, the connecting frame, bars): changed = draw */
void wifi_note_online(void);         /* an app just reached the internet itself (counts as the icon's check) */
void wifi_tap(void);                 /* the icon's tap: on if off, "no internet": check again (status.c's card) */
void wifi_arcs(double x, double y, double w, double h);   /* the arcs, for status.c's slot (what's shown: wifi_look) */
int wifi_bars(void);                 /* 1–3, connected */
extern void (*wifi_repaint)(void);   /* set (status.c): the icon changed, repaint the slot it's in */

/* status.c: the header's top right (2026-11-08; 2026-11-10 on every screen): the Wi-Fi arcs above the battery; a tap
 * opens the quick-settings panel (Wi-Fi, Bluetooth and SSH tiles, the light, Dark mode, Battery ›, Sync now) */
void status_setup(void), status_tick(void);
void status_slot(double x, double y, double w, double h);   /* drawn somewhere else than a header (Bitcoin's clock) */
void status_open(void);              /* the panel */
void status_open_soon(void);         /* the panel, once the screen in front has drawn the slot (`rossini apps:status`) */
int battery_now(int *cap, int *charging);   /* the gauge: 1 = read (charging: 1 charging, 2 full) */
void draw_battery_icon(double cx, double cy, double w, double h, int level, int charging);
extern Screen status_screen, battery_screen;
extern Screen hotspot_screen;    /* app_hotspot.c (2026-11-10): Hotspot Hunt, the Spin (Wi-Fi direction); Apps › Utilities */
#define STATUS_W 150.0   /* status.c: the header's slot, Wi-Fi and Bluetooth over the battery and SSH, the light's bar */
extern Screen keyboard_screen;   /* app_keyboard.c (2026-11-09): the on-screen keyboard's style and swipe typing; Apps › Utilities */
void icon_keyboard_tile(double cx, double cy, double s, int g);

/* battlog.c: the battery's log (2026-11-08): a child of the gesture watcher writes a line a minute while awake to
 * logs/battery.tsv ("EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP"; ~2 weeks, then battery.tsv.1) */
void battlog_start(void);
/* the program's own columns after ASLEEP (the CyberSlate's: awake.c's BT LIGHT IDLE_s HOLD; Bitchit: NULL, none):
 * their names for the "# …" line, and the minute's values, each after a space, asked in the watcher's child */
extern const char *battlog_more_names;
extern void (*battlog_more)(char *o, size_t n);
void battlog_head(char *o, size_t n);                        /* the "# …" line naming the columns */
void battlog_line(char *o, size_t n, long ma, int audio);    /* this minute's line (`rossini battlog-line` prints both: tests) */
typedef struct { long t; int cap, mah, ma; char st; char app[24]; int wifi, audio, asleep; } BattRow;
/* on the charger that minute (2026-11-11): Charging, Full or Not charging (N, logged since then), or next to nothing
 * drawn from the battery (older lines logged Not charging as D: 0 mA, now and then 1 mA, gauge noise; a Kindle on
 * battery draws ~15 mA and up even with the sleep screen up) */
static inline int batt_plugged(const BattRow *r) { return r->st != 'D' || r->ma <= 2; }
int battlog_load(long since, BattRow **rows);   /* the rows since SINCE (epoch), oldest first; *rows malloc'd */
double battlog_hours_left(void);            /* screen-on hours at the recent screen-on rate (sleep left out); -1 not known */
void front_set(const char *app);            /* main.c: our app in front, for the log (/tmp/rossini-front) */
void wifi_check_soon(void);          /* an app couldn't reach what it needs: check the internet now */
extern int (*wifi_icon_visible)(void);   /* the internet is checked only while this says the icon shows */
/* app_storytime.c: Storytime (2026-11-06): new stories after a book on this Kindle, written on ABVStudio
 * (storytime-sync.sh in a child), read or heard in the Reader */
extern Screen storytime_screen, storytime_new_screen, storytime_pick_screen, storytime_story_screen;
extern Screen storytime_style_screen, storytime_view_screen;   /* Illustrated (2026-11-09): Choose a style, the booklet viewer */
void storytime_show(const char *id, int read);   /* the story page's story, before storytime_story_screen is pushed (a
						 * deep link); READ: then Read it */
void icon_storytime(double cx, double cy, double s, int g);   /* (app_apps.c: a big open book, three twinkles, Aa) */
/* Photos (2026-11-09): ABVStudio's canvases as albums, their pictures full screen, 👍/👎 sent back (pyapps/photos:
 * its network over app.https with the keys the system grants it: SECRETS/grants/photos) */
void icon_socrates(double cx, double cy, double s, int g);   /* (app_apps.c: Debate's tile, the painting's Socrates) */
void icon_academy(double cx, double cy, double s, int g);   /* (app_apps.c: the Academy's tile, Raphael's Plato) */
void icon_photos(double cx, double cy, double s, int g);   /* (app_apps.c: a mountain and the sun in a print) */
/* app_pinknoise.c: Pink Noise (2026-11-14): sounds made as they play (noise_synth.c, by rossini-noise), mixed, a sleep
 * timer, the players' sleep screen on the power button */
extern Screen pinknoise_screen, pn_mixes_screen, pn_timer_screen, pn_doze_screen, pn_out_screen;
extern const char *pinknoise_cmd;            /* rossini-noise (set by rossini); NULL: nothing plays */
extern void (*pinknoise_powerkey)(int on);   /* take the power button from powerd (1) or give it back (0); NULL: never */
void pinknoise_power_key(void);              /* rossini's `powerkey` line while it holds the button */
int pinknoise_hears_buttons(void);           /* its helper runs: the headphones' buttons are its own */
void pinknoise_tick(void);                   /* (Apps' row: each second, whatever is in front) the sleep timer */
int pinknoise_dozing(void);                  /* its sleep screen is up */
int pinknoise_playing(void);                 /* its sounds play now (awake.c: a hold) */
/* the headset's microphone (voice.c; Voice Memo, app_voicememo.c of 2026-11-28, is Journal's since 2026-11-30) */
extern const char *voice_mic_cmd, *voice_play_cmd;   /* rossini-mic, rossini-play (set by rossini); NULL: none */
extern const char *tone_cmd;   /* rossini-tone: the apps' instrument (pyapp.c's {"c":"tone"}); NULL: none */
int transcribe_endpoint(char *url, size_t un, char *key, size_t kn);   /* ABVStudio's transcription: its address and key; 0: no key */
#include "transcript.h"   /* (a recording made text: transcript.c) */
/* (dictate.c, the CyberSlate's) dictation into whatever text is being typed: the keyboard's microphone key */
int dictate_state(void);   /* -1 no headset's microphone to use; 0 idle; 1 listening; 2 the words being fetched */
void dictate_tap(void);    /* the key: start listening; again: stop, and the words go in where the cursor is */
void dictate_cancel(const char *why);   /* dictation, if any, ends now with nothing typed (the power button) */
double voice_settings(double y);             /* Settings › hold Bluetooth: headset mic stack switch */
int voice_settings_tap(const Ev *e);
int headset_stack(void);                     /* (headset.c) our Bluetooth stack is active */
void audiobooks_release(void);               /* (app_audiobooks.c) pause player and close audio stream */
void reader_release(void);                   /* (app_reader.c) stop Read Along Listen and close TTS helper */
void pinknoise_release(void);                /* (app_pinknoise.c) stop Pink Noise and close helper */
void audio_quiet(const char *who);           /* (cyberslate.c) stop all audio players before call/recording */
void audio_back(const char *who);            /* (cyberslate.c) resume player stopped by audio_quiet */
/* radio.c: Boondocking (Wi-Fi off no matter what) and No emissions (no radio at all), the CyberSlate's (2026-11-21) */
enum { RADIO_NORMAL, RADIO_BOONDOCKING, RADIO_NO_EMISSIONS };
int radio_mode(void);                         /* config/radio.conf's, read again when it changes */
const char *radio_mode_word(int m);           /* "Boondocking", "No emissions"; NULL: neither */
long radio_mode_since(void);                  /* when the mode came on (an epoch; 0 none) */
void radio_mode_set(int m, const char *who);  /* the user's tap: M on (its radios off), or RADIO_NORMAL */
void radio_init(void);                        /* (prog_init) the hook every radio-on asks */
void radio_guard_start(void);                 /* (the watcher) the guard: a radio on in a mode goes off again; #55 */
int radio_look_main(int argc, char **argv);   /* `rossini radio-look SECONDS`: the guard's look, once a second, by hand and for the test */
void pinknoise_sleep_prep(void);             /* (awake.c, before any sleep) its sleep screen closed, the button given back */
void icon_pinknoise(double cx, double cy, double s, int g);   /* its tile: a moon and waves */
#endif
