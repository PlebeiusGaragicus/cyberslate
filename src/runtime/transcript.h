/*
 * transcript.h — ABVStudio audio transcript manager (transcript.c), stored in cache/books/listen-HASH alongside the
 * Agent's other texts (meta kind=transcript, files, status, sentences.tsv, paper.md with per-paragraph timestamps).
 * An app's way to it is os.h (os_transcript_…), which declares TrFile, TR_… and TR_START_….
 */
#ifndef CYBERSLATE_TRANSCRIPT_H
#define CYBERSLATE_TRANSCRIPT_H
#include <stddef.h>

#include "os.h"

void transcript_dir_of(const char *key, char *dir, size_t n);   /* KEY's folder (made by transcript_prepare) */
int transcript_prepare(const char *key, const char *title, const char *author, const char *app, const char *url,
		       const TrFile *f, int nf, double seconds, char *dir, size_t dn);   /* its meta and files; DIR its folder */
int transcript_state(const char *dir, int *pct, char *why, size_t wn);   /* TR_…; running: PCT and what it does ("Sending"),
									  * failed: WHY */
int transcript_start(const char *dir);   /* 0: begun (or running); TR_START_… */
int transcript_busy(void);               /* one is being made */
void transcript_clock(double s, char *o, size_t n);   /* 2:03, 1:02:03 */
double transcript_time_of(const char *s);             /* "2:03…" → 123; -1 not a time */
extern void (*transcript_changed)(const char *dir);   /* one began or ended (the screens that show it) */
#endif
