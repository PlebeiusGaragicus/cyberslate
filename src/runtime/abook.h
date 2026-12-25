/*
 * abook.h — Audiobooks' books (abook.c): what is in AUDIOBOOKS_DIR, named, timed and with covers.
 * The slow part (tags, durations, covers) is `abook-index`, run in a child; abook_load reads what it wrote,
 * and each book's place.
 */
#ifndef CYBERSLATE_ABOOK_H
#define CYBERSLATE_ABOOK_H

#include <stddef.h>

typedef struct { char *path, *name; double ms, start; } AbFile;
typedef struct { char *name; double ms; } AbChap;
typedef struct {
	char id[17];
	char *dir, *title, *author, *cover;
	AbFile *f;
	int nf;
	double ms;
	int file, finished;
	double at;
	long when;
	AbChap *ch;
	int nch;
} AbBook;

int abook_load(AbBook **out);
int abook_stale(void);
void abook_free(AbBook *b, int n);
int id3_chapters(const char *path, AbChap **out);
void abook_chaps_free(AbChap *c, int n);
void abook_save_place(const AbBook *b);
double abook_elapsed(const AbBook *b);
int abook_index_main(int argc, char **argv);
int abook_serve_main(int argc, char **argv);

#endif
