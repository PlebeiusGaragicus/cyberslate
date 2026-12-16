/*
 * zip.h — the minimum ZIP reader an EPUB needs: the end-of-central-directory
 * record, the central directory, and deflate/stored entries. No ZIP64, no
 * encryption, size caps (zip bombs). Deflate entries are inflated with puff.
 */
#ifndef CYBERSLATE_READER_ZIP_H
#define CYBERSLATE_READER_ZIP_H

#include <stddef.h>

typedef struct {
	char name[512];
	unsigned method;           /* 0 stored, 8 deflate */
	unsigned long long usize, csize;
	long long off;             /* local header offset */
} ZipEntry;

typedef struct Zip Zip;

Zip *zip_open(const char *path, char *err, size_t errn);
int zip_count(const Zip *z);
const ZipEntry *zip_entry(const Zip *z, int i);
/* case-sensitive first, then case-insensitive; -1 if absent */
int zip_find(const Zip *z, const char *name);
/* malloc'd bytes (NUL-terminated for convenience), *len set; NULL on error */
unsigned char *zip_read(Zip *z, int idx, size_t *len, char *err, size_t errn);
void zip_close(Zip *z);

#endif
