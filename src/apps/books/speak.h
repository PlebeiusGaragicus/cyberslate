/*
 * speak.h — a voice for text that isn't a book (such as BookChat's replies read aloud):
 * reader_tts_cmd (cyberslate-tts) run with pipes, as the Reader's Listen runs it, with sentences queued.
 * One voice at a time; without reader_tts_cmd nothing here does anything.
 */
#ifndef CYBERSLATE_SPEAK_H
#define CYBERSLATE_SPEAK_H
#include <stddef.h>

int speak_available(void);               /* there's a voice program */
void speak_say(const char *s, size_t n); /* queue a sentence (the program starts if it isn't running) */
void speak_stop(void);                   /* drop what's queued and playing */
void speak_close(void);                  /* the program ends */
int voice_files(int salli, char *json, size_t nj, char *mpa, size_t nm);   /* a voice's json and .mpa (0 Joanna, 1 Salli): 1 if both are here */
void speak_poll(void);                   /* read its lines: call every second or so while it runs */
int speak_busy(void);                    /* something queued or being said */
int speak_out(void);                     /* headphones: -1 not known yet, 0 none (the voice waits for them), 1 connected */
int speak_failed(void);                  /* it didn't start, or it died */
int speak_last_id(void);                 /* the id the last speak_say got (ids go up from 1) */
int speak_started(void);                 /* the id of the sentence the voice started last (0: none yet) */
int speak_word(int *at);                 /* the last word heard: its sentence's id (returned) and *AT its byte offset in it */
void speak_watch(void (*fn)(void));      /* FN after the voice program's lines are read and when it ends (pyapp.c: an app's speak) */
/* the voice: "kindle:joanna" (the default), "kindle:salli", or a Studio voice's id with the Studio's URL, key
 * and a folder for its audio (cleared each time the program starts); without them a Studio id is said by the Kindle's
 * own. A change stops what's being said: the next sentence starts the program again */
void speak_voice(const char *id, const char *url, const char *key, const char *dir);
/* app_reader.c's: Read Along's voice picker for another app (TITLE, CUR chosen; the Kindle's own voices first,
 * the Studio's if its key is here; a tap calls CHOSE(id)), the Studio's URL and key (0: none here), a voice's name */
void voice_pick(const char *title, const char *cur, void (*chose)(const char *id));
void voice_pick_studio(const char *title, const char *cur, void (*chose)(const char *id));   /* the Studio's voices only */
int studio_voice_key(const char **url, const char **key);
const char *voice_label(const char *id);
void speak_rate(double r);               /* the speaking rate (1 = the voice's own), from the next sentence on */
void speak_route(const char *to);        /* dual-headset route ("both", "1", "2", or ""/"default" for system route) */
/* Markdown (a model's answer) as what to say: no markers, code blocks left out, links as their text, a list item
 * or a heading its own sentence; '\n' ends a sentence. Malloc'd. The same prefix gives the same text (streaming) */
char *speak_plain(const char *md);
/* the next sentence of PLAIN from *AT: its bytes [*s, *e), *AT moved past it; 0 when none is complete yet
 * (FINAL: the text is all there, the rest is a sentence too) */
int speak_next(const char *plain, size_t *at, size_t *s, size_t *e, int final);
#endif
