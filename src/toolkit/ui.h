/*
 * ui.h — the CyberSlate toolkit: one native process draws the whole UI.
 *
 * Layouts use a 758x1024 @ 212 dpi design canvas; every
 * coordinate below is in design units and is scaled (uniformly, centred) to
 * the real screen. Drawing goes straight into the framebuffer (FBInk's mmap)
 * and nothing shows until a refresh: the e-ink panel only updates when asked,
 * so the framebuffer is effectively our back buffer.
 *
 * Shapes are antialiased (signed distance per pixel), text is IBM Plex via
 * stb_truetype with a glyph cache, images (book covers) via stb_image.
 * FBInk is only used for the framebuffer and the refresh ioctls, which differ
 * between Kindle generations.
 */
#ifndef CYBERSLATE_UI_H
#define CYBERSLATE_UI_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

/* ---- design canvas --------------------------------------------------------- */
extern double ui_dw, ui_dh;
#define DW (ui_dw)
#define DH (ui_dh)
#define DDPI 212.0
#define MARGIN 30.0

/* greys (logical: 0 black … 255 white) */
#define BLACK 0x00
#define DARK 0x44
#define GRAY 0x88
#define LIGHT 0xC4
#define PALE 0xE8
#define WHITE 0xFF
/* intentional accent colors (color panels only) */
#define DANGER_R 176
#define DANGER_G 26
#define DANGER_B 30
#define TRASH_R 156
#define TRASH_G 22
#define TRASH_B 26

typedef struct { int x, y, w, h; } Rect;   /* device pixels */

extern int W, H, stride;      /* device screen */
extern double U, OX, OY;      /* design → device: OX + x * U */
extern unsigned char *fb;
extern int screen_dpi, fb_rotate, inv_gray, fb_color;
extern char ui_device_name[64];
extern unsigned char *fb_rgb, *fb_rgb_tag, *fb_rgb_luma;
extern int fb_rgb_on;
#define CS_DEFAULT_DIR     "/opt/cyberslate"
#define CS_DEFAULT_HOME    "/mnt/onboard/cyberslate"
#define CS_DEFAULT_STORAGE "/mnt/onboard"
extern const char *cs_dir, *cs_home;

double X(double x);
double Y(double y);
int px(double v);                                   /* design length → device px */
Rect drect(double x, double y, double w, double h); /* design rect → device rect */
Rect rect_union(Rect a, Rect b);
Rect rect_clamp(Rect r);
int rect_empty(Rect r);
Rect full_screen(void);
double ux(int devx);                                /* device → design */
double uy(int devy);

/* ---- drawing (design units, into the framebuffer, clipped) ------------------ */
void set_clip(Rect r);
Rect current_clip(void);
void clear_clip(void);
void clear_screen(int g);
void fill_rect(double x, double y, double w, double h, int g);          /* sharp, snapped */
void round_rect(double x, double y, double w, double h, double r, int g); /* antialiased */
void round_frame(double x, double y, double w, double h, double r, double t, int g);
void line(double x0, double y0, double x1, double y1, double t, int g); /* round caps */
void dashed_line(double x0, double y0, double x1, double y1, double t, double dash, int g);
void disc(double cx, double cy, double r, int g);
void ring(double cx, double cy, double r, double t, int g);           /* r = middle of the stroke */
void arc(double cx, double cy, double r, double t, double a0, double a1, int g); /* degrees, 0 = east, clockwise */
void polygon(const double *xy, int n, int g);                         /* n points, even-odd */
void hline(double x0, double x1, double y, double t, int g);           /* sharp rule */
void invert_round(Rect r, double radius);                              /* device rect, design radius */
void invert_round_gray(Rect r, double radius);                         /* invert only untagged grayscale pixels (dark-mode tiles) */

/* pixel save/restore (device rects) */
typedef struct { Rect r; unsigned char *px; } Saved;
Saved save_rect(Rect r);
void restore_rect(Saved *s);   /* also frees */
void free_saved(Saved *s);
extern int (*panel_inverted)(void);   /* set where the panel can invert what it shows (dark mode): pictures drawn inverted */
void blur_rect(Rect r, int rad, int fade);   /* soften what is there (device px radius), washed toward white by FADE 0–255 */

