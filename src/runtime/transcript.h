/*
 * transcript.h — ABVStudio audio transcript manager (transcript.c), stored in cache/books/listen-HASH alongside the
 * Agent's other texts (meta kind=transcript, files, status, sentences.tsv, paper.md with per-paragraph timestamps).
 * Kept separate from cyberslate.h so audio players (apps/audio) can include it directly.
 */
#ifndef CYBERSLATE_TRANSCRIPT_H
#define CYBERSLATE_TRANSCRIPT_H
#include <stddef.h>
typedef struct { const char *path; double start_s; } TrFile;   /* a file of the recording, and where it starts in the whole */
enum { TR_NONE, TR_RUNNING, TR_DONE, TR_FAILED };
enum { TR_START_BUSY = -1, TR_START_NOKEY = -2, TR_START_FAILED = -3 };
void transcript_dir_of(const char *key, char *dir, size_t n);   /* KEY's folder (made by transcript_prepare) */
int transcript_prepare(const char *key, const char *title, const char *author, const char *app, const char *url,
		       const TrFile *f, int nf, double seconds, char *dir, size_t dn);   /* its meta and files; DIR its folder */
int transcript_state(const char *dir, int *pct, char *why, size_t wn);   /* TR_…; running: PCT and what it does ("Sending"),
									  * failed: WHY */
int transcript_start(const char *dir);   /* 0: begun (or running); TR_START_… */
int transcript_busy(void);               /* one is being made */
void transcript_stop(void);              /* (closing) */
void transcript_clock(double s, char *o, size_t n);   /* 2:03, 1:02:03 */
double transcript_time_of(const char *s);             /* "2:03…" → 123; -1 not a time */
extern void (*transcript_changed)(const char *dir);   /* one began or ended (the screens that show it) */
#endif
