/* player_ui.h — shared UI and controls for Audiobooks' player (app_audiobooks.c: files played by cyberslate-play;
 * Podcasts uses it too) and the Reader's Listen (app_reader.c: sentences fed to cyberslate-tts). Each keeps its engine,
 * its screens and its settings; they share the controls' glyphs, the bottom row's pills, the Light card, the No
 * headphones card, the sleep screen, and bookmark helpers. */
#ifndef PLAYER_UI_H
#define PLAYER_UI_H
#include "ui.h"

/* the speeds, by index (both players' settings files keep the index) */
extern const double PLAYER_RATES[];
#define PLAYER_NRATES 15

void fmt_clock(double ms, char *o, size_t n);   /* 1:02:03, 2:03 */

/* glyphs */
void player_tri(double x, double cy, double h, int right, int g);   /* ▶ ◀ from X */
void player_skip_icon(double cx, double cy, double r, int fwd, const char *secs);   /* a circular arrow with SECS in it */
void player_icon_headphones(double cx, double cy, double s, int g);

/* the big row: ⏮ 30 ⏯ 30 ⏭ centred on CY. PLAYING 1: ⏯ shows pause. NEXT_G: ⏭'s grey (LIGHT: nothing after) */
typedef struct { int prev, back, play, fwd, next, back_s, fwd_s; } PlayerHots;   /* back_s/fwd_s: the skips' seconds (0: 30) */
void player_transport(double cy, int playing, int next_g, const PlayerHots *h);
void player_transport_small(double x0, double x1, double cy, int playing, const PlayerHots *h);   /* BACK_S ⏯ FWD_S in X0…X1 */

/* Stateless spatial bottom dock aligned directly above the physical Left & Right bezel buttons:
 * Left pill: [ « BACK_S | ⏸ Pause ] (above Left button), Right pill: [ ▶ Play | FWD_S » ] (above Right button).
 * Highlights the actionable CTA solid black: PLAYING == 1 highlights Pause, PLAYING == 0/2 highlights Play, <0 disabled. */
#define PLAYER_DOCK_H 86.0
typedef struct { int back, pause, play, fwd, back_s, fwd_s; } SpatialDockHots;
void player_spatial_dock(double y, int playing, const SpatialDockHots *h);

/* beside the cover, centred on (MX, MY): Contents (three bars), Bookmark (a ribbon with a +) */
void player_contents_icon(double mx, double my, int hot);
void player_bookmark_icon(double mx, double my, int hot);

/* the bottom row's pills, centred on RY */
#define PLAYER_SPEED_W 190.0
#define PLAYER_ROW_H 64.0   /* the pills' height */
#define PLAYER_ROW_GAP 16.0
#define PLAYER_VOL_X MARGIN
#define PLAYER_VOL_SEG 56.0 /* the − and + ends */
void player_volume(double ry, double w, int vol, int hot_down, int hot_up);   /* from PLAYER_VOL_X, W wide: − ▁▂▃▅ + (VOL 0–100) */
void player_volume_at(double x, double ry, double w, int vol, int hot_down, int hot_up);   /* … from X (the control center's) */
Rect player_volume_area(double ry, double w);                                /* … what a repaint of it refreshes */
/* What a player's volume pill shows and steps: the headset's own volume when it reports one (headset.c, the same
 * level its buttons change), leaving the player's own gain at full; when the headset doesn't report volume, fall back
 * to the player's own gain (OWN, 0–100, squared). */
int headset_volume(void);                 /* (headset.c, as cyberslate.h says them) */
void headset_volume_step(int dir);
int headset_calls(void);
int bt_state(void);
int player_vol_now(int own);              /* the level to draw */
float player_vol_gain(int own);           /* the gain the player's program gets */
int player_vol_step(int *own, int dir);   /* a tap on − or +: 1 *OWN changed (the caller sends its gain and saves it); 0 the headset's was stepped */
int player_vol_top(int own, int up);      /* at the end: nothing more that way */
void player_vol_told(void);               /* the headset told of a change: the pill on screen, if it shows another level, drawn again */
void player_speed(double sx, double ry, int rate, int hot_slower, int hot_faster);   /* − 1.2× + */

/* the light (cyberslate-powerd's level) */
int player_light_get(void);
void player_light_set(int v);
int cyberslate_awake(void);   /* (shell.c; as cyberslate.h) 0 while the slate sleeps: the players ignore headphone buttons then */
void light_sleeping(void);   /* (power 1) the daemon has put the bezel LED out */

/* the Light card: − level +, Dark mode. The owner's Screen is an overlay with .area; it calls _open in enter */
typedef struct {
	double y;               /* the card's top */
} LightCard;
void light_card_open(void);
Rect light_card_area(const LightCard *c);
void light_card_draw(const LightCard *c);
int light_card_event(const LightCard *c, const Ev *e);   /* 0: a tap outside it (the owner pops); 1: its own, or nothing */

/* No headphones (the Kindle Basic has no speaker): Connect NAME (the headphones last used), Bluetooth ›, Not now.
 * The owner keeps the state (it also changes with the player's lines) and pushes its own overlay Screen */