/* color tint mode (no-op when !fb_color): maps logical grey 0..255 between two RGB endpoints into the RGB overlay */
void draw_tint_begin(int r, int g, int b);                        /* 0 (BLACK) -> (r,g,b), 255 (WHITE) -> white */
void draw_ink_begin(int r, int g, int b);                         /* 0 (BLACK) -> black, 255 (WHITE) -> (r,g,b) */
void draw_hl_begin(int r, int g, int b);                          /* translucent multiply highlighter (keeps dark ink underneath) */
void draw_ramp_begin(int r0, int g0, int b0, int r1, int g1, int b1);
void draw_tint_end(void);
void stroke_seg(double x0, double y0, double r0, double x1, double y1, double r1, int g); /* tapered round-capped segment */
void stroke_seg_pencil(double x0, double y0, double r0, double x1, double y1, double r1, int g, double density); /* world-space paper-tooth graphite/colored pencil */
void draw_tint_reset(void);                                            /* clear tint stack between screen draws */
int draw_tint_active(void);
int draw_ramp_get(int *r0, int *g0, int *b0, int *r1, int *g1, int *b1);
void draw_blend_px(int x, int y, int g, int a);   /* clip-free antialiased pixel write honoring tint & RGB tag */
void draw_rgb_clear_rect(Rect r);                 /* clear RGB tags over R (used when blurring or painting grey backdrops) */
int draw_write_png(const char *path);             /* save framebuffer PNG: 3-ch RGB when color pixels exist, else 1-ch grey */
int qr_draw_ex(const char *text, double cx, double y, double box, int ecc, int max_ver, int invert, int fill_bg);
void qr_draw(const char *text, double cx, double y, double box);   /* … as most screens show one */

/* ---- text -------------------------------------------------------------------- */
/* (italics, serif: Reader; MARKER: Audiobooks' cassette labels, optional → SEMI; CYBER: Apps wordmark,
 * optional → MONO_BOLD; CLOCK: Apps clock, fonts/clock.ttf (Vollazee, device only), optional → MONO_BOLD;
 * SCRIPT: Allura (OFL), optional → SERIF_I; BOOK_R..BOOK_BI: Books' swappable reading font family) */
enum {
	SANS, SEMI, BOLD, MONO, MONO_BOLD, SANS_I, SERIF, SERIF_I, SERIF_B,
	MARKER, CYBER, CLOCK, SCRIPT,
	BOOK_R, BOOK_I, BOOK_B, BOOK_BI,
	NFONTS
};
enum { LEFT, CENTRE, RIGHT };
int fonts_load(void);
int font_swap(int f, const char *path);   /* CYBER from another font file: 0, or -1 (as it was) */
/* Swap BOOK_R..BOOK_BI to a reading font family: "plex-serif", "plex-sans", or paths to Regular/Italic/Bold/BoldItalic. */
int book_font_load(const char *reg, const char *ital, const char *bold, const char *bold_ital);
/* Draw a font specimen string using a cached arbitrary TTF/OTF file (or "plex-serif" / "plex-sans"), centred in box. */
void font_specimen_box(const char *path, double pt, double x, double y, double w, double h, int align, int g, const char *s);
double text_w(int f, double pt, const char *s);                        /* design units */
double line_h(int f, double pt);                                       /* design units */
double cap_h(int f, double pt);
double ascent(int f, double pt);                                       /* top of a line → its baseline */
/* one line with its top at y; returns the x after it. Clipped to the clip rect. */
double text(int f, double pt, double x, double y, int g, const char *s);
extern int text_bold;       /* 0–5: draw text heavier (isotropic optical weight in book mode). Set around a draw. */
extern int text_book_mode;  /* 1: 4-phase subpixel glyphs, e-ink contrast gamma, OpenType fi/fl ligatures, isotropic weight */
extern double text_track;   /* extra inter-glyph tracking in design units (for micro-tracking justified lines) */
/* Told each text as it is drawn, in design units (NULL but while a test asks what is on the screen: ui.c, `seen`) */
extern void (*text_seen)(double x, double y, double w, double h, const char *s);
/* one line in a box: vertically centred on the cap height, aligned, ellipsized */
void text_box(int f, double pt, double x, double y, double w, double h, int align, int g, const char *s);
/* word-wrapped; returns the y below the last line drawn; maxlines 0 = no limit.
 * lh = line pitch (0 = the font's). Lines past maxlines are cut with an ellipsis. */
double text_wrap(int f, double pt, double x, double y, double w, int maxlines, double lh, int align, int g,
		 const char *s);
int text_lines(int f, double pt, double w, const char *s);             /* how many lines text_wrap would use */
void fit_text(char *s, size_t n, int f, double pt, double w);          /* ellipsize in place */
unsigned utf8_decode(const char **s);                                  /* next code point; advances *s */
int glyph_exists(int f, unsigned cp);                                  /* the font has it (emoji: no) */

