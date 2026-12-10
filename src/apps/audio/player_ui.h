/* player_ui.h — what the two players draw and ask the same way (2026-11-12, docs/plan-cleanup.md step 5).
 * The players: Audiobooks' (app_audiobooks.c: files played by rossini-play; Podcasts plays in it) and the Reader's
 * Listen (app_reader.c: sentences fed to rossini-tts). Each keeps its engine, its screens and its settings; these are
 * the parts that were two copies: the controls' glyphs, the bottom row's pills, the Light card, the No headphones
 * card, the paused Kindle's sleep. */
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
void player_light_icon(double cx, double cy, int lv);   /* a sun, grey and struck through when the light is off */

/* the big row: ⏮ 30 ⏯ 30 ⏭ centred on CY. PLAYING 1: ⏯ shows pause. NEXT_G: ⏭'s grey (LIGHT: nothing after) */
typedef struct { int prev, back, play, fwd, next, back_s, fwd_s; } PlayerHots;   /* back_s/fwd_s: the skips' seconds (0: 30) */
void player_transport(double cy, int playing, int next_g, const PlayerHots *h);
void player_transport_small(double x0, double x1, double cy, int playing, const PlayerHots *h);   /* BACK_S ⏯ FWD_S in X0…X1 */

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
/* What a player's pill shows and steps (2026-11-30, the user: "replace the volume control we currently have in our
 * players with a true headset control"): the headset's own volume when it tells it (headset.c: what its buttons
 * change too), and then the player's own gain is left at full; a headset that doesn't tell: the player's own gain
 * (OWN, 0–100, squared), as before. */
int headset_volume(void);                 /* (headset.c, as rossini.h says them) */
void headset_volume_step(int dir);
int headset_calls(void);
int bt_state(void);
int player_vol_now(int own);              /* the level to draw */
float player_vol_gain(int own);           /* the gain the player's program gets */
int player_vol_step(int *own, int dir);   /* a tap on − or +: 1 *OWN changed (the caller sends its gain and saves it); 0 the headset's was stepped */
int player_vol_top(int own, int up);      /* at the end: nothing more that way */
void player_vol_told(void);               /* the headset told of a change: the pill on screen, if it shows another level, drawn again */
void player_speed(double sx, double ry, int rate, int hot_slower, int hot_faster);   /* − 1.2× + */

/* the light (powerd's flIntensity). "Off while listening": off while it plays, its level kept in *SAVED (-1: not
 * turned off by us) and put back on a pause, a stop, while the Light card is open, as the player goes */
int player_light_get(void);
void player_light_set(int v);
/* the light while listening (statusrow.c, 2026-11-13): DIM fades slowly to 1, NORMAL slowly back up, OFF is 0 at once
 * (the players' sleep screen); light_forget: a level set by hand, nothing to come back to */
enum { LIGHT_NORMAL, LIGHT_DIM, LIGHT_OFF };
void light_mode(int mode, const char *who), light_forget(void);
int light_is_dim(void);
/* each second, whatever is in front (the CyberSlate's prog_tick): Playback Dimming's dim is given up while the control
 * center is open or another screen (Dream catcher's note, an app) covers the player that asked for it. The player dims
 * again when it is back in front (the user, 2026-11-15: "if I'm playing a podcast with dimming.. and I use the control
 * center it should brighten"; a Dream catcher note was typed dimmed) */
void player_light_front(void);
int rossini_awake(void);   /* (shell.c; as rossini.h) 0 while the Kindle sleeps: the players ignore headphone buttons then */
void light_restore_stale(void);   /* an app start: a dim an earlier run left (config/light-base): the light back */
void light_sleeping(void);   /* (power 1) a fade under way: stopped at once, its end level kept for the wake */
void light_woke(void);       /* (power 0) that level */
void light_sleep_coming(void);   /* a sleep asked for (awake.c): levels set till power 1 (≤ 3 s) wait for the wake */
void light_closing(void);   /* (shell.c, the app closing awake) a fade under way: its end level now, no loop left */
void player_light_hold(int dim, int *saved, const char *who);   /* DIM 1: slowly to 1; 0: slowly back (statusrow.c light_mode) */

/* the Light card: − level +, "Off while listening" (OFF_WHILE NULL: no such row), Dark mode (where Amazon has it).
 * The owner's Screen is an overlay with .area; it calls _open in enter (after its light is back on) */