typedef struct {
	const char *who;        /* the log's prefix ("audiobooks", "listen") */
	const char *paused;     /* the line when they went while playing */
	const char *waiting;    /* the line when there were none at Play */
	int *lost;              /* 1: they went while playing */
	int *want;              /* play as soon as they connect */
	double *asked;          /* when Connect was tapped (0: not) */
} OutCard;
Rect out_card_area(void);
int out_card_look(const OutCard *c);   /* changes when the card should be drawn again (connecting, given up) */
void out_card_draw(const OutCard *c);
void out_card_event(const OutCard *c, const Ev *e);   /* (Not now, or a tap outside: pops) */
void out_card_auto(const OutCard *c);                 /* auto-connect if HFP is alive while A2DP dropped */

/* the slate put to sleep as by its power button (lockscreen.c; SSH's hold on the screen saver let go first, back at the
 * wake). The CyberSlate's code asks awake.c (awake_sleep), which calls this: when it sleeps by itself is awake.c's */
void player_sleep_slate(void);
#define PLAYER_SKIPS_N 5
extern const int PLAYER_SKIPS[PLAYER_SKIPS_N];   /* the skips' choices in seconds (Apps › Podcasts/Audiobooks' page) */
void player_skips(const char *conf, int *back, int *fwd);   /* app_audiobooks.c: CONF's (podcasts, audiobooks) skips, s */
void player_set_skip(const char *conf, int fwd, int secs);
/* standby's face (each player's own, standby.c) says what a bookmark made meanwhile saved, for 3 s (the headphones'
 * bookmark; the face's look changes with player_doze_noting) */
void player_doze_note(const char *s);
int player_doze_noting(void);
/* Each player keeps its own bookmarks in a tab-separated marks file (with the note as one of the fields), separate from
 * Journal. Helpers for that file: */
int player_marks_drop(const char *path, const char *prefix);   /* its newest line starting PREFIX gone */
int player_marks_field(const char *path, const char *prefix, int field, const char *text);   /* … that line's field
	FIELD (from 0) set to TEXT (tabs and newlines in it: spaces; fields before it that aren't there: empty): 1 done */
int player_mark_fields(char *line, char **f, int max);   /* LINE cut at its tabs (and its newline): how many fields */
/* a bookmark made on the player (not its sleep screen): "Bookmarked at WHEN" and [Add a note] [Done]; Add a note pauses
 * (STATE() 1: playing → TOGGLE()), the note typed in (field_screen), and Save or ‹ plays on. NOTE: the player keeps the
 * note typed (in its marks file); UNDO: the card's trash (confirmed in a popup): the bookmark out of the player's list */
extern Screen player_mark_screen;
void player_mark_card(const char *when, int (*state)(void), void (*toggle)(void), void (*undo)(void), void (*note)(const char *text));
/* the last thing played: CYBERSLATE_HOME/config/lastplay, one line APP\tID\tTITLE\tSUB\tCOVER, written as each player starts
 * (Podcasts, Audiobooks: play_book; Books: listen_start). The control center's play row and the headphones' Play
 * read it (cyberslate.c) */
typedef struct { char app[16], id[72], title[300], sub[300], cover[600]; } PlayerLast;
void player_now_playing(const char *app, const char *id, const char *title, const char *sub, const char *cover);
int player_last(PlayerLast *l);   /* 1: there is one */
void player_last_clear(const char *app, const char *id);   /* played to its end: no last played (if it's this one) */
#define PLAYER_SIDE_TOP (HEADER_H + 22)   /* the right column's first icon (level with the cover's top) */
/* the player's title in the header, as large as fits left of RIGHT */
void player_header_title(const char *t, double right);

/* ---- Shared countdown sleep timer and chooser card (Audiobooks/Podcasts, Pink Noise) -------------------------------- */
typedef struct {
	double at;       /* deadline (now_ms), 0 = off */
	int mins;        /* selected choice in minutes (0 = off, <0 = player-specific e.g. end of chapter) */
	int fading;      /* 1 while fading down before expiration */
	double fade_ms;  /* fade duration in ms (10000 Audiobooks, 30000 Pink Noise) */
} PlayerTimer;
void player_timer_set(PlayerTimer *t, int mins);
void player_timer_clear(PlayerTimer *t);
int player_timer_mins_left(const PlayerTimer *t);
int player_timer_fast(const PlayerTimer *t, int playing);
/* Advance countdown while PLAYING: returns 0 (idle/waiting), 1 (fading: *GAIN_SCALE in 0..1), 2 (expired & cleared). */
int player_timer_tick(PlayerTimer *t, int playing, double *gain_scale);

typedef struct {
	double bottom_ref;                        /* y reference above bottom row (card top is bottom_ref - h) */
	double h;                                 /* card height (470 Audiobooks, 540 Pink Noise) */
	double grid_y;                            /* y offset of choice grid from card top (146 or 160) */
	int wrap_sub;                             /* 0 single-line text_box (+86), 1 two-line text_wrap (+84) */
	void (*moon_icon)(double cx, double cy);  /* header crescent glyph */
	const int *choices;                       /* choice values in minutes */
	int nchoices;
	int current;                              /* currently selected choice value */
	const char *(*label)(int idx);
	void (*subtitle)(char *buf, size_t n);
	void (*on_pick)(int idx, int mins);       /* called right after pop() on choice tap */
} PlayerSleepCard;
Rect player_sleep_card_area(const PlayerSleepCard *c);
void player_sleep_card_draw(const PlayerSleepCard *c);
void player_sleep_card_event(const PlayerSleepCard *c, const Ev *e);
#endif