/* ---- images ------------------------------------------------------------------ */
typedef struct { int w, h; unsigned char *px; unsigned char *rgb; } Gray; /* 8-bit grey w*h; optional RGB w*h*3 on color panels */
Gray image_load(const char *path, int maxw, int maxh);                 /* device px box, fitted; px NULL = failed */
Gray image_load_fd(int fd, int maxw, int maxh);                        /* from an already-opened regular file fd */
Gray image_load_shrunk(const char *path, int maxw, int maxh);          /* the same, but never enlarged */
int image_save_jpg(const Gray *g, const char *path, int quality);     /* JPEG (color if g->rgb, else grey) */
int image_is_color(const char *path);                                  /* 1 if >= 3 channels with non-grey RGB pixels */
int image_size(const char *path, int *w, int *h);                      /* header only */
int image_size_fd(int fd, int *w, int *h);                             /* header only, from an open regular fd */
Gray image_from_memory_color(const unsigned char *b, size_t n, int maxw, int maxh, long max_px, int *sw, int *sh, int want_color);
int image_write_jpg(const Gray *g, FILE *f, int quality);             /* JPEG into an open file; 0 = written */
void image_draw(const Gray *g, int devx, int devy);                    /* ordered-dithered to 16 levels */
void gray_free(Gray *g);
int svg_icon(const char *path, double cx, double cy, double s, int g);  /* (svg.c) an SVG file as a glyph S across at (CX, CY), its ink G; 0: not drawn */
Gray gray_fit(const Gray *g, int maxw, int maxh);                      /* shrink to fit */
Gray gray_turn(Gray g, int degrees);                                   /* turned 90, 180 or 270 clockwise; g is consumed */

/* ---- refresh ----------------------------------------------------------------- */
enum { WF_AUTO, WF_DU, WF_GC16, WF_GL16, WF_A2, WF_REAGL, WF_DU4 };
void update(Rect r, int wf, int flash);   /* device rect */
void update_all(int wf, int flash);
void wait_ink(void);
void wait_ink_rect(Rect r);
/* Refreshes that never land on one still inking (ui.c; the Kindle Basic's swipe trail): after ui_track_ink(),
 * update_free sends R where nothing inks and the rest once it's done (1: some of it waits; the loop sends it). */
void ui_track_ink(void);
/* wait_ink() uses cell time estimates (≤ 2 s) instead of driver markers, whose store overflows on the Kindle Basic
 * 2024 and can stall 5 s (ui.c). Set before the first update; leave 0 on panels without that overflow. */
extern int ink_wait_estimated;
extern Rect ui_actual_rects[4];
extern int ui_actual_nrects;
int update_free(Rect r, int wf);
int ink_busy(Rect r);   /* some of R is still inking, by those estimates: a frame sent now would be held behind it */

const char *wf_name(int wf);

/* ---- events -------------------------------------------------------------------- */
enum {
	EV_DOWN = 1,  /* only to screens with moves on (and always to the press feedback) */
	EV_MOVE,
	EV_UP,
	EV_TAP,       /* x, y = where the finger went down; hot = hotspot there */
	EV_SWIPE,     /* dir: 'u' 'd' 'l' 'r' (the way the finger moved) */
	EV_KEY,       /* key: "pageup" / "pagedown" */
	EV_WAKE,      /* the slate woke from sleep (pause mode) */
	EV_HOLD,      /* the finger stayed put for HOLD_MS (screens with moves on); no tap or swipe follows */
	EV_TYPE,      /* a key on a physical keyboard, only to type_screen: key = the character (UTF-8) or enter, backspace,
	               * delete, tab, esc, left, right, up, down, home, end; "s+" before a name: with shift (selects),
	               * "c+" before a key: with ctrl or cmd (c+a c+c c+x c+v; c+backspace a word), "a+": with alt.
	               * The editor takes them while typing; Tab switches it to reading (and back), where Up and Down
	               * that it doesn't scroll itself come to the host (ed_event 0) */
	EV_FDOWN,     /* each finger apart (screens with fingers on): one came down, moved, lifted. finger = which (the */
	EV_FMOVE,     /* panel's slot: the same from its down to its up; the Kindle Basic tells two at most), x, y; read */
	EV_FUP,       /* from the panel beside X, which goes on giving the first finger's tap, hold and swipe as ever */
	EV_PEN_DOWN,  /* active stylus (MT_TOOL_PEN): only delivered to screens with .stylus=1, never triggers finger UI */
	EV_PEN_MOVE,
	EV_PEN_UP,
};
typedef struct {
	int type;
	double x, y;     /* design units */
	double x0, y0;   /* where the finger went down */
	int devx, devy, rawx, rawy;
	long cs;         /* CLOCK_BOOTTIME centiseconds (kinput serve's stamp) */
	int hot;         /* hotspot id at x0,y0 or -1 */
	int dir;
	char key[16];
	int finger;      /* EV_FDOWN, EV_FMOVE, EV_FUP: which finger */
	double pressure; /* EV_PEN_*: normalized tip pressure 0.0..1.0 */
	int pen_btns;    /* EV_PEN_*: bit 0 = BTN_STYLUS (highlight/side), bit 1 = BTN_STYLUS2 (eraser) */
	int tilt_x, tilt_y; /* EV_PEN_*: tilt degrees (-60..60) */
} Ev;

