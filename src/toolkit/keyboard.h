/*
 * keyboard.h — the on-screen keyboard.
 *
 * It sits at the bottom of the screen and handles its own touches (screens
 * with moves on): the key under the finger inverts at once (DU), follows a
 * sliding finger, and types when the finger lifts. A swipe across the
 * letters draws a trail and comes out as KB_SWIPE with its path; a slide
 * along the space bar moves the cursor (KB_CURSOR) instead of typing a space. Backspace deletes on touch
 * and repeats while held. Shift: one tap = the next letter, a double tap =
 * caps lock. 123 / #+= / ABC switch pages. Refreshes are DU (fast, 1-bit); a
 * screen should GL16 kb_dirty()'s area once typing pauses, to restore the
 * antialiasing.
 */
#ifndef CYBERSLATE_KEYBOARD_H
#define CYBERSLATE_KEYBOARD_H
#include <stdio.h>
#include "ui.h"

#define KB_H (DH < 900 ? 284.0 : 398.0)     /* design units, at the bottom of the canvas */
#define KB_Y (DH - KB_H)
#define KB_STRIP_H (DH < 900 ? 50.0 : 62.0) /* the suggestion strip, just above the keys */
#define KB_TOP (KB_Y - KB_STRIP_H)

enum { KB_NONE, KB_TEXT, KB_BACKSPACE, KB_ENTER, KB_PICK, KB_SWIPE, KB_CURSOR, KB_MIC, KB_HIDE };
/* When the text is empty, the backspace key becomes a keyboard-dismiss key (showing a keyboard with ▾) and emits
 * KB_HIDE so the editor hides the keyboard. Call kb_set_back_hides() when emptiness changes; the key repaints. */
void kb_set_back_hides(int on);
/* x, y: where the finger was for that key (design units: the dictionary decodes them);
 * pick: the suggestion slot tapped (KB_PICK), or characters to move (KB_CURSOR: a slide along the
 * space bar, ±1 per step); KB_SWIPE: the path (npath points, valid until the
 * next touch) and the shift state it was drawn under (1 = capitalise, 2 = caps lock) */
typedef struct {
	int action;
	char text[8];
	double x, y;
	int pick;
	const double *px, *py, *pt;   /* (pt: centiseconds) */
	int npath, shift;
} KbOut;

/* Swipe detection, per device: 0 (PW2/Oasis) = a motion that starts with a jump (a second finger landing:
 * their controllers glide between the two over ~100 ms) needs SWIPE_CS_JUMP of fast motion to be a swipe;
 * N > 0 = it's a swipe once N reports in a row moved fast (the Kindle Basic: X jumps to a second finger in
 * one report and then stays, so a jump that keeps moving is a quick swipe). CYBERSLATE_KB_JUMP_STEPS overrides. */
extern int kb_jump_steps;
/* 1 (Kindle Basic 2024): defer swipe-trail updates that overlap an inking region until it finishes (ui.c
 * update_free; HWTCON stalls overlapping updates and flashes keys black). 0: send immediately. CYBERSLATE_KB_TRAIL_PACE overrides. */
extern int kb_trail_pace;
/* > 0 (Kindle Basic 2024: 45, 0.6 key): treat a touch as a swipe once the finger moves this far (design units)
 * from touch-down onto another letter at any speed (catches slow, short swipes like "as"). 0: speed and length
 * rules only. CYBERSLATE_KB_SWIPE_DIST overrides. */
extern double kb_swipe_dist;
/* Keyboard preferences in CYBERSLATE_HOME/config/keyboard.conf (`style=outlined|large`, `swipe=on|off`), reloaded by
 * kb_reset(). Large: bare bigger letters without key outlines. Swipe off: hunt-and-peck only. */
enum { KB_STYLE_OUTLINED, KB_STYLE_LARGE };
extern int kb_style, kb_swipe_on;
/* 1: letter keys always show uppercase labels and only the shift key reflects shift state (repaints one key in DU
 * instead of the whole keyboard). 0: switch letter labels between lowercase and uppercase. */
extern int kb_caps_keys;
/* 1: tie style and swipe typing into one toggle key left of the comma (outlined keys = hunt-and-peck; bare letters =
 * swipe typing; key is inverted when swipe is on), saved in keyboard.conf. 0: configure style and swipe separately. */
extern int kb_mode_key;
void kb_set_swipe_mode(int on);   /* the choice made (saved; the next draw lays the keys out in it) */
/* Dictation: shows a microphone key left of the comma whenever kb_mic() returns ≥ 0 or -2 (headset mic available):
 * -2 disabled (offline, greyed out), 0 idle, 1 listening (inverted), 2 transcribing (grey). Tapping emits KB_MIC when
 * enabled; call kb_mic_show() on state change. NULL disables the key. */
extern int (*kb_mic)(void);
void kb_mic_show(void);
void kb_settings_load(void);
int kb_settings_save(void);          /* 0: written */
/* the user's average tap offset (editor.c learns it from finished words): a tap picks its key at (x - dx, y - dy) */
void kb_offset(double dx, double dy);
/* Configure the keyboard for a field (called by the editor before kb_reset()). NUMPAD opens on a ten-key number
 * pad (7 8 9 on top; − / , . space, ABC for letters, whose 123 returns to the pad). STRIP 0 hides the suggestion
 * strip so the keyboard occupies only KB_Y..DH and the band above belongs to the screen. */
void kb_layout(int numpad, int strip);
void kb_reset(int cap);              /* the first page (letters, or the pad); shift on for the first letter if cap (no drawing) */
void kb_draw(void);                  /* the whole keyboard (no refresh) */
void kb_seen(FILE *f);               /* write keyboard key rects/ids to `seen` output when visible */
/* a touch event: 1 if it was the keyboard's; OUT = the first keystroke it made (KB_NONE if none),
 * kb_next() the others (a glide can make two) */
int kb_event(const Ev *e, KbOut *out);
int kb_next(KbOut *out);
void kb_flush(void);                 /* after each batch of input: refresh the swipe trail (A2) */
int kb_repeating(void);              /* backspace held: call kb_tick every ~80 ms */
int kb_tick(KbOut *out);             /* 1 with an action while repeating */
void kb_autocap(int on);             /* shift for the next letter (sentence start); not over caps lock */
Rect kb_dirty(void);                 /* the area refreshed with DU since the last call (device px) */
/* the strip's three slots (NULL or "" = empty); BOLD = the slot space will type. REFRESH: DU it now */
void kb_suggest(const char *const s[3], int bold, int refresh);
/* the clipboard (shared by every text field) */
void kb_clip_set(const char *s, int n);
const char *kb_clip(void);   /* "" when empty */
#endif
