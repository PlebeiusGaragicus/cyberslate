/*
 * blk.c — the normalised chapter file (.blk): one line per block, tab-separated
 * header fields and the block text last. Text uses \x1f style-run marks and \x1e
 * hard line breaks; it never contains tabs or newlines. See reader.h and
 * docs/understanding-ereaders.md §6.5.
 */
#include "reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Chapter *chapter_new(void) { return calloc(1, sizeof(Chapter)); }

Block *chapter_add(Chapter *c, int kind) {
	if (c->n == c->cap) { c->cap = c->cap ? c->cap * 2 : 64; c->b = realloc(c->b, c->cap * sizeof(Block)); }
	Block *b = &c->b[c->n++];
	memset(b, 0, sizeof(*b));
	b->kind = kind;
	b->align = AL_LEFT;
	return b;
}

void chapter_free(Chapter *c) {
	if (!c) return;
	for (int i = 0; i < c->n; i++) free(c->b[i].text);
	free(c->b);
	free(c);
}

int chapter_write(const Chapter *c, const char *path) {
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	fputs("#blk 1\n", f);
	for (int i = 0; i < c->n; i++) {
		const Block *b = &c->b[i];
		fprintf(f, "%d\t%d\t%d\t%d\t%d\t%d\t%s\n", b->kind, b->align, b->indent, b->space_before,
			b->space_after, b->flags, b->text ? b->text : "");
	}
	return fclose(f);
}

Chapter *chapter_load(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = malloc(n + 1);
	if (!buf || fread(buf, 1, n, f) != (size_t)n) { free(buf); fclose(f); return NULL; }
	fclose(f);
	buf[n] = 0;
	Chapter *c = chapter_new();
	char *line = buf, *nl;
	while (line && *line) {
		nl = strchr(line, '\n');
		if (nl) *nl = 0;
		if (strncmp(line, "#blk", 4) != 0) {
			/* kind align indent sb sa flags text (six tabs) */
			char *fields[6], *p = line;
			int ok = 1;
			for (int i = 0; i < 6; i++) {
				fields[i] = p;
				char *t = strchr(p, '\t');
				if (!t) { ok = 0; break; }
				*t = 0;
				p = t + 1;
			}
			if (ok) {
				Block *b = chapter_add(c, atoi(fields[0]));
				b->align = atoi(fields[1]);
				b->indent = atoi(fields[2]);
				b->space_before = atoi(fields[3]);
				b->space_after = atoi(fields[4]);
				b->flags = atoi(fields[5]);
				b->text = strdup(p);
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	free(buf);
	return c;
}