/* hotspots: registered while drawing; feedback = invert while pressed */
#define HOLD_MS 600
void hot(int id, double x, double y, double w, double h, double radius);
/* until hots_band(0, 0): the touch areas made are cut to the band Y…Y+H (rows drawn in a part of the screen that scrolls:
 * one scrolled out of it isn't there to tap); set and unset within one draw */
void hots_band(double y, double h);
void hot_plain(int id, double x, double y, double w, double h);       /* no press feedback */
/* a tap anywhere in x,y,w,h; the press inverts just the button drawn at sx,sy,sw,sh (radius r): THE RULE, the highlight
 * is the button's shape, never a bigger box round it */
void hot_shape(int id, double x, double y, double w, double h, double sx, double sy, double sw, double sh, double r);
int hot_at(double x, double y);
extern int press_feedback;   /* 0 while a screen shows something other than its hotspots */

/* ---- screens ------------------------------------------------------------------- */
typedef struct Screen Screen;
struct Screen {
	const char *name;
	void (*enter)(void);        /* pushed */
	void (*draw)(void);         /* draw everything into the fb (no refresh) */
	void (*event)(const Ev *e); /* input */
	void (*tick)(void);         /* about once a second while on top */
	void (*leave)(void);        /* popped */
	int moves;                  /* wants down/move/up/hold (switches kinput's move lines on) */
	int overlay;                /* draws over the screen below; refreshed in `area` only */
	Rect (*area)(void);         /* overlay: its device rect */
	void (*flush)(void);        /* after each batch of input (e.g. draw one drag frame) */
	void (*resume)(void);       /* back on top after the screen above it closed */
	int tick_ms;                /* tick every tick_ms instead of every second (0 = 1 s); may change */
	int deghost;                /* leaving flashes the screen black, then white (A2/GL16 frames leave ghosts) */
	int blur;                   /* an overlay: the screen below blurred behind it */
	int fingers;                /* wants EV_FDOWN/EV_FMOVE/EV_FUP: each finger apart, two at once (set_fingers) */
	int stylus;                 /* wants EV_PEN_DOWN/EV_PEN_MOVE/EV_PEN_UP (stylus input is ignored elsewhere) */
	int stylus_ui;              /* allow real stylus tip contact outside paper to tap UI buttons (Scratch exception) */
	int (*stylus_on_paper)(double x, double y); /* optional: 1 if (x,y) is on the drawing paper (else UI if stylus_ui) */
	int player;                 /* a player's own screen: awake, the front buttons are its Pause and Play (shell/buttons.c) */
	int no_home;                /* a swipe down from the top edge is its own, not Home (the lock, player sleep, a canvas): ui_home */
	int secure;                 /* trusted secret screen: blocks screenshots/sleep-capture, PR_SET_DUMPABLE=0, flashes on leave */
	void *ctx;                  /* optional per-instance owner (read via ui_active_screen()->ctx inside callbacks) */
};
unsigned char *blur_take(void);              /* the screen as shown now, blurred (W × H bytes, malloc'd; NULL: no memory) */
void blur_put(const unsigned char *b);       /* … drawn back as the whole screen */
void push(Screen *s);
void pop(void);                 /* the last screen: quit (unless pop_root takes it) */
extern int (*pop_root)(void);   /* the last screen's Back: 1 = handled (it replaced the screen), 0 = quit */
void replace_root(Screen *s);   /* one screen left: S replaces it (leave, then S's enter) */
void replace_top(Screen *s);    /* the top screen goes (its leave; no resume below), S in its place (its enter) */
Screen *top(void);
Screen *top_base(void);         /* the top screen under any overlays (cards, the control center) */
int depth(void);
int stack_has(const Screen *s);   /* S's place on the stack (1: the bottom); 0: not on it */
int stack_has_secure(void);       /* 1 if any screen on the stack has .secure */
void ui_pop_secure(void);         /* pop any top .secure screens (called before sleep) */
Screen *screen_under(const Screen *s);   /* the screen just under S on the stack (NULL: the bottom, or not on it) */
/* the screen whose draw() is running and its depth (else top() and depth()): a screen under an overlay is drawn as
 * though on top (header hooks: ✕ or ‹, the Wi-Fi icon) */
