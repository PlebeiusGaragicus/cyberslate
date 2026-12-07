/*
 * zip.c — see zip.h. Reads the central directory (the only reliable source of
 * entry metadata), then a local header per entry. Deflate entries go through
 * stb_image's raw-deflate inflater, which the kapps binary already links for PNG.
 */
#include "zip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "puff.h"   /* the zlib reference inflate: stb v2.27's is buggy (see NOTES) */

#define MAX_ENTRY (96u * 1024 * 1024)   /* refuse absurd entries (zip bombs) */
#define MAX_ENTRIES 20000

struct Zip { FILE *f; ZipEntry *e; int n; };

static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned long rd32(const unsigned char *p) {
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}
Zip *zip_open(const char *path, char *err, size_t errn) {
	FILE *f = fopen(path, "rb");
	if (!f) { snprintf(err, errn, "cannot open %s", path); return NULL; }
	if (fseek(f, 0, SEEK_END) != 0) { fclose(f); snprintf(err, errn, "not seekable"); return NULL; }
	long fsz = ftell(f);
	if (fsz < 22) { fclose(f); snprintf(err, errn, "file too small for a ZIP"); return NULL; }
	long tail = fsz < 65557 ? fsz : 65557;
	unsigned char *buf = malloc(tail);
	if (!buf) { fclose(f); snprintf(err, errn, "out of memory"); return NULL; }
	if (fseek(f, fsz - tail, SEEK_SET) != 0 || fread(buf, 1, tail, f) != (size_t)tail) {
		free(buf); fclose(f); snprintf(err, errn, "cannot read the ZIP tail"); return NULL;
	}
	long eocd = -1;
	for (long i = tail - 22; i >= 0; i--)
		if (rd32(buf + i) == 0x06054b50) { eocd = i; break; }
	if (eocd < 0) { free(buf); fclose(f); snprintf(err, errn, "no ZIP end-of-central-directory (not a ZIP?)"); return NULL; }
	unsigned count = rd16(buf + eocd + 10);
	unsigned long cdoff = rd32(buf + eocd + 16);
	if (count == 0xFFFF || cdoff == 0xFFFFFFFF) {   /* ZIP64 */
		free(buf); fclose(f); snprintf(err, errn, "ZIP64 is not supported"); return NULL;
	}
	free(buf);
	if (count > MAX_ENTRIES) { fclose(f); snprintf(err, errn, "%u entries: too many", count); return NULL; }

	Zip *z = calloc(1, sizeof(*z));
	if (!z) { fclose(f); snprintf(err, errn, "out of memory"); return NULL; }
	z->f = f;
	z->e = calloc(count ? count : 1, sizeof(ZipEntry));
	if (!z->e) { zip_close(z); snprintf(err, errn, "out of memory"); return NULL; }

	/* walk the central directory */
	unsigned char h[46];
	if (fseek(f, (long)cdoff, SEEK_SET) != 0) { zip_close(z); snprintf(err, errn, "bad central directory offset"); return NULL; }
	for (unsigned i = 0; i < count; i++) {
		if (fread(h, 1, 46, f) != 46 || rd32(h) != 0x02014b50) {
			snprintf(err, errn, "corrupt central directory at entry %u", i);
			zip_close(z);
			return NULL;
		}
		unsigned flags = rd16(h + 8), method = rd16(h + 10);
		unsigned long long csize = rd32(h + 20), usize = rd32(h + 24);
		unsigned nlen = rd16(h + 28), elen = rd16(h + 30), clen = rd16(h + 32);
		unsigned long long off = rd32(h + 42);
		if (usize == 0xFFFFFFFF || csize == 0xFFFFFFFF || off == 0xFFFFFFFF) {
			snprintf(err, errn, "ZIP64 entry is not supported");
			zip_close(z);
			return NULL;
		}
		if (flags & 1) { snprintf(err, errn, "entry is encrypted (password-protected ZIP)"); zip_close(z); return NULL; }
		ZipEntry *e = &z->e[z->n];
		if (nlen >= sizeof(e->name)) { snprintf(err, errn, "entry name too long"); zip_close(z); return NULL; }
		if (fread(e->name, 1, nlen, f) != nlen) { snprintf(err, errn, "truncated entry name"); zip_close(z); return NULL; }
		e->name[nlen] = 0;
		if (fseek(f, elen + clen, SEEK_CUR) != 0) { snprintf(err, errn, "truncated central directory"); zip_close(z); return NULL; }
		if (usize > MAX_ENTRY) { snprintf(err, errn, "entry %s is too large", e->name); zip_close(z); return NULL; }
		e->method = method, e->usize = usize, e->csize = csize, e->off = (long long)off;
		z->n++;
	}
	return z;
}

