/*
 * bookdirs.c — where the slate's books and audiobooks are kept (bookdirs.h).
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bookdirs.h"
#include "ui.h"

const char *books_dirs(void) { return env_or("CYBERSLATE_BOOKS", "/mnt/us/books /mnt/us/documents"); }
void books_write_dir(char *o, size_t n) {
	const char *p = books_dirs();
	while (*p == ' ' || *p == '\t') p++;
	size_t l = strcspn(p, " \t");
	snprintf(o, n, "%.*s", (int)l, p);
}
const char *audiobooks_dir(void) { return env_or("AUDIOBOOKS_DIR", "/mnt/us/audiobooks"); }
int audiobook_ext_ok(const char *path) {
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".mp3") || !strcasecmp(e, ".m4b") || !strcasecmp(e, ".m4a") || !strcasecmp(e, ".mp4"));
}
static void (*ab_added_fn)(void);
void os_on_audiobook_added(void (*fn)(void)) { ab_added_fn = fn; }
void bookdirs_audiobook_added(void) { if (ab_added_fn) ab_added_fn(); }