Screen *top_drawn(void);
int depth_drawn(void);
Screen *ui_active_screen(void);   /* the screen whose callback (enter/draw/event/leave/resume/tick/flush) is running */
/* a physical keyboard (the Kindle Basic's Bluetooth one: `CS kbd 1|0` and `CS type KEY` lines). Typing goes to
 * type_screen (the editor's host) while it's on top; on other screens the arrows and space are the page keys
 * (EV_KEY pageup / pagedown). hw_keyboard_changed: called when one connects or goes. */
extern int hw_keyboard;
extern Screen *type_screen;
extern void (*hw_keyboard_changed)(void);
enum { RD_NONE, RD_FAST, RD_FULL, RD_FLASH };
void redraw(int how);           /* draw + refresh the top screen(s) after this event */
void redraw_now(int how);
int redraw_pending(void);       /* a full redraw is coming (skip partial ones) */
extern void (*ui_after_draw)(void);   /* drawn over every full redraw, after the screens (NULL: nothing) */
extern void (*ui_on_frame)(void);     /* called after a frame is refreshed to the panel (NULL: nothing) */
extern void (*ui_on_input)(void);     /* called when a real user touch, key, or button press is handled (NULL: nothing) */
extern void (*ui_on_pagebtn)(int btn, int down);   /* a front button: btn 0 left, 1 right; down 1, then 0. With ui_input_off too: it is not input then */
extern int (*ui_pagebtn_timeout)(void);            /* ms until next page-button gesture deadline, or -1 if idle */
extern void (*ui_pagebtn_tick)(void);              /* fire any expired page-button hold / single-press deadline */
void ui_send_key(const char *k);                   /* deliver an EV_KEY ("pageup" / "pagedown") to the top screen */
extern int ui_hold_draw;              /* 1 while our window is covered by another X window: don't touch /dev/fb0 */
void redraw_area(Rect r);             /* everything drawn again, only R refreshed (GL16); not while a redraw is due */
void ui_after(double ms, void (*fn)(void));   /* one timer: FN once, MS from now (a new call replaces it) */
void redraw_overlay(void);      /* the top screen, an overlay with an area: draw it alone over what's there, refresh its area
                                   (else redraw(RD_FAST)) */
void present(int how);          /* refresh after drawing yourself (RD_FAST: GL16, RD_FULL: GC16, RD_FLASH) */

/* common chrome */
#define HEADER_H 88.0
enum { HOT_BACK = 9000 };
void header(const char *title, const char *right_label, int right_hot);
/* the title as a button: NAME in an outlined pill with a down chevron (a tap: PILL_HOT); returns its right edge */
double header_switch(const char *title, const char *right_label, int right_hot, int pill_hot);
/* the same with N buttons on the right, B[0] at the right edge (NULL labels skipped); a label "+", "…", "trash" or
 * "localsend" is drawn as a round icon button (grey and not tappable when its hot is 0) */
typedef struct { const char *label; int hot; } HeaderBtn;
void header_n(const char *title, const HeaderBtn *b, int n);
/* bold outlined stop/hangup pill ("‹ LABEL") at X, Y with height H (touch target matches pill shape, hot ID); returns
 * its width. header_end(LABEL) places this pill (HOT_BACK) in the next header in place of ‹ or ✕, before the title. */
double end_pill(int id, double x, double y, double h, const char *label);
void header_end(const char *label);
void button(int id, double x, double y, double w, double h, const char *label, int primary);
void small_button(int id, double x, double y, double w, double h, const char *label, int primary);
void footer_note(const char *s);
void panel(double x, double y, double w, double h);
void kv_row(double x, double y, double w, const char *k, const char *v);   /* label left, value right */
void progress_bar(double x, double y, double w, double h, double frac);
void pager(double y, int page, int npages);   /* a screen's pages: at its foot the front buttons' dock, higher up dots in a 64-high band; HOT_PREV / HOT_NEXT */
enum { HOT_PREV = 9001, HOT_NEXT = 9002 };
/* handle page turns for a paged screen: pager-half taps, swipes (left/up: next; right/down: prev), and page keys.
 * Updates *PAGE and requests a redraw if it moved; returns 1 if E was consumed.
 * PG_WRAP wraps past ends; PG_POP/PG_POP1 consume a right swipe on page 0 (or single-page) as a no-op;
 * PG_FULL uses RD_FULL (for covers); PG_TAPS handles pager taps only. */
