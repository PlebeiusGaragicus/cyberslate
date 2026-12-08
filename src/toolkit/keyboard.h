/*
 * keyboard.h — the on-screen keyboard (Notes now, the chat app later).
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
#ifndef KAPPS_KEYBOARD_H
#define KAPPS_KEYBOARD_H
#include "ui.h"

#define KB_H 398.0                 /* design units, at the bottom of the canvas */
#define KB_Y (DH - KB_H)
#define KB_STRIP_H 62.0            /* the suggestion strip, just above the keys */
#define KB_TOP (KB_Y - KB_STRIP_H)

enum { KB_NONE, KB_TEXT, KB_BACKSPACE, KB_ENTER, KB_PICK, KB_SWIPE, KB_CURSOR, KB_MIC, KB_HIDE };
/* the backspace key with nothing to delete (the user, 2026-12-04, ticket #159: "We almost need a keyboard dismiss
 * option", then "Maybe the backspace button can be the keyboard dismiss button when there is no text entered?"): the
 * key shows a keyboard with a ▾ and its touch is KB_HIDE (the editor puts the keyboard away). The editor says when:
 * kb_set_back_hides(its text is empty); the key is drawn again when that changes */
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
 * one report and then stays, so a jump that keeps moving is a quick swipe). KAPPS_KB_JUMP_STEPS overrides. */
extern int kb_jump_steps;
/* 1 (the Kindle Basic): the swipe trail never lands on an update still inking; that part goes once it has
 * (ui.c update_free: its HWTCON holds such updates, and keys along the path flashed black). 0 (PW2/Oasis): as
 * before. KAPPS_KB_TRAIL_PACE overrides. */
extern int kb_trail_pace;
/* > 0 (the Kindle Basic: 45, 0.6 key): a touch is a swipe once the finger is that far (design units) from where it
 * landed and over another letter, at any speed (the speed rules missed slow, short ones: "as" typed "s",
 * 2026-11-04). 0 (PW2/Oasis): only the speed and length rules. KAPPS_KB_SWIPE_DIST overrides. */
extern double kb_swipe_dist;
/* the user's keyboard (the Kindle Basic's Keyboard app, 2026-11-09): KAPPS_HOME/config/keyboard.conf, `style=outlined|large`
 * and `swipe=on|off`, read by kb_reset (every time a keyboard opens). Large: no outlines on the letter keys, bigger
 * letters. Swipe off: no swipe typing; a fast second finger is always a second keystroke (hunt and peck) */
enum { KB_STYLE_OUTLINED, KB_STYLE_LARGE };
extern int kb_style, kb_swipe_on;
/* 1 (the CyberSlate, 2026-11-15): the letter keys always show capitals, as a real keyboard's; only the shift key shows
 * the state, so a shift change repaints that one key (DU), not the keyboard. 0 (Bitchit): a/A faces as before */
extern int kb_caps_keys;
/* 1 (the CyberSlate, 2026-11-15; the user: "normal keyboard with hunt and peck and the second theme with swipe"): the
 * style and swipe typing are one choice (outlined keys: every touch a key; bare letters: swipe typing), switched by a
 * key on the keyboard itself, left of the comma (black while swipe typing is on), and kept in keyboard.conf.
 * 0 (Bitchit): style and swipe apart, set in its Keyboard app, no such key */
extern int kb_mode_key;
void kb_set_swipe_mode(int on);   /* the choice made (saved; the next draw lays the keys out in it) */
/* Dictation (the CyberSlate, 2026-11-30; the user: "I also want dictation opened up everywhere!"): a microphone key left
 * of the comma, there while the program's kb_mic says ≥ 0 (a headset's microphone can be used; looked at as a keyboard
 * opens): 0 idle, 1 listening (the key black), 2 the words being fetched (grey). A tap on it comes out as KB_MIC; the
 * program repaints the key with kb_mic_show when its state changes. NULL (Bitchit): no such key */
extern int (*kb_mic)(void);
void kb_mic_show(void);
void kb_settings_load(void);
int kb_settings_save(void);          /* 0: written */
/* the user's average tap offset (editor.c learns it from finished words): a tap picks its key at (x - dx, y - dy) */
void kb_offset(double dx, double dy);
/* the keys a field wants (the editor, before each kb_reset; the user, 2026-12-07, Math's typed answers: "I dont want
 * [the suggestion bar] - we should be able to disable word suggestion … a 10 key number pad"). NUMPAD: the keyboard
 * opens on a ten-key pad (7 8 9 on top; − / , . space, ABC for the letters, whose 123 comes back to it). STRIP 0: no
 * suggestion strip: the keyboard is only its keys (from KB_Y), the band above them the screen's */
void kb_layout(int numpad, int strip);
int kb_strip_on(void);               /* the strip is there (the keyboard's top: KB_TOP, else KB_Y) */
void kb_reset(int cap);              /* the first page (letters, or the pad); shift on for the first letter if cap (no drawing) */
void kb_draw(void);                  /* the whole keyboard (no refresh) */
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
