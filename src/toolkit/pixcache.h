/*
 * pixcache.h — what is slow to make and safe to keep between processes, kept in a folder only root can reach:
 * pictures as they were decoded and fitted (an app's thumbnails: decoded once, not at every open), and the CA bundle's
 * trust anchors (net.c: parsed once, not at every https request).
 */
#ifndef CYBERSLATE_PIXCACHE_H
#define CYBERSLATE_PIXCACHE_H
#include <sys/stat.h>
#include "ui.h"

/* the folder: /var/local/cyberslate-cache on the Kindle (ext4, 0700, root's), when this process is root; CYBERSLATE_PRIV_DIR if
 * set (the Mac's tests; "" = none). NULL: nothing is kept (not root, or the folder isn't root's alone) */
const char *priv_dir(void);

/* PATH as it was decoded fitted into W x H pixels (TURN degrees), if kept since the file last changed: 1, *G filled
 * (its px malloc'd). 0: not kept. *_stat takes a caller's verified fstat (no extra stat on an untrusted path). */
int pixcache_get(const char *path, int w, int h, int turn, Gray *g);
int pixcache_get_stat(const char *path, const struct stat *st, int w, int h, int turn, Gray *g);
/* keep G (PATH fitted into W x H, TURN), for the next process that draws it; the oldest go past PIXCACHE_MB */
void pixcache_put(const char *path, int w, int h, int turn, const Gray *g);
void pixcache_put_stat(const char *path, const struct stat *st, int w, int h, int turn, const Gray *g);
#endif
