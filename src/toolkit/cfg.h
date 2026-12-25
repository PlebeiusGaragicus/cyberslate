/*
 * cfg.h — KEY=value settings and secret file reader/writer (.conf and .env files).
 *
 * Reading skips leading/trailing whitespace, optional "export ", and surrounding quotes; '#' lines are ignored.
 * Writing updates KEY in place (or appends) and writes atomically via write_file().
 */
#ifndef CYBERSLATE_CFG_H
#define CYBERSLATE_CFG_H
#include <stddef.h>

void cfg_path(char *p, size_t n, const char *name);                      /* CYBERSLATE_HOME/config/NAME */
int cfg_get(const char *path, const char *key, char *out, size_t n);     /* 1: KEY present and non-empty */
long cfg_int(const char *path, const char *key, long def);               /* KEY as integer, or DEF */
int cfg_set(const char *path, const char *key, const char *value);       /* 0: written (no line breaks) */
int cfg_seti(const char *path, const char *key, long v);
int cfg_has_keys(const char *path);                                      /* file uses KEY=value format */

/* Secrets live in CYBERSLATE_SECRETS (default SECRETS_DEFAULT, mode 0700/0600, root-only). */
#define SECRETS_DEFAULT "/var/local/cyberslate"
#define SECRET_FILES "llm.env voice.env storytime.env photos.env add-event.env calendars.txt"
void secret_path(char *p, size_t n, const char *name);
int secret_get(const char *file, const char *key, char *out, size_t n);  /* KEY=value from secret FILE */
int abv_studio_key(char *out, size_t n);                                 /* voice.env API_KEY, else llm.env if Cyberstudio */
int abv_studio_origin(char *out, size_t n);                              /* scheme://host[:port] of Studio, else https://api.abvstudio.net */
const char *secrets_dir(void);
void secrets_move_all(void);
#endif
