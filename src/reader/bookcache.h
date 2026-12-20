/*
 * bookcache.h — shared helpers for reading ingested book caches (cache/books/<sha>/meta, ch/NNNN.blk
 * and books/<sha>.state), shared across app_reader.c, app_books.c, booktools.c, bookctx.c, chatpick.c, and pyapp.c.
 */
#ifndef CYBERSLATE_BOOKCACHE_H
#define CYBERSLATE_BOOKCACHE_H

#include <stddef.h>

/* Read KEY=VAL from a cache/books/<sha>/meta buffer; sets out[0]=0 when absent, returns 1 if found. */
int book_meta_get(const char *buf, const char *key, char *out, size_t n);

/* Strip \x1fX style marks and map \x1e -> ' ' into OUT (no trim). */
void book_plain_buf(const char *s, char *out, size_t n);

/* Strip \x1fX style marks, map \x1e -> ' ', trim leading/trailing spaces; caller frees result (NULL on OOM). */
char *book_plain_dup(const char *s);

/* Return pointer to supported ingestible extension (.epub/.azw3/.azw/.mobi/.kfx) or NULL. */
const char *book_ingest_ext_ok(const char *path);

/* True when a short first paragraph is a bare heading label ("CHAPTER 2", "Part I", "12") that pairs with the next line. */
int book_bare_heading(const char *s);

typedef struct {
	int ch, pg, blk0, blk1, pct;
	int lp_ch, lp_blk, lp_wi;
	int back_ch, back_pg, back_blk, back_pct;
	float pt;
	int nfields;
} BookState;

/* Parse HOME/books/SHA.state; returns 1 if the file existed and had >= 1 field, 0 otherwise. */
int book_read_state(const char *home, const char *sha, BookState *st);

#endif