int zip_count(const Zip *z) { return z->n; }
const ZipEntry *zip_entry(const Zip *z, int i) { return i >= 0 && i < z->n ? &z->e[i] : NULL; }

int zip_find(const Zip *z, const char *name) {
	for (int i = 0; i < z->n; i++)
		if (!strcmp(z->e[i].name, name)) return i;
	for (int i = 0; i < z->n; i++)
		if (!strcasecmp(z->e[i].name, name)) return i;
	return -1;
}

unsigned char *zip_read(Zip *z, int idx, size_t *len, char *err, size_t errn) {
	const ZipEntry *e = zip_entry(z, idx);
	if (!e) { snprintf(err, errn, "no such entry"); return NULL; }
	unsigned char lh[30];
	if (fseek(z->f, (long)e->off, SEEK_SET) != 0 || fread(lh, 1, 30, z->f) != 30 || rd32(lh) != 0x04034b50) {
		snprintf(err, errn, "bad local header for %s", e->name);
		return NULL;
	}
	unsigned nlen = rd16(lh + 26), elen = rd16(lh + 28);
	if (fseek(z->f, nlen + elen, SEEK_CUR) != 0) { snprintf(err, errn, "bad local header for %s", e->name); return NULL; }
	unsigned char *raw = malloc(e->csize ? (size_t)e->csize : 1);
	if (!raw) { snprintf(err, errn, "out of memory"); return NULL; }
	if (e->csize && fread(raw, 1, (size_t)e->csize, z->f) != (size_t)e->csize) {
		free(raw);
		snprintf(err, errn, "truncated data for %s", e->name);
		return NULL;
	}
	unsigned char *out;
	if (e->usize == 0) {   /* an empty entry: nothing to inflate */
		free(raw);
		out = malloc(1);
		if (!out) { snprintf(err, errn, "out of memory"); return NULL; }
		out[0] = 0;
		*len = 0;
		return out;
	}
	if (e->method == 0) {
		out = malloc(e->usize + 1);
		if (!out) { free(raw); snprintf(err, errn, "out of memory"); return NULL; }
		memcpy(out, raw, (size_t)e->usize);
		*len = (size_t)e->usize;
	} else if (e->method == 8) {
		out = malloc((size_t)e->usize + 1);   /* (+1: the NUL below; one byte short until 2026-11-15) */
		if (!out) { free(raw); snprintf(err, errn, "out of memory"); return NULL; }
		unsigned long dlen = (unsigned long)e->usize, slen = (unsigned long)e->csize;
		int rc = puff(out, &dlen, raw, &slen);
		if (rc != 0 || (unsigned long long)dlen != e->usize) {
			free(out);
			free(raw);
			snprintf(err, errn, "inflate failed for %s (csize %llu usize %llu out %lu rc %d)", e->name,
				 e->csize, e->usize, dlen, rc);
			return NULL;
		}
		*len = (size_t)dlen;
	} else {
		free(raw);
		snprintf(err, errn, "unsupported compression method %u for %s", e->method, e->name);
		return NULL;
	}
	free(raw);
	out[*len] = 0;   /* NUL for callers that treat it as text */
	return out;
}

void zip_close(Zip *z) {
	if (!z) return;
	if (z->f) fclose(z->f);
	free(z->e);
	free(z);
}
