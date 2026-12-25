/*
 * chatdoor.c — the way from C to Blank Slate (chatdoor.h).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "chatdoor.h"
#include "cfg.h"
#include "json.h"
#include "pyapp.h"
#include "ui.h"

static Screen *picker_sc;
void os_chat_picker_register(Screen *s) { picker_sc = s; }
Screen *chat_picker_get(void) { return picker_sc; }

/* blankslate/chats.tsv, a chat a line, newest first: ID \t WHEN \t TURNS \t PENDING \t KEY \t ABOUT \t TITLE [\t LIVE] */
int chat_list(const char *key, ChatRef *out, int max) {
	char p[700];
	snprintf(p, sizeof(p), "%s/%s/chats.tsv", cs_home, CHAT_APP);
	FILE *f = fopen(p, "rb");
	if (!f) return 0;
	char *line = NULL;
	size_t cap = 0;
	int n = 0;
	while (getline(&line, &cap, f) > 0) {
		char *c[8] = {0}, *s = line;
		int k = 0;
		line[strcspn(line, "\n")] = 0;
		for (; k < 8; k++) {
			c[k] = s;
			char *tab = strchr(s, '\t');
			if (!tab) { k++; break; }
			*tab = 0, s = tab + 1;
		}
		if (k < 7 || (key && strcmp(c[4], key))) continue;
		if (n < max && out) {
			ChatRef *r = &out[n];
			memset(r, 0, sizeof(*r));
			snprintf(r->id, sizeof(r->id), "%s", c[0]), snprintf(r->title, sizeof(r->title), "%s", c[6]);
			snprintf(r->about, sizeof(r->about), "%s", c[5]);
			r->when = atol(c[1]), r->turns = atoi(c[2]), r->pending = atoi(c[3]), r->live = k > 7 && c[7] && atoi(c[7]) > 0;
		}
		n++;
	}
	free(line);
	fclose(f);
	return out && n > max ? max : n;
}
void chat_key_of(const char *dir, char *key, size_t n) {
	const char *b = strrchr(dir, '/');
	snprintf(key, n, "about:%s", b ? b + 1 : dir);
}
typedef struct { char *s; size_t n, cap; } Item;
static void put(Item *it, const char *k, const char *v) {   /* ,"K":"V" (V NULL: left out) */
	if (!v) return;
	json_put(&it->s, &it->n, &it->cap, it->n ? ",\"" : "{\"", 2), json_put(&it->s, &it->n, &it->cap, k, strlen(k));
	json_put(&it->s, &it->n, &it->cap, "\":", 2), json_quote(&it->s, &it->n, &it->cap, v, strlen(v));
}
static int hand(Item *it) {   /* the item to the app's inbox, the app opened at it */
	Screen *s = pyapp_screen(CHAT_APP);
	json_put(&it->s, &it->n, &it->cap, "}", 1);
	if (s && it->s) pyapp_inbox(CHAT_APP, it->s), pyapp_push_at(s, "open");
	else logm("chat: %s isn't here", CHAT_APP);
	free(it->s);
	return s != NULL;
}
int chat_new(void) {
	Item it = {0};
	put(&it, "kind", "open"), put(&it, "fresh", "1");
	logm("chat: a fresh one");
	return hand(&it);
}
static int about(const char *dir, const char *title, const char *how) {
	Item it = {0};
	char key[200];
	const char *b = strrchr(dir, '/');
	chat_key_of(dir, key, sizeof(key));
	put(&it, "kind", "open"), put(&it, "key", key), put(&it, "about", b ? b + 1 : dir), put(&it, "title", title), put(&it, how, "1");
	logm("chat: about %s (%s)", key + 6, how);
	return hand(&it);
}
int chat_about(const char *dir, const char *title, int fresh) { return about(dir, title, fresh ? "fresh" : "last"); }
int chat_about_pick(const char *dir, const char *title) { return about(dir, title, "pick"); }
int chat_take(const char *id) {
	Item it = {0};
	put(&it, "kind", "open"), put(&it, "sid", id);
	logm("chat: %s taken up", id);
	return hand(&it);
}
int chat_take_key(const char *key, const char *id) {
	ChatRef r[64];
	int n = chat_list(key, r, 64);
	for (int i = 0; i < n; i++)
		if (!id || !strcmp(r[i].id, id)) return chat_take(r[i].id);
	return 0;
}
int chat_add(const char *dir, const char *title) {
	Item it = {0};
	const char *b = strrchr(dir, '/');
	put(&it, "kind", "open"), put(&it, "add", b ? b + 1 : dir), put(&it, "title", title);
	logm("chat: %s added", b ? b + 1 : dir);
	return hand(&it);
}
int chat_seed(const char *user, const char *shown, const char *answer, const char *key) {
	Item it = {0};
	put(&it, "kind", "open"), put(&it, "fresh", "1"), put(&it, "key", key), put(&it, "user", user), put(&it, "shown", shown), put(&it, "answer", answer);
	logm("chat: one begun%s%s", key ? " for " : "", key ? key : "");
	return hand(&it);
}
int chat_start(const char *text) {
	Item it = {0};
	put(&it, "kind", "open"), put(&it, "fresh", "1"), put(&it, "text", text);
	logm("chat: a new one, its first message given");
	return hand(&it);
}
int chat_article_cache(const char *app, const char *key, const char *title, const char *author, const char *url,
		       const char *md, char *dir, size_t dn, int *words) {
	char t[300], u[600], au[200], p[900];
	snprintf(t, sizeof(t), "%s", title && *title ? title : "Article");
	snprintf(u, sizeof(u), "%s", url ? url : "");
	snprintf(au, sizeof(au), "%s", author ? author : "");
	for (char *c = t; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	for (char *c = u; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
	for (char *c = au; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
	uint64_t h = 1469598103934665603ULL;
	for (const char *c = app; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	h = (h ^ 0) * 1099511628211ULL;
	for (const char *c = key && *key ? key : t; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	snprintf(dir, dn, "%s/cache", cs_home), mkdir(dir, 0755);
	snprintf(dir, dn, "%s/cache/books", cs_home), mkdir(dir, 0755);
	snprintf(dir, dn, "%s/cache/books/article-%016llx", cs_home, (unsigned long long)h), mkdir(dir, 0755);
	int w = 0;
	for (const char *c = md; *c; c++) w += (c == md || c[-1] == ' ' || c[-1] == '\n') && *c != ' ' && *c != '\n';
	if (words) *words = w;
	char *meta = malloc(2400);
	if (!meta) return 1;
	snprintf(meta, 2400, "title=%s\nauthor=%s\nlang=en\ningest=1\nchapters=0\nwords=%d\nsource=%s\nkind=article\napp=%s\n", t, au, w, u, app);
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	int bad = write_file(p, md);
	snprintf(p, sizeof(p), "%s/meta", dir);
	bad |= write_file(p, meta);
	free(meta);
	return bad != 0;
}