enum { PG_WRAP = 1, PG_POP = 2, PG_POP1 = 4, PG_FULL = 8, PG_TAPS = 16 };
int pager_event(const Ev *e, int *page, int npages, int flags);
/* discrete list scroller: snaps between row stops as the finger drags, refreshing its band with GL16 at most every
 * 250 ms (a 100 ms tick catches the resting stop; DU is avoided because it flattens greys to black/white). Finger lift
 * triggers a full redraw so hotspots match the new row positions. Owner enables .moves and calls scroller_tick() from
 * tick and flush. */
typedef struct Scroller {
	Screen *screen;                        /* the owner's: its tick_ms is 100 while a finger scrolls */
	double *off;                           /* the scroll (the owner's, in design units) */
	double y, h;                           /* the band */
	double (*stop)(double want, int dir);  /* the stop nearest WANT (DIR 0), the next at or after it (1), before it (-1) */
	void (*draw)(int with_hots);           /* the band drawn at *off (no refresh) */
	int scrolling, scrolled;               /* (ours) a finger is down in the band; this touch scrolled: its tap isn't one */
	double off0, want, pop;
} Scroller;
/* 1 = E was the scroller's (down, move, up, hold, swipe, a page key, the tap of a touch that scrolled): the screen
 * returns. ON 0: nothing to scroll (an empty list) */
int scroller_event(Scroller *s, const Ev *e, int on);
void scroller_tick(Scroller *s);
void scroller_bar(const Scroller *s, double content_h, double max_off);   /* the thin bar at the right (none if it all fits) */
void card_frame(double x, double y, double w, double h);
void toast(const char *msg);        /* a ✓ and MSG in a small card for 1.6 s ("Saved in Journal"); a tap closes it */
void toast_note(const char *msg, const char *sub);   /* no ✓: MSG in bold, SUB in italics under it, centred, 2.6 s */
extern Screen toast_screen;   /* an overlay card: its shadow, white, a black frame */
/* Popup confirmation card (.blur = 1), positioned in the vertical half opposite AT_Y so a second tap
 * in the same spot never triggers YES. Cancel / tap outside pops without calling ON_YES. */
void ui_confirm(double at_y, const char *title, const char *note, const char *yes_label,
		void (*on_yes)(void *), void *ctx);
extern Screen confirm_screen;
#define SWITCH_W 112.0
#define SWITCH_H 60.0
void switch_pill(double x, double y, int on, int g);   /* SWITCH_W x SWITCH_H, the knob right = on; G: BLACK (GRAY: pending) */
/* tabs under a header, as words from the left margin: SEL bold with a bar under it, the others grey; tab i's hot is
 * HOT0 + i. Returns where the row is free again (a status line's x) */
double text_tabs(int hot0, const char *const *labels, int n, int sel);
/* N choices in one pill, SEL filled; choice i's hot is HOT0 + i (FONTS: each label's, NULL = SANS) */
void segmented_pill(int hot0, double x, double y, double w, double h, const char **labels, const int *fonts, int n, int sel);
/* optional rightmost header slot (e.g. status/control-center shortcut): header_extra_w design units wide, drawn by
 * header_extra_draw; taps invoke header_extra_tap instead of the screen. header_extra_rect returns its last rect. */
enum { HOT_HEADER_EXTRA = 9003 };
extern double header_extra_w;
extern void (*header_extra_draw)(double x, double y, double w, double h);
extern void (*header_extra_tap)(void);
extern int (*header_extra_show)(void);
/* Continuous top-right pull-down hook (status.c): what = 0 open mid-swipe, 1 drag move, 2 finger up. */
extern int (*header_extra_drag)(int what, double x, double y);   /* NULL = on every header; else only where it returns 1 */
/* swipe down from within HOME_EDGE_H of the top edge (at least HOME_SWIPE_H down, outside the control-center slot):
 * routed to ui_home unless the top screen is an overlay or sets .no_home, or a keyboard is visible (ui_kb_up).
 * ui_home returns 1 if handled (0 passes the swipe to the screen). */
