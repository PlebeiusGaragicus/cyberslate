/*
 * json.h — a small JSON tokenizer (jsmn-style): one pass over the text fills an
 * array of tokens that point back into it; nothing is copied until asked.
 * Enough for Nostr relay messages and our own cache files.
 */
#ifndef CYBERSLATE_JSON_H
#define CYBERSLATE_JSON_H
#include <stddef.h>

enum { J_OBJ = 1, J_ARR, J_STR, J_PRIM };   /* PRIM: number, true, false, null */
typedef struct {
	int type;
	int start, end;   /* J_STR: the characters between the quotes */
	int size;         /* children: elements, or keys + values of an object */
} jtok;

/* returns the token count, or -1 (bad JSON) / -2 (more than max tokens) */
int json_parse(const char *s, size_t len, jtok *t, int max);
int json_skip(const jtok *t, int i);                          /* the token after i and everything in it */
int json_get(const char *s, const jtok *t, int obj, const char *key);   /* value token, -1 */
int json_at(const jtok *t, int arr, int n);                   /* nth element, -1 */
int json_eq(const char *s, const jtok *t, int i, const char *lit);
/* string token → UTF-8 (unescaped, \u surrogates joined); returns the length, truncates */
size_t json_str(const char *s, const jtok *t, int i, char *out, size_t n);
char *json_strdup(const char *s, const jtok *t, int i);      /* malloc'd, unescaped */
long long json_int(const char *s, const jtok *t, int i);
/* append raw bytes to a malloc'd, NUL-terminated buffer */
void json_put(char **buf, size_t *len, size_t *cap, const char *s, size_t n);
/* append S to a malloc'd buffer as a JSON string literal, with Nostr's (NIP-01) escaping */
void json_quote(char **buf, size_t *len, size_t *cap, const char *s, size_t n);

#endif
