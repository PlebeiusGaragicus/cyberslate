/*
 * editor.h — the text editor (keyboard, autocorrect, swipe, selection) in an
 * area of a screen: Notes full-screen, BookChat's message box. One at a time.
 */
#ifndef KAPPS_EDITOR_H
#define KAPPS_EDITOR_H
#include "ui.h"

#define ED_CAP (64 * 1024)   /* bytes of text it edits */

typedef struct {
	Screen *screen;                /* the host (its tick_ms runs the backspace repeat and the GL16 settle) */
	double x, w, pt;               /* the text column (design units) and the font size */
	double y, bottom, bottom_kb;   /* the text area's top and bottom, without and with the keyboard */
	double fx, fw;                 /* the band a repainted line is cleared in (the area's full width) */
	int page_keys;                 /* the page keys scroll the text (and a physical keyboard's Up / Down while reading) */
	/* after each edit, the text laid out (ed_lines): return 1 if you moved or resized the area (ed_area)
	 * and will redraw the screen, 0 to let the editor repaint the lines that changed */
	int (*changed)(void);
	void (*kb_changed)(int on);    /* the keyboard was shown or hidden (a redraw follows) */
	int plain;                     /* typed as is: no autocorrect, no capital at a sentence's start, no suggestions (a URL,
	                                * a login, a password: Apps' settings, 2026-11-04) */
	int (*enter)(void);            /* Enter on a physical keyboard: 1 = taken (BookChat: Send); shift+Enter is a new line */
	int nostrip;                   /* plain, and no suggestion strip over the keys (its band is the screen's: KB_Y) */
	int numpad;                    /* a number: the keyboard opens on its ten-key pad (ABC for letters); as nostrip
	                                * (Math's typed answers, 2026-12-07) */
} EdOpts;

void ed_open(const EdOpts *o, const char *text, int n, int readonly);   /* the keyboard starts hidden */
void ed_area(double y, double bottom, double bottom_kb);
void ed_draw(void);                /* the text area, and the keyboard if it's shown (no refresh) */
void ed_draw_text(void);           /* the text area only (no refresh) */
int ed_event(const Ev *e);         /* 1 = the editor's (the keyboard, the text area, a handle drag) */
void ed_tick(void);                /* from the host's tick while its tick_ms is set */
void ed_flush(void);               /* from the host's flush */
void ed_close(void);               /* the host is leaving */
void ed_set_kb(int on);
int ed_kb_on(void);                /* editing (the cursor shows) */
int ed_osk(void);                  /* and the on-screen keyboard is up (not while a physical one is connected) */
const char *ed_text(int *n);
void ed_clear(void);
int ed_dirty(void);                /* edited since ed_open / ed_saved */
void ed_saved(void);
double ed_last_edit(void);
int ed_lines(void);                /* wrapped lines */
double ed_line_h(void);
int ed_readonly(void);
void ed_type(const char *s);       /* previews: type S as keystrokes */
/* Dictation (the CyberSlate's dictate.c): the keyboard's microphone key calls ed_mic_tap (NULL: nothing); the words,
 * when they come, go in with ed_dictated (at the cursor or over the selection, a space before them where the text
 * needs one and one after; nothing if no editor is open or it is read-only: 0); ed_mic_show repaints the key if an
 * editor's keyboard is up */
extern void (*ed_mic_tap)(void);
int ed_dictated(const char *s);
void ed_mic_show(void);
#endif