#define HOME_EDGE_H 78.0    /* (~9 mm on the Basic: inside HEADER_H and strictly within HOT_HEADER_EXTRA's y range) */
#define HOME_SWIPE_H 200.0  /* (~24 mm down: avoids sloppy header taps while staying comfortable one-handed) */
extern int (*ui_home)(void);
extern int ui_kb_up;
Rect header_extra_rect(void);
void header_extra_mark(double x, double y, double w, double h);   /* mark a custom control-center slot rect for this frame */
/* optional Genie / per-app Settings button immediately left of header_extra */
enum { HOT_HEADER_GENIE = 9005 };
/* the front buttons' dock at a screen's foot (the shell's): a tap on one of its places (HOT_DOCK0 + button * 3 + press,
 * two presses, hold) is not the screen's but this hook's */
enum { HOT_DOCK0 = 9010 };
extern void (*ui_before_draw)(Screen *s);   /* a screen is about to be drawn again (the shell forgets the dock it drew) */
extern void (*ui_dock_tap)(int which, int how);
extern int (*ui_dock_pages)(int page, int pages);   /* the shell draws a foot pager as the dock; 1: the left button turns back */
extern int (*header_genie_show)(void);
extern void (*header_genie_tap)(void);
/* optional second header slot, immediately left of Genie / header_extra (e.g. Calendar's sync icon) */
enum { HOT_HEADER_EXTRA2 = 9004 };
extern double header_extra2_w;
extern void (*header_extra2_draw)(double x, double y, double w, double h);
extern void (*header_extra2_tap)(void);
extern int (*header_extra2_show)(void);
Rect header_extra2_rect(void);
double header_right_x(void);   /* the left edge of the last header's right-hand items (design units) */
/* header's left icon: ✕ when header_is_close() returns 1 (Back leaves the app), ‹ otherwise; press highlights a
 * 64-unit circle around the icon */
extern int (*header_is_close)(void);
/* when non-NULL and returning 1, omit the header's ‹/✕ icon and disable HOT_BACK */
extern int (*header_no_back)(void);

/* ---- timers & child processes ---------------------------------------------------- */
double now_ms(void);   /* CLOCK_MONOTONIC */
long boot_cs(void);
typedef void (*job_fn)(int status, const char *out, void *ctx);
/* run `sh -c CMD` in the background; FN gets its exit status and stdout (≤ 1 MiB). FN always runs, once: if the job
 * can't start (JOBS_MAX running, or fork failed) spawn returns -1 and FN gets status -1 and "" from the loop's next pass
 * (never from inside spawn), as for a command that failed */
#define JOBS_MAX 32
pid_t spawn(const char *cmd, job_fn fn, void *ctx);
void jobs_flush_failed(void);                    /* (the loop: the callbacks of jobs that couldn't start) */
int run(const char *cmd, char *out, size_t n);   /* blocking; returns exit status */
void run_bg(const char *cmd);                    /* fire and forget */
int jobs_running(void);
void kill_tree(pid_t pid, int sig);
#define HELPER_STOP_MS 2000
void stop_child(pid_t pid, int ms);              /* a helper child: SIGTERM, ≤ MS for it to go, then SIGKILL */

/* ---- system ------------------------------------------------------------------------ */
void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* when non-zero, never trim logs/ and archive last month's files into logs/YYYY-MM/ on the new month's first write (sys.c) */
extern int logs_keep;
void logs_month(void);   /* before a log's line is written by anything but logm: the month's turn, if it has come */
void logs_each(const char *name, const char *from, void (*fn)(const char *path, void *ctx), void *ctx);   /* NAME's
				files, oldest first: logs/YYYY-MM/NAME (from month FROM, NULL all), logs/NAME.1, logs/NAME */
/* the touch recorder: on while CYBERSLATE_HOME/touchlog exists; lines go to CYBERSLATE_HOME/logs/touch.txt */
extern int tlog_on;
void tlog_check(void);   /* (the main loop, every 2 s) */
void tlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int read_file(const char *path, char *buf, size_t n);   /* bytes read, -1; NUL-terminated */
char *slurp_file(const char *path, size_t max_bytes, size_t *len_out);   /* safe regular-file read (malloc'd, NUL-terminated) */
int write_file(const char *path, const char *s);   /* whole, atomically (PATH.tmp.PID renamed over it); 0 = ok */
void ensure_runtime_dirs(void);                    /* ensure cs_run_dir() (/tmp/cyberslate) and /var/run/cyberslate exist */
const char *cs_run_dir(void);                      /* CYBERSLATE_RUN_DIR or /tmp/cyberslate */
void cs_tz_set(void);                              /* TZ for this process: the owner's zone (the slate's clock is UTC) */
const char *run_path(const char *name);            /* cs_run_dir()/NAME (8-slot ring buffer; single-threaded main loop) */
int exists(const char *path);
int storage_present(void);                    /* storage is mounted (not exported over USB) */
const char *env_or(const char *name, const char *def);
const char *dev_input(const char *env, const char *words, const char *def);   /* env, else the first input device whose
							   * name has one of WORDS (space-separated, lower case, in order), else DEF */