typedef struct {
	double y;               /* the card's top */
	int *off_while;         /* the setting (NULL: the row isn't offered) */
	void (*changed)(void);  /* … was switched: save it */
	int *saved;             /* player_light_hold's: forgotten when the level is set by hand */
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
void out_card_auto(const OutCard *c);                 /* auto-connect if HFP is alive while A2DP dropped (ticket #224) */

/* the Kindle put to sleep as by its power button (lockscreen.c; SSH's hold on the screen saver let go first, back at the
 * wake). The CyberSlate's code asks awake.c (awake_sleep), which calls this: when it sleeps by itself is awake.c's */
void player_sleep_kindle(void);
/* ---- the players' sleep screen (2026-11-13: Podcasts, Audiobooks and Read Along's Listen the same) ------------------
 * Small buttons along the top (back 15 · ⏯ · on 15, the skips as far in from the edges as from ⏯), the picture full
 * width under them, the title centred under it (or a line over it), and the power button's tab: WAKE. In each player,
 * while it plays, the tab says LOCK. The tab: black, rounded at the top, square into the bottom edge, at
 * PLAYER_POWER_X across (the Kindle Basic 2024's button, on its bottom edge right of the middle). */
#define PLAYER_POWER_X 0.70   /* (0.6 at first, then 0.64, 0.68, 0.70: the user's, 2026-11-11) */
#define PLAYER_DZ_BH 60.0     /* the buttons' height */
#define PLAYER_DZ_BY 16.0     /* … their top */
#define PLAYER_DZ_SKIP_W 150.0
#define PLAYER_DZ_PLAY_W 210.0
#define PLAYER_DZ_TOP (PLAYER_DZ_BY + PLAYER_DZ_BH + 16)   /* the picture's top */
#define PLAYER_DZ_LINES 174.0  /* under it (full width: DH - TOP - DW): two lines of title, centred, and the tab */
#define PLAYER_DZ_SKIP_MS 15000
double player_doze_side(void);      /* the picture's square */
double player_doze_lines_y(void);   /* the lines' top (the picture's foot) */
void player_power_tab(const char *what);
void player_doze_buttons(int playing, int hot_back, int back_s, int fwd_s);   /* hots HOT_BACK, +1 ⏯, +2 on; the skips' seconds */
#define PLAYER_SKIPS_N 5
extern const int PLAYER_SKIPS[PLAYER_SKIPS_N];   /* the skips' choices in seconds (Apps › Podcasts/Audiobooks' page) */
void player_skips(const char *conf, int *back, int *fwd);   /* app_audiobooks.c: CONF's (podcasts, audiobooks) skips, s */
void player_set_skip(const char *conf, int fwd, int secs);
void player_doze_lines(const char *over, const char *title);   /* OVER NULL: the title alone, centred; the tab WAKE */
/* the line over the title says what a bookmark made meanwhile saved, for 3 s (the headphones' bookmark;
 * player_doze_note; the players' ticks redraw the lines as player_doze_noting changes) */
void player_doze_note(const char *s);
int player_doze_noting(void);
/* A bookmark is its player's own (2026-11-29, the user: "Journal should only contain the journal, no more bookmarks";
 * until then each also went to Journal, which kept its note): a line of the player's marks file, tab-separated, its
 * note one of the fields. These work on such a file: */
int player_marks_drop(const char *path, const char *prefix);   /* its newest line starting PREFIX gone */
int player_marks_field(const char *path, const char *prefix, int field, const char *text);   /* … that line's field
	FIELD (from 0) set to TEXT (tabs and newlines in it: spaces; fields before it that aren't there: empty): 1 done */
int player_mark_fields(char *line, char **f, int max);   /* LINE cut at its tabs (and its newline): how many fields */
/* a bookmark made on the player (not its sleep screen): "Bookmarked at WHEN" and [Add a note] [Done]; Add a note pauses
 * (STATE() 1: playing → TOGGLE()), the note typed in (field_screen), and Save or ‹ plays on. NOTE: the player keeps the
 * note typed (in its marks file); UNDO: the card's trash (two taps): the bookmark out of the player's list */
extern Screen player_mark_screen;
void player_mark_card(const char *when, int (*state)(void), void (*toggle)(void), void (*undo)(void), void (*note)(const char *text));
/* the last thing played (2026-11-13, the user: "The cyberslate should know the last thing that was playing.. read
 * along|audiobook|etc"): KAPPS_HOME/config/lastplay, one line APP\tID\tTITLE\tSUB\tCOVER, written as each player
 * starts (Podcasts, Audiobooks: play_book; Read Along: listen_start). The control center's play row and the
 * headphones' Play read it (cyberslate.c) */
typedef struct { char app[16], id[72], title[300], sub[300], cover[600]; } PlayerLast;
void player_now_playing(const char *app, const char *id, const char *title, const char *sub, const char *cover);
int player_last(PlayerLast *l);   /* 1: there is one */
void player_last_clear(const char *app, const char *id);   /* played to its end: no last played (if it's this one) */
/* Dim while listening, the players' one light control (2026-11-13, the user: "our brightness control is no longer
 * needed - the only thing we need is a 'dim while listening' toggle"): since that evening in the header, left of the
 * control center's box and as tall (the user: "move the "Dim" button to the top bar and have it say "([] Playback\n
 * Dimming)" as a checkbox button on/off. Small font that takes up verticle space of the top bar"): a ☐ (☑ on) and two
 * small lines. (A "Dim" button under the box, struck through when off, before; a ☀ and its Light card before that.)
 * Called after the header; returns its left edge (the title ends 16 before it) */
#define PLAYER_SIDE_TOP (HEADER_H + 22)   /* the right column's first icon (level with the cover's top) */
double player_dim_button(int on, int hot_id);
/* Auto Sleep (the user, 2026-11-15, tickets #33, #34: "Add auto sleep toggle to top"): the same kind of button left of
 * Playback Dimming (RIGHT: its left edge): on, playing untouched for the one sleep setting brings the sleep screen by
 * itself (awake.c; config/power.conf listen_doze, also on Utilities › Power). Its tap: player_auto_tap. The title then
 * gets what's left, as large as fits: player_header_title */
double player_auto_button(int hot_id, double right);
void player_auto_tap(void);
void player_header_title(const char *t, double right);
#endif
