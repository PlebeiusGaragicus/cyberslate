/*
 * voices.h — the voices the slate reads aloud in (voices.c): its own two, and the Studio's as the slate keeps their
 * list; and the screen one is chosen on (src/shell/voicepick.c). Books' Listen and the voice answers are read in
 * (readaloud.c) are both chosen from here.
 */
#ifndef CYBERSLATE_VOICES_H
#define CYBERSLATE_VOICES_H

/* the slate's own (speak.h's voice_files finds each: 0 Joanna, 1 Salli) */
extern const char *const VOICE_OWN_ID[2], *const VOICE_OWN_NAME[2];   /* "kindle:joanna", "Joanna" */
const char *voice_label(const char *id);      /* a voice's name, whichever it is */

/* ---- The Studio's ---- */
enum { VG_MINE, VG_BM, VG_BF, VG_AM, VG_AF, VG_ES, VG_FR, VG_HI, VG_IT, VG_PT, VG_OTHER, VG_N };   /* their groups; MINE: cloned */
extern const char *const VOICE_GROUP[VG_N];   /* "British · men" */
typedef struct { char id[64], name[48]; int group, rank; } StudioVoice;
int studio_here(void);                        /* there is a key for the Studio's speech, and a voice program */
void studio_look(void);                       /* the key and the address are read again at the next question */
int studio_voice_key(const char **url, const char **key);   /* the Studio's speech URL and key (0: no key here) */
const StudioVoice *studio_voices(int *n);     /* the list as kept, by group; good until the next studio_voices_load */
void studio_voices_load(void);                /* read again from the cache */
void studio_voices_fetch(void);               /* asked of the Studio again (once a minute at most) */
const StudioVoice *studio_voice(const char *id);   /* one in the list (NULL: not in it) */
const char *studio_voice_name(const char *id);     /* its name, in the list or not */
int studio_voice_id_ok(const char *id);
int studio_voice_kokoro(const char *id);      /* one of Kokoro's by its id's shape, not a cloned one */

/* ---- The picker (src/shell/voicepick.c) ---- */
typedef struct {
	const char *title, *cur;              /* the header; the voice chosen now */
	int studio;                           /* 1: the Studio's voices only; 0: the slate's own first */
	void (*chose)(const char *id);        /* a voice tapped: to be kept, and heard. The picker stays up, to try others */
	void (*left)(void), (*tick)(void);    /* it closed; five times a second while it is up (NULL: nothing) */
} VoicePick;
void voice_pick(const VoicePick *p);
int voice_pick_up(void);                      /* it is the screen in front */
void voice_pick_say(const char *note);        /* the line over the voices, from the next drawing ("": what a tap does) */
void voice_pick_list_changed(void);           /* (voices.c) the Studio's list is another */
#endif