const char *batt_dir(void);         /* the fuel gauge's sysfs folder (CYBERSLATE_BATT or bd71827_bat) */
long batt_read(const char *name);   /* fuel gauge attribute (µA, µAh, °C) */
int batt_charging(void);              /* on the charger (its status: Charging, Full, Not charging) */
int ui_dark_get(void);      /* dark mode: 1 on, 0 off, -1 unsupported */
void ui_dark_set(int on);
extern int (*ui_dark_direct_get)(void);   /* direct /dev/fb0 dark-mode hooks */
extern int (*ui_dark_direct_set)(int on);
int wifi_ip(char *out, size_t n);             /* wlan0's IPv4, 0 if none */
void commas(char *out, size_t n, long v);
void sh_quote(char *out, size_t n, const char *s);
int random_token(char *out);                 /* 32 hex characters from /dev/urandom (OUT ≥ 33); 0: none ("") */
extern int ui_mode_pause;                     /* pause (1) or stop (0) launcher session */
extern int ui_power_exit;                     /* pause + POWER_EXIT: we own power, cover, idle */
extern int exit_code;                         /* set + quit = 1 to leave the main loop */
extern int quit;
void after_exit(const char *cmd);             /* run CMD in background and exit the main loop */

/* ---- main loop ---------------------------------------------------------------------- */
int ui_init(void);
void ui_loop(void);
void ui_close(void);
int ui_set_rotate(int rot); /* rotate /dev/fb0 (0..3), reinit geometry, and redraw (no-op if unchanged) */
int ui_set_rotate_quiet(int rot); /* rotate /dev/fb0 (0..3) and reinit geometry without triggering redraw yet */
void tap_reset(void);       /* ignore input made before now */
void set_moves(int on);
void ui_inject_finger(const char *what, int finger, int devx, int devy);   /* (evdev_input.c: per-slot multi-touch) */
void ui_draw_now(void);       /* draw the stack into the fb, no refresh (screenshots) */
double ui_last_input(void);
/* standby (the shell's standby.c): a finger, the pen, the front buttons and a keyboard do nothing, and are no input
 * to anyone's clock. Off again counts as a touch. */
/* A tap made before the panel has finished showing a new screen is dropped (docs/device-contract.md), when this is
 * set; and a full flash cleans the ghosts after this many screens (0: the toolkit's own count). The shell sets both
 * from Settings › Display. */
extern int ui_tap_settle, ui_flash_every;
extern int ui_input_off;
void ui_input_set_off(int off);
/* … but the pen, where the shell says so (a quick note drawn in standby): on a screen for drawing it draws on the
 * paper and picks a control beside it, as awake; a swipe of it does nothing */
extern int ui_pen_standby;
/* … and while input is closed a finger or the pen put down on the screen is still said, answered or not, for the
 * shell to know the slate is handled (NULL: nothing) */
extern void (*ui_closed_touch)(void);
/* called every ui_often_ms while that is over 0 (the shell: the accelerometer looked at, in standby) */
extern void (*ui_often)(void);
extern int ui_often_ms;
void ui_run_jobs(double ms);  /* wait for background jobs (screenshots) */
/* a screen that wants its own job's answer before its first draw: `unsigned m = spawn_mark(); ask(); ui_run_since(m, MS);`
 * waits (input unread!) for the jobs started after M only, MS at most. Keep MS short, or draw first and redraw */
unsigned spawn_mark(void);
int jobs_running_since(unsigned mark);
void ui_run_since(unsigned mark, double ms);
int jobs_fds(int *fds, int max);
void jobs_read(int fd);
void jobs_reap(void);
void on_power(const char *what, int value);
void ui_wake_hook(void);
void ui_tick_hook(void);

/* Direct non-blocking fd watches & in-process event injection (used by sysbus.c on Kobo) */
int ui_poll_watch(int fd, void (*fn)(int fd, void *ud), void *ud);
void ui_poll_unwatch(int fd);
void ui_inject_touch(const char *what, int devx, int devy, int rawx, int rawy);
void ui_inject_pen(const char *what, int devx, int devy, int pressure, int btns, int tilt_x, int tilt_y);
void ui_inject_pagebtn(int which, int down);
void ui_inject_type(const char *key);
void ui_inject_key(const char *key);
void ui_inject_kbd(int present);
void ui_inject_wake(void);

#endif
