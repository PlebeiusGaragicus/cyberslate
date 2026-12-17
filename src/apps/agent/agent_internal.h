/*
 * agent_internal.h — private types and cross-module helpers shared among agent_chat.c,
 * agent_picker.c, and agent_home.c.
 */
#ifndef CYBERSLATE_AGENT_INTERNAL_H
#define CYBERSLATE_AGENT_INTERNAL_H
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "cfg.h"
#include "apps.h"
#include "booktools.h"
#include "editor.h"
#include "helper.h"
#include "icons.h"
#include "agenttools.h"
#include "agentopts.h"
#include "abook.h"
#include "json.h"
#include "keyboard.h"
#include "llm_core.h"
#include "reader/reader.h"
#include "rich.h"
#include "cyberslate.h"
#include "settings.h"
#include "speak.h"



#define AG_MAX_ITEMS 4
#define AG_MAX_JOBS 5
typedef struct { pid_t pid; int id, stopped; char link[700], stream[700]; } AgJob;

/* Shared chat state & helpers (agent_chat.c) */
extern char ag_conv[600], ag_book_file[600], ag_err_msg[600];
extern char ag_notes_owed[AG_MAX_JOBS][64];
extern int ag_conv_voice, ag_home_open_chat, ag_follow, ag_pin, ag_notes_due;
extern double ag_off;
extern const char *(*ag_pick_for)(const char *dir, const char *title);

void ag_paths(void);
void ag_set_of(const char *jsonl, char *o, size_t n);
void ag_set_move(const char *from_jsonl, const char *to_jsonl);
void ag_src_of(const char *jsonl, char *o, size_t n);
void ag_src_move(const char *from_jsonl, const char *to_jsonl);
long ag_fsize(const char *p);
char *ag_slurp(const char *p, long max);
void ag_load_book_choice(void);
const char *ag_item_add(const char *dir, const char *title);
void ag_sidecar_path(const char *jsonl, char *out, size_t n);
void ag_voice_path(const char *jsonl, char *out, size_t n);
void ag_versions_delete(const char *jsonl);
void ag_versions_move(const char *from_jsonl, const char *to_jsonl);
AgJob *ag_job_on(const char *link);
int ag_turns_running(void);
void ag_cur_forget(void);
int ag_bring_in(const char *from);
void ag_archive_chat(void);
void ag_load_transcript(void);
void ag_icon_listen(double cx, double cy, double s, int g);
int ag_chat_empty(void);
const char *ag_chat_title(void);
void ag_segmented(double x, double y, double w, double h, const char **lbl, int n, int cur, int hot0);
jtok *ag_j_parse(const char *s, int *nt);
void ag_first_question(const char *path, char *out, size_t n);

/* Shared home/history helpers (agent_home.c) */
void ag_icon_voice_bars(double cx, double cy, double s, int g);
void ag_home_jobs_changed(void);
int ag_reopen_name(const char *name);
void ag_call_audio_synced(const char *chat_name, const char *base, const char *text);
void ag_call_online_changed(void);
#endif
