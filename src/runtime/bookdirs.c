/*
 * bookdirs.c — where the slate's books and audiobooks are kept (bookdirs.h).
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bookdirs.h"
#include "ui.h"

const char *books_dirs(void) { return env_or("CYBERSLATE_BOOKS", CS_DEFAULT_STORAGE "/books"); }
void books_write_dir(char *o, size_t n) {
	const char *p = books_dirs();
	while (*p == ' ' || *p == '\t') p++;
	size_t l = strcspn(p, " \t");
	snprintf(o, n, "%.*s", (int)l, p);
}
const char *audiobooks_dir(void) { return env_or("AUDIOBOOKS_DIR", CS_DEFAULT_STORAGE "/audiobooks"); }
int audiobook_ext_ok(const char *path) {
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".mp3") || !strcasecmp(e, ".m4b") || !strcasecmp(e, ".m4a") || !strcasecmp(e, ".mp4"));
}
static void (*ab_added_fn)(void);
void os_on_audiobook_added(void (*fn)(void)) { ab_added_fn = fn; }
void bookdirs_audiobook_added(void) { if (ab_added_fn) ab_added_fn(); }
static const OsReader *reader_ops;
void os_reader_register(const OsReader *r) { reader_ops = r; }
void bookdirs_open_dir(const char *dir, int from_chat) {
	if (reader_ops && reader_ops->open_dir) reader_ops->open_dir(dir, from_chat);
}
void bookdirs_open_find(const char *path, const char *title, const char *quote, const char *chapter,
			void (*failed)(const char *why)) {
	if (reader_ops && reader_ops->open_find) reader_ops->open_find(path, title, quote, chapter, failed);
	else if (failed) failed("Books isn't available");
}
void bookdirs_open_file(const char *path, const char *title, const char *author, const char *cover,
			int listen, void (*failed)(const char *why)) {
	if (reader_ops && reader_ops->open_file) reader_ops->open_file(path, title, author, cover, listen, failed);
	else if (failed) failed("Books isn't available");
}
static void (*rec_list_fn)(void (*add)(const char *key, const char *title, const char *sub, long when));
static int (*rec_dir_fn)(const char *key, char *dir, size_t n);
void os_recordings_register(void (*list_fn)(void (*add)(const char *key, const char *title, const char *sub, long when)),
			    int (*dir_fn)(const char *key, char *dir, size_t n)) {
	rec_list_fn = list_fn, rec_dir_fn = dir_fn;
}
void bookdirs_recordings(void (*add)(const char *key, const char *title, const char *sub, long when)) {
	if (rec_list_fn && add) rec_list_fn(add);
}
int bookdirs_transcript_dir(const char *key, char *dir, size_t n) {
	return rec_dir_fn ? rec_dir_fn(key, dir, n) : 0;
}
