/*
 * agent_chat.c — Agent chat screen: transcript, composer, multi-job turns, settings/voice/model cards.
 */
#include "agent_internal.h"
#include "call.h"

#define T_PT 9.0              /* the transcript */
#define N_PT 8.0              /* the grey notes */
#define E_PT 11.0             /* the message box */
#define BAR_H 58.0            /* the book bar */
#define SB 62.0               /* the Send/Stop button's diameter */
#define BOX_R 28.0            /* the box's corner radius */
#define BOX_PX 22.0           /* the box's inner margins */
#define BOX_PY 12.0
#define MAX_LINES 4
#define BUB_PX 18.0           /* a bubble's inner margins */
#define BUB_PY 10.0
#define TAIL_H 16.0           /* the bubble's tail, below it */
#define VER_H 50.0            /* ‹ 2/3 › under a question with versions */
#define DOWN_R 30.0           /* the down arrow's radius */
#define GAP 20.0              /* between messages */
#define BAR_W 6.0             /* the scroll bar */
#define BAR_GRAB 40.0         /* the strip along the right edge where a finger takes the scroll bar */
enum { HOT_DELETE = 1, HOT_SEND, HOT_BOOK, HOT_HISTORY, HOT_EDIT_CANCEL, HOT_MORE, HOT_SKILL_X, HOT_TTS, HOT_TTS_MORE, HOT_TALK, HOT_UNSENT_SEND };
/* set if this chat has a .voice sidecar (shown with voice-bars icon in lists); preserved when re-archived */
int ag_conv_voice;
static char last_filed[700];   /* (ag_archive_chat: where the conversation went) */
void (*agent_voice_resume)(const char *name);
void (*agent_voice_new)(const char *const *dirs, const char *const *titles, int n);
static double sp_anchor = -1;          /* (the voice ▾ card: under this x, a call's button; -1: the chat's) */
static void (*sp_changed)(void);       /* (… told when its speed changes: a call's) */
extern Screen agent_history_screen, agent_menu_screen, agent_more_screen, agent_models_screen, agent_speed_screen, agent_think_screen, agent_note_screen;

int (*agent_online)(void);
char ag_conv[600], ag_book_file[600], ag_err_msg[600];
static char stream[600];
static char set_file[600];   /* the conversation's own settings, once it has begun (chats/current.set: llm.c's llm_chat_set) */
static char src_file[600];   /* optional app seed key linking a chat back to its source item (e.g. journal:V-….wav) */
static char book_dir[700], book_title[256];   /* (the first of the chat's items: the book, if one is there) */
/* Attached items for this chat (chats/current.book, one "DIR TAB TITLE" line each, at most one book listed first);
 * editable only before the chat's first message. */
enum { IT_BOOK, IT_PAPER, IT_ARTICLE, IT_AUDIO };   /* (IT_AUDIO: a recording's transcript, transcript.c) */
typedef struct { char dir[700], title[256]; int kind; } Item;
static Item items[AG_MAX_ITEMS];
static int nitem;
static int is_paper;          /* the book is an arXiv paper (its dir has paper.md) */
static int is_article;        /* … an app's article (kind=article: kit.ArticleScreen's Ask, pyapp.c chat_about) */
static int is_listen;         /* … a recording's transcript (kind=transcript: the players' AI button) */
static char listen_sum[48] = "Summarize this recording.";   /* (updated to podcast/audiobook in ag_load_book_choice) */
static int chat_over_app;     /* this chat was opened from an app's article: Read › goes back to it */
static int s_from_apps;   /* Chat settings opened from Apps › hold Agent */
static char *ask_waiting;     /* a starter question tapped offline: sent once the connection comes */
static int chat_over_reader;  /* this chat was opened from the Reader (its Ask): Read › goes back to it */
static char *draft;           /* the box's text while the screen is closed (and chats/draft.txt) */
static int edit_from = -1;    /* Edit: the conversation line of the question being changed (Send replaces it and the rest) */
static int edit_undo = -1;    /* the version an Edit's turn set aside (version_save): put back if that turn brings no answer */
static int chat_open;         /* the chat's screen is open (perhaps under another): its box is the editor's */
static char *owed_back;       /* a message given back while another screen was over the chat: into the box at chat_resume */
static char *edit_saved;      /* …and what the box held before */
static int draft_read, wifi_note;   /* wifi_note: err_msg says Send waits for Wi-Fi */
static int cur_skill = -1;   /* the skill the next message goes with (the chip in the box), an index in skills */
/* Selected starter question (index in starters()): shown as a removable chip in the input box and prepended to typed
 * text on Send; at most one at a time, hiding the remaining starter chips while selected. */
static int cur_start = -1;
static pid_t turn_pid;        /* the open chat's turn (0: none; others run on as jobs) */
static int stopped;
/* Concurrent turns across chats: each turn runs against chats/STAMP.jsonl (hard-linked to current.jsonl when started)
 * and streams to chats/.stream-STAMP. Leaving the chat unlinks current.jsonl while the turn keeps writing to the filed
 * hard link; reopening a running chat hard-links it back to current.jsonl. jobs[] tracks all running turns; turn_pid
 * is the open chat's turn. */
static AgJob jobs[AG_MAX_JOBS];
static int job_ids;
static char cur_link[700];    /* the open chat's other name (from its first turn here), "" none yet */
static char cur_stream[700];  /* its turns' stream, "" the default */
char ag_notes_owed[AG_MAX_JOBS][64];   /* chats whose turn ended away from them: their calendar notes asked at opening */
int ag_home_open_chat;   /* (home: the screen above it chose a chat: home opens it as it comes back) */
static long shown_size = -1, shown_think = -1;
static char shown_status[300];

/* ---- paths and files ------------------------------------------------------------------------------ */
void ag_paths(void) {
	char d[600];
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	mkdir(d, 0755);
	snprintf(ag_conv, sizeof(ag_conv), "%s/current.jsonl", d);
	if (cur_stream[0]) snprintf(stream, sizeof(stream), "%s", cur_stream);
	else snprintf(stream, sizeof(stream), "%s/.stream", d);
	snprintf(ag_book_file, sizeof(ag_book_file), "%s/current.book", d);
	snprintf(set_file, sizeof(set_file), "%s/current.set", d);
	snprintf(src_file, sizeof(src_file), "%s/current.src", d);
}
/* a filed chat's settings file: its .jsonl's name with .set */
void ag_set_of(const char *jsonl, char *o, size_t n) {
	snprintf(o, n, "%s", jsonl);
	char *dot = strrchr(o, '.');
	if (dot && !strcmp(dot, ".jsonl")) snprintf(dot, n - (size_t)(dot - o), ".set");
	else snprintf(o + strlen(o), n - strlen(o), ".set");
}
void ag_set_move(const char *from_jsonl, const char *to_jsonl) {   /* (with its chat; none: the place's old one goes) */
	char a[700], b[700];
	ag_set_of(from_jsonl, a, sizeof(a)), ag_set_of(to_jsonl, b, sizeof(b));
	unlink(b);   /* (first: a turn's copy there, or an old one) */
	rename(a, b);
}
void ag_src_of(const char *jsonl, char *o, size_t n) {   /* a chat's source seed key (.src beside .jsonl) */
	snprintf(o, n, "%s", jsonl);
	char *dot = strrchr(o, '.');
	if (dot && !strcmp(dot, ".jsonl")) snprintf(dot, n - (size_t)(dot - o), ".src");
	else snprintf(o + strlen(o), n - strlen(o), ".src");
}
void ag_src_move(const char *from_jsonl, const char *to_jsonl) {
	char a[700], b[700];
	ag_src_of(from_jsonl, a, sizeof(a)), ag_src_of(to_jsonl, b, sizeof(b));
	unlink(b);
	rename(a, b);
}
static void tps_forget(void);
long ag_fsize(const char *p) {
	struct stat st;
	return stat(p, &st) == 0 ? (long)st.st_size : -1;
}
char *ag_slurp(const char *p, long max) {
	FILE *f = fopen(p, "rb");
	if (!f) return NULL;
	char *b = malloc(max + 1);
	long n = (long)fread(b, 1, max, f);
	fclose(f);
	b[n < 0 ? 0 : n] = 0;
	return b;
}
static int online(void) { return !agent_online || agent_online(); }
/* the draft (takes S; NULL or "" = none), on disk as well */
static void set_draft(char *s) {
	char p[640];
	snprintf(p, sizeof(p), "%s/chats/draft.txt", cs_home);
	free(draft);
	draft = s && *s ? s : (free(s), NULL);
	if (draft) write_file(p, draft);
	else unlink(p);
}
static int configured(void) {
	char p[600];
	secret_path(p, sizeof(p), "llm.env");
	return exists(p);
}
static int item_kind(const char *dir) {   /* IT_…; -1: not in the cache (it was deleted) */
	char meta[800], m[2048];
	snprintf(meta, sizeof(meta), "%s/meta", dir);
	if (!exists(meta)) return -1;
	if (read_file(meta, m, sizeof(m)) > 0 && strstr(m, "\nkind=transcript")) return IT_AUDIO;   /* (its paper.md comes when made) */
	snprintf(meta, sizeof(meta), "%s/paper.md", dir);
	if (!exists(meta)) return IT_BOOK;
	snprintf(meta, sizeof(meta), "%s/meta", dir);
	return read_file(meta, m, sizeof(m)) > 0 && strstr(m, "\nkind=article") ? IT_ARTICLE : IT_PAPER;
}
void ag_load_book_choice(void) {
	book_dir[0] = book_title[0] = 0, is_paper = is_article = is_listen = 0, nitem = 0;
	char b[AG_MAX_ITEMS * 1000 + 100];
	if (read_file(ag_book_file, b, sizeof(b)) <= 0) return;
	for (char *l = b, *nl; *l && nitem < AG_MAX_ITEMS; l = nl) {
		nl = l + strcspn(l, "\n");
		if (*nl) *nl++ = 0;
		char *tab = strchr(l, '\t');
		if (!tab || tab == l) continue;
		*tab = 0;
		Item *it = &items[nitem];
		if ((it->kind = item_kind(l)) < 0) continue;
		snprintf(it->dir, sizeof(it->dir), "%s", l);
		snprintf(it->title, sizeof(it->title), "%s", tab + 1);
		nitem++;
	}
	if (!nitem) return;
	snprintf(book_dir, sizeof(book_dir), "%s", items[0].dir);
	snprintf(book_title, sizeof(book_title), "%s", items[0].title);
	is_paper = items[0].kind != IT_BOOK, is_article = items[0].kind == IT_ARTICLE, is_listen = items[0].kind == IT_AUDIO;
	if (is_listen) {   /* (match the starter prompt noun to the source app) */
		char meta[800], m[2048] = "";
		snprintf(meta, sizeof(meta), "%s/meta", items[0].dir);
		read_file(meta, m, sizeof(m));
		snprintf(listen_sum, sizeof(listen_sum), "Summarize this %s.",
			 strstr(m, "\napp=podcasts") ? "podcast" : strstr(m, "\napp=audiobooks") ? "audiobook" : "recording");
	}
}
/* a recording among the items whose transcript isn't made yet: its index (-1 none); *ST its state */
static int listen_pending(int *st, int *pct, char *why, size_t wn) {
	for (int i = 0; i < nitem; i++) {
		if (items[i].kind != IT_AUDIO) continue;
		int s = transcript_state(items[i].dir, pct, why, wn);
		if (s != TR_DONE) { if (st) *st = s; return i; }
	}
	return -1;
}
static void items_save(void) {   /* ITEMS → chats/current.book (none: no file) */
	cur_start = -1;   /* (other items: other questions) */
	char b[AG_MAX_ITEMS * 1000 + 100];
	int n = 0;
	b[0] = 0;
	for (int i = 0; i < nitem && n < (int)sizeof(b); i++) n += snprintf(b + n, sizeof(b) - n, "%s\t%s\n", items[i].dir, items[i].title);
	if (nitem) write_file(ag_book_file, b);
	else unlink(ag_book_file);
	ag_load_book_choice();
}
/* DIR added to the chat (the picker's choice): NULL, or why not */
const char *ag_item_add(const char *dir, const char *title) {
	int k = item_kind(dir);
	if (k < 0) return "It isn't ready: open it again.";
	for (int i = 0; i < nitem; i++)
		if (!strcmp(items[i].dir, dir)) return NULL;   /* (there already) */
	if (nitem >= AG_MAX_ITEMS) return "A chat holds four at most: remove one first.";
	if (k == IT_BOOK && nitem && items[0].kind == IT_BOOK) return "A chat holds one book: remove the other first.";
	Item it = {.kind = k};
	snprintf(it.dir, sizeof(it.dir), "%s", dir);
	snprintf(it.title, sizeof(it.title), "%s", title);
	if (k == IT_BOOK) memmove(items + 1, items, (size_t)nitem * sizeof(Item)), items[0] = it;   /* (the book first) */
	else items[nitem] = it;
	nitem++;
	items_save();
	return NULL;
}
static void item_remove(int i) {
	if (i < 0 || i >= nitem) return;
	memmove(items + i, items + i + 1, (size_t)(nitem - i - 1) * sizeof(Item));
	nitem--;
	items_save();
}
/* Pick chats/<date-time>.jsonl (incrementing by 1 s on collision) using the file's last-write mtime rather than now,
 * so History stays ordered by last activity and merely viewing a past chat doesn't bump it to the top. */
static void archive_name(char *to, size_t n) {
	char stamp[32];
	struct stat st;
	time_t t = stat(ag_conv, &st) == 0 && st.st_mtime > 1700000000 ? st.st_mtime : time(NULL);
	do {
		strftime(stamp, sizeof(stamp), "%Y-%m-%d-%H%M%S", localtime(&t));
		snprintf(to, n, "%s/chats/%s.jsonl", cs_home, stamp);
		t++;
	} while (exists(to));
}
/* the book of a filed chat: X.jsonl → X.book ("dir TAB title") */
void ag_sidecar_path(const char *jsonl, char *out, size_t n) {
	snprintf(out, n, "%.*s.book", (int)(strlen(jsonl) > 6 ? strlen(jsonl) - 6 : strlen(jsonl)), jsonl);
}
static void sidecar_write(const char *jsonl) {   /* the book the chat is about now ("TAB" alone: none) */
	char p[720], b[AG_MAX_ITEMS * 1000 + 100];
	ag_sidecar_path(jsonl, p, sizeof(p));
	int n = snprintf(b, sizeof(b), "%s", nitem ? "" : "\t\n");   /* ("TAB" alone: none) */
	for (int i = 0; i < nitem && n < (int)sizeof(b); i++) n += snprintf(b + n, sizeof(b) - n, "%s\t%s\n", items[i].dir, items[i].title);
	write_file(p, b);
}
/* Voice-chat marker: empty X.voice sidecar beside X.jsonl so History and Home display the voice-bars icon and label
 * (preserved via ag_conv_voice when re-archived). */
void ag_voice_path(const char *jsonl, char *out, size_t n) {
	snprintf(out, n, "%.*s.voice", (int)(strlen(jsonl) > 6 ? strlen(jsonl) - 6 : strlen(jsonl)), jsonl);
}
/* (agent.h) Voice mode's call written as a chat: chats/NAME (a new <date-time>.jsonl when NAME is "", kept in it), the
 * whole call each time (N lines, AGENT[i] 1 for the Agent's), and its .voice mark */
void agent_voice_save(char *name, size_t nn, const char *const *text, const int *agent, int n) {
	char d[600], p[700], m[720];
	ag_paths();
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	if (!name[0]) {
		char stamp[32];
		time_t t = time(NULL);
		do {
			strftime(stamp, sizeof(stamp), "%Y-%m-%d-%H%M%S", localtime(&t));
			snprintf(p, sizeof(p), "%s/%s.jsonl", d, stamp);
			t++;
		} while (exists(p));
		snprintf(name, nn, "%s.jsonl", stamp);
	}
	snprintf(p, sizeof(p), "%s/%s", d, name);
	char *o = NULL;
	size_t l = 0, c = 0;
	for (int i = 0; i < n; i++) {
		if (agent[i] == 4) {   /* durable offline audio clip awaiting transcription ("BASE.wav\tSECS") */
			char base[120] = "";
			int secs = 1;
			const char *tab = strchr(text[i], '\t');
			if (tab) {
				snprintf(base, sizeof(base), "%.*s", (int)(tab - text[i]), text[i]);
				secs = atoi(tab + 1);
			} else {
				snprintf(base, sizeof(base), "%s", text[i]);
			}
			if (secs < 1) secs = 1;
			const char *h = "{\"role\":\"user\",\"content\":\"\",\"audio\":";
			json_put(&o, &l, &c, h, strlen(h));
			json_quote(&o, &l, &c, base, strlen(base));
			char tail[64];
			int tn = snprintf(tail, sizeof(tail), ",\"secs\":%d,\"pending\":1}\n", secs);
			json_put(&o, &l, &c, tail, (size_t)tn);
			continue;
		}
		const char *h = agent[i] == 1 ? "{\"role\":\"assistant\",\"content\":" : "{\"role\":\"user\",\"content\":";
		json_put(&o, &l, &c, h, strlen(h));
		json_quote(&o, &l, &c, text[i], strlen(text[i]));
		if (agent[i] == 5) json_put(&o, &l, &c, ",\"unsent\":1}\n", 13);
		else json_put(&o, &l, &c, "}\n", 2);
	}
	if (o) write_file(p, o);
	free(o);
	ag_voice_path(p, m, sizeof(m));
	if (!exists(m)) write_file(m, "");
}

/* ---- conversation versions -----------------------------------------------------------------------------------------
 * Editing a question saves the prior conversation whole in X.v/SEQ.jsonl beside X.jsonl (X.v/active holds the active
 * SEQ), and questions with alternates show ‹ i/n › underneath. Each version branches at the first differing question,
 * grouped by that exchange and ordered by oldest SEQ. Because every file is a full conversation, switching versions is
 * two renames and llm.c always sees a plain chat. X.v moves and deletes alongside X.jsonl. */
static void vdir_of(const char *jsonl, char *out, size_t n) {   /* X.jsonl → X.v */
	size_t l = strlen(jsonl);
	snprintf(out, n, "%.*s.v", (int)(l > 6 && !strcmp(jsonl + l - 6, ".jsonl") ? l - 6 : l), jsonl);
}
void ag_versions_delete(const char *jsonl) {
	char d[720], p[800];
	vdir_of(jsonl, d, sizeof(d));
	DIR *dd = opendir(d);
	if (!dd) return;
	struct dirent *de;
	while ((de = readdir(dd)))
		if (de->d_name[0] != '.') snprintf(p, sizeof(p), "%s/%s", d, de->d_name), unlink(p);
	closedir(dd);
	rmdir(d);
}
void ag_versions_move(const char *from_jsonl, const char *to_jsonl) {
	char a[720], b[720];
	vdir_of(from_jsonl, a, sizeof(a)), vdir_of(to_jsonl, b, sizeof(b));
	if (!exists(a)) return;
	ag_versions_delete(to_jsonl);   /* (a stale one: its chat was replaced) */
	if (rename(a, b) != 0) logm("bookchat: can't move %s", a);
}
AgJob *ag_job_on(const char *link) {   /* the turn running on chats/STAMP.jsonl LINK, or NULL */
	for (int i = 0; link && link[0] && i < AG_MAX_JOBS; i++)
		if (jobs[i].pid > 0 && !strcmp(jobs[i].link, link)) return &jobs[i];
	return NULL;
}
int ag_turns_running(void) {
	int n = 0;
	for (int i = 0; i < AG_MAX_JOBS; i++) n += jobs[i].pid > 0;
	return n;
}
static void stream_drop(const char *st) {   /* a turn's stream and what goes with it */
	static const char *const X[] = {"", ".think", ".status", ".tps", ".ctx"};
	char p[720];
	for (int i = 0; st[0] && i < 5; i++) snprintf(p, sizeof(p), "%s%s", st, X[i]), unlink(p);
}
static int same_file(const char *a, const char *b) {
	struct stat x, y;
	return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_ino == y.st_ino && x.st_dev == y.st_dev;
}
/* the open chat is another now: its link and stream forgotten (a turn still running on them keeps them) */
void ag_cur_forget(void) {
	if (cur_stream[0] && !ag_job_on(cur_link)) stream_drop(cur_stream);
	cur_link[0] = cur_stream[0] = 0, turn_pid = 0, edit_undo = -1;
	ag_paths();
}
/* chats/… FROM becomes the conversation: moved, or, while its turn runs, linked (the turn writes on there) */
int ag_bring_in(const char *from) {
	AgJob *j = ag_job_on(from);
	if (!j) return rename(from, ag_conv) == 0;
	unlink(ag_conv);
	if (link(from, ag_conv) != 0) return 0;
	snprintf(cur_link, sizeof(cur_link), "%s", j->link), snprintf(cur_stream, sizeof(cur_stream), "%s", j->stream);
	turn_pid = j->pid;
	ag_paths();
	agent_screen.tick_ms = 700;
	return 1;
}
void ag_archive_chat(void) {   /* the conversation, filed away (with its book); the next starts on the defaults */
	char cp[640];
	llm_next_reset();   /* (a new chat's per-chat choices do not carry over to the next one) */
	snprintf(cp, sizeof(cp), "%s.ctx", stream);
	if (!ag_job_on(cur_link)) unlink(cp);   /* (the context indicator starts again) */
	if (!ag_job_on(cur_link)) tps_forget();
	if (ag_fsize(ag_conv) <= 0) { ag_versions_delete(ag_conv); unlink(set_file); unlink(src_file); ag_conv_voice = 0; ag_cur_forget(); return; }
	char to[700];
	int linked = 0;
	if (cur_link[0] && same_file(ag_conv, cur_link)) linked = 1, snprintf(to, sizeof(to), "%s", cur_link);   /* (its turn's name: kept) */
	else if (cur_link[0] && !ag_job_on(cur_link)) unlink(cur_link), snprintf(to, sizeof(to), "%s", cur_link);   /* (rewritten since) */
	else archive_name(to, sizeof(to));
	if (linked ? unlink(ag_conv) == 0 : rename(ag_conv, to) == 0) {
		sidecar_write(to), ag_versions_move(ag_conv, to), ag_set_move(ag_conv, to), ag_src_move(ag_conv, to);
		snprintf(last_filed, sizeof(last_filed), "%s", to);
		if (ag_conv_voice) { char m[720]; ag_voice_path(to, m, sizeof(m)); write_file(m, ""); }   /* (a call's: still one) */
	}
	ag_conv_voice = 0;
	ag_cur_forget();
}
/* the newest filed chat about DIR becomes the conversation again (its sidecar goes); 1 = there was one */
static int restore_chat_for(const char *dir) {
	if (ag_fsize(ag_conv) > 0) return 0;   /* (filing it away failed: never overwrite the conversation) */
	char d[600], best[64] = "";
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	DIR *dd = opendir(d);
	struct dirent *de;
	size_t dl = strlen(dir);
	while (dd && (de = readdir(dd))) {
		size_t l = strlen(de->d_name);
		if (l != 22 || strcmp(de->d_name + 17, ".book") || strcmp(de->d_name, best) <= 0) continue;
		char p[700], b[AG_MAX_ITEMS * 1000 + 100], j[700];
		snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
		snprintf(j, sizeof(j), "%s/%.17s.jsonl", d, de->d_name);
		if (!exists(j)) { unlink(p); continue; }   /* (its chat was deleted: an orphan) */
		const char *nl = read_file(p, b, sizeof(b)) > 0 ? strchr(b, '\n') : NULL;
		if (!strncmp(b, dir, dl) && b[dl] == '\t' && (!nl || !nl[1]))   /* (about it alone: one with more is History's) */
			snprintf(best, sizeof(best), "%s", de->d_name);
	}
	if (dd) closedir(dd);
	if (!best[0]) return 0;
	char side[700], from[700];
	snprintf(side, sizeof(side), "%s/%s", d, best);
	snprintf(from, sizeof(from), "%s/%.17s.jsonl", d, best);
	if (!ag_bring_in(from)) return 0;
	unlink(side);
	ag_versions_move(from, ag_conv), ag_set_move(from, ag_conv), ag_src_move(from, ag_conv);
	logm("bookchat: the chat about %s is back (%s)", dir, best);
	return 1;
}

/* the conversation's lines (as load_transcript counts them: empty ones skipped), pointing into *all */
static int conv_lines(char **all, char ***out) {
	*out = NULL;
	*all = ag_slurp(ag_conv, 8 << 20);
	int n = 0, cap = 0;
	for (char *line = *all ? strtok(*all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		if (n == cap) cap = cap ? cap * 2 : 64, *out = realloc(*out, cap * sizeof(char *));
		(*out)[n++] = line;
	}
	return n;
}
static int is_user_line(const char *l) {   /* {"role":"user",… (spaces allowed: a file written elsewhere) */
	const char *r = strstr(l, "\"role\"");
	if (!r || r - l > 8) return 0;
	for (r += 6; *r == ' ' || *r == ':'; r++) {}
	return !strncmp(r, "\"user\"", 6);
}
/* a file's lines (empty ones skipped, as conv_lines), pointing into *all */
static int file_lines(const char *path, char **all, char ***out) {
	*out = NULL;
	*all = ag_slurp(path, 8 << 20);
	int n = 0, cap = 0;
	for (char *line = *all ? strtok(*all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		if (n == cap) cap = cap ? cap * 2 : 64, *out = realloc(*out, cap * sizeof(char *));
		(*out)[n++] = line;
	}
	return n;
}
static int v_active(void) {   /* the SEQ of the version in conv (0: none kept yet) */
	char d[720], p[740], b[32];
	vdir_of(ag_conv, d, sizeof(d));
	snprintf(p, sizeof(p), "%s/active", d);
	return read_file(p, b, sizeof(b)) > 0 ? atoi(b) : 0;
}
static void v_set_active(int seq) {
	char d[720], p[740], b[32];
	vdir_of(ag_conv, d, sizeof(d));
	snprintf(p, sizeof(p), "%s/active", d), snprintf(b, sizeof(b), "%d\n", seq);
	write_file(p, b);
}
/* the other versions: SEQ, last write, the question line of conv they branch at, their exchange there (a hash) */
typedef struct { int seq; long when; int q; unsigned key; } Ver;
static unsigned exchange_key(char **l, int n, int q) {   /* lines [q, the next question) */
	unsigned h = 5381;
	for (int i = q; i < n && (i == q || !is_user_line(l[i])); i++)
		for (const char *c = l[i]; *c; c++) h = h * 33 + (unsigned char)*c;
	return h;
}
static int v_scan(Ver **out, int *maxseq) {
	*out = NULL, *maxseq = v_active();
	char d[720], p[800];
	vdir_of(ag_conv, d, sizeof(d));
	DIR *dd = opendir(d);
	if (!dd) return 0;
	char *call, **cl;
	int cn = conv_lines(&call, &cl), n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(dd))) {
		int seq;
		char tail[16];
		if (sscanf(de->d_name, "%d.%15s", &seq, tail) != 2 || strcmp(tail, "jsonl")) continue;
		if (seq > *maxseq) *maxseq = seq;
		snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
		char *fall, **fl;
		int fn = file_lines(p, &fall, &fl), k = 0;
		while (k < cn && k < fn && !strcmp(cl[k], fl[k])) k++;
		int q = -1;
		if (k < cn && k < fn)   /* (a version that only ends sooner or goes on further has no question to show it at) */
			for (int i = k; i >= 0 && q < 0; i--)
				if (is_user_line(cl[i])) q = i;
		if (q >= 0 && is_user_line(fl[q])) {
			struct stat st;
			if (n == cap) cap = cap ? cap * 2 : 8, *out = realloc(*out, cap * sizeof(Ver));
			(*out)[n++] = (Ver){seq, stat(p, &st) == 0 ? (long)st.st_mtime : 0, q, exchange_key(fl, fn, q)};
		}
		free(fl), free(fall);
	}
	closedir(dd);
	free(cl), free(call);
	return n;
}
/* the versions at question line Q: how many, which one conv is (*cur, from 0), and for the one at index WANT the SEQ
 * to switch to (the one of them last written: back where you were) */
static int v_at(const Ver *v, int nv, int q, int *cur, int want, int *seq) {
	int act = v_active(), cmin = act;   /* conv's own: it and every version branching after Q */
	for (int i = 0; i < nv; i++)
		if (v[i].q > q && v[i].seq < cmin) cmin = v[i].seq;
	unsigned keys[64];
	int mins[64], nk = 0;
	for (int i = 0; i < nv; i++) {
		if (v[i].q != q) continue;
		int j = 0;
		while (j < nk && keys[j] != v[i].key) j++;
		if (j == nk) {
			if (nk == 64) continue;
			keys[nk] = v[i].key, mins[nk++] = v[i].seq;
		} else if (v[i].seq < mins[j]) mins[j] = v[i].seq;
	}
	if (!nk) return 1;
	*cur = 0;   /* conv's place: how many of the others are older */
	for (int j = 0; j < nk; j++) *cur += mins[j] < cmin;
	if (seq && want != *cur) {   /* the others in order: the WANT-th, skipping conv's place */
		int rank = want > *cur ? want - 1 : want, pick = -1;
		for (int j = 0; j < nk && pick < 0; j++) {
			int r = 0;
			for (int k = 0; k < nk; k++) r += mins[k] < mins[j];
			if (r == rank) pick = j;
		}
		long best = -1;
		*seq = -1;
		for (int i = 0; pick >= 0 && i < nv; i++)
			if (v[i].q == q && v[i].key == keys[pick] && v[i].when > best) best = v[i].when, *seq = v[i].seq;
	}
	return nk + 1;
}
/* before an edit: conv kept whole as a version (its last-write time kept: History and "last used" order), and conv
 * becomes a new one */
static void version_save(void) {
	char d[720], p[800];
	vdir_of(ag_conv, d, sizeof(d));
	mkdir(d, 0755);
	Ver *v;
	int top, act = v_active();
	free((v_scan(&v, &top), v));
	snprintf(p, sizeof(p), "%s/%d.jsonl", d, act);
	char *all = ag_slurp(ag_conv, 8 << 20);
	struct stat st;
	if (!all || write_file(p, all) != 0) { free(all); logm("bookchat: can't keep the version %s", p); return; }
	free(all);
	if (stat(ag_conv, &st) == 0) {
		struct utimbuf u = {st.st_atime, st.st_mtime};
		utime(p, &u);
	}
	v_set_active(top + 1);
	logm("bookchat: version %d kept, the edit is %d", act, top + 1);
}
/* an Edit whose turn brought nothing (failed, stopped before a word): the chat as it was before the Edit is back, and
 * the version set aside for it is no more (the edited question is in the box again: give_back) */
static void edit_restore(void) {
	if (edit_undo < 0) return;
	char d[720], p[800];
	vdir_of(ag_conv, d, sizeof(d));
	snprintf(p, sizeof(p), "%s/%d.jsonl", d, edit_undo);
	char *all = ag_slurp(p, 8 << 20);
	if (all && write_file(ag_conv, all) == 0) {
		unlink(p);
		v_set_active(edit_undo);
		logm("bookchat: the edit wasn't answered: version %d is the chat again", edit_undo);
	}
	free(all);
	edit_undo = -1;
}
/* conv becomes version SEQ (conv itself kept as its own) */
static int version_switch(int seq) {
	char d[720], a[800], b[800];
	vdir_of(ag_conv, d, sizeof(d));
	snprintf(a, sizeof(a), "%s/%d.jsonl", d, v_active());
	snprintf(b, sizeof(b), "%s/%d.jsonl", d, seq);
	if (!exists(b) || rename(ag_conv, a) != 0) return 0;
	if (rename(b, ag_conv) != 0) { rename(a, ag_conv); return 0; }
	v_set_active(seq);
	return 1;
}
/* the conversation becomes its lines [0, from) and [to, end) (a temp file, then rename) */
static int conv_keep(int from, int to) {
	char *all, **l, tmp[640];
	int n = conv_lines(&all, &l), ok = 1;
	snprintf(tmp, sizeof(tmp), "%s.tmp", ag_conv);
	FILE *f = fopen(tmp, "wb");
	if (!f) ok = 0;
	for (int i = 0; ok && i < n; i++)
		if (i < from || i >= to) ok = fputs(l[i], f) >= 0 && fputc('\n', f) != EOF;
	if (f) ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, ag_conv) != 0) { unlink(tmp); logm("bookchat: can't rewrite %s", ag_conv); ok = 0; }
	free(l), free(all);
	return ok;
}
/* the exchange line K belongs to: from its question to the next question, [*from, *to) */
static void exchange_of(int k, int *from, int *to) {
	char *all, **l;
	int n = conv_lines(&all, &l);
	*from = 0, *to = n;
	for (int i = k < n ? k : n - 1; i >= 0; i--)
		if (is_user_line(l[i])) { *from = i; break; }
	for (int i = *from + 1; i < n; i++)
		if (is_user_line(l[i])) { *to = i; break; }
	free(l), free(all);
}

/* ---- geometry ------------------------------------------------------------------------------------- */
static int box_lines = 1;
#define FOOT_H 34.0   /* the model and its thinking, small, under the box (the keyboard hidden) */
static double box_bottom(void) { return ed_osk() ? KB_TOP - 12 : DH - 10 - FOOT_H; }
#define CHIP_ROW 60.0   /* the chip's row inside the box, over the text */
static int chip_on(void) { return cur_skill >= 0 || cur_start >= 0; }
static double chip_row(void) { return chip_on() ? CHIP_ROW : 0; }
static double box_h(void) { return box_lines * ed_line_h() + 2 * BOX_PY + chip_row(); }
static double box_top(void) { return box_bottom() - box_h(); }
static double box_x(void) { return MARGIN - 6; }
static int talk_shown(void);
static void talk(void);
static double box_w(void) { return DW - 2 * MARGIN + 6 - SB - 12 - (talk_shown() ? SB + 12 : 0); }
/* Attached-item bars (above the input box before a chat begins, under the header once begun), plus a "Tap here to add
 * content" row before the first message; a started chat with no items shows no bars. */
int chat_begun(void) { return ag_fsize(ag_conv) > 0 || chat_over_reader || chat_over_app; }
int add_bar(void) { return !chat_begun() && nitem < AG_MAX_ITEMS; }
static int nbars(void) { return nitem + add_bar(); }
static int has_bar(void) { return nbars() > 0; }
#define EDIT_H 58.0           /* the "Editing" strip above the box */
#define OFFLINE_H 40.0        /* the "No Wi-Fi" notice banner under the header */
static double edit_h(void) { return edit_from >= 0 ? EDIT_H : 0; }
static double offline_h(void) { return !online() && !getenv("CYBERSLATE_PREVIEW") ? OFFLINE_H : 0; }
static int bars_low(void) { return !chat_begun(); }
static double bars_y(void) { return bars_low() ? box_top() - 12 - edit_h() - nbars() * BAR_H : HEADER_H + offline_h(); }
static double view_top(void) { return HEADER_H + offline_h() + (bars_low() ? 0 : nbars() * BAR_H); }
static double view_bottom(void) { return bars_low() && has_bar() ? bars_y() - 4 : box_top() - 14 - edit_h(); }
static double view_h(void) { return view_bottom() - view_top(); }
static void send_xy(double *x, double *y) { *x = DW - MARGIN - SB / 2 - (talk_shown() ? SB + 12 : 0), *y = box_bottom() - (ed_line_h() + 2 * BOX_PY) / 2; }
static void place_editor(void) {
	double y = box_top() + BOX_PY + chip_row(), b = y + box_lines * ed_line_h();
	ed_area(y, b, b);
}

/* ---- the transcript --------------------------------------------------------------------------------- */
enum { M_ANSWER, M_USER, M_NOTE, M_AUDIO };
typedef struct {
	int kind, live;   /* live: the answer streaming in */
	char *text;
	Rich *r;
	double w, h, y;   /* the block's size and its top in the transcript */
	int line;         /* the conversation line it came from (conv_lines' numbering) */
	int vi, vn;       /* a question with versions: this is vi (from 0) of vn (‹ i/n › under it) */
	char audio[96];   /* M_AUDIO: durable WAV basename under chats/audio/ */
	int secs;         /* M_AUDIO: duration in seconds */
	int unsent;       /* M_USER: queued offline or transcribed from offline audio, waiting for explicit Send now */
	int unsent_btn;   /* 1 on the last unsent bubble: reserves space for "Send now ›" / "Queued · waiting for Wi-Fi" */
} Msg;
static Msg *msgs;
static int nmsg, cmsg;
double ag_off;
static double content_h, drag_y0, drag_off0, drag_frame;
int ag_follow = 1;          /* the view is pinned to the end (and follows a streaming answer) */
int ag_pin = -1;            /* or: this message (the one just sent) is pinned to the top */
static int arrow_shown;         /* the down arrow is on screen */

static double text_w_max(void) { return DW - 2 * MARGIN - BAR_W - 10; }
static double note_lines_h(const char *s) { return s && *s ? text_lines(SANS, N_PT, text_w_max(), s) * line_h(SANS, N_PT) : 0; }
/* a step's tool calls ("name\tlabel" lines) as icon + label chips that wrap; returns the height */
static double chips(const char *s, double x0, double y0, int draw) {
	double lh = line_h(SANS, N_PT), is = lh * 0.9, x = 0, y = y0;
	char name[48], label[200];
	for (const char *p = s; p && *p;) {
		size_t l = strcspn(p, "\n"), t = strcspn(p, "\t");
		if (t > l) t = l;
		snprintf(name, sizeof(name), "%.*s", (int)t, p);
		snprintf(label, sizeof(label), "%.*s", (int)(t < l ? l - t - 1 : 0), p + t + 1);
		p += l + (p[l] == '\n');
		double w = is + 8 + text_w(SANS, N_PT, label);
		if (x > 0 && x + w > text_w_max()) x = 0, y += lh + 6;
		if (draw) {
			icon_tool(name, x0 + x + is / 2, y + lh / 2, is, DARK);
			text(SANS, N_PT, x0 + x + is + 8, y, GRAY, label);
		}
		x += w + 26;
	}
	return y - y0 + lh;
}
/* the live status line: a tool's chip ("read\tch/09…") or text ("Writing…") */
static double status_h(void) { return strchr(shown_status, '\t') ? chips(shown_status, 0, 0, 0) : note_lines_h(shown_status); }
static void draw_status(double y) {
	if (strchr(shown_status, '\t')) chips(shown_status, MARGIN, y, 1);
	else text_wrap(SANS, N_PT, MARGIN, y, text_w_max(), 0, 0, LEFT, GRAY, shown_status);
}
/* a plain status ("Reading the paper… 42%", "Writing…") before any words takes the "…" line itself */
static int status_in_place(const Msg *m) {
	return m->live && !(m->text && *m->text) && shown_status[0] && !strchr(shown_status, '\t') && shown_think <= 0;
}
/* In answers about a recording, turn "[12:34]" timestamps into tappable listen:SECONDS links that jump playback there.
 * Returns malloc'd text, or NULL if inapplicable. */
static int listen_item(void) {
	for (int i = 0; i < nitem; i++)
		if (items[i].kind == IT_AUDIO) return i;
	return -1;
}
static char *link_times(const char *t) {
	if (!t || listen_item() < 0 || !strchr(t, '[')) return NULL;
	size_t n = strlen(t), cap = n * 2 + 64, l = 0;
	char *o = malloc(cap);
	if (!o) return NULL;
	for (const char *c = t; *c;) {
		const char *e = *c == '[' ? strchr(c, ']') : NULL;
		double sec = e && e - c < 12 ? transcript_time_of(c + 1) : -1;
		if (sec >= 0 && e[1] != '(') {
			if (l + (size_t)(e - c) + 40 >= cap) break;
			l += (size_t)sprintf(o + l, "[**%.*s**](listen:%.0f)", (int)(e - c - 1), c + 1, sec);   /* (bold: it can be tapped) */
			c = e + 1;
			continue;
		}
		if (l + 2 >= cap) break;
		o[l++] = *c++;
	}
	o[l] = 0;
	return o;
}
static void msg_layout(Msg *m) {
	if (m->r) rich_free(m->r);
	m->r = NULL;
	if (m->kind == M_NOTE) { m->w = text_w_max(), m->h = chips(m->text, 0, 0, 0); return; }
	if (m->kind == M_AUDIO) {
		double mw = text_w_max() * 0.92;
		m->w = mw < 468.0 ? mw : 468.0;
		m->h = 84.0 + TAIL_H;
		return;
	}
	double right = 0, bottom = 0;
	if (m->text && *m->text) {
		double w = m->kind == M_USER ? text_w_max() * 0.8 - 2 * BUB_PX : text_w_max();
		RichOpts o = {.markdown = m->kind != M_USER, .pt = T_PT, .x = 0, .w = w, .first_top = 0, .top = 0, .bottom = 1e9,
			      .image = m->kind == M_ANSWER ? agent_view_file : NULL};   /* (a view's picture: agenttools.c) */
		char *plain = m->kind == M_ANSWER ? tex_md_rich(m->text) : NULL;   /* ($x^2$ → x²: no LaTeX on this screen) */
		char *timed = m->kind == M_ANSWER ? link_times(plain ? plain : m->text) : NULL;
		m->r = rich_layout(timed ? timed : plain ? plain : m->text, &o);
		free(plain), free(timed);
		rich_extent(m->r, &right, &bottom);
	} else if (status_in_place(m)) bottom = status_h(), right = text_w(SANS, N_PT, shown_status);
	else bottom = line_h(SANS, T_PT), right = text_w(SANS, T_PT, "Thinking…");
	if (m->live && shown_status[0] && !status_in_place(m)) bottom += 8 + status_h();
	m->w = m->kind == M_USER ? right + 2 * BUB_PX : right;
	m->h = m->kind == M_USER ? bottom + 2 * BUB_PY + TAIL_H + (m->vn > 1 ? VER_H : 0) + (m->unsent_btn ? 58.0 : 0.0) : bottom;
}
static Ver *vers;   /* the other versions of this chat (load_transcript) */
static int nvers;
static void msg_add(int kind, int live, char *text, int line) {
	if (nmsg == cmsg) cmsg = cmsg ? cmsg * 2 : 32, msgs = realloc(msgs, cmsg * sizeof(Msg));
	Msg *m = &msgs[nmsg++];
	memset(m, 0, sizeof(*m));
	m->kind = kind, m->live = live, m->text = text, m->line = line, m->vn = 1;
	if (kind == M_USER && nvers) m->vn = v_at(vers, nvers, line, &m->vi, -1, NULL);
	msg_layout(m);
}
static void msgs_free(void) {
	for (int i = 0; i < nmsg; i++) free(msgs[i].text), rich_free(msgs[i].r);
	nmsg = 0;
}
double err_h(void) { return ag_err_msg[0] ? text_lines(SANS, 9, text_w_max() - 40, ag_err_msg) * line_h(SANS, 9) + 30 : 0; }
static double pin_off(void) { return ag_pin >= 0 && ag_pin < nmsg ? msgs[ag_pin].y - 8 : -1; }
static double last_user_off(void) {   /* the scroll that puts your latest message at the top */
	for (int i = nmsg - 1; i >= 0; i--)
		if (msgs[i].kind == M_USER) return msgs[i].y - 8;
	return 0;
}
/* the furthest scroll: the end, or further if that's what puts your latest message at the top (blank
 * room below a short answer), so that message can always be scrolled to the top */
static double max_off(void) {
	double m = content_h > view_h() ? content_h - view_h() : 0, p = last_user_off();
	return p > m ? p : m;
}
static int more_below(void) { return !ag_follow && content_h - ag_off > view_h() + 4; }
static void stack(void) {   /* the blocks' places, and where the view is */
	double y = 16;
	for (int i = 0; i < nmsg; i++) {
		int tight = msgs[i].kind == M_NOTE || (i + 1 < nmsg && msgs[i + 1].kind == M_NOTE);
		msgs[i].y = y, y += msgs[i].h + (tight ? GAP / 2 : GAP);
	}
	content_h = y + err_h();
	if (ag_pin >= 0 && ag_pin < nmsg) ag_off = pin_off();
	else if (ag_follow || ag_off > max_off()) ag_off = max_off();
	if (ag_off < 0) ag_off = 0;
}
/* the live answer so far, from the stream file */
static char *live_text(void) {
	char *s = ag_slurp(stream, 1 << 20);
	if (s && !*s) free(s), s = NULL;
	return s;
}
static void read_status(void) {
	char p[700];
	snprintf(p, sizeof(p), "%s.status", stream);
	if (turn_pid <= 0 || read_file(p, shown_status, sizeof(shown_status)) <= 0) shown_status[0] = 0;
}
/* an assistant message's tool calls → "grep\t“Gage” in ch/09\nread\tch/09" (chips) */
static char *tool_note(const char *line, const jtok *t, int calls) {
	char *o = NULL;
	size_t l = 0, c = 0;
	for (int i = 0; i < t[calls].size; i++) {
		int cl = json_at(t, calls, i), fn = cl >= 0 ? json_get(line, t, cl, "function") : -1;
		int nm = fn >= 0 ? json_get(line, t, fn, "name") : -1, ar = fn >= 0 ? json_get(line, t, fn, "arguments") : -1;
		if (nm < 0) continue;
		char name[48], label[200];
		json_str(line, t, nm, name, sizeof(name));
		char *args = ar >= 0 ? json_strdup(line, t, ar) : strdup("{}");
		int ag = agent_tool_is(name);   /* (the Agent's own tools: agenttools.c) */
		if (ag) agent_tool_chip(name, args, label, sizeof(label));
		else book_tool_chip(name, args, label, sizeof(label));
		free(args);
		if (ag) snprintf(name, sizeof(name), "%s", agent_tool_icon(name));
		if (l) json_put(&o, &l, &c, "\n", 1);
		json_put(&o, &l, &c, name, strlen(name));
		json_put(&o, &l, &c, "\t", 1);
		json_put(&o, &l, &c, label, strlen(label));
	}
	return o;
}
void ag_load_transcript(void) {
	msgs_free();
	int top;
	free(vers);
	nvers = v_scan(&vers, &top);
	char *all = ag_slurp(ag_conv, 8 << 20);
	static jtok t[512];
	int ln = -1;
	for (char *line = all ? strtok(all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		ln++;
		if (strncmp(line, "{\"role\":\"tool\"", 14) == 0) continue;   /* (results: not shown) */
		int nt = json_parse(line, strlen(line), t, 512);
		if (nt < 1 || t[0].type != J_OBJ) continue;
		int r = json_get(line, t, 0, "role"), k = json_get(line, t, 0, "content"), calls = json_get(line, t, 0, "tool_calls");
		if (r < 0) continue;
		int user = json_eq(line, t, r, "user");
		int pend = user ? json_get(line, t, 0, "pending") : -1;
		int aud = user ? json_get(line, t, 0, "audio") : -1;
		int uns = user ? json_get(line, t, 0, "unsent") : -1;
		if (user && pend >= 0 && json_int(line, t, pend) && aud >= 0 && t[aud].type == J_STR) {
			msg_add(M_AUDIO, 0, strdup(""), ln);
			Msg *m = &msgs[nmsg - 1];
			json_str(line, t, aud, m->audio, sizeof(m->audio));
			int sc = json_get(line, t, 0, "secs");
			m->secs = sc >= 0 ? (int)json_int(line, t, sc) : 1;
			if (m->secs < 1) m->secs = 1;
			msg_layout(m);
			continue;
		}
		if (k >= 0 && t[k].type == J_STR && t[k].end > t[k].start) {
			msg_add(user ? M_USER : M_ANSWER, 0, json_strdup(line, t, k), ln);
			if (user && uns >= 0 && json_int(line, t, uns))
				msgs[nmsg - 1].unsent = 1;
		}
		if (!user && calls >= 0 && t[calls].type == J_ARR) {
			char *note = tool_note(line, t, calls);
			if (note) msg_add(M_NOTE, 0, note, ln);
			for (int i = 0; i < t[calls].size; i++) {   /* a view the step drew (`show`): its picture, under the chips */
				int cl = json_at(t, calls, i), fn = cl >= 0 ? json_get(line, t, cl, "function") : -1;
				int nm = fn >= 0 ? json_get(line, t, fn, "name") : -1, ar = fn >= 0 ? json_get(line, t, fn, "arguments") : -1;
				if (nm < 0 || ar < 0 || !json_eq(line, t, nm, "show")) continue;
				static jtok at[16];
				char *args = json_strdup(line, t, ar), url[80];
				int vk = args && json_parse(args, strlen(args), at, 16) > 0 && at[0].type == J_OBJ ? json_get(args, at, 0, "view") : -1;
				char *view = vk >= 0 ? json_strdup(args, at, vk) : NULL;
				if (view && agent_view_url(view, url, sizeof(url))) msg_add(M_ANSWER, 0, strdup(url), ln);
				free(view), free(args);
			}
		}
	}
	free(all);
	for (int i = nmsg - 1; i >= 0; i--) {
		if (msgs[i].kind == M_USER && msgs[i].unsent) {
			msgs[i].unsent_btn = 1;
			msg_layout(&msgs[i]);
			break;
		}
	}
	if (turn_pid > 0) msg_add(M_ANSWER, 1, live_text(), -1);
	stack();
}
/* the streaming answer grew: lay out only that block */
static void update_live(void) {
	if (!nmsg || !msgs[nmsg - 1].live) return;
	Msg *m = &msgs[nmsg - 1];
	free(m->text);
	m->text = live_text();
	msg_layout(m);
	stack();
}

static int bar_drag;   /* a finger holds the scroll bar: the view follows it */
static void bar_geom(double *t, double *th, double *h) {   /* the track's top and height, the thumb's height */
	*t = view_top() + 8, *th = view_h() - 16, *h = *th * view_h() / content_h;
	if (*h < 44) *h = 44;
}
static void draw_scrollbar(void) {
	if (content_h <= view_h()) return;
	double t, th, h, w = bar_drag ? 2.5 * BAR_W : BAR_W;   /* (wider while held) */
	bar_geom(&t, &th, &h);
	double y = t + (th - h) * (max_off() > 0 ? ag_off / max_off() : 1);
	round_rect(DW - w - 6, y, w, h, w / 2, DARK);
}
static double bar_off(double y) {   /* the scroll that puts the thumb's middle at y */
	double t, th, h;
	bar_geom(&t, &th, &h);
	double f = th > h ? (y - t - h / 2) / (th - h) : 1;
	return (f < 0 ? 0 : f > 1 ? 1 : f) * max_off();
}
/* starter question chips for a new chat with attached content */
typedef struct { const char *label, *prompt; } Starter;
static const Starter ARTICLE_STARTERS[] = {   /* (an app's article: kit.ArticleScreen's Ask) */
	{"Summarize", "Summarize this article."},
	{"Key points", "What are the key points, in a short list?"},
	{"The argument", "What is the author's main argument, and how well is it supported?"},
	{"Explain simply", "Explain this article in simple terms."},
	{"Counterpoints", "What would a thoughtful critic say against it?"},
	{"Key terms", "Explain the key terms and names a newcomer needs."},
	{NULL, NULL},
};
static const Starter PAPER_STARTERS[] = {
	{"Summarize", "Summarize this paper."},
	{"What's new?", "What is new in this paper compared with earlier work?"},
	{"The method, simply", "Explain the method in simple terms."},
	{"The results", "Explain the main results, with the paper's numbers, and how strong the evidence is."},
	{"Limitations", "What are the limitations and the open questions?"},
	{"Key terms", "Explain the key terms and notation a newcomer needs."},
	{NULL, NULL},
};
static const Starter MULTI_STARTERS[] = {   /* (two or more items) */
	{"Summarize each", "Summarize each of these texts in a short paragraph."},
	{"Compare them", "Compare these texts: where do they agree, and where do they differ?"},
	{"Common thread", "What connects these texts? What is the common thread?"},
	{"Disagreements", "Where do these texts disagree or contradict each other, and who has the better case?"},
	{NULL, NULL},
};
static Starter LISTEN_STARTERS[] = {   /* (a recording's transcript: the players' AI button) */
	{"Summarize", listen_sum},
	{"Key points", "What are its key points, each with its time?"},
	{"Worth listening to?", "Is it worth listening to? Which parts, with their times, and why?"},
	{NULL, NULL},
};
static const Starter BOOK_STARTERS[] = {
	{"Summarize chapter", "Summarize the chapter I'm reading."},
	{"Story so far", "Summarize the book up to where I am."},   /* (reading position is injected in the system prompt) */
	{"Themes", "What are the main themes so far?"},
	{NULL, NULL},
};
/* skills loaded from CYBERSLATE_DIR/skills (llm.c), exposed as "/NAME " starter entries */
static Skill *skills;
static int nskills = -1;
static Starter SKILL_STARTERS[17];
static char skill_cmd[16][40];
static void load_skills(void) {
	if (nskills >= 0) return;
	nskills = skills_load(&skills);
	int k = 0;
	for (int i = 0; i < nskills && k < 16; i++) {
		if (skills[i].hidden) continue;   /* (a skill an app uses by name: no chip) */
		snprintf(skill_cmd[k], sizeof(skill_cmd[0]), "/%s ", skills[i].name);
		SKILL_STARTERS[k] = (Starter){skills[i].label, skill_cmd[k]};
		k++;
	}
	SKILL_STARTERS[k] = (Starter){NULL, NULL};
}
/* Active skill for the next message: displayed as a removable chip inside the box rather than "/NAME " text, and sent
 * as "/NAME text" for llm.c to expand. Typing "/NAME " at the start of the box converts into the chip. */
static const Skill *chosen(void) {
	if (cur_skill < 0) return NULL;
	load_skills();
	return cur_skill < nskills ? &skills[cur_skill] : NULL;
}
/* "/NAME " at the start of S (END_OK: "/NAME" with nothing after it too): the skill's index and *REST after it; -1 */
static int skill_prefix(const char *s, int end_ok, const char **rest) {
	load_skills();
	const Skill *k = skill_of(skills, nskills > 0 ? nskills : 0, s, rest);
	if (!k) return -1;
	char c = s[1 + strlen(k->name)];
	if (c ? c != ' ' && c != '\n' : !end_ok) return -1;
	return (int)(k - skills);
}
/* the box's "/NAME " becomes the chip; 1 if it did */
static int absorb_skill(int end_ok) {
	if (cur_skill >= 0) return 0;
	int n;
	const char *s = ed_text(&n), *rest;
	if (!n || s[0] != '/') return 0;
	char *t = strndup(s, (size_t)n);
	int k = t ? skill_prefix(t, end_ok, &rest) : -1;
	if (k >= 0) cur_skill = k, cur_start = -1, ed_clear(), ed_type(rest);
	free(t);
	return k >= 0;
}
/* what the box holds, the chip in front ("/NAME text"; malloc'd, NULL for nothing): the draft, Edit's saved text */
static char *box_full(void) {
	int n;
	const char *s = ed_text(&n);
	const Skill *k = chosen();
	if (!n && !k) return NULL;
	size_t l = (k ? strlen(k->name) + 2 : 0) + (size_t)n + 1;
	char *o = malloc(l);
	if (o) snprintf(o, l, "%s%s%s%.*s", k ? "/" : "", k ? k->name : "", k ? " " : "", n, s);
	return o;
}
/* what the next message runs with: the model's name, its thinking ("Thinking medium", "Thinking on", "No thinking")
 * and Short replies, the settings raised or overridden by skill K (as llm.c's effort() and short_replies()) */
static void run_desc(const Skill *k, char *name, size_t nn, char *think, size_t tn, int *short_on) {
	char def[200], cur[200], ch[16], sh[8];
	llm_models(def, sizeof(def), cur, sizeof(cur));
	LlmModel m;
	llm_model_meta(cur, &m);
	snprintf(name, nn, "%s", m.name[0] ? m.name : cur);
	llm_setting("thinking", ch, sizeof(ch));
	const char *want = ch[0] ? ch : "none";
	if (k && k->thinking[0] && llm_effort_rank(k->thinking) > llm_effort_rank(want)) want = k->thinking;
	const char *e = llm_effort_for(&m, want);
	int r = e[0] ? llm_effort_rank(e) : -1, sw = m.thinks == 1 && !strchr(strchr(m.efforts, ',') ? strchr(m.efforts, ',') + 1 : "", ',');
	static const char *L[] = {"off", "minimal", "low", "medium", "high", "xhigh", "max"};
	if (r < 0 || r >= 7) snprintf(think, tn, "No thinking");
	else snprintf(think, tn, "Thinking %s", r >= 2 && sw ? "on" : L[r]);
	llm_setting("short_replies", sh, sizeof(sh));
	*short_on = k && !strcmp(k->length, "long") ? 0 : k && !strcmp(k->length, "short") ? 1 : !strcmp(sh, "on");
}
enum { HOT_STARTER0 = 40 };
static const Starter *starters(void) {
	if (!configured()) return NULL;
	if (nitem > 1) return MULTI_STARTERS;
	if (is_listen) return LISTEN_STARTERS;
	if (is_article) return ARTICLE_STARTERS;
	if (is_paper) return PAPER_STARTERS;
	if (book_dir[0]) return BOOK_STARTERS;
	load_skills();
	return nskills > 0 ? SKILL_STARTERS : NULL;
}
static void draw_options(double y, double bot);
#define OPT_GAP 44.0   /* between the starters and the model's options, a rule in its middle (every new chat alike) */
static void draw_empty(double top, double bot) {
	if (!configured()) {
		double y = top + (bot - top) * 0.22;
		text_box(SEMI, 14, MARGIN, y, DW - 2 * MARGIN, 50, CENTRE, BLACK, "Not set up yet");
		text_wrap(SANS, 10, MARGIN + 50, y + 64, DW - 2 * MARGIN - 100, 0, 0, CENTRE, DARK,
			  "Put LLM_URL, API_KEY and MODEL in /var/local/cyberslate/llm.env over SSH (or drop llm.env in cyberslate/config/ over USB: it moves there).");
		return;
	}
	/* While the on-screen keyboard is open, lightly blur the option controls and suppress their hotspots so taps in
	 * the blurred area dismiss the keyboard instead of toggling options. */
	int typing = ed_osk();
	if (typing) hots_band(-10000, 1);   /* (every touch area cut to nothing) */
	draw_options(top + 14, bot);
	if (typing) hots_band(0, 0), blur_rect(drect(0, top, DW, bot - top), px(5), 90);
}
/* a speech bubble: a thick dotted outline (dots along a rounded rectangle) with a small tail at the
 * bottom right, below it */
void dotted_bubble(double x, double y, double w, double h, double r) {   /* (also White Noise's, rossini) */
	const double dot = 2.6, step = 9.5;
	double straight[4] = {w - 2 * r, h - 2 * r, w - 2 * r, h - 2 * r}, arc = M_PI * r / 2;
	double per = 2 * (w - 2 * r) + 2 * (h - 2 * r) + 4 * arc;
	int n = (int)(per / step);
	double tx0 = x + w - 44, tx1 = x + w - 18;   /* where the tail leaves the bottom edge */
	for (int i = 0; i < n; i++) {
		double d = per * i / n, px = 0, py = 0;
		for (int side = 0; side < 4; side++) {   /* top, right, bottom, left, each followed by its corner */
			if (d <= straight[side]) {
				if (side == 0) px = x + r + d, py = y;
				else if (side == 1) px = x + w, py = y + r + d;
				else if (side == 2) px = x + w - r - d, py = y + h;
				else px = x, py = y + h - r - d;
				break;
			}
			d -= straight[side];
			if (d <= arc) {
				double a = d / r, cx, cy, a0;
				if (side == 0) cx = x + w - r, cy = y + r, a0 = -M_PI / 2;
				else if (side == 1) cx = x + w - r, cy = y + h - r, a0 = 0;
				else if (side == 2) cx = x + r, cy = y + h - r, a0 = M_PI / 2;
				else cx = x + r, cy = y + r, a0 = M_PI;
				px = cx + r * cos(a0 + a), py = cy + r * sin(a0 + a);
				break;
			}
			d -= arc;
		}
		if (fabs(py - (y + h)) < 0.5 && px > tx0 + 2 && px < tx1 - 2) continue;   /* (the tail's mouth) */
		disc(px, py, dot, BLACK);
	}
	double tipx = x + w - 6, tipy = y + h + TAIL_H - 2;   /* the tail: two dotted strokes */
	for (int k = 0; k < 2; k++) {
		double bx = k ? tx1 : tx0, len = hypot(tipx - bx, tipy - (y + h));
		int m = (int)(len / step) + 1;
		for (int i = 1; i <= m; i++) disc(bx + (tipx - bx) * i / m, y + h + (tipy - (y + h)) * i / m, dot, BLACK);
	}
}
/* Inline human audio bubble shared across Blank Slate (agent_chat.c / agent_call.c), matching Personal Assistant:
 * right-aligned dotted bubble containing a circular Play/Pause button, compact 7-bar audio glyph, duration, and status. */
void agent_draw_audio_bubble(double bx, double ly, double bw, double bh, int secs, int playing, int syncing, int online_now) {
	static const double BARS[7] = {10.0, 19.0, 27.0, 15.0, 24.0, 17.0, 11.0};
	dotted_bubble(bx, ly, bw, bh, 20);
	double pcx = bx + 42.0, pcy = ly + bh / 2.0, pr = 23.0;
	disc(pcx, pcy, pr, playing ? BLACK : WHITE);
	ring(pcx, pcy, pr, 2.5, BLACK);
	if (playing) {
		fill_rect(pcx - 7.5, pcy - 9.0, 5.0, 18.0, WHITE);
		fill_rect(pcx + 2.5, pcy - 9.0, 5.0, 18.0, WHITE);
	} else {
		double tri[6] = {pcx - 5.5, pcy - 9.5, pcx + 10.5, pcy, pcx - 5.5, pcy + 9.5};
		polygon(tri, 3, BLACK);
	}
	double gx = bx + 80.0, gmid = ly + 29.0;
	for (int bi = 0; bi < 7; bi++)
		round_rect(gx + bi * 8.0, gmid - BARS[bi] / 2.0, 4.5, BARS[bi], 2.2, BLACK);
	char dur[24];
	int s = secs > 0 ? secs : 1;
	snprintf(dur, sizeof(dur), "%d:%02d", s / 60, s % 60);
	text_box(SEMI, 10.0, gx + 68.0, ly + 12.0, bw - 166.0, 34.0, LEFT, BLACK, dur);
	const char *sub = playing ? "Playing\xe2\x80\xa6"
			: syncing ? "Transcribing\xe2\x80\xa6"
			: online_now ? "Audio saved \xc2\xb7 tap to transcribe"
			: "Audio saved \xc2\xb7 syncs on Wi-Fi";
	text_box(SANS, 8.0, bx + 80.0, ly + 47.0, bw - 98.0, 28.0, LEFT, DARK, sub);
}
/* ---- inline audio playback & system-wide background sync for Blank Slate offline audio bubbles ---------------------- */
static Helper chat_ply = HELPER_INIT;
static char chat_playing[96];
static void chat_play_stop(void) {
	if (helper_running(&chat_ply)) helper_stop(&chat_ply);
	chat_playing[0] = 0;
}
static void chat_play_line(char *l) {
	if (!strncmp(l, "end", 3) || !strncmp(l, "err ", 4)) {
		chat_play_stop();
		if (top() == &agent_screen) redraw(RD_FAST);
	}
}
static void chat_play_poll(void) {
	if (helper_poll(&chat_ply, chat_play_line) < 0 && chat_playing[0]) {
		chat_playing[0] = 0;
		if (top() == &agent_screen) redraw(RD_FAST);
	}
}
static void chat_play_toggle(const char *base) {
	if (!base || !base[0]) return;
	if (!strcmp(chat_playing, base)) { chat_play_stop(); redraw(RD_FAST); return; }
	chat_play_stop();
	if (!voice_play_cmd) return;
	char p[760];
	snprintf(p, sizeof(p), "%s/chats/audio/%s", cs_home, base);
	if (!exists(p)) return;
	audio_claim("chat", 0);
	char *const av[] = {(char *)voice_play_cmd, NULL};
	if (!helper_start(&chat_ply, av, NULL)) return;
	helper_watch(&chat_ply, chat_play_poll);
	helper_sendf(&chat_ply, "add %s", p);
	helper_sendf(&chat_ply, "go 0 0");
	snprintf(chat_playing, sizeof(chat_playing), "%s", base);
	redraw(RD_FAST);
}
static pid_t ag_sync_pid;
static char ag_sync_chat[700], ag_sync_base[96], ag_sync_hdr[120], ag_sync_out[120];
int agent_audio_syncing(const char *base) { return ag_sync_pid > 0 && base && !strcmp(ag_sync_base, base); }
static int rewrite_chat_audio(const char *path, const char *base, const char *text) {
	char *all = NULL, **ls = NULL;
	int n = file_lines(path, &all, &ls);
	if (!n) { free(ls), free(all); return 0; }
	char tmp[720];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");
	if (!f) { free(ls), free(all); return 0; }
	int changed = 0, kept = 0;
	static jtok t[64];
	for (int i = 0; i < n; i++) {
		int nt = json_parse(ls[i], strlen(ls[i]), t, 64);
		int p = nt > 0 ? json_get(ls[i], t, 0, "pending") : -1;
		int a = nt > 0 ? json_get(ls[i], t, 0, "audio") : -1;
		char ab[96] = "";
		if (p >= 0 && json_int(ls[i], t, p) && a >= 0 && t[a].type == J_STR &&
		    json_str(ls[i], t, a, ab, sizeof(ab)) && !strcmp(ab, base)) {
			if (text && text[0]) {
				char *o = NULL;
				size_t ol = 0, oc = 0;
				const char *h = "{\"role\":\"user\",\"content\":";
				json_put(&o, &ol, &oc, h, strlen(h));
				json_quote(&o, &ol, &oc, text, strlen(text));
				json_put(&o, &ol, &oc, ",\"unsent\":1}\n", 13);
				if (o) fwrite(o, 1, ol, f), free(o), kept++;
			}
			changed = 1;
		} else {
			fputs(ls[i], f), fputc('\n', f);
			kept++;
		}
	}
	int ok = fclose(f) == 0;
	free(ls), free(all);
	if (ok && changed) {
		if (!kept) {
			unlink(tmp);
			unlink(path);
			size_t pl = strlen(path);
			if (pl > 6 && !strcmp(path + pl - 6, ".jsonl")) {
				char vp[720];
				snprintf(vp, sizeof(vp), "%.*s.voice", (int)(pl - 6), path);
				unlink(vp);
			}
			return 1;
		}
		if (rename(tmp, path) == 0) return 1;
	}
	unlink(tmp);
	return 0;
}
static int find_pending_in(const char *path, char *base, size_t bn) {
	char *all = ag_slurp(path, 1 << 20);
	if (!all) return 0;
	static jtok t[64];
	int found = 0;
	for (char *ln = strtok(all, "\n"); ln; ln = strtok(NULL, "\n")) {
		if (!strstr(ln, "\"pending\"") || !strstr(ln, "\"audio\"")) continue;
		int nt = json_parse(ln, strlen(ln), t, 64);
		int p = nt > 0 ? json_get(ln, t, 0, "pending") : -1;
		int a = nt > 0 ? json_get(ln, t, 0, "audio") : -1;
		if (p >= 0 && json_int(ln, t, p) && a >= 0 && t[a].type == J_STR && json_str(ln, t, a, base, bn) && base[0] &&
		    !agent_call_owns_audio(base)) {
			char wp[760];
			snprintf(wp, sizeof(wp), "%s/chats/audio/%s", cs_home, base);
			if (exists(wp)) { found = 1; break; }
		}
	}
	free(all);
	return found;
}
static void ag_sync_done(int status, const char *out, void *ctx) {
	(void)ctx;
	(void)out;
	ag_sync_pid = 0;
	if (ag_sync_hdr[0]) unlink(ag_sync_hdr), ag_sync_hdr[0] = 0;
	char txt[4000] = "";
	if (status == 0 && ag_sync_out[0] && read_file(ag_sync_out, txt, sizeof(txt)) > 0) {
		size_t tl = strlen(txt);
		while (tl && (txt[tl - 1] == '\n' || txt[tl - 1] == '\r' || txt[tl - 1] == ' ')) txt[--tl] = 0;
		char *s = txt;
		while (*s == ' ' || *s == '\n' || *s == '\r') s++;
		int open_chat = !strcmp(ag_sync_chat, ag_conv) || (cur_link[0] && !strcmp(ag_sync_chat, cur_link));
		if (ag_job_on(ag_sync_chat) || (open_chat && cur_link[0] && ag_job_on(cur_link))) {
			/* (rewriting the file would part it from the name its turn appends to, and the answer would be lost: the
			 * clip stays as it is, and is sent again when the answer has ended, turn_done) */
			logm("bookchat: %s's words wait: an answer is being written in its chat", ag_sync_base);
			status = -1;
		} else if (rewrite_chat_audio(ag_sync_chat, ag_sync_base, s)) {
			if (!strcmp(ag_sync_chat, ag_conv) && cur_link[0] && exists(cur_link))
				rewrite_chat_audio(cur_link, ag_sync_base, s);
			else if (cur_link[0] && !strcmp(ag_sync_chat, cur_link) && exists(ag_conv))
				rewrite_chat_audio(ag_conv, ag_sync_base, s);
			char wp[760];
			snprintf(wp, sizeof(wp), "%s/chats/audio/%s", cs_home, ag_sync_base);
			unlink(wp);
			const char *bn = strrchr(ag_sync_chat, '/');
			logm("bookchat: synced offline audio %s (%zu chars)", ag_sync_base, strlen(s));
			ag_call_audio_synced(bn ? bn + 1 : ag_sync_chat, ag_sync_base, s);
			ag_home_jobs_changed();
			if (top() == &agent_screen) ag_load_transcript(), redraw(RD_FAST);
		}
	} else {
		logm("bookchat: offline audio sync failed for %s (status %d)", ag_sync_base, status);
	}
	if (ag_sync_out[0]) unlink(ag_sync_out), ag_sync_out[0] = 0;
	ag_sync_chat[0] = 0, ag_sync_base[0] = 0;
	if (status == 0) agent_sync_pending();   /* chain next pending clip if any */
}
void agent_sync_pending(void) {
	if (!wifi_online()) return;
	if (agent_call_owns_audio(NULL)) call_retry();
	if (ag_sync_pid > 0) return;
	char url[400], key[200];
	if (!transcribe_endpoint(url, sizeof(url), key, sizeof(key))) return;
	ag_paths();
	char hit_chat[700] = "", hit_base[96] = "";
	if (exists(ag_conv) && find_pending_in(ag_conv, hit_base, sizeof(hit_base))) {
		snprintf(hit_chat, sizeof(hit_chat), "%s", ag_conv);
	} else {
		char d[620];
		snprintf(d, sizeof(d), "%s/chats", cs_home);
		DIR *dir = opendir(d);
		struct dirent *de;
		while (dir && (de = readdir(dir))) {
			size_t l = strlen(de->d_name);
			if (l != 23 || strcmp(de->d_name + 17, ".jsonl")) continue;
			char fp[700];
			snprintf(fp, sizeof(fp), "%s/%s", d, de->d_name);
			if (find_pending_in(fp, hit_base, sizeof(hit_base))) {
				snprintf(hit_chat, sizeof(hit_chat), "%s", fp);
				break;
			}
		}
		if (dir) closedir(dir);
	}
	if (!hit_chat[0] || !hit_base[0]) return;
	snprintf(ag_sync_chat, sizeof(ag_sync_chat), "%s", hit_chat);
	snprintf(ag_sync_base, sizeof(ag_sync_base), "%s", hit_base);
	snprintf(ag_sync_hdr, sizeof(ag_sync_hdr), "/tmp/cyberslate-agsync-h-%ld", (long)getpid());
	snprintf(ag_sync_out, sizeof(ag_sync_out), "/tmp/cyberslate-agsync-o-%ld", (long)getpid());
	unlink(ag_sync_hdr);
	int fd = open(ag_sync_hdr, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	if (fd < 0) { ag_sync_chat[0] = 0, ag_sync_base[0] = 0; return; }
	char hb[260];
	int hn = snprintf(hb, sizeof(hb), "Authorization: Bearer %s\n", key);
	if (write(fd, hb, (size_t)hn) != hn) { close(fd); unlink(ag_sync_hdr); ag_sync_chat[0] = 0, ag_sync_base[0] = 0; return; }
	close(fd);
	char wp[760], qu[500], qh[200], qo[200], qw[900], cmd[2200];
	snprintf(wp, sizeof(wp), "%s/chats/audio/%s", cs_home, hit_base);
	sh_quote(qu, sizeof(qu), url);
	sh_quote(qh, sizeof(qh), ag_sync_hdr);
	sh_quote(qo, sizeof(qo), ag_sync_out);
	sh_quote(qw, sizeof(qw), wp);
	snprintf(cmd, sizeof(cmd), "curl -sS -f --connect-timeout 8 -m 30 -H @%s -F file=@%s -F response_format=text -o %s %s",
		 qh, qw, qo, qu);
	logm("bookchat: syncing offline audio %s", hit_base);
	ag_sync_pid = spawn(cmd, ag_sync_done, NULL);
	if (ag_sync_pid <= 0) {
		ag_sync_pid = 0;
		unlink(ag_sync_hdr);
		ag_sync_hdr[0] = 0, ag_sync_out[0] = 0, ag_sync_chat[0] = 0, ag_sync_base[0] = 0;
	} else {
		ag_home_jobs_changed();
		if (top() == &agent_screen) redraw(RD_FAST);
	}
}
static void arrow_xy(double *x, double *y) { *x = DW / 2, *y = view_bottom() - DOWN_R - 14; }
static void draw_down_arrow(void) {
	double cx, cy;
	arrow_xy(&cx, &cy);
	disc(cx, cy, DOWN_R + 4, WHITE);
	disc(cx, cy, DOWN_R, BLACK);
	line(cx, cy - 13, cx, cy + 13, 5, WHITE);
	line(cx - 11, cy + 2, cx, cy + 13, 5, WHITE);
	line(cx + 11, cy + 2, cx, cy + 13, 5, WHITE);
}
/* a tap on the arrow, found by where it is, not by a hotspot: the arrow mostly appears in a partial refresh (after
 * a drag, or as an answer grows), and only a full draw registers hotspots, so its hotspot was often missing */
static int on_arrow(double x, double y) {
	double cx, cy;
	arrow_xy(&cx, &cy);
	return arrow_shown && hypot(x - cx, y - cy) <= DOWN_R + 14;
}
/* ‹ 2/3 › at the right under a question (a tap on either side: ver_tap, by position: the transcript scrolls in
 * partial refreshes, which register no hotspots) */
#define VER_W 210.0
static void draw_versions(const Msg *m, double y) {
	double r = DW - MARGIN - BAR_W - 4, x = r - VER_W, cy = y + VER_H / 2 + 4;
	char t[32];
	snprintf(t, sizeof(t), "%d / %d", m->vi + 1, m->vn);
	text_box(SANS, 9.5, x + 50, y + 4, VER_W - 100, VER_H, CENTRE, DARK, t);
	int on[2] = {m->vi > 0, m->vi < m->vn - 1};
	for (int s = 0; s < 2; s++) {   /* chevrons */
		double cx = s ? r - 22 : x + 22, d = s ? 1 : -1;
		line(cx - 6 * d, cy - 11, cx + 6 * d, cy, 3.5, on[s] ? BLACK : LIGHT);
		line(cx + 6 * d, cy, cx - 6 * d, cy + 11, 3.5, on[s] ? BLACK : LIGHT);
	}
}
/* question I's version DIR (-1, 1) becomes the chat, the question staying where it was on the screen */
static void ver_go(int i, int dir) {
	const Msg *m = &msgs[i];
	int want = m->vi + dir, seq = -1, cur, line = m->line, vn = m->vn;
	if (want < 0 || want >= vn) return;
	v_at(vers, nvers, line, &cur, want, &seq);
	double at = m->y - ag_off;
	if (seq < 0 || !version_switch(seq)) { logm("bookchat: can't switch to version %d", seq); return; }
	logm("bookchat: question line %d: version %d of %d (%d)", line, want + 1, vn, seq);
	ag_load_transcript();
	for (int k = 0; k < nmsg; k++)
		if (msgs[k].line == line) { ag_off = msgs[k].y - at; break; }
	ag_follow = 0, ag_pin = -1;
	if (ag_off > max_off()) ag_off = max_off();
	if (ag_off < 0) ag_off = 0;
	char cp[640];
	snprintf(cp, sizeof(cp), "%s.ctx", stream);
	unlink(cp);   /* (the context indicator: another conversation now) */
	redraw(RD_FAST);
}
/* a time in an answer tapped: its recording plays from there */
static int listen_tap(double x, double y) {
	int li = listen_item();
	if (li < 0 || !agent_listen_at) return 0;
	double top = view_top();
	for (int i = 0; i < nmsg; i++) {
		const Msg *m = &msgs[i];
		if (m->kind != M_ANSWER || !m->r) continue;
		double my = top + m->y - ag_off;
		if (y < my - 10 || y > my + m->h + 10) continue;
		RLinkRect rr[64];
		int n = rich_link_rects(m->r, rr, 64);
		for (int k = 0; k < n; k++) {
			const char *u = rich_link_url(m->r, rr[k].link);
			if (!u || strncmp(u, "listen:", 7)) continue;
			if (x < MARGIN + rr[k].x - 12 || x > MARGIN + rr[k].x + rr[k].w + 12 || y < my + rr[k].y - 10 || y > my + rr[k].y + rr[k].h + 10) continue;
			logm("bookchat: listen from %s s", u + 7);
			agent_listen_at(items[li].dir, atof(u + 7));
			return 1;
		}
	}
	return 0;
}
/* a tap on a question's ‹ or › */
static int ver_tap(double x, double y) {
	double top = view_top(), r = DW - MARGIN - BAR_W - 4;
	for (int i = 0; i < nmsg; i++) {
		const Msg *m = &msgs[i];
		if (m->kind != M_USER || m->vn < 2) continue;
		double vy = top + m->y - ag_off + m->h - VER_H;
		if (y < vy - 6 || y > vy + VER_H + 10 || x < r - VER_W - 30 || x > r + 30) continue;
		ver_go(i, x < r - VER_W / 2 ? -1 : 1);
		return 1;
	}
	return 0;
}
static void draw_transcript(void) {
	double top = view_top(), bot = view_bottom();
	Rect old = current_clip();
	set_clip(drect(0, top, DW, bot - top));
	fill_rect(0, top, DW, bot - top, WHITE);
	if (!nmsg && !ag_err_msg[0]) draw_empty(top, bot);
	for (int i = 0; i < nmsg; i++) {
		const Msg *m = &msgs[i];
		double y = top + m->y - ag_off;
		if (y > bot || y + m->h < top) continue;
		if (m->kind == M_AUDIO) {
			double x = DW - MARGIN - BAR_W - 4 - m->w;
			agent_draw_audio_bubble(x, y, m->w, m->h - TAIL_H, m->secs,
						!strcmp(chat_playing, m->audio), agent_audio_syncing(m->audio), wifi_online());
		} else if (m->kind == M_USER) {
			double x = DW - MARGIN - BAR_W - 4 - m->w;
			double vh = m->vn > 1 ? VER_H : 0;
			double uh = m->unsent_btn ? 58.0 : 0.0;
			dotted_bubble(x, y, m->w, m->h - TAIL_H - vh - uh, 20);
			rich_draw_at(m->r, 0, x + BUB_PX, y + BUB_PY, top - 40, bot);
			if (vh) draw_versions(m, y + m->h - vh - uh);
			if (m->unsent_btn && turn_pid <= 0) {
				double sh = 46.0, sy = y + m->h - uh + 6.0;
				if (online()) {
					double sw = 188.0, sx = DW - MARGIN - BAR_W - 4 - sw;
					small_button(HOT_UNSENT_SEND, sx, sy, sw, sh, "Send now \xe2\x80\xba", 1);
				} else {
					double sx = MARGIN, sw = DW - 2 * MARGIN - BAR_W - 4;
					text_box(SANS, 8.5, sx, sy, sw, sh, RIGHT, GRAY, "Queued \xc2\xb7 waiting for Wi-Fi");
				}
			}
		} else if (m->kind == M_NOTE) chips(m->text, MARGIN, y, 1);
		else {
			double right, b = line_h(SANS, T_PT);
			if (m->r) rich_draw_at(m->r, 0, MARGIN, y, top - 40, bot), rich_extent(m->r, &right, &b);
			else if (status_in_place(m)) draw_status(y);
			else text(SANS, T_PT, MARGIN, y, GRAY, shown_think > 0 ? "Thinking…" : "…");
			if (m->live && shown_status[0] && !status_in_place(m)) draw_status(y + b + 8);
		}
	}
	if (ag_err_msg[0]) {
		double y = top + content_h - ag_off - err_h() + 4;
		text_wrap(SANS, 9, MARGIN + 20, y, text_w_max() - 40, 0, 0, CENTRE, DARK, ag_err_msg);
	}
	draw_scrollbar();
	arrow_shown = more_below();
	if (arrow_shown) draw_down_arrow();
	set_clip(old);
}
static void refresh_transcript(int wf) {
	draw_transcript();
	update(drect(0, view_top(), DW, view_h()), wf, 0);
}
/* Content bars: editable before the first message, then locked to the chat and linking back to the Reader/player/app. */
enum { HOT_ITEM_X0 = 20, HOT_READ0 = 30 };   /* (+ the item's index) */
/* (agent.h) Draw content bars from Y downward (BAR_H each): item icon, title, optional tag, and either × (X_HOT0 + i)
 * or "Read ›"/"Listen ›" (READ_HOT0 + i), followed by the add-content bar when ADD_HOT != 0. Returns the bottom y. */
void ag_icon_listen(double cx, double cy, double s, int g) {   /* a recording: headphones */
	double r = s * 0.36;
	arc(cx, cy, r, s * 0.08, 180, 360, g);
	round_rect(cx - r - s * 0.06, cy - s * 0.02, s * 0.2, s * 0.36, s * 0.06, g);
	round_rect(cx + r - s * 0.14, cy - s * 0.02, s * 0.2, s * 0.36, s * 0.06, g);
}
double agent_content_bars(double y, const char *const *title, const int *kind, int n, int x_hot0, const int *read, int read_hot0, int add_hot,
			     const char *const *tag) {
	double y0 = y;
	for (int i = 0; i < n; i++, y += BAR_H) {
		double cy = y + BAR_H / 2;
		if (kind[i] == IT_ARTICLE) icon_news(MARGIN + 20, cy, 40, BLACK);
		else if (kind[i] == IT_PAPER) icon_paper(MARGIN + 20, cy, 40, BLACK);
		else if (kind[i] == IT_AUDIO) ag_icon_listen(MARGIN + 20, cy - 2, 40, BLACK);
		else icon_kindle(MARGIN + 20, cy, 40, BLACK);
		/* optional tag (e.g. "(56%)" reading progress or "(Transcribing 40%)") just left of × or Read ›; title
		 * truncates before it so the tag always stays visible */
		char t[300], pc[80] = "";
		if (tag && tag[i] && tag[i][0]) snprintf(pc, sizeof(pc), "(%s)", tag[i]);
		double right = DW - MARGIN - (x_hot0 ? 56 : read && read[i] ? 110 : 0), pw = pc[0] ? text_w(SANS, 9.5, pc) + 12 : 0;
		snprintf(t, sizeof(t), "%s", title[i]);
		fit_text(t, sizeof(t), SEMI, 10, right - pw - (MARGIN + 52));
		double tw = text_w(SEMI, 10, t);
		text_box(SEMI, 10, MARGIN + 52, y, tw + 4, BAR_H, LEFT, BLACK, t);
		if (pc[0]) text_box(SANS, 9.5, MARGIN + 52 + tw + 12, y, pw, BAR_H, LEFT, DARK, pc);
		if (x_hot0) {   /* (a small ×: out again) */
			double xc = DW - MARGIN - 20, r = 17;
			ring(xc, cy, r, 2.5, DARK);
			line(xc - 6, cy - 6, xc + 6, cy + 6, 3, DARK), line(xc + 6, cy - 6, xc - 6, cy + 6, 3, DARK);
			hot_shape(x_hot0 + i, DW - MARGIN - 80, y, 80 + MARGIN, BAR_H - 2, xc - r, cy - r, 2 * r, 2 * r, r);
		} else if (read && read[i]) {
			text_box(SANS, 9.5, DW - MARGIN - 110, y, 110, BAR_H, RIGHT, DARK, kind[i] == IT_AUDIO ? "Listen \xe2\x80\xba" : "Read \xe2\x80\xba");
			hot(read_hot0 + i, 0, y, DW, BAR_H - 2, 0);
		}
		hline(MARGIN, DW - MARGIN, y + BAR_H - 1, 1.5, LIGHT);
	}
	if (add_hot) {
		double cy = y + BAR_H / 2, xc = MARGIN + 20;
		ring(xc, cy, 15, 2.5, DARK);
		line(xc - 7, cy, xc + 7, cy, 3, DARK), line(xc, cy - 7, xc, cy + 7, 3, DARK);
		text_box(SANS, 10, MARGIN + 52, y, DW - 2 * MARGIN - 52, BAR_H, LEFT, DARK, n ? "Tap here to add more" : "Tap here to add content");
		hot(add_hot, 0, y, DW, BAR_H - 2, 0);
		y += BAR_H;
	}
	if (y > y0) hline(0, DW, y - 1, 1.5, LIGHT);
	return y;
}
double agent_bar_h(void) { return BAR_H; }
int agent_item_kind(const char *dir) { return item_kind(dir); }   /* (agent.h) 0 book, 1 paper, 2 article, 3 audio; -1 missing */
static void draw_bookbar(void) {   /* the items' bars, then the add bar (has_bar) */
	int begun = chat_begun(), idle = turn_pid <= 0;
	const char *t[AG_MAX_ITEMS];
	int k[AG_MAX_ITEMS], rd[AG_MAX_ITEMS];
	static char tags[AG_MAX_ITEMS][80];
	const char *tg[AG_MAX_ITEMS];
	for (int i = 0; i < nitem; i++) {
		t[i] = items[i].title, k[i] = items[i].kind, rd[i] = items[i].kind != IT_ARTICLE || chat_over_app;   /* (Read ›: an
			article only back to its app) */
		const char *sha = strrchr(items[i].dir, '/');   /* (a book: the Reader's % of it) */
		int pc = items[i].kind == IT_BOOK && sha ? reader_progress(sha + 1, NULL) : -1, st;
		char why[200];
		tags[i][0] = 0, tg[i] = tags[i];
		if (pc >= 0) snprintf(tags[i], sizeof(tags[0]), "%d%%", pc);
		else if (items[i].kind == IT_AUDIO && (st = transcript_state(items[i].dir, &pc, why, sizeof(why))) != TR_DONE)
			snprintf(tags[i], sizeof(tags[0]), "%s", st == TR_RUNNING ? (snprintf(why + strlen(why), sizeof(why) - strlen(why), " %d%%", pc), why)
								 : st == TR_FAILED ? "not transcribed" : "not transcribed yet");
	}
	double by = bars_y();
	fill_rect(0, by, DW, nbars() * BAR_H, WHITE);
	if (bars_low()) hline(0, DW, by, 1.5, LIGHT);
	agent_content_bars(by, t, k, nitem, !begun && idle ? HOT_ITEM_X0 : 0, begun ? rd : NULL, HOT_READ0, add_bar() && idle ? HOT_BOOK : 0, tg);
}

/* ---- the message box ------------------------------------------------------------------------------------ */
static int box_empty(void) {
	int n;
	const char *s = ed_text(&n);
	for (int i = 0; i < n; i++)
		if (s[i] != ' ' && s[i] != '\n') return 0;
	return 1;
}
static void draw_send(void) {
	double cx, cy;
	send_xy(&cx, &cy);
	fill_rect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8, WHITE);
	if (turn_pid > 0) {   /* Stop: a square */
		disc(cx, cy, SB / 2, BLACK);
		round_rect(cx - 10, cy - 10, 20, 20, 3, WHITE);
	} else {              /* Send: an arrow up (always enabled when text/starter is ready; queues offline) */
		int on = !box_empty() || cur_start >= 0;
		disc(cx, cy, SB / 2, on ? BLACK : LIGHT);
		line(cx, cy + 13, cx, cy - 13, 5, WHITE);
		line(cx - 11, cy - 2, cx, cy - 13, 5, WHITE);
		line(cx + 11, cy - 2, cx, cy - 13, 5, WHITE);
	}
	hot(HOT_SEND, cx - SB / 2, cy - SB / 2, SB, SB, SB / 2);
}
/* this chat's book, whole, in tokens (-1: no book, or a paper); read once per book (it reads every chapter) */
static long book_tokens(void) {
	static char sized[700];
	static long tokens = -1;
	if (strcmp(sized, book_dir)) {
		snprintf(sized, sizeof(sized), "%s", book_dir);
		tokens = -1;
		Book *b = book_dir[0] && !is_paper ? book_load(book_dir, cs_home) : NULL;
		if (b) tokens = llm_book_tokens(b), book_free(b);
	}
	return tokens;
}
/* how the book is sent to llm.c: "Read book" (bookmode=whole and fits context), "Search book" (tool-based), or ""
 * when there is no book or it is a paper/article/transcript (always sent whole) */
static const char *book_how(void) {
	if (is_paper || !book_dir[0]) return "";
	char bm[16];
	llm_setting("bookmode", bm, sizeof(bm));
	long t = strcmp(bm, "whole") ? -1 : book_tokens();
	return t >= 0 && llm_book_fits(t, llm_context()) ? "Read book" : "Search book";
}
static char shown_tps[16];
static double tps_drawn;
static void tps_read(char *o, size_t n) {
	char p[640], b[32] = "";
	snprintf(p, sizeof(p), "%s.tps", stream);
	o[0] = 0;
	if (read_file(p, b, sizeof(b)) > 0 && atoi(b) > 0) snprintf(o, n, "%d", atoi(b));
}
static void tps_forget(void) {
	char p[640];
	snprintf(p, sizeof(p), "%s.tps", stream);
	unlink(p);
}
/* Footer under the input box: model · <brain> level · Detailed|Terse · Search|Read book (skill) · mode · tok/s;
 * truncates the model name first to fit one line. */
#define FT_PT 7.5
#define FT_SEP "  \xc2\xb7  "
#define FT_BRAIN 29.0   /* (the brain and the space after it) */
static void draw_footer(void) {
	char name[200], think[40], a[160], b[300];
	int sh;
	if (!configured()) return;
	const Skill *k = chosen();
	const char *bh = book_how();
	run_desc(k, name, sizeof(name), think, sizeof(think), &sh);
	const char *lv = !strncmp(think, "Thinking ", 9) ? think + 9 : "off";
	snprintf(a, sizeof(a), "%s", lv);   /* (after the brain) */
	snprintf(b, sizeof(b), FT_SEP "%s%s%s%s%s%s", sh ? "Terse" : "Detailed", bh[0] ? FT_SEP : "", bh, k ? "  (" : "", k ? k->label : "", k ? ")" : "");
	char md[40];   /* (the chat's mode, after: "model · thinking · replies · mode") */
	llm_setting("mode", md, sizeof(md));
	load_skills();
	for (int i = 0; md[0] && i < nskills; i++)
		if (!strcmp(skills[i].name, md)) snprintf(b + strlen(b), sizeof(b) - strlen(b), FT_SEP "%s", skills[i].label);
	tps_read(shown_tps, sizeof(shown_tps));   /* (how fast the answer comes or came: llm.c's STREAM.tps) */
	tps_drawn = now_ms();
	if (shown_tps[0] && ag_fsize(ag_conv) > 0) snprintf(b + strlen(b), sizeof(b) - strlen(b), FT_SEP "%s tok/s", shown_tps);
	double room = DW - 2 * MARGIN, sep = text_w(SANS, FT_PT, FT_SEP), wa = text_w(SANS, FT_PT, a), wb = text_w(SANS, FT_PT, b);
	fit_text(name, sizeof(name), SANS, FT_PT, room - sep - FT_BRAIN - wa - wb > 80 ? room - sep - FT_BRAIN - wa - wb : 80);
	double wn = text_w(SANS, FT_PT, name), tot = wn + sep + FT_BRAIN + wa + wb, x = (DW - (tot < room ? tot : room)) / 2, y = DH - FOOT_H - 2;
	fill_rect(0, DH - FOOT_H - 4, DW, FOOT_H + 4, WHITE);
	text_box(SANS, FT_PT, x, y, wn + 2, FOOT_H, LEFT, GRAY, name), x += wn;
	text_box(SANS, FT_PT, x, y, sep + 2, FOOT_H, LEFT, GRAY, FT_SEP), x += sep;
	icon_brain(x + 12, y + FOOT_H / 2 - 1, 25, GRAY), x += FT_BRAIN;
	text_box(SANS, FT_PT, x, y, wa + 2, FOOT_H, LEFT, GRAY, a), x += wa;
	text_box(SANS, FT_PT, x, y, DW - MARGIN - x, FOOT_H, LEFT, GRAY, b);
}
/* the chip in the box, over the text: a skill's or a question's, black, its name and an × (a tap on it takes it away);
 * beside a skill's, what it changes ("Thinking medium · Terse") */
static const Starter *starters(void);
static void draw_skill(double bx, double by) {
	const Skill *k = chosen();
	const Starter *st = !k && cur_start >= 0 ? starters() : NULL;
	if (!k && !st) return;
	char name[200], think[40], f[220] = "";
	const char *label = k ? k->label : st[cur_start].label;
	int sh;
	if (k) run_desc(k, name, sizeof(name), think, sizeof(think), &sh), snprintf(f, sizeof(f), "%s  ·  %s", think, sh ? "Terse" : "Detailed");
	double h = 46, y = by + 12, tw = text_w(SANS, 9, label), w = 20 + tw + 16 + 30, x = bx + 10;
	round_rect(x, y, w, h, h / 2, BLACK);
	text_box(SANS, 9, x + 20, y, tw + 4, h, LEFT, WHITE, label);
	double cx = x + w - 26, cy = y + h / 2, a = 7;
	line(cx - a, cy - a, cx + a, cy + a, 3.5, WHITE);
	line(cx - a, cy + a, cx + a, cy - a, 3.5, WHITE);
	hot(HOT_SKILL_X, x - 6, y - 6, w + 12, h + 12, h / 2);
	if (f[0]) text_box(SANS, 8, x + w + 14, y, box_x() + box_w() - (x + w + 14) - 10, h, LEFT, GRAY, f);
}
/* Talk button beside the input box (shown when voice calls are wired via agent_voice_resume/new, disabled during a
 * turn): switches the chat into a live voice call; ‹ End returns here to continue typing. */
static int talk_shown(void) { return agent_voice_resume && agent_voice_new; }
static void talk_xy(double *x, double *y) { double sx, sy; send_xy(&sx, &sy); *x = sx + SB + 12, *y = sy; }
static void draw_talk(void) {
	if (!talk_shown()) return;
	double cx, cy;
	talk_xy(&cx, &cy);
	int on = turn_pid <= 0 && headset_calls() > 0;
	fill_rect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8, WHITE);
	ring(cx, cy, SB / 2 - 1.5, 3, on ? BLACK : LIGHT);
	ag_icon_voice_bars(cx + 2, cy, 34, on ? BLACK : LIGHT);
	if (on) hot(HOT_TALK, cx - SB / 2, cy - SB / 2, SB, SB, SB / 2);
}
static void draw_box(void) {
	double x = box_x(), y = box_top(), w = box_w(), h = box_h();
	fill_rect(0, y - 12, DW, h + 24, WHITE);
	if (edit_from >= 0) {   /* Edit: what Send will do, and a way out */
		double by = y - 10 - EDIT_H;
		fill_rect(0, by, DW, EDIT_H, WHITE);
		hline(MARGIN, DW - MARGIN, by, 1.5, LIGHT);
		text_box(SANS, 9, MARGIN, by + 4, DW - 2 * MARGIN - 150, EDIT_H - 4, LEFT, DARK, "Editing: Send makes a new version (‹ › under it)");
		small_button(HOT_EDIT_CANCEL, DW - MARGIN - 136, by + 8, 136, EDIT_H - 12, "Cancel", 0);
	}
	round_rect(x, y, w, h, BOX_R, WHITE);
	round_frame(x, y, w, h, BOX_R, 2.5, ed_kb_on() ? BLACK : GRAY);
	ed_draw_text();
	draw_skill(x, y);
	if (box_empty() && !ed_kb_on())
		text(SANS, E_PT, x + BOX_PX, y + BOX_PY + chip_row(), GRAY, "Ask anything");
	draw_send();
	draw_talk();
	if (!ed_osk()) draw_footer();
}

static int was_empty = 1;
/* after each edit: grow or shrink the box; the Send button follows the text */
static int box_changed(void) {
	if (absorb_skill(0)) {   /* "/NAME " typed: the chip */
		int l = ed_lines();
		box_lines = l < 1 ? 1 : l > MAX_LINES ? MAX_LINES : l;
		was_empty = box_empty();
		place_editor();
		stack();
		redraw(RD_FAST);
		return 1;
	}
	int n = ed_lines();
	if (n < 1) n = 1;
	if (n > MAX_LINES) n = MAX_LINES;
	int empty = box_empty();
	if (n != box_lines) {   /* the box and the transcript above it move */
		box_lines = n;
		place_editor();
		stack();
		was_empty = empty;
		redraw(RD_FAST);
		return 1;
	}
	if (empty != was_empty) {
		was_empty = empty;
		draw_send();
		double cx, cy;
		send_xy(&cx, &cy);
		update(drect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8), WF_GL16, 0);
	}
	return 0;
}
static void kb_changed(int on) {
	(void)on;
	place_editor();
	stack();
}

/* ---- a turn ----------------------------------------------------------------------------------------------- */
/* the conversation's last line */
static char *last_line(char **all) {
	*all = ag_slurp(ag_conv, 8 << 20);
	if (!*all) return NULL;
	size_t n = strlen(*all);
	while (n && (*all)[n - 1] == '\n') n--;
	(*all)[n] = 0;
	char *last = strrchr(*all, '\n');
	return last ? last + 1 : *all;
}
/* the last line, if it is the user's: removed, its text returned (malloc'd) */
static char *take_back_last_user(void) {
	char *all, *text = NULL, *last = last_line(&all);
	if (!last) return NULL;
	static jtok t[64];
	int nt = json_parse(last, strlen(last), t, 64), r = nt > 0 ? json_get(last, t, 0, "role") : -1;
	int k = nt > 0 ? json_get(last, t, 0, "content") : -1;
	if (r >= 0 && k >= 0 && json_eq(last, t, r, "user")) {
		text = json_strdup(last, t, k);
		char tmp[640];   /* (atomic rewrite via temp file + rename, like conv_keep) */
		snprintf(tmp, sizeof(tmp), "%s.tmp", ag_conv);
		FILE *f = fopen(tmp, "wb");
		int ok = f != NULL;
		if (f) ok = fwrite(all, 1, (size_t)(last - all), f) == (size_t)(last - all) && fputs(last > all ? "\n" : "", f) >= 0, ok = fclose(f) == 0 && ok;
		if (!ok || rename(tmp, ag_conv) != 0) unlink(tmp), logm("bookchat: can't rewrite %s", ag_conv);
	}
	free(all);
	return text;
}
static void box_set(const char *text) {   /* the box holds TEXT now ("/NAME …": the chip and the rest) */
	cur_skill = -1;
	ed_clear();
	ed_type(text);
	absorb_skill(1);
	int n = ed_lines();
	box_lines = n < 1 ? 1 : n > MAX_LINES ? MAX_LINES : n;
	was_empty = box_empty();
	place_editor();
}
/* the open chat's name among the filed chats (from its turns here) and what is kept beside it: gone, unless a turn
 * still writes there */
static void link_delete(void) {
	if (!cur_link[0] || ag_job_on(cur_link)) return;
	char sc[720];
	unlink(cur_link), ag_versions_delete(cur_link);
	ag_set_of(cur_link, sc, sizeof(sc)), unlink(sc);
	ag_src_of(cur_link, sc, sizeof(sc)), unlink(sc);
	ag_sidecar_path(cur_link, sc, sizeof(sc)), unlink(sc);
	ag_voice_path(cur_link, sc, sizeof(sc)), unlink(sc);
}
/* the chat has no line left (its only question taken back, or deleted): its filed name goes, or Recent chats would
 * list it with that question. SETTINGS: its frozen settings too (deleted: the next message is a new chat's, and
 * takes what is chosen then; a message taken back keeps them, it is sent again) */
static void chat_emptied(int settings) {
	if (ag_fsize(ag_conv) > 0 || turn_pid > 0) return;
	link_delete();
	if (settings) unlink(set_file);
	ag_cur_forget();
}
/* a message that wasn't answered: back into the box if it's empty (or into the draft, the screen closed) */
static void give_back(char *text) {
	if (!text) return;
	if (top() != &agent_screen) {
		if (chat_open) free(owed_back), owed_back = text, text = NULL;   /* (another screen is over the chat: at chat_resume) */
		else if (!draft || !*draft) set_draft(text), text = NULL;
	} else if (box_empty()) box_set(text);
	free(text);
}
/* the turn ended without a final answer (stopped, failed): keep the conversation valid for the API */
static void close_turn(const char *partial, const char *mark) {
	char *all, *last = last_line(&all);
	int answered = last && !strncmp(last, "{\"role\":\"assistant\"", 19) && !strstr(last, "\"tool_calls\"");
	free(all);
	if (answered && !partial) return;   /* (it had finished just before) */
	char *o = NULL;
	size_t l = 0, c = 0;
	const char *head = "{\"role\":\"assistant\",\"content\":";
	json_put(&o, &l, &c, head, strlen(head));
	char text[300];
	snprintf(text, sizeof(text), "%s", mark);
	if (partial && *partial) {
		char *s = malloc(strlen(partial) + strlen(mark) + 2);
		sprintf(s, "%s %s", partial, mark);
		json_quote(&o, &l, &c, s, strlen(s));
		free(s);
	} else json_quote(&o, &l, &c, text, strlen(text));
	json_put(&o, &l, &c, "}\n", 2);
	FILE *f = fopen(ag_conv, "ab");
	if (f) fwrite(o, 1, l, f), fclose(f);
	free(o);
}
static void tts_feed(void);
int ag_notes_due;
/* Chat settings are frozen into set_file on the first message and read via llm_chat_set() for subsequent turns and
 * footer display. Older chats without a .set file freeze the current settings on their next message. */
static void set_sync(void) { llm_chat_set(ag_fsize(ag_conv) > 0 && exists(set_file) ? set_file : ""); }
static void set_keep(void) {
	if (!exists(set_file)) {
		char def[200], cur[200], th[16], sh[8], bm[16], b[800];
		llm_chat_set("");
		llm_models(def, sizeof(def), cur, sizeof(cur));
		llm_setting("thinking", th, sizeof(th)), llm_setting("short_replies", sh, sizeof(sh));
		llm_setting("bookmode", bm, sizeof(bm));
		int ts = llm_tool_sets();   /* (the three sets, as chosen: tools= kept for a chat read by an older build) */
		char sty[40];
		llm_setting("mode", sty, sizeof(sty));
		snprintf(b, sizeof(b), "model=%s\nthinking=%s\nshort_replies=%s\nbookmode=%s\ntools=%s\ntools_web=%s\ntools_cal=off\ntools_views=%s\nmode=%s\n", cur,
			 th[0] ? th : "none", sh[0] ? sh : "off", bm[0] ? bm : "search", ts ? "on" : "off", ts & AT_WEB ? "on" : "off",
			 ts & AT_VIEWS ? "on" : "off", sty);
		write_file(set_file, b);
		logm("bookchat: this chat's settings: %s %s short=%s books=%s tools=%d", cur, th, sh, bm, ts);
		llm_next_model("");   /* (a model picked for it was this chat's alone: the next starts on the Studio's default) */
	}
	llm_chat_set(set_file);
}
static void turn_done(int status, const char *out, void *ctx) {
	AgJob *j = NULL;
	for (int i = 0; i < AG_MAX_JOBS; i++)
		if (jobs[i].pid != 0 && jobs[i].id == (int)(intptr_t)ctx) j = &jobs[i];
	if (!j) return;
	int here = cur_link[0] && !strcmp(j->link, cur_link);   /* (the open chat's: as always; else a chat filed meanwhile) */
	if (!here) {
		char c0[sizeof(ag_conv)], s0[sizeof(stream)];
		snprintf(c0, sizeof(c0), "%s", ag_conv), snprintf(s0, sizeof(s0), "%s", stream);
		snprintf(ag_conv, sizeof(ag_conv), "%s", j->link), snprintf(stream, sizeof(stream), "%s", j->stream);
		if (exists(ag_conv) && (j->stopped || status != 0)) {   /* (deleted meanwhile: nothing to keep) */
			char *all, *last = last_line(&all);
			int mid = last && (!strncmp(last, "{\"role\":\"tool\"", 14) || strstr(last, "\"tool_calls\""));
			int after_user = last && !strncmp(last, "{\"role\":\"user\"", 14);
			free(all);
			char *sx = live_text(), mark[300];
			snprintf(mark, sizeof(mark), j->stopped ? "[stopped]" : "[failed: %s]", out && *out ? out : "the turn failed");
			mark[strcspn(mark, "\n")] = 0;
			if (after_user || mid || sx) close_turn(sx, mark);
			free(sx);
		}
		if (!j->stopped && status == 0) {   /* (its calendar notes: asked when it is opened) */
			const char *nm = strrchr(j->link, '/');
			for (int i = 0; nm && i < AG_MAX_JOBS; i++)
				if (!ag_notes_owed[i][0]) { snprintf(ag_notes_owed[i], sizeof(ag_notes_owed[0]), "%s", nm + 1); break; }
		}
		logm("bookchat: a filed chat's answer ended (%d%s): %s", status, j->stopped ? ", stopped" : "", j->link);
		stream_drop(j->stream);
		snprintf(ag_conv, sizeof(ag_conv), "%s", c0), snprintf(stream, sizeof(stream), "%s", s0);
		j->pid = 0;
		ag_home_jobs_changed();
		return;
	}
	stopped = stopped || j->stopped;
	j->pid = 0;
	turn_pid = 0;
	char *all, *last = last_line(&all);
	int after_user = last && !strncmp(last, "{\"role\":\"user\"", 14);
	int mid_tools = last && (!strncmp(last, "{\"role\":\"tool\"", 14) || strstr(last, "\"tool_calls\""));
	free(all);
	if (stopped || status != 0) {
		if (status != 0 && !stopped) {
			snprintf(ag_err_msg, sizeof(ag_err_msg), "%s: %s", after_user ? "Not sent" : "Stopped", out && *out ? out : "the turn failed");
			ag_err_msg[strcspn(ag_err_msg, "\n")] = 0;
			logm("bookchat: turn failed (%d): %s", status, ag_err_msg);
		}
		/* (a plain answer reaches the conversation only when it ends: stopped, what had streamed is kept) */
		char *s = stopped || mid_tools ? live_text() : NULL;
		if (after_user && !(stopped && s)) ag_pin = -1, ag_follow = 1, give_back(take_back_last_user()), edit_restore(), chat_emptied(0);   /* nothing came: back in the box */
		else if (mid_tools || stopped) close_turn(s, stopped ? "[stopped]" : "[failed]");
		free(s);
	}
	stopped = 0, edit_undo = -1;
	ag_notes_due = 1;   /* (what the answer wrote for the calendar: asked about when this screen is in front, chat_tick) */
	agent_sync_pending();   /* (a clip's words held back while this answer was written: now) */
	if (top() != &agent_screen) return;
	ag_load_transcript();
	tts_feed();   /* (the answer's last sentence: complete now) */
	redraw(RD_FAST);
}
static void send_message(void) {
	int n;
	const char *text = ed_text(&n);
	while (n && (text[n - 1] == ' ' || text[n - 1] == '\n')) n--;
	while (n && (*text == ' ' || *text == '\n')) text++, n--;
	if (!n || turn_pid > 0) return;
	AgJob *jb = NULL;
	for (int i = 0; i < AG_MAX_JOBS && !jb; i++)
		if (!jobs[i].pid) jb = &jobs[i];
	if (!jb) {   /* (five answers coming already) */
		snprintf(ag_err_msg, sizeof(ag_err_msg), "Answers are still coming in %d other chats: send this once one has ended.", AG_MAX_JOBS);
		stack(), redraw(RD_FAST);
		return;
	}
	const Skill *sk = chosen();
	edit_undo = -1;
	if (edit_from >= 0) {   /* Edit: the chat kept as a version, then the question and everything after it go */
		int was = v_active();
		version_save();
		if (!conv_keep(edit_from, 1 << 30)) return;
		edit_undo = was;
		logm("bookchat: edited the question at line %d", edit_from);
		edit_from = -1;
		free(edit_saved), edit_saved = NULL;
	}
	const char *head = "{\"role\":\"user\",\"content\":";
	char *o = NULL;
	size_t l = 0, c = 0;
	json_put(&o, &l, &c, head, strlen(head));
	char *with = NULL;   /* the chip's skill in front: "/NAME text" */
	if (sk && (with = malloc(strlen(sk->name) + n + 3))) {
		n = sprintf(with, "/%s %.*s", sk->name, n, text);
		text = with;
	}
	json_quote(&o, &l, &c, text, n);
	free(with);
	json_put(&o, &l, &c, "}\n", 2);
	FILE *f = fopen(ag_conv, "ab");
	if (!f) { snprintf(ag_err_msg, sizeof(ag_err_msg), "Can't write %s", ag_conv); free(o); redraw(RD_FAST); return; }
	fwrite(o, 1, l, f), fclose(f);
	free(o);
	ag_err_msg[0] = 0, shown_status[0] = 0, wifi_note = 0;
	set_keep();
	/* the turn's own names: the chat's filed name, linked to current.jsonl, its settings beside it, its stream */
	if (!cur_link[0]) archive_name(cur_link, sizeof(cur_link));
	unlink(cur_link);
	if (link(ag_conv, cur_link) != 0) logm("bookchat: can't link %s", cur_link);
	{
		char sl[720], b[2000];
		ag_set_of(cur_link, sl, sizeof(sl));
		if (read_file(set_file, b, sizeof(b)) > 0) write_file(sl, b);
		const char *nm = strrchr(cur_link, '/');
		snprintf(cur_stream, sizeof(cur_stream), "%s/chats/.stream-%.17s", cs_home, nm ? nm + 1 : "x");
		ag_paths();
	}
	write_file(stream, "");
	char th[640], q1[1300], q2[1300], q3[700], q4[AG_MAX_ITEMS * 1500], cmd[AG_MAX_ITEMS * 1500 + 3500];
	snprintf(th, sizeof(th), "%s.think", stream);
	unlink(th);
	snprintf(th, sizeof(th), "%s.status", stream);
	unlink(th);
	sh_quote(q1, sizeof(q1), exists(cur_link) ? cur_link : ag_conv);
	sh_quote(q2, sizeof(q2), stream);
	sh_quote(q3, sizeof(q3), self_exe);
	q4[0] = 0;   /* (every item's folder, the book first) */
	for (int i = 0, n = 0; i < nitem && n < (int)sizeof(q4) - 1500; i++) {
		if (i) q4[n++] = ' ';
		sh_quote(q4 + n, 1500, items[i].dir);
		n += (int)strlen(q4 + n);
	}
	if (!nitem) sh_quote(q4, sizeof(q4), "");
	snprintf(cmd, sizeof(cmd), "exec %s agent-turn %s %s %s 2>&1", q3, q1, q2, q4);   /* (exec: Stop kills the turn itself) */
	stopped = 0, ag_follow = 0;
	*jb = (AgJob){0};
	jb->id = ++job_ids, jb->pid = -1;   /* (taken: turn_done may come at once) */
	snprintf(jb->link, sizeof(jb->link), "%s", cur_link), snprintf(jb->stream, sizeof(jb->stream), "%s", stream);
	pid_t pid = spawn(cmd, turn_done, (void *)(intptr_t)jb->id);
	if (pid <= 0) { turn_pid = 0; return; }   /* (turn_done comes anyway: "Not sent", the question back in the box; the job
		stays taken till then) */
	jb->pid = turn_pid = pid;
	shown_size = shown_think = -1;
	agent_screen.tick_ms = 700;
	ed_clear();
	cur_skill = cur_start = -1;
	set_draft(NULL);   /* (sent: none on disk either, should the program not close cleanly) */
	box_lines = 1, was_empty = 1;
	if (ed_kb_on()) ed_set_kb(0);   /* the answer gets the room (kb_changed places the box) */
	place_editor();
	ag_load_transcript();
	ag_pin = -1;   /* the message just sent goes to the top of the view, and stays there */
	for (int i = nmsg - 1; i >= 0 && ag_pin < 0; i--)
		if (msgs[i].kind == M_USER) ag_pin = i;
	stack();
	redraw(RD_FAST);
}

/* Queue a typed message locally when Wi-Fi is off; awaits an explicit "Send now ›" tap once Wi-Fi returns. */
static void queue_offline_message(void) {
	int n;
	const char *text = ed_text(&n);
	while (n && (text[n - 1] == ' ' || text[n - 1] == '\n')) n--;
	while (n && (*text == ' ' || *text == '\n')) text++, n--;
	if (!n || turn_pid > 0) return;
	const Skill *sk = chosen();
	if (edit_from >= 0) {
		version_save();
		if (!conv_keep(edit_from, 1 << 30)) return;
		logm("bookchat: edited the question at line %d (queued offline)", edit_from);
		edit_from = -1;
		free(edit_saved), edit_saved = NULL;
	}
	const char *head = "{\"role\":\"user\",\"content\":";
	char *o = NULL;
	size_t l = 0, c = 0;
	json_put(&o, &l, &c, head, strlen(head));
	char *with = NULL;
	if (sk && (with = malloc(strlen(sk->name) + n + 3))) {
		n = sprintf(with, "/%s %.*s", sk->name, n, text);
		text = with;
	}
	json_quote(&o, &l, &c, text, n);
	free(with);
	json_put(&o, &l, &c, ",\"unsent\":1}\n", 13);
	FILE *f = fopen(ag_conv, "ab");
	if (!f) { snprintf(ag_err_msg, sizeof(ag_err_msg), "Can't write %s", ag_conv); free(o); redraw(RD_FAST); return; }
	fwrite(o, 1, l, f), fclose(f);
	free(o);
	ag_err_msg[0] = 0, shown_status[0] = 0, wifi_note = 0;
	set_keep();
	ed_clear();
	cur_skill = cur_start = -1;
	set_draft(NULL);
	box_lines = 1, was_empty = 1;
	if (ed_kb_on()) ed_set_kb(0);
	place_editor();
	ag_load_transcript();
	ag_pin = -1, ag_follow = 1;
	stack();
	redraw(RD_FAST);
}

/* send Q without losing what the box holds (a draft stays in it) */
static void send_aside(const char *q) {
	char *keep = box_empty() && cur_skill < 0 ? NULL : box_full();
	box_set(q);
	send_message();
	if (keep) box_set(keep), set_draft(keep);
	else free(keep);
}
static int audio_tap(double x, double y) {
	double top = view_top(), right = DW - MARGIN - BAR_W - 4;
	for (int i = 0; i < nmsg; i++) {
		const Msg *m = &msgs[i];
		if (m->kind != M_AUDIO) continue;
		double my = top + m->y - ag_off, mx = right - m->w, mh = m->h - TAIL_H;
		if (x < mx || x > right || y < my || y > my + mh) continue;
		if (x <= mx + 76.0) chat_play_toggle(m->audio);
		else if (wifi_online()) agent_sync_pending();
		else toast("Will transcribe when Wi-Fi returns");
		return 1;
	}
	return 0;
}
static void send_unsent(void) {
	if (turn_pid > 0 || !online()) return;
	size_t tot = 0;
	int cnt = 0;
	for (int i = 0; i < nmsg; i++)
		if (msgs[i].kind == M_USER && msgs[i].unsent && msgs[i].text && msgs[i].text[0])
			tot += strlen(msgs[i].text) + 2, cnt++;
	if (!cnt) return;
	char *q = malloc(tot + 1);
	if (!q) return;
	q[0] = 0;
	for (int i = 0; i < nmsg; i++) {
		if (msgs[i].kind == M_USER && msgs[i].unsent && msgs[i].text && msgs[i].text[0]) {
			if (q[0]) strcat(q, "\n\n");
			strcat(q, msgs[i].text);
		}
	}
	for (int i = nmsg - 1; i >= 0; i--) {
		if (msgs[i].kind == M_USER && msgs[i].unsent && msgs[i].line >= 0)
			conv_keep(msgs[i].line, msgs[i].line + 1);
	}
	send_aside(q);
	free(q);
}

/* ---- the screen ------------------------------------------------------------------------------------------- */
/* the context indicator: "41k / 260k" left of the header's buttons, from llm.c's STREAM.ctx (the server's token count) */
static char shown_ctx[48];
static void ctx_label(char *out, size_t n) {
	char p[640], b[64];
	long used = 0, size = 0;
	snprintf(p, sizeof(p), "%s.ctx", stream);
	out[0] = 0;
	if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%ld %ld", &used, &size) != 2 || size <= 0) return;
	snprintf(out, n, "%ldk / %ldk", (used + 500) / 1000, (size + 500) / 1000);
}
int ag_chat_empty(void) { return ag_fsize(ag_conv) <= 0; }
const char *ag_chat_title(void) { return "Assistant"; }
static void draw_header(void) {
	HeaderBtn b[1] = {{ag_chat_empty() ? NULL : "trash", HOT_DELETE}};
	header_n(ag_chat_title(), b, turn_pid > 0 ? 0 : 1);
}
static void new_chat(int delete);
/* Delete confirmation card (no single-tap delete), with Delete placed low on screen, far from the header trash icon */
#define DC_W (DW - 2 * MARGIN)
#define DC_H 300.0
#define DC_X MARGIN
#define DC_Y 380.0
enum { HOT_DC_KEEP = 1, HOT_DC_DELETE };
static Rect dc_area(void) { return drect(DC_X - 6, DC_Y - 6, DC_W + 18, DC_H + 18); }
static void dc_draw(void) {
	card_frame(DC_X, DC_Y, DC_W, DC_H);
	icon_trash(DC_X + 60, DC_Y + 62, 52, BLACK);
	text_box(SEMI, 14, DC_X + 100, DC_Y + 30, DC_W - 130, 64, LEFT, BLACK, "Delete this chat?");
	char q[200] = "";
	ag_first_question(ag_conv, q, sizeof(q));
	text_box(SANS, 10, DC_X + 30, DC_Y + 104, DC_W - 60, 44, LEFT, DARK, q[0] ? q : "This chat");
	double bw = (DC_W - 90) / 2;
	button(HOT_DC_KEEP, DC_X + 30, DC_Y + DC_H - 120, bw, 90, "Cancel", 1);
	button(HOT_DC_DELETE, DC_X + 60 + bw, DC_Y + DC_H - 120, bw, 90, "Delete", 0);
}
static void dc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	pop();   /* (Cancel, or a tap beside the card: nothing changes) */
	if (e->hot != HOT_DC_DELETE || turn_pid > 0) return;
	new_chat(1);   /* (gone: not in History) */
	if (top() == &agent_screen) pop();   /* (back to the home, its list without it) */
	else redraw(RD_FULL);
}
static Screen agent_delete_card = {.name = "bookchat_delete", .draw = dc_draw, .event = dc_event, .overlay = 1, .area = dc_area, .blur = 1};
/* the context indicator's room: between the title and the header's buttons (and its extra slot) */
double ctx_x(void) { return 76 + text_w(SEMI, 15, ag_chat_title()) + 8; }
static double ctx_w(void) { double w = header_right_x() - 8 - ctx_x(); return w > 0 ? w : 0; }
static void draw_ctx(void) {
	if (ctx_w() <= 0) return;
	fill_rect(ctx_x(), 0, ctx_w(), HEADER_H - 4, WHITE);
	ctx_label(shown_ctx, sizeof(shown_ctx));
	if (shown_ctx[0]) text_box(SANS, 8.5, ctx_x(), 0, ctx_w(), HEADER_H - 4, RIGHT, GRAY, shown_ctx);
}
/* Read aloud (speak.c): on devices with speech output, a speaking-head toggle right of the title replaces the context
 * indicator. When on, reads the latest reply from the start and streams subsequent sentences as each completes.
 * Joining a finished turn's answer blocks the same way as the stream keeps tts_at aligned across turn completion. */
static int tts_on, tts_noted;
static int tts_turn = -3;   /* the conversation line of the question whose answer is being read (-3: none yet) */
static size_t tts_at;       /* how far into its speak_plain text the sentences have been queued */
#define TTS_S 60.0
#define TTS_CARET 44.0   /* ▾ segment at right of the TTS button, always shown to open voice & speed settings */
double tts_x(void) { return 76 + text_w(SEMI, 15, ag_chat_title()) + 16; }
static double tts_w(void) { return TTS_S + TTS_CARET; }
static void draw_tts(void) {
	double x = tts_x(), y = (HEADER_H - TTS_S) / 2 - 1, cx = x + TTS_S + TTS_CARET / 2 - 2, cy = y + TTS_S / 2 + 3;
	fill_rect(x - 4, 4, TTS_S + TTS_CARET + 8, HEADER_H - 8, WHITE);
	if (tts_on) round_rect(x, y, tts_w(), TTS_S, 16, BLACK);
	else round_frame(x, y, tts_w(), TTS_S, 16, 2.5, BLACK);
	line(x + TTS_S, y + 14, x + TTS_S, y + TTS_S - 14, 1.5, GRAY);
	double tri[] = {cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6};
	polygon(tri, 3, tts_on ? WHITE : BLACK);
	hot(HOT_TTS_MORE, x + TTS_S, y, TTS_CARET, TTS_S, 16);
	icon_speaking_head(x + TTS_S / 2, y + TTS_S / 2, TTS_S * 0.66, tts_on ? WHITE : BLACK);
	hot(HOT_TTS, x, y, TTS_S, TTS_S, 16);
}
/* the speed: the Reader's steps, kept in CYBERSLATE_HOME/config/bot-voice.conf ("rate=INDEX") */
static const double TTS_RATES[] = {0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0, 2.2, 2.4, 2.6, 2.8, 3.0, 3.2, 3.4};
#define TTS_NRATES ((int)(sizeof(TTS_RATES) / sizeof(TTS_RATES[0])))
static int tts_rate = -1;   /* an index; -1: not read yet */
/* Read-aloud voice: bot-voice.conf "voice=ID" (default "kindle:joanna"), chosen via voice_pick() from the popover's
 * Voice row. Studio voices cache audio in CYBERSLATE_HOME/cache/bot-voice (cleared by speak.c when started). */
static char tts_voice[64];
static void tts_voice_apply(void) {
	const char *url = NULL, *key = NULL;
	char d[640];
	snprintf(d, sizeof(d), "%s/cache/bot-voice", cs_home);
	if (strncmp(tts_voice, "kindle:", 7) && studio_voice_key(&url, &key)) speak_voice(tts_voice, url, key, d);
	else speak_voice(tts_voice, NULL, NULL, NULL);
}
static void tts_rate_load(void) {
	if (tts_rate >= 0) return;
	char p[640];
	cfg_path(p, sizeof(p), "bot-voice.conf");
	long r = cfg_int(p, "rate", 2);
	tts_rate = r >= 0 && r < TTS_NRATES ? (int)r : 2;
	speak_rate(TTS_RATES[tts_rate]);
	if (!cfg_get(p, "voice", tts_voice, sizeof(tts_voice))) snprintf(tts_voice, sizeof(tts_voice), "kindle:joanna");
	tts_voice_apply();
}
#define TTS_SAMPLE "Hello! This is how I'll read my answers to you."
static void tts_voice_chosen(const char *id) {   /* (the picker's tap) kept, and heard */
	char p[640];
	if (strcmp(id, tts_voice)) {
		snprintf(tts_voice, sizeof(tts_voice), "%s", id);
		cfg_path(p, sizeof(p), "bot-voice.conf");
		cfg_set(p, "voice", tts_voice);
		logm("bookchat: read aloud in %s (%s)", voice_label(tts_voice), tts_voice);
	}
	tts_voice_apply();
	if (call_busy()) {
		if (call_voice(tts_voice)) call_sample(TTS_SAMPLE);
		return;
	}
	audio_claim("agent", AUDIO_SPEAK);
	speak_stop();
	speak_say(TTS_SAMPLE, strlen(TTS_SAMPLE));
}
static void tts_rate_set(int r) {
	if (r < 0 || r >= TTS_NRATES || r == tts_rate) return;
	tts_rate = r;
	speak_rate(TTS_RATES[r]);
	char p[640];
	cfg_path(p, sizeof(p), "bot-voice.conf");
	cfg_seti(p, "rate", r);
	logm("bookchat: read aloud at %g×", TTS_RATES[r]);
}
/* (agent.h) Shared read-aloud voice and speed (bot-voice.conf), used by Agent and by Python apps (pyapp.c speak with
 * voice="chosen") so all read-aloud shares one voice and speed setting. */
void readaloud_apply(void) { tts_rate_load(), tts_voice_apply(), speak_rate(TTS_RATES[tts_rate]); }
const char *readaloud_voice(void) { tts_rate_load(); return tts_voice; }
int readaloud_rate(void) { tts_rate_load(); return tts_rate; }
int readaloud_nrates(void) { return TTS_NRATES; }
double readaloud_rate_x(int i) { return TTS_RATES[i < 0 ? 0 : i >= TTS_NRATES ? TTS_NRATES - 1 : i]; }
void readaloud_rate_set(int r) { tts_rate_load(), tts_rate_set(r); }
static void (*ra_after)(void);
static void ra_chosen(const char *id) { tts_voice_chosen(id); if (ra_after) ra_after(); }
void readaloud_pick(void (*after)(void)) {
	tts_rate_load(), ra_after = after;
	if (call_busy()) voice_pick_studio("Voice", strncmp(tts_voice, "kindle:", 7) ? tts_voice : "bm_george", ra_chosen);
	else voice_pick("Read-aloud voice", tts_voice, ra_chosen);
}
static char *turn_answer(int *qline) {   /* the latest question's answer so far, as Markdown (NULL: none) */
	int u = -1;
	for (int i = nmsg - 1; i >= 0 && u < 0; i--) if (msgs[i].kind == M_USER) u = i;
	*qline = u >= 0 ? msgs[u].line : -2;
	if (turn_pid > 0) return live_text();
	char *o = NULL;
	size_t l = 0, c = 0;
	for (int i = u + 1; i < nmsg; i++) {
		if (msgs[i].kind != M_ANSWER || !msgs[i].text) continue;
		if (l) json_put(&o, &l, &c, "\n\n", 2);
		json_put(&o, &l, &c, msgs[i].text, strlen(msgs[i].text));
	}
	if (o) json_put(&o, &l, &c, "", 1);   /* (its NUL) */
	return o;
}
static void tts_feed(void) {   /* the sentences complete since the last time, to the voice */
	if (!tts_on) return;
	speak_poll();
	if (speak_out() == 0 && !tts_noted) {
		tts_noted = 1;
		if (bt_state() == 1 && headset_calls() > 0) {
			bt_connect_last();
			snprintf(ag_err_msg, sizeof(ag_err_msg), "Reconnecting headphones…");
		} else {
			snprintf(ag_err_msg, sizeof(ag_err_msg), "No headphones connected: replies are read aloud once they are.");
		}
		stack();
		redraw(RD_FAST);
	} else if (speak_out() == 1 && tts_noted) {
		tts_noted = 0;
		ag_err_msg[0] = 0;
		stack();
		redraw(RD_FAST);
	}
	int q;
	char *md = turn_answer(&q);
	if (q != tts_turn) {   /* (a new question: its answer from the start, in the Agent's voice: Voice mode's samples use speak.c too) */
		audio_claim("agent", AUDIO_SPEAK);
		speak_stop(), tts_turn = q, tts_at = 0;
		if (tts_rate >= 0) tts_voice_apply(), speak_rate(TTS_RATES[tts_rate]);
	}
	if (!md) return;
	char *tx = tex_md_plain(md), *pl = speak_plain(tx ? tx : md);
	size_t a, b;
	while (pl && speak_next(pl, &tts_at, &a, &b, turn_pid <= 0)) speak_say(pl + a, b - a);
	free(tx), free(pl), free(md);
}
static void tts_toggle(void) {
	tts_on = !tts_on, tts_noted = 0;
	logm("bookchat: read aloud %s", tts_on ? "on" : "off");
	if (tts_on) tts_rate_load(), tts_turn = -3, tts_feed();
	else speak_stop();
	redraw(RD_FAST);   /* (full draw to keep hotspots registered) */
}
static void draw_offline_banner(void) {
	if (offline_h() <= 0) return;
	fill_rect(0, HEADER_H, DW, OFFLINE_H, PALE);
	hline(0, DW, HEADER_H + OFFLINE_H, 1.0, LIGHT);
	text_box(SEMI, 8.5, MARGIN, HEADER_H, DW - 2 * MARGIN, OFFLINE_H, CENTRE, DARK,
		 "No Wi-Fi \xc2\xb7 Messages queue until connected");
}
static int listen_pending(int *st, int *pct, char *why, size_t wn);
static void chat_draw(void) {
	set_sync();
	if (agent_screen.tick_ms == 0 && listen_pending(NULL, NULL, NULL, 0) >= 0) agent_screen.tick_ms = 2000;   /* (a
		transcript being made: followed) */
	clear_screen(WHITE);
	draw_header();
	if (speak_available()) draw_tts();
	else draw_ctx();
	draw_offline_banner();
	if (has_bar()) draw_bookbar();
	draw_transcript();
	draw_box();
	if (ed_osk()) kb_draw();
}
static void scroll_to(double o, int wf) {
	double m = max_off();
	if (o > m) o = m;
	if (o < 0) o = 0;
	ag_pin = -1, ag_follow = o >= m - 1;
	if (fabs(o - ag_off) < 0.5) return;
	ag_off = o;
	stack();
	refresh_transcript(wf);
}
static int dragging, drag_moved, drag_dirty;
static double drag_y0, drag_off0, drag_frame;
static void drag_set(double o) {   /* the view where the drag puts it; drawn by the next frame */
	double m = max_off();
	ag_off = o > m ? m : o < 0 ? 0 : o;
	ag_pin = -1, ag_follow = ag_off >= m - 1;
	drag_dirty = 1;
}
/* drag frames: GL16 at most every 250 ms (DU drops greys on this panel) */
static void drag_frame_check(void) {
	if (!drag_dirty || now_ms() - drag_frame < 250) return;
	drag_dirty = 0, drag_frame = now_ms();
	refresh_transcript(WF_GL16);
}
/* Sideways swipe: swipe right jumps up to the previous user question; swipe left jumps down to the next (or end). */
static void jump_prompt(int dir) {
	double to = -1;
	for (int i = 0; i < nmsg; i++) {
		if (msgs[i].kind != M_USER) continue;
		double y = msgs[i].y - 8;
		if (dir < 0 && y < ag_off - 1) to = y;
		if (dir > 0 && y > ag_off + 1) { to = y; break; }
	}
	if (to < 0) to = dir < 0 ? 0 : max_off();
	scroll_to(to, WF_GL16);
}
static void keep_tick(void);
/* Edit ends: Cancel puts back what the box held (RESTORE), or the text stays (sent, or a new chat) */
static void edit_end(int restore) {
	if (edit_from < 0) return;
	edit_from = -1;
	if (restore) box_set(edit_saved ? edit_saved : "");
	free(edit_saved), edit_saved = NULL;
	stack();
}
/* Long-press on a user question bubble opens Edit / Delete (agent_menu_screen); answers and empty space ignore holds. */
static int menu_msg;
static double menu_at;
static void hold_message(double x, double y) {
	if (turn_pid > 0 || edit_from >= 0) return;   /* (the conversation is changing, or a question is being edited) */
	for (int i = 0; i < nmsg; i++) {
		const Msg *m = &msgs[i];
		double top = view_top() + m->y - ag_off, left = DW - MARGIN - BAR_W - 4 - m->w;   /* (the bubble, as drawn) */
		if (m->kind != M_USER || m->live || m->line < 0) continue;
		if (y < top - 12 || y > top + m->h + 4 || x < left - 16 || x > left + m->w + 16) continue;
		menu_msg = i, menu_at = y;
		dragging = 0, agent_screen.tick_ms = 0;   /* (the lift goes to the menu) */
		keep_tick();
		push(&agent_menu_screen);
		return;
	}
}
static void keep_tick(void) {   /* (the editor resets tick_ms; a running turn needs it) */
	if (turn_pid > 0 && agent_screen.tick_ms == 0) agent_screen.tick_ms = 700;
}
/* Archive (or delete if DELETE != 0) the current chat and reset to a blank chat with no attached items. */
static void new_chat(int delete) {
	edit_end(0);
	if (delete) {
		char cp[640];
		snprintf(cp, sizeof(cp), "%s.ctx", stream);
		unlink(cp);
		if (unlink(ag_conv) == 0) logm("bookchat: the chat was deleted");
		ag_versions_delete(ag_conv), unlink(set_file), unlink(src_file), tps_forget(), llm_next_reset();
		link_delete();   /* (Recent chats would list it still) */
		ag_cur_forget();
	} else ag_archive_chat();
	unlink(ag_book_file), ag_load_book_choice();
	chat_over_reader = chat_over_app = 0;
	ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
	ag_load_transcript();
}
static void send_or_note(void) {
	int lst, lpct;
	char lwhy[200];
	int li = listen_pending(&lst, &lpct, lwhy, sizeof(lwhy));
	if (li >= 0) {   /* a recording's transcript not made yet: Send waits (it is begun again if it isn't running) */
		if (lst != TR_RUNNING) {
			int r = transcript_start(items[li].dir);
			if (r == TR_START_NOKEY) snprintf(ag_err_msg, sizeof(ag_err_msg), "Transcripts need ABVStudio's key.");
			else if (r == TR_START_BUSY) snprintf(ag_err_msg, sizeof(ag_err_msg), "Another recording is being transcribed: this one is next. Send once it's ready.");
			else snprintf(ag_err_msg, sizeof(ag_err_msg), "%sThe transcript is being made again: Send once it's ready.", lst == TR_FAILED ? "It failed before. " : "");
		} else snprintf(ag_err_msg, sizeof(ag_err_msg), "The transcript is still being made (%s %d%%): Send once it's ready.", lwhy, lpct);
		stack(), redraw(RD_FAST);
		return;
	}
	if (cur_start >= 0 && starters() && turn_pid <= 0) {   /* a question chosen: its words, what is typed after them */
		int n;
		const char *t = ed_text(&n), *q = starters()[cur_start].prompt;
		char *m = malloc(strlen(q) + (size_t)n + 4);
		if (!m) return;
		sprintf(m, "%s", q);
		if (!box_empty()) sprintf(m + strlen(m), "\n\n%.*s", n, t);
		logm("bookchat: the question \"%s\" %s", starters()[cur_start].label, online() ? "sent" : "queued offline");
		cur_start = -1;
		box_set(m);
		free(m);
		place_editor(), stack();
		if (online()) send_message();
		else queue_offline_message();
		return;
	}
	if (online()) send_message();
	else if (!box_empty()) queue_offline_message();
}
static int enter_sends(void) {   /* Enter on a physical keyboard (shift+Enter: a new line); not while an answer comes */
	if (turn_pid <= 0 && !box_empty()) send_or_note();
	return 1;
}
enum { HOT_O_MODEL = 70, HOT_O_THINK, HOT_O_SHORT, HOT_O_TOOLS, HOT_O_BOOK0, HOT_O_STUDIO = HOT_O_BOOK0 + 2, HOT_O_SET0, HOT_O_THINK0 = HOT_O_SET0 + OPT_NSETS,
       HOT_O_MODE0 = HOT_O_THINK0 + 6, HOT_O_MORE = HOT_O_MODE0 + 16 };   /* (sixteen styles at most; to 103) */
static void options_tap(int h);
/* Toggle a content starter question chip inside the input box; its prompt is prepended to any typed text on Send. */
static void starter_tap(int i) {
	const Starter *st = starters();
	int n = 0;
	while (st && st[n].label) n++;
	if (!st || st == SKILL_STARTERS || i < 0 || i >= n) return;
	cur_start = cur_start == i ? -1 : i, cur_skill = -1;
	place_editor(), stack();
	logm("bookchat: the question \"%s\" %s", st[i].label, cur_start >= 0 ? "chosen" : "put away");
	redraw(RD_FAST);
}
static void chat_event(const Ev *e) {
	int in_view = e->y0 >= view_top() && e->y0 < view_bottom();
	if (e->type == EV_DOWN) drag_moved = bar_drag = 0;   /* (a new gesture) */
	if (!(dragging && (e->type == EV_MOVE || e->type == EV_UP)) && ed_event(e)) { keep_tick(); return; }
	switch (e->type) {
	case EV_DOWN:
		if (!in_view) return;
		dragging = 1, drag_y0 = e->y, drag_off0 = ag_off, drag_frame = 0;
		agent_screen.tick_ms = 100;   /* catches the frame the finger stopped on */
		if (e->x >= DW - BAR_GRAB && content_h > view_h()) {   /* the scroll bar: jump there */
			bar_drag = drag_moved = 1;
			drag_set(bar_off(e->y));
		}
		return;
	case EV_MOVE:
		if (!dragging) return;
		if (bar_drag) { drag_set(bar_off(e->y)); return; }
		if (fabs(e->y - drag_y0) > 12 && nmsg) drag_moved = 1;   /* (empty chat doesn't scroll, so slight finger drift on an option still counts as a tap) */
		if (drag_moved) drag_set(drag_off0 - (e->y - drag_y0));
		return;
	case EV_UP:
		if (!dragging) return;
		dragging = bar_drag = 0;
		agent_screen.tick_ms = 0, keep_tick();
		if (drag_moved) drag_dirty = 0, refresh_transcript(WF_GL16);
		return;
	case EV_KEY: scroll_to(ag_off + (!strcmp(e->key, "pageup") ? -1 : 1) * view_h() * 0.85, WF_GL16); return;
	case EV_TYPE: {   /* a physical keyboard's Up / Down, the box not typing (Tab): a third of the view (≤ 4 a second, held) */
		static double last;
		if ((strcmp(e->key, "up") && strcmp(e->key, "down")) || now_ms() - last < 250) return;
		last = now_ms();
		scroll_to(ag_off + (e->key[0] == 'u' ? -1 : 1) * view_h() / 3, WF_GL16);
		return;
	}
	case EV_SWIPE:   /* (swipes jump between questions; no swipe closes the chat) */
		if (drag_moved || !in_view) return;   /* (already scrolled by the drag) */
		if (e->dir == 'r' || e->dir == 'l') jump_prompt(e->dir == 'r' ? -1 : 1);
		return;
	case EV_HOLD:
		if (!nmsg && turn_pid <= 0 && ((e->hot >= HOT_O_MODEL && e->hot <= HOT_O_MORE) || (e->hot >= HOT_STARTER0 && e->hot < HOT_STARTER0 + 16))) {
			Ev t = *e;   /* (a long press on an option is its tap: e-ink is slow to show the press, and a finger waits) */
			t.type = EV_TAP, drag_moved = 0;
			chat_event(&t);
			return;
		}
		if (in_view && !bar_drag) hold_message(e->x0, e->y0);
		return;
	case EV_TAP:
		if (e->hot == HOT_TTS) { tts_toggle(); return; }
		if (e->hot == HOT_TTS_MORE) { sp_anchor = -1, sp_changed = NULL; push(&agent_speed_screen); return; }
		if (e->hot == HOT_TALK) { talk(); return; }
		if (drag_moved && in_view) return;   /* (it scrolled, or took the scroll bar) */
		if (e->hot == HOT_UNSENT_SEND) { send_unsent(); return; }
		if (in_view && turn_pid <= 0 && edit_from < 0 && ver_tap(e->x, e->y)) return;
		if (in_view && audio_tap(e->x, e->y)) return;
		if (in_view && listen_tap(e->x, e->y)) return;
		if (e->hot == HOT_BACK) { pop(); return; }
		if (e->hot == HOT_SEND) {
			if (turn_pid > 0) stopped = 1, kill_tree(turn_pid, SIGTERM);
			else send_or_note();
			return;
		}
		if (e->hot == HOT_BOOK && add_bar()) { ag_pick_for = NULL, push(&agent_picker_screen); return; }
		if (e->hot >= HOT_ITEM_X0 && e->hot < HOT_ITEM_X0 + AG_MAX_ITEMS && !chat_begun() && turn_pid <= 0) {
			item_remove(e->hot - HOT_ITEM_X0);
			stack();
			redraw(RD_FULL);   /* (the bars and the view below them move) */
			return;
		}
		if (!nmsg && ed_osk() && in_view) { logm("bookchat: the keyboard put away (a tap on the blurred options)"); ed_set_kb(0); return; }   /* (clear again; what was typed stays) */
		if (e->hot >= HOT_O_MODEL && e->hot <= HOT_O_MORE && !nmsg && turn_pid <= 0) { options_tap(e->hot); return; }
		if (e->hot >= HOT_STARTER0 && e->hot < HOT_STARTER0 + 16 && !nmsg && turn_pid <= 0 && starters()) {
			starter_tap(e->hot - HOT_STARTER0);
			return;
		}
		if (e->hot >= HOT_READ0 && e->hot < HOT_READ0 + nitem) {   /* to the Reader: back to it if this chat came from it (or to
			the app it came from), else the item opened over us */
			if (chat_over_reader || chat_over_app) pop();
			else if (items[e->hot - HOT_READ0].kind == IT_AUDIO) { if (agent_listen_at) agent_listen_at(items[e->hot - HOT_READ0].dir, -1); }
			else if (items[e->hot - HOT_READ0].kind != IT_ARTICLE) reader_from_chat = 1, reader_open_dir(items[e->hot - HOT_READ0].dir);
			return;
		}
		if (on_arrow(e->x, e->y)) {   /* pin to the end: it follows the answer from now on */
			ag_pin = -1, ag_follow = 1;
			stack();
			refresh_transcript(WF_GL16);
			return;
		}
		if (e->hot == HOT_HISTORY && turn_pid <= 0) { push(&agent_history_screen); return; }
		if (e->hot == HOT_EDIT_CANCEL && edit_from >= 0) { edit_end(1); redraw(RD_FAST); return; }
		if (e->hot == HOT_SKILL_X && chip_on()) { cur_skill = cur_start = -1, place_editor(), stack(); redraw(RD_FAST); return; }
		if (e->hot == HOT_DELETE && turn_pid <= 0 && !ag_chat_empty()) { push(&agent_delete_card); return; }
		if (in_view && ed_kb_on()) ed_set_kb(0);   /* tapping the transcript puts the keyboard away */
		return;
	}
}
static void chat_flush(void) {
	ed_flush();
	drag_frame_check();
}
static void note_start(void);
static char listen_shown[240];   /* a recording's transcript as last drawn (its state and %): drawn again when it moves */
static void listen_tick(void) {
	int st = TR_DONE, pct = 0;
	char why[200] = "", now[240];
	int li = listen_pending(&st, &pct, why, sizeof(why));
	snprintf(now, sizeof(now), "%d %d %d %s", li, st, pct / 5, why);   /* (every 5%) */
	if (li >= 0 && st == TR_RUNNING) keep_awake();
	if (strcmp(now, listen_shown)) {
		snprintf(listen_shown, sizeof(listen_shown), "%s", now);
		if (li < 0 && strstr(ag_err_msg, "transcript")) ag_err_msg[0] = 0;   /* (made: the note goes) */
		if (top() == &agent_screen) stack(), redraw(RD_FAST);
	}
	if (li < 0 && turn_pid <= 0 && agent_screen.tick_ms == 2000) agent_screen.tick_ms = 0;
}
static void chat_tick(void) {
	listen_tick();
	if (ag_notes_due && turn_pid <= 0 && top() == &agent_screen) { ag_notes_due = 0; note_start(); }
	drag_frame_check();
	ed_tick();
	keep_tick();
	tts_feed();
	if (turn_pid <= 0 || dragging) return;
	keep_awake();   /* (powerd would put the Kindle to sleep, and Wi-Fi with it) */
	char th[640], old[300];
	snprintf(th, sizeof(th), "%s.think", stream);
	long s = ag_fsize(stream), t = ag_fsize(th) > 0;
	snprintf(old, sizeof(old), "%s", shown_status);
	read_status();
	char ctx[48];
	ctx_label(ctx, sizeof(ctx));
	if (!speak_available() && strcmp(ctx, shown_ctx))   /* (each request of a long answer) */
		draw_ctx(), update(drect(ctx_x(), 0, ctx_w(), HEADER_H - 4), WF_GL16, 0);
	char tps[16];   /* (tokens a second: drawn again no sooner than 3 s after the last time) */
	tps_read(tps, sizeof(tps));
	if (strcmp(tps, shown_tps) && now_ms() - tps_drawn >= 3000 && !ed_osk())
		draw_footer(), update(drect(0, DH - FOOT_H - 4, DW, FOOT_H + 4), WF_GL16, 0);
	if (s == shown_size && t == shown_think && !strcmp(old, shown_status)) return;
	shown_size = s, shown_think = t;
	update_live();
	/* refresh only when something on screen changes: the answer in view, or the arrow appearing */
	const Msg *lm = nmsg ? &msgs[nmsg - 1] : NULL;
	int in_view = lm && view_top() + lm->y - ag_off < view_bottom();
	if (ag_follow || in_view || more_below() != arrow_shown) refresh_transcript(WF_GL16);
}
static void chat_enter(void) {
	chat_open = 1;
	ag_paths();
	ag_load_book_choice();
	if (!draft_read) {   /* (a message not sent when the program last closed) */
		char p[640];
		snprintf(p, sizeof(p), "%s/chats/draft.txt", cs_home);
		draft_read = 1;
		if (!draft) draft = ag_slurp(p, ED_CAP - 1);
		if (draft && !*draft) free(draft), draft = NULL;
	}
	if (turn_pid <= 0) ag_err_msg[0] = 0, wifi_note = 0;
	EdOpts o = {.screen = &agent_screen, .x = box_x() + BOX_PX, .w = box_w() - 2 * BOX_PX, .pt = E_PT,
		    .fx = box_x() + 8, .fw = box_w() - 16, .changed = box_changed, .kb_changed = kb_changed, .enter = enter_sends};
	ed_open(&o, draft, draft ? (int)strlen(draft) : 0, 0);
	cur_skill = cur_start = -1;
	absorb_skill(1);   /* (a draft "/NAME …": the chip) */
	int n = ed_lines();
	box_lines = n < 1 ? 1 : n > MAX_LINES ? MAX_LINES : n;
	was_empty = box_empty();
	place_editor();
	ag_follow = 1, ag_pin = -1, ag_off = 0, dragging = 0;
	read_status();
	ag_load_transcript();
	keep_tick();
	free(ask_waiting), ask_waiting = NULL;
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_KB") && !ed_kb_on()) ed_set_kb(1);
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_TYPE")) ed_type(getenv("CYBERSLATE_TYPE")), box_changed();
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_VER")) {   /* "LINE:DIR": that question's ‹ (-1) or › (1) */
		int ln = 0, dir = 0;
		sscanf(getenv("CYBERSLATE_VER"), "%d:%d", &ln, &dir);
		for (int i = 0; i < nmsg; i++)
			if (msgs[i].line == ln && msgs[i].kind == M_USER) { ver_go(i, dir); break; }
	}
}
/* Talk: a started chat is archived (with its .voice, .book, and .set) and resumed as a call (agent_voice_resume ->
 * agent_call_resume); an empty chat starts a new call with its items (agent_voice_new). This screen stays underneath
 * so ending the call returns here via agent_back_from_call(). */
static void talk(void) {
	if (!talk_shown() || turn_pid > 0 || !headset_calls()) return;
	edit_end(0);
	if (ag_chat_empty()) {
		const char *d[AG_MAX_ITEMS], *t[AG_MAX_ITEMS];
		for (int i = 0; i < nitem; i++) d[i] = items[i].dir, t[i] = items[i].title;
		logm("bookchat: talked in (a new chat, about %d)", nitem);
		agent_voice_new(d, t, nitem);
		return;
	}
	ag_conv_voice = 1;
	last_filed[0] = 0;
	ag_archive_chat();
	if (!last_filed[0]) return;
	unlink(ag_book_file);
	ag_load_book_choice();
	char name[80];
	const char *b = strrchr(last_filed, '/');
	snprintf(name, sizeof(name), "%s", b ? b + 1 : last_filed);
	logm("bookchat: talked in (%s)", name);
	agent_voice_resume(name);
}
static void box_owed(void) {   /* a message given back while the chat was covered: in the box, if nothing was typed since */
	if (owed_back && box_empty()) box_set(owed_back);
	free(owed_back), owed_back = NULL;
}
static void chat_resume(void) {   /* back from the book list (or from USB mode) */
	box_owed();
	ag_load_book_choice();
	ag_load_transcript();
}
static void chat_leave(void) {
	free(ask_waiting), ask_waiting = NULL;   /* (left before the connection came: not sent) */
	chat_over_reader = chat_over_app = 0;
	edit_end(0);   /* (what was typed stays, as the draft) */
	chat_open = 0;
	char *bf = box_full();
	if (owed_back && (!bf || !*bf)) free(bf), bf = owed_back, owed_back = NULL;   /* (given back under another screen, never seen: the draft) */
	free(owed_back), owed_back = NULL;
	set_draft(bf);
	cur_skill = cur_start = -1;
	ed_close();
	msgs_free();
	agent_screen.tick_ms = 0;
	chat_play_stop();
	speak_close();   /* (the voice stops with the chat) */
	tts_on = 0;      /* (reset TTS toggle on leave so the next chat opens quiet) */
}
Screen agent_screen = {
	.name = "bookchat", .enter = chat_enter, .draw = chat_draw, .event = chat_event, .tick = chat_tick,
	.leave = chat_leave, .resume = chat_resume, .flush = chat_flush, .moves = 1,
};
/* connectivity changed (via agent_online): update banner, queued-message Send buttons, and offline voice screen */
void agent_online_changed(void) {
	if (top() == &agent_call_screen) { ag_call_online_changed(); return; }
	if (top() != &agent_screen || turn_pid > 0) return;
	if (ask_waiting && online()) {   /* (a Summarize that came while offline) */
		char *q = ask_waiting;
		ask_waiting = NULL, ag_err_msg[0] = 0;
		send_aside(q);
		free(q);
		return;
	}
	if (wifi_note && online()) wifi_note = 0, ag_err_msg[0] = 0;
	stack();
	redraw(RD_FAST);
}
void agent_headset_changed(void) {
	if (top() != &agent_screen || !talk_shown()) return;
	redraw(RD_FAST);
}
/* ---- question long-press menu: Edit · Delete -----------------------------------------------------------------------
 * Edit loads the question into the input box with an "Editing" bar; Send branches a new version while keeping the
 * original (navigable via ‹ ›). Delete removes the question and its answer (after confirmation) so turns stay paired. */
#define MENU_H 204.0
enum { HOT_M_EDIT = 1, HOT_M_DELETE };
static double menu_y;
static int menu_armed;
static Rect menu_area(void) { return drect(MARGIN - 6, menu_y, DW - 2 * MARGIN + 12, MENU_H); }
static void menu_enter(void) {
	menu_armed = 0;
	menu_y = menu_at + 40;   /* below the finger, or above it near the bottom */
	if (menu_y + MENU_H > DH - 8) menu_y = menu_at - 40 - MENU_H;
	if (menu_y < HEADER_H + 8) menu_y = HEADER_H + 8;
}
static void menu_draw(void) {
	if (menu_msg >= nmsg) return;
	int nb = 2;
	double x = MARGIN - 6, w = DW - 2 * MARGIN + 12, y = menu_y, gap = 14, bw = (w - 48 - gap * (nb - 1)) / nb;
	double bx = x + 24, by = y + MENU_H - 22 - 76;   /* (under two lines of text) */
	round_rect(x, y, w, MENU_H, 22, WHITE);
	round_frame(x, y, w, MENU_H, 22, 3, BLACK);
	const char *say = menu_armed ? "Delete this question and its answer?"
				     : "Edit: change it and ask again. The chat as it was stays: ‹ › under the question.";
	text_wrap(SANS, 9, x + 24, y + 16, w - 48, 2, 0, LEFT, DARK, say);
	button(HOT_M_EDIT, bx, by, bw, 76, "Edit", 0), bx += bw + gap;
	button(HOT_M_DELETE, bx, by, bw, 76, "Delete", menu_armed);
}
static void menu_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (menu_msg >= nmsg || e->hot < 0 || msgs[menu_msg].kind != M_USER) { pop(); return; }   /* (a tap outside closes it) */
	const Msg *m = &msgs[menu_msg];
	int from, to;
	exchange_of(m->line, &from, &to);
	char *text = strdup(m->text ? m->text : "");   /* (pop reloads the transcript) */
	if (e->hot == HOT_M_DELETE) {
		if (!menu_armed) { menu_armed = 1, free(text); redraw(RD_FAST); return; }
		if (conv_keep(from, to)) logm("bookchat: deleted lines %d–%d", from, to - 1), chat_emptied(1);
		free(text);
		pop();
		return;
	}
	if (e->hot == HOT_M_EDIT) {
		free(edit_saved);
		edit_saved = box_full(), edit_from = from;
		pop();
		box_set(text);
		ed_set_kb(1);
		stack();
	}
	free(text);
}
Screen agent_menu_screen = {
	.name = "bookchat_menu", .enter = menu_enter, .draw = menu_draw, .event = menu_event, .overlay = 1, .area = menu_area,
	.blur = 1,   /* (a choice card: blurred behind, the standard) */
};

/* ---- calendar & to-do approval cards (add_todo, add_event, change_todo: agenttools.c) ------------------------------
 * Calendar and to-do mutations always require approval: after a turn finishes, each proposed action is shown as a card
 * (sticky note or invitation) with approve/decline buttons. Approving hands it to Calendar (to-dos sync immediately;
 * events open the Calendar form to save); declining or tapping outside leaves everything unchanged. */
enum { HOT_N_YES = 1, HOT_N_NO };
#define NT_H 400.0
static AgentNote nt;
static int nt_i;
static int note_load(int want) {   /* the WANT-th such call since the user's last message: 1 = there is one (nt) */
	char *all = ag_slurp(ag_conv, 8 << 20);
	static jtok t[512];
	int found = 0, seen = 0;
	char *from = all;
	for (char *l = all; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, "{\"role\":\"user\"", 14)) from = l;
	for (char *l = from, *nx; l && *l && !found; l = nx) {
		nx = strchr(l, '\n');
		size_t n = nx ? (size_t)(nx - l) : strlen(l);
		if (nx) nx++;
		int nt_ = json_parse(l, n, t, 512), calls = nt_ > 0 && t[0].type == J_OBJ ? json_get(l, t, 0, "tool_calls") : -1;
		for (int i = 0; calls >= 0 && t[calls].type == J_ARR && i < t[calls].size && !found; i++) {
			int cl = json_at(t, calls, i), fn = cl >= 0 ? json_get(l, t, cl, "function") : -1;
			int nm = fn >= 0 ? json_get(l, t, fn, "name") : -1, ar = fn >= 0 ? json_get(l, t, fn, "arguments") : -1;
			char name[32] = "";
			if (nm < 0 || ar < 0) continue;
			json_str(l, t, nm, name, sizeof(name));
			if (strcmp(name, "add_todo") && strcmp(name, "add_event") && strcmp(name, "change_todo")) continue;
			char *args = json_strdup(l, t, ar);
			free(nt.inbox), nt.inbox = NULL;
			if (args && agent_note(name, args, &nt) && seen++ == want) found = 1;
			free(args);
		}
	}
	free(all);
	return found;
}
static void note_start(void) {
	nt_i = 0;
	if (note_load(0)) push(&agent_note_screen);
}
static double nt_y(void) { return DH - NT_H - 150; }
static Rect note_area(void) { return drect(MARGIN - 10, nt_y(), DW - 2 * MARGIN + 20, NT_H); }
static void note_draw(void) {
	double x = MARGIN - 10, y = nt_y(), w = DW - 2 * MARGIN + 20, bw = (w - 48 - 20) / 2, by = y + NT_H - 76 - 24;
	round_rect(x, y, w, NT_H, 22, WHITE);
	round_frame(x, y, w, NT_H, 22, 3, BLACK);
	text_box(SEMI, 11, x + 28, y + 14, w - 56, 48, LEFT, BLACK, nt.head);
	agent_call_note_card(nt.card, y + 76, DW - 2 * MARGIN);
	button(HOT_N_NO, x + 24, by, bw, 76, nt.no, 0);
	button(HOT_N_YES, x + 24 + bw + 20, by, bw, 76, nt.yes, 1);
}
static void note_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int yes = e->hot == HOT_N_YES;
	AgentNote did = nt;
	nt.inbox = NULL;
	logm("bookchat: %s: %s", yes ? did.yes : "not done", did.what);
	int more = !(yes && did.form) && note_load(++nt_i);   /* (an event's form opens over the chat: what else was written isn't asked) */
	if (!more) pop();
	if (yes) agent_note_do(&did);
	else free(did.inbox);
	if (more) redraw(RD_FAST);
}
Screen agent_note_screen = {
	.name = "bookchat_note", .draw = note_draw, .event = note_event, .overlay = 1, .area = note_area, .blur = 1,
};

/* ---- read-aloud popover under the header's ▾ -----------------------------------------------------------------------
 * Speed pill (− 1.2× +, applied from the next sentence) above the Voice row (which opens voice_pick). Tapping outside
 * closes the popover. */
#define SP_W 330.0
#define SP_H 236.0
#define SP_PILL_W 230.0
#define SP_VOICE_Y 150.0
enum { HOT_SP_SLOWER = 1, HOT_SP_FASTER, HOT_SP_VOICE };
static double sp_ax(void) { return (sp_anchor >= 0 ? sp_anchor : tts_x()) + TTS_S + TTS_CARET / 2; }
static double sp_x(void) {
	double x = sp_ax() - SP_W / 2;
	return x < MARGIN - 10 ? MARGIN - 10 : x + SP_W > DW - MARGIN + 10 ? DW - MARGIN + 10 - SP_W : x;
}
static Rect sp_area(void) { return drect(sp_x(), HEADER_H - 6, SP_W, SP_H + 6); }
static void sp_draw(void) {
	double x = sp_x(), y = HEADER_H + 4, cx = sp_ax() - 2;
	round_rect(x, y, SP_W, SP_H - 4, 22, WHITE);
	round_frame(x, y, SP_W, SP_H - 4, 22, 3, BLACK);
	double tip[] = {cx - 14, y + 2, cx + 14, y + 2, cx, y - 10};   /* (pointing at the ▾) */
	polygon(tip, 3, BLACK);
	text_box(SEMI, 9, x + 24, y + 10, SP_W - 48, 40, LEFT, DARK, "Reading speed");
	double px = x + (SP_W - SP_PILL_W) / 2, ry = y + 50 + 34, hh = 64, seg = 56;
	int r = tts_rate < 0 ? 2 : tts_rate, lo = r > 0, hi = r + 1 < TTS_NRATES;
	round_frame(px, ry - hh / 2, SP_PILL_W, hh, hh / 2, 2.5, BLACK);
	line(px + seg, ry - 18, px + seg, ry + 18, 1.5, LIGHT);
	hline(px + 18, px + 40, ry, 4, lo ? BLACK : LIGHT);
	double fx = px + SP_PILL_W;
	line(fx - seg, ry - 18, fx - seg, ry + 18, 1.5, LIGHT);
	hline(fx - 40, fx - 18, ry, 4, hi ? BLACK : LIGHT);
	line(fx - 29, ry - 11, fx - 29, ry + 11, 4, hi ? BLACK : LIGHT);
	char t[16];
	snprintf(t, sizeof(t), "%g\xc3\x97", TTS_RATES[r]);
	text_box(SEMI, 10.5, px + seg, ry - 25, SP_PILL_W - 2 * seg, 50, CENTRE, BLACK, t);
	hot(HOT_SP_SLOWER, px - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0);
	hot(HOT_SP_FASTER, fx - seg - 10, ry - hh / 2 - 10, seg + 20, hh + 20, 0);
	double vy = y + SP_VOICE_Y;   /* the voice: its name, › to the picker */
	hline(x + 20, x + SP_W - 20, vy - 8, 1.5, LIGHT);
	char nm[64];
	snprintf(nm, sizeof(nm), "%s", voice_label(tts_voice));
	fit_text(nm, sizeof(nm), SEMI, 10.5, SP_W - 150);
	text_box(SEMI, 9, x + 24, vy, 100, 64, LEFT, DARK, "Voice");
	text_box(SEMI, 10.5, x + 110, vy, SP_W - 110 - 50, 64, RIGHT, BLACK, nm);
	text_box(SEMI, 12, x + SP_W - 46, vy, 22, 64, RIGHT, BLACK, "\xe2\x80\xba");
	hot(HOT_SP_VOICE, x + 8, vy - 4, SP_W - 16, 72, 16);
}
static void sp_enter(void) {
	tts_rate_load();
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_BOT_VOICE")) {   /* (previews: the picker over the card) */
		reader_tts_cmd = reader_tts_cmd ? reader_tts_cmd : "true";
		voice_pick("Read-aloud voice", tts_voice, tts_voice_chosen);
	}
}
static void sp_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_SP_VOICE) {
		if (call_busy()) voice_pick_studio("Voice", strncmp(tts_voice, "kindle:", 7) ? tts_voice : "bm_george", tts_voice_chosen);
		else voice_pick("Read-aloud voice", tts_voice, tts_voice_chosen);
		return;
	}
	if (e->hot != HOT_SP_SLOWER && e->hot != HOT_SP_FASTER) { pop(); return; }
	tts_rate_set(tts_rate + (e->hot == HOT_SP_FASTER ? 1 : -1));
	if (sp_changed) sp_changed();
	redraw(RD_FAST);
}
void agent_voice_card(double anchor_x, void (*changed)(void)) {   /* (agent.h) a call's ▾ */
	sp_anchor = anchor_x, sp_changed = changed;
	tts_rate_load();
	push(&agent_speed_screen);
}
Screen agent_speed_screen = {
	.name = "bookchat_speed", .enter = sp_enter, .draw = sp_draw, .event = sp_event, .overlay = 1, .area = sp_area,
};

static char cur_model[200], def_model[200];

/* Model list populated by `rossini agent-models` (cached in cache/models.txt for instant display), always including
 * def_model. Picking a model here applies to the next chat only; every new chat starts on the Studio default. */
#define MD_ROW_H 84.0
#define MD_LIST_Y (HEADER_H + 60)
#define MD_PAGER_Y (DH - 74)
#define MD_PER ((int)((MD_PAGER_Y - MD_LIST_Y) / MD_ROW_H))
#define MD_MAX 64
enum { HOT_MD_ROW0 = 100 };
static char md_ids[MD_MAX][200], md_names[MD_MAX][160], md_msg[200];   /* (names: the list's, "" if it gives none) */
static int md_n, md_page, md_busy;
/* when opened from Apps › hold Agent › Default model (or Settings › Providers): lists Studio models only and persists
 * the chosen model via studio_set_default() for all new chats, calls, and app requests */
static int md_default;
static long md_gen;
static void md_add(const char *id, const char *name) {
	if (!*id || md_n >= MD_MAX || (md_default && llm_is_claude(id))) return;
	for (int i = 0; i < md_n; i++)
		if (!strcmp(md_ids[i], id)) {
			if (*name) snprintf(md_names[i], sizeof(md_names[0]), "%s", name);
			return;
		}
	snprintf(md_ids[md_n], sizeof(md_ids[0]), "%s", id);
	snprintf(md_names[md_n++], sizeof(md_names[0]), "%s", name);
}
static const char *md_label(int i) { return md_names[i][0] ? md_names[i] : md_ids[i]; }
/* `rossini agent-models`' lines: ID \t NAME \t CONTEXT \t EFFORTS \t DEFAULT (older caches: ID alone); def_model first */
static void md_load(const char *text) {
	md_n = 0;
	md_add(def_model, "");
	for (const char *p = text; p && *p;) {
		size_t l = strcspn(p, "\n"), il = strcspn(p, "\t\n");
		char id[200], name[160] = "";
		snprintf(id, sizeof(id), "%.*s", (int)(il < sizeof(id) - 1 ? il : sizeof(id) - 1), p);
		if (p[il] == '\t') {
			const char *n = p + il + 1;
			size_t nl = strcspn(n, "\t\n");
			snprintf(name, sizeof(name), "%.*s", (int)(nl < sizeof(name) - 1 ? nl : sizeof(name) - 1), n);
		}
		md_add(id, name);
		p += l + (p[l] == '\n');
	}
	if (!md_default) md_add(cur_model, "");
}
/* a model picked: the next chat's alone (llm.c's llm_next_model: every new chat starts on the Studio's default) */
static void pick_model(const char *id) {
	llm_next_model(strcmp(id, def_model) ? id : "");
	logm("bookchat: the next chat's model is %s", id);
	snprintf(cur_model, sizeof(cur_model), "%s", id);
}
/* a list just came from the server, and the model picked for the next chat isn't in it: dropped or renamed there, and
 * every answer would fail. Back to the default (llm.env's MODEL, or the server's own "default"), said once */
static void chosen_checked(const char *list) {
	char cur[200], say[200];
	snprintf(cur, sizeof(cur), "%s", llm_next_model_id());
	size_t n = strlen(cur);
	if (!n) return;
	for (const char *l = list; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, cur, n) && (l[n] == '\t' || l[n] == '\n' || !l[n])) return;
	llm_next_model("");
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	logm("bookchat: the model %s isn't on the server any more: the default (%s) for the next chat", cur, def_model);
	snprintf(say, sizeof(say), "%.60s is gone from the server: the default answers now", cur);
	toast(say);
}
/* … and the same for the Studio's default chosen in the settings: gone from the list, the server's own again */
static void default_checked(const char *list) {
	char cur[200];
	studio_chosen_default(cur, sizeof(cur));
	size_t n = strlen(cur);
	if (!n) return;
	for (const char *l = list; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, cur, n) && (l[n] == '\t' || l[n] == '\n' || !l[n])) return;
	studio_set_default("");
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	logm("bookchat: the default model %s isn't on the server any more: the server's own default", cur);
}
static void md_listed(int st, const char *out, void *ctx) {
	if ((long)(intptr_t)ctx != md_gen) return;
	md_busy = 0;
	if (st == 0 && out && *out) {
		char p[640];
		snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
		write_file(p, out);
		chosen_checked(out);
		default_checked(out);
		md_load(out), md_msg[0] = 0;
	} else if (st == 2) snprintf(md_msg, sizeof(md_msg), "Couldn't reach the server: its models as last listed.");   /* (the
		list kept as it is: llm.c's exit 2) */
	else snprintf(md_msg, sizeof(md_msg), "%.*s", (int)strcspn(out && *out ? out : "Couldn't get the list", "\n"),
			out && *out ? out : "Couldn't get the list");
	if (top() == &agent_models_screen || top() == &agent_more_screen) redraw(RD_FAST);
}
static void models_fetch(void) {   /* the cached list at once, the endpoint's in the background */
	md_msg[0] = 0;
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	char p[640], *cached;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	md_load(cached = ag_slurp(p, 64 << 10));
	free(cached);
	md_gen++, md_busy = 0;
	if (!configured()) snprintf(md_msg, sizeof(md_msg), "No endpoint set up (llm.env, over SSH).");
	else if (!online()) snprintf(md_msg, sizeof(md_msg), "%s", wifi_off_say("No Wi-Fi: the list may be out of date."));
	else {
		char exe[700], cmd[800];
		sh_quote(exe, sizeof(exe), self_exe);
		snprintf(cmd, sizeof(cmd), "%s agent-models", exe);
		md_busy = 1;
		spawn(cmd, md_listed, (void *)(intptr_t)md_gen);
	}
}
/* (agent.h) Refresh cache/models.txt on demand when an app that needs models opens (Agent, Storytime), throttled to
 * at most once every 10 minutes instead of polling on a timer. Keeps model names, context sizes, and thinking efforts
 * current as the server's model list changes. */
void agent_models_refresh(void) {
	char p[640], exe[700], cmd[800];
	struct stat st;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (md_busy || !configured() || !online()) return;
	if (!stat(p, &st) && time(NULL) - st.st_mtime < 600) return;
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	sh_quote(exe, sizeof(exe), self_exe);
	snprintf(cmd, sizeof(cmd), "%s agent-models", exe);
	md_busy = 1;
	spawn(cmd, md_listed, (void *)(intptr_t)md_gen);
	logm("bookchat: the models list asked for again");
}
static void models_enter(void) {
	md_page = 0;
	if (!md_busy) { models_fetch(); return; }
	char p[640], *cached;   /* (from the settings page: its fetch may still be on its way; the cached list as this screen lists it) */
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	md_load(cached = ag_slurp(p, 64 << 10));
	free(cached);
}
static void models_draw(void) {
	clear_screen(WHITE);
	header(md_default ? "Default model" : "Model", NULL, 0);
	text_box(SANS, 9.5, MARGIN, HEADER_H + 6, DW - 2 * MARGIN, 48, LEFT, DARK,
		 md_busy ? "Asking the server for its models…" : md_msg[0] ? md_msg
		 : md_default ? "Your Studio's models: every new chat, call and app starts on this one."
			      : "For the next chat only: every chat starts on the Studio's default.");
	int first = md_page * MD_PER;
	for (int k = 0; k < MD_PER && first + k < md_n; k++) {
		const char *id = md_ids[first + k];
		double y = MD_LIST_Y + k * MD_ROW_H, cy = y + (MD_ROW_H - 6) / 2;
		int sel = !strcmp(id, md_default ? def_model : cur_model);
		ring(MARGIN + 22, cy, 16, 3, BLACK);
		if (sel) disc(MARGIN + 22, cy, 9, BLACK);
		double tx = MARGIN + 56, tw = DW - MARGIN - tx;
		if (!md_default && !strcmp(id, def_model)) {
			text_box(SANS, 9, tx, y, tw, MD_ROW_H - 6, RIGHT, GRAY, "default");
			tw -= text_w(SANS, 9, "default") + 16;
		}
		text_box(sel ? SEMI : SANS, 11, tx, y, tw, MD_ROW_H - 6, LEFT, BLACK, md_label(first + k));
		hline(MARGIN, DW - MARGIN, y + MD_ROW_H - 3, 1, LIGHT);
		hot(HOT_MD_ROW0 + k, MARGIN - 10, y, DW - 2 * MARGIN + 20, MD_ROW_H - 6, 12);
	}
	int np = md_n ? (md_n + MD_PER - 1) / MD_PER : 1;
	if (np > 1) pager(MD_PAGER_Y, md_page, np);
}
static void models_event(const Ev *e) {
	int np = md_n ? (md_n + MD_PER - 1) / MD_PER : 1;
	if (pager_event(e, &md_page, np, PG_WRAP | PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	int i = md_page * MD_PER + e->hot - HOT_MD_ROW0;
	if (e->hot < HOT_MD_ROW0 || i >= md_n) return;
	if (md_default) {   /* (the default of every new chat from now on; the next chat's own pick let go) */
		studio_set_default(md_ids[i]);
		llm_next_model("");
		llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
		logm("bookchat: the Studio's default model is %s", md_ids[i]);
	} else pick_model(md_ids[i]);
	md_gen++, md_busy = 0;   /* (a late list is dropped) */
	pop();
}
static void choose_model(int i) { pick_model(md_ids[i]); }
void agent_default_model_open(void) { md_default = 1, push(&agent_models_screen); }   /* (agent.h; also used by Settings › Providers) */
Screen agent_models_screen = {
	.name = "bookchat_models", .enter = models_enter, .draw = models_draw, .event = models_event,
};

/* ---- Chat settings screen (agent_more_screen) ----------------------------------------------------------------------
 * Edits the global defaults in config/ for new chats:
 *   Thinking       model-supported efforts (default High)    config/thinking
 *   Terse replies  checkbox (concise + max_tokens 6000)      config/short_replies
 *   Books          Search the book · Whole book (default)    config/bookmode
 *   Model          endpoint models (omitted when opened from Apps, where Default model handles it)
 *   Delete chat    confirmation dialog (only when a started chat is active, not from Apps) */
enum { HOT_S_THINK0 = 10, HOT_S_SHORT = 20, HOT_S_BOOK0 = 30, HOT_S_MODEL0 = 40, HOT_S_ALL = 60, HOT_S_DELETE = 61 };
#define S_SEG_H 66.0
#define S_ROW_H 64.0
#define S_MODELS 3      /* model rows on the page (the last becomes "All models ›" when there are more) */
static char s_think[16], s_short[8], s_book[16];
static long s_tokens = -1;   /* this chat's book, whole, in tokens (-1: no book, or a paper) */
/* Thinking effort options from llm_model_meta() (e.g. none/low/medium/high, or none/high shown as Off · On); defaults
 * to Off · Low · Medium · High if unspecified, or empty if the model doesn't think. Stored as reasoning_effort in
 * config/thinking; unsupported levels map to the nearest supported effort. */
static char t_val[7][16];
static int t_n;
static void think_opts(void) {
	LlmModel m;
	llm_model_meta(cur_model, &m);
	t_n = 0;
	const char *list = m.thinks == 1 ? m.efforts : m.thinks == 0 ? "" : "none,low,medium,high";
	for (const char *p = list; *p && t_n < 7;) {
		size_t l = strcspn(p, ",");
		snprintf(t_val[t_n], sizeof(t_val[0]), "%.*s", (int)l, p);
		if (llm_effort_rank(t_val[t_n]) >= 0) t_n++;
		p += l + (p[l] == ',');
	}
}
static const char *think_label(int i) {
	static const char *L[] = {"Off", "Minimal", "Low", "Medium", "High", "XHigh", "Max"};
	int r = llm_effort_rank(t_val[i]);
	if (r < 0 || r >= 7) return t_val[i];
	return r == 4 && t_n == 2 ? "On" : L[r];
}
static int think_sel(void) {   /* the chosen effort among the choices, or its nearest (as llm.c sends it) */
	LlmModel m;
	llm_model_meta(cur_model, &m);
	const char *e = llm_effort_for(&m, s_think[0] ? s_think : "none");
	for (int i = 0; i < t_n; i++)
		if (!strcmp(t_val[i], e)) return i;
	return 0;
}
static const char *BOOK_V[] = {"search", "whole"}, *BOOK_L[] = {"Search the book", "Whole book"};
static int s_index(const char *v, const char **vals, int n, int def) {
	for (int i = 0; i < n; i++)
		if (!strcmp(v, vals[i])) return i;
	return def;
}
static void more_enter(void) {
	llm_chat_set("");   /* (the page is config/'s: the defaults every new chat starts with) */
	llm_default_setting("thinking", s_think, sizeof(s_think));
	llm_default_setting("short_replies", s_short, sizeof(s_short));
	llm_default_setting("bookmode", s_book, sizeof(s_book));
	s_tokens = book_tokens();
	md_page = 0, md_default = 0;
	if (!md_busy) models_fetch();
}
/* a row of N choices, the chosen one black; hot HOT0 + i */
void ag_segmented(double x, double y, double w, double h, const char **labels, int n, int sel, int hot0) {
	double sw = w / n;
	round_rect(x, y, w, h, 14, WHITE);
	for (int i = 0; i < n; i++) {
		double sx = x + i * sw;
		if (i == sel) round_rect(sx + 5, y + 5, sw - 10, h - 10, 10, BLACK);
		else if (i > 0 && i - 1 != sel) fill_rect(sx - 0.75, y + 16, 1.5, h - 32, LIGHT);
		text_box(i == sel ? SEMI : SANS, 10, sx + 6, y, sw - 12, h, CENTRE, i == sel ? WHITE : BLACK, labels[i]);
		hot(hot0 + i, sx, y, sw, h, 12);
	}
	round_frame(x, y, w, h, 14, 2.5, BLACK);
}
static double s_label(double y, const char *name) {
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, name);
	return y + 38;
}
static double s_caption(double y, const char *t) {   /* (wrapped: as many lines as it takes) */
	return text_wrap(SANS, 9, MARGIN + 4, y + 8, DW - 2 * MARGIN - 8, 0, 34, LEFT, DARK, t) + 16;
}
static void more_draw(void) {
	clear_screen(WHITE);
	header("Chat settings", NULL, 0);
	double y = HEADER_H + 12, w = DW - 2 * MARGIN;
	int sh = !strcmp(s_short, "on"), bk = s_index(s_book, BOOK_V, 2, 0);
	think_opts();
	y = s_label(y, "THINKING");
	if (t_n) {
		static const char *C[] = {"Answers right away, without reasoning first.", "Reasons very little before it answers.",
					  "Reasons a little before it answers.", "Reasons before it answers: slower.",
					  "Reasons at length: slower, for hard questions.",
					  "Reasons at great length: very slow, for the hardest questions.",
					  "Reasons the most: the slowest of all."};
		const char *lab[7];
		for (int i = 0; i < t_n; i++) lab[i] = think_label(i);
		int th = think_sel(), r = llm_effort_rank(t_val[th]);
		ag_segmented(MARGIN, y, w, S_SEG_H, lab, t_n, th, HOT_S_THINK0);
		y = s_caption(y + S_SEG_H, r == 4 && t_n == 2 ? "Reasons before it answers: slower." : (r >= 0 && r < 7 ? C[r] : ""));
	} else y = s_caption(y - 8, "This model answers without reasoning first.");
	y += 8;   /* Short replies: a checkbox and its label, the whole row a hotspot */
	double bx = MARGIN + 4, bs = 44, by = y + (S_SEG_H - bs) / 2;
	round_rect(bx, by, bs, bs, 8, sh ? BLACK : WHITE);
	round_frame(bx, by, bs, bs, 8, 3, BLACK);
	if (sh) line(bx + 10, by + 23, bx + 19, by + 32, 5, WHITE), line(bx + 19, by + 32, bx + 35, by + 13, 5, WHITE);
	text_box(SEMI, 11, bx + bs + 22, y, w - bs - 30, S_SEG_H, LEFT, BLACK, "Terse replies");
	hot(HOT_S_SHORT, MARGIN - 10, y, w + 20, S_SEG_H, 12);
	y = s_caption(y + S_SEG_H - 8, sh ? "Concise answers; each stops at 6,000 tokens." : "No limit on a reply's length.");
	y = s_label(y, "BOOKS");
	ag_segmented(MARGIN, y, w, S_SEG_H, BOOK_L, 2, bk, HOT_S_BOOK0);
	char c[400], fit[200] = "";
	long ctx = llm_context();
	if (is_paper) snprintf(fit, sizeof(fit), " A paper or an article always goes whole.");
	else if (s_tokens >= 0)
		snprintf(fit, sizeof(fit), " This book: ~%ldk tokens, %s.", (s_tokens + 500) / 1000,
			 llm_book_fits(s_tokens, ctx) ? "fits whole" : "too long to go whole (searched)");
	if (bk == 0) snprintf(c, sizeof(c), "The model looks things up as it needs them (search, grep, read): any book, quick to start.%s", fit);
	else snprintf(c, sizeof(c), "The whole book goes with every question. The first reads all of it (a novel: ~25 min); "
				    "later ones are quick while the server keeps it.%s", fit);
	y = s_caption(y + S_SEG_H, c);
	if (s_from_apps) return;   /* (from Apps: the model is the settings page's Default model, the Studio's alone) */
	y = s_label(y, "MODEL");
	int rows = md_n > S_MODELS ? S_MODELS - 1 : md_n;
	if (!md_n) text_box(SANS, 10, MARGIN, y, w, S_ROW_H, LEFT, GRAY, md_busy ? "Asking the server…" : md_msg[0] ? md_msg : "(not set up)");
	for (int k = 0; k < rows; k++) {
		const char *id = md_ids[k];
		double ry = y + k * S_ROW_H, cy = ry + S_ROW_H / 2;
		int sel = !strcmp(id, cur_model);
		ring(MARGIN + 20, cy, 15, 3, BLACK);
		if (sel) disc(MARGIN + 20, cy, 8.5, BLACK);
		double tx = MARGIN + 52, tw = DW - MARGIN - tx;
		if (!strcmp(id, def_model)) {
			text_box(SANS, 9, tx, ry, tw, S_ROW_H, RIGHT, GRAY, "default");
			tw -= text_w(SANS, 9, "default") + 16;
		}
		text_box(sel ? SEMI : SANS, 10.5, tx, ry, tw, S_ROW_H, LEFT, BLACK, md_label(k));
		hot(HOT_S_MODEL0 + k, MARGIN - 10, ry, w + 20, S_ROW_H, 12);
	}
	if (md_n > S_MODELS) {
		double ry = y + rows * S_ROW_H;
		char l[48];
		snprintf(l, sizeof(l), "All %d models", md_n);
		text_box(SEMI, 10.5, MARGIN + 52, ry, w - 52, S_ROW_H, LEFT, BLACK, l);
		text_box(SEMI, 13, MARGIN, ry, w, S_ROW_H, RIGHT, BLACK, "\xe2\x80\xba");
		hot(HOT_S_ALL, MARGIN - 10, ry, w + 20, S_ROW_H, 12);
	}
	if (ag_chat_empty() || s_from_apps) return;   /* (from Apps: no chat in front, nothing to delete) */
	double dy = DH - 96;
	round_frame(MARGIN, dy, w, 72, 16, 2.5, BLACK);
	text_box(SEMI, 11, MARGIN, dy, w, 72, CENTRE, BLACK, "Delete chat");
	hot(HOT_S_DELETE, MARGIN, dy, w, 72, 16);
}
static void more_del_yes(void *ctx) { (void)ctx; new_chat(1); pop(); redraw(RD_FULL); }
static void more_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h >= HOT_S_THINK0 && h < HOT_S_THINK0 + t_n) {
		snprintf(s_think, sizeof(s_think), "%s", t_val[h - HOT_S_THINK0]);
		llm_set_setting("thinking", s_think), logm("bookchat: thinking %s", s_think);
	} else if (h == HOT_S_SHORT) {
		snprintf(s_short, sizeof(s_short), "%s", strcmp(s_short, "on") ? "on" : "off");
		llm_set_setting("short_replies", s_short), logm("bookchat: short replies %s", s_short);
	} else if (h >= HOT_S_BOOK0 && h < HOT_S_BOOK0 + 2) {
		snprintf(s_book, sizeof(s_book), "%s", BOOK_V[h - HOT_S_BOOK0]);
		llm_set_setting("bookmode", s_book), logm("bookchat: books %s", s_book);
	} else if (h >= HOT_S_MODEL0 && h < HOT_S_MODEL0 + S_MODELS && h - HOT_S_MODEL0 < md_n) {
		choose_model(h - HOT_S_MODEL0);
	} else if (h == HOT_S_ALL) {
		md_default = 0, push(&agent_models_screen);
		return;
	} else if (h == HOT_S_DELETE && turn_pid <= 0 && !ag_chat_empty()) {
		ui_confirm(e->y, "Delete this chat?", "Its messages cannot be recovered.", "Delete", more_del_yes, NULL);
		return;
	} else return;
	redraw(RD_FAST);
}
/* ---- new-chat inline options (shown before the first message, then frozen into CHAT.set by set_keep()) -------------
 * Layout top down: Model (Anthropic / Studio provider pill), Thinking (segmented efforts), Tools (three toggle chips
 * when no content is attached), Conversational modes (two rows + More ›), Terse replies checkbox, Search | Whole book
 * (for books), and content starter chips ("Ask about it") at the bottom. Changes stay in-memory (llm_next_setting). */
static void option_check(int id, double x, double y, double w, double h, const char *label, int on) {
	double bs = 36, by = y + (h - bs) / 2;
	round_rect(x + 4, by, bs, bs, 7, on ? BLACK : WHITE);
	round_frame(x + 4, by, bs, bs, 7, 2.5, BLACK);
	if (on) line(x + 12, by + 19, x + 19, by + 26, 4, WHITE), line(x + 19, by + 26, x + 33, by + 10, 4, WHITE);
	text_box(SANS, 9.5, x + 4 + bs + 16, y, w - bs - 24, h, LEFT, BLACK, label);
	hot(id, x, y, w, h, 10);
}
static void options_tap(int h);
static void starter_tap(int i);
#define MODE_H 46.0
/* up to two mode rows fitting above the content starters, with the remaining modes on the More › card */
static double mode_w(const char *label) { return text_w(SANS, 9, label) + 30; }   /* (fits six modes plus More › in two rows) */
static void mode_chip(int id, double x, double y, const char *label, int on) {
	double cw = mode_w(label);
	if (on) round_rect(x, y, cw, MODE_H, MODE_H / 2, BLACK);
	else round_rect(x, y, cw, MODE_H, MODE_H / 2, WHITE), round_frame(x, y, cw, MODE_H, MODE_H / 2, 2, BLACK);
	text_box(on ? SEMI : SANS, 9, x, y, cw, MODE_H, CENTRE, on ? WHITE : BLACK, label);
	hot(id, x, y, cw, MODE_H, MODE_H / 2);
}
typedef struct { int id; const char *label; int on; } ModeIt;
static int modes_list(ModeIt *m) {   /* all visible skill modes in fixed order so chips keep their position when toggled */
	char cur[40];
	int n = 0;
	load_skills();
	llm_setting("mode", cur, sizeof(cur));
	for (int i = 0; i < nskills && i < 16; i++)
		if (!skills[i].hidden) m[n++] = (ModeIt){HOT_O_MODE0 + i, skills[i].label, !strcmp(cur, skills[i].name)};
	return n;
}
/* Primary modes shown inline in two rows (the rest live under More ›); a mode picked from the More › card replaces the
 * last inline slot before More ›. */
static const char *const MODES_SHOWN[] = {"explain", "evidence", "steelman", "lecture", "wiki", "socratic"};
#define NMODES_SHOWN 6
/* Pack mode chips into up to MAXROWS rows of WIDTH: greedily picks the widest chip that still fits each row (or keeps
 * input order when pack_in_order is set), reserving space for More › on the last row if any chips overflow. Fills
 * ORDER and ROW_END; returns row count and sets *SHOWN. */
#define MODE_GAP 10.0
static int pack_in_order;   /* (set: the next in order, no best fit: a content's questions, Summarize first) */
static int pack_modes(const ModeIt *m, int n, double width, int maxrows, double more, int *order, int *row_end, int *shown) {
	int used[40] = {0}, k = 0, rows = 0, left = n;
	while (left && rows < maxrows) {
		double room = width - (rows == maxrows - 1 && left > 1 ? 0 : 0), x = 0;
		int start = k;
		for (int pass = 0; pass < 2; pass++) {   /* (pass 1: the last row, More › kept room for when some don't fit) */
			k = start, x = 0;
			for (int i = 0; i < n; i++) used[i] &= 1;
			for (;;) {
				int best = -1;
				for (int i = 0; i < n; i++) {
					if (used[i]) continue;
					double cw = mode_w(m[i].label);
					if (x + (k > start ? MODE_GAP : 0) + cw > room) { if (pack_in_order) break; continue; }
					if (pack_in_order) { best = i; break; }
					if (best < 0 || cw > mode_w(m[best].label)) best = i;
				}
				if (best < 0) break;
				x += (k > start ? MODE_GAP : 0) + mode_w(m[best].label);
				used[best] = 2, order[k++] = best;
			}
			int placed = k - start;
			if (rows == maxrows - 1 && placed < left && pass == 0) {   /* (not all fit: again, with More › room) */
				for (int i = 0; i < n; i++) if (used[i] == 2) used[i] = 0;
				room = width - more - MODE_GAP;
				continue;
			}
			break;
		}
		for (int i = 0; i < n; i++) if (used[i] == 2) used[i] = 1;
		if (k == start) break;   /* (none fits a row: too wide) */
		left -= k - start, row_end[rows++] = k;
	}
	*shown = k;
	return rows;
}
/* the rows from X0 (WIDTH wide), Y down: every row but the last widened to the full width (its chips share the rest),
 * the last too when More › ends it */
static double draw_mode_rows(const ModeIt *m, int n, double x0, double y, double width, int maxrows, int with_more) {
	int order[40], row_end[40], shown, rows;
	double more = mode_w("More \xe2\x80\xba");
	rows = pack_modes(m, n, width, maxrows, with_more ? more : 0, order, row_end, &shown);
	for (int r = 0, k = 0; r < rows; r++, y += MODE_H + MODE_GAP) {
		int a = k, b = row_end[r], last = r == rows - 1, cnt = b - a;
		double tot = 0, x = x0;
		for (int i = a; i < b; i++) tot += mode_w(m[order[i]].label);
		int more_here = last && shown < n;
		double room = width - (more_here ? more + MODE_GAP : 0), extra = (!last || more_here) && cnt ? (room - tot - MODE_GAP * (cnt - 1)) / cnt : 0;
		for (int i = a; i < b; i++) {
			const ModeIt *it = &m[order[i]];
			double cw = mode_w(it->label) + extra;
			if (it->id == HOT_O_MORE) { mode_chip(HOT_O_MORE, x0 + width - mode_w(it->label), y, it->label, 0); continue; }   /* (at the right) */
			if (it->on) round_rect(x, y, cw, MODE_H, MODE_H / 2, BLACK);
			else round_rect(x, y, cw, MODE_H, MODE_H / 2, WHITE), round_frame(x, y, cw, MODE_H, MODE_H / 2, 2, BLACK);
			text_box(it->on ? SEMI : SANS, 9, x, y, cw, MODE_H, CENTRE, it->on ? WHITE : BLACK, it->label);
			hot(it->id, x, y, cw, MODE_H, MODE_H / 2);
			x += cw + MODE_GAP;
		}
		if (more_here) mode_chip(HOT_O_MORE, x0 + width - more, y, "More \xe2\x80\xba", 0);
		k = b;
	}
	return y - MODE_GAP;
}
static double draw_modes(double y, double bot) {   /* MODES_SHOWN in two rows (fewer when no room to BOT), More › after them */
	ModeIt all[40], m[40];
	int n = modes_list(all), k = 0, chosen_at = -1, rows = (int)((bot - y + MODE_GAP) / (MODE_H + MODE_GAP));
	if (rows > 2) rows = 2;
	if (rows < 1) rows = 1;
	for (int j = 0; j < NMODES_SHOWN; j++)
		for (int i = 0; i < n; i++)
			if (!strcmp(skills[all[i].id - HOT_O_MODE0].name, MODES_SHOWN[j])) m[k++] = all[i];
	for (int i = 0; i < n; i++) if (all[i].on) chosen_at = i;
	int in = 0;
	for (int i = 0; i < k; i++) in |= m[i].on;
	if (chosen_at >= 0 && !in) {   /* (chosen on the card: in the last place) */
		if (k) m[k - 1] = all[chosen_at];
		else m[k++] = all[chosen_at];
	}
	int order[40], row_end[40], shown;
	m[k] = (ModeIt){HOT_O_MORE, "More \xe2\x80\xba", 0};   /* (always, last: the rest are there) */
	pack_in_order = 1;
	for (;;) {   /* (what doesn't fit with More › after it: the last not chosen goes, till it does) */
		pack_modes(m, k + 1, DW - 2 * MARGIN, rows, 0, order, row_end, &shown);
		if (shown >= k + 1 || !k) break;
		int j = k - 1;
		while (j > 0 && m[j].on) j--;
		memmove(m + j, m + j + 1, (size_t)(k - j) * sizeof(ModeIt)), k--;
	}
	double yb = draw_mode_rows(m, k + 1, MARGIN, y, DW - 2 * MARGIN, rows, 0);
	pack_in_order = 0;
	return yb;
}
/* Modal card showing all conversational modes packed as compact chips on one page (selected chip filled black).
 * Tapping a chip toggles it and closes the card; tapping outside closes without changes. */
#define MO_X (MARGIN - 8)
#define MO_W (DW - 2 * MARGIN + 16)
enum { HOT_MO_CARD = 1 };
static double mo_layout(int draw, double y0) {   /* the chips from Y0 inside the card, packed as on the chat; the y under them */
	ModeIt m[40];
	int n = modes_list(m), order[40], row_end[40], shown;
	double w = MO_W - 48;
	if (draw) return draw_mode_rows(m, n, MO_X + 24, y0, w, 40, 0);
	int rows = pack_modes(m, n, w, 40, 0, order, row_end, &shown);
	return y0 + rows * (MODE_H + MODE_GAP) - MODE_GAP;
}
static double mo_h(void) { return mo_layout(0, 0) + 96 + 70; }
static double mo_y(void) { return (DH - mo_h()) / 2 - 40; }
static Rect mo_area(void) { return drect(MO_X - 6, mo_y() - 6, MO_W + 18, mo_h() + 18); }
static void mo_draw(void) {
	double y = mo_y(), h = mo_h();
	card_frame(MO_X, y, MO_W, h);
	hot_plain(HOT_MO_CARD, MO_X, y, MO_W, h);
	text_box(SEMI, 12, MO_X + 24, y + 18, MO_W - 48, 44, LEFT, BLACK, "Conversational modes");
	text_box(SANS, 9, MO_X + 24, y + 58, MO_W - 48, 34, LEFT, DARK, "How the Agent answers you, typed or talked.");
	mo_layout(1, y + 96);
	text_box(SANS, 8.5, MO_X + 24, y + h - 52, MO_W - 48, 36, CENTRE, GRAY, "A tap outside closes this");
}
static void mo_event(const Ev *e) {
	if (e->type != EV_TAP || e->hot == HOT_MO_CARD) return;
	int h = e->hot;
	pop();   /* (a chip, or a tap beside the card: closed) */
	if (h >= HOT_O_MODE0 && h < HOT_O_MORE) options_tap(h);
}
static Screen agent_modes_card = {.name = "bookchat_modes", .draw = mo_draw, .event = mo_event, .overlay = 1, .area = mo_area, .blur = 1};
static void modes_card(void) { push(&agent_modes_card); }
static void draw_options(double y, double bot) {
	if (!configured()) return;
	int book = is_paper || book_dir[0], seg = book && !is_paper, sh;
	double w = DW - 2 * MARGIN;
	if (y + OPT_CAP_H + 92 > bot - 6) return;   /* (the keyboard is up: no room) */
	char name[200], think[40], v[16], def[200], cur[200];
	llm_chat_set("");
	run_desc(NULL, name, sizeof(name), think, sizeof(think), &sh);
	llm_models(def, sizeof(def), cur, sizeof(cur));
	snprintf(cur_model, sizeof(cur_model), "%s", cur);
	int studio = !llm_is_claude(cur);
	y = opt_caption(y, "Model");
	y = model_row(y, studio, studio ? NULL : name, studio ? name : NULL, HOT_O_MODEL, HOT_O_STUDIO) + 16;
	llm_setting("thinking", s_think, sizeof(s_think));
	think_opts();
	if (t_n > 1 && y + OPT_CAP_H + 60 < bot) {   /* Thinking: the model's own efforts, one row (none: no row) */
		const char *lab[7];
		for (int i = 0; i < t_n; i++) lab[i] = think_label(i);
		y = opt_caption(y, "Thinking");
		ag_segmented(MARGIN, y, w, 60, lab, t_n, think_sel(), HOT_O_THINK0);
		y += 60 + 12;
	}
	if (!book && y + OPT_CAP_H + 52 < bot) {
		y = opt_caption(y, "Tools");
		y = tool_chips(y, llm_tool_sets(), HOT_O_SET0) + 12;
	}
	/* Place content starter questions at the bottom (up to two rows) first, then lay out Conversational modes,
	 * Terse replies, and (for books) Search | Whole in the remaining space above them. */
	const Starter *sts = starters();
	double qtop = bot;
	if (sts && sts != SKILL_STARTERS && cur_start < 0) {   /* (one chosen, in the box: the rest hidden) */
		ModeIt q[16];
		int nq = 0, order[40], row_end[40], shown;
		for (int k = 0; sts[k].label && k < 16; k++) q[nq++] = (ModeIt){HOT_STARTER0 + k, sts[k].label, 0};
		pack_in_order = 1;
		int rows = pack_modes(q, nq, w, 2, 0, order, row_end, &shown);
		double qh = OPT_CAP_H + rows * (MODE_H + MODE_GAP) - MODE_GAP;
		if (rows && bot - qh > y + 40) {
			qtop = bot - qh - 4;
			draw_mode_rows(q, nq, MARGIN, opt_caption(qtop, "Ask about it"), w, 2, 0);
		}
		pack_in_order = 0;
	}
	double below = 56 + 12 + (seg ? 60 + 12 : 0);   /* (Terse replies, and Search | Whole) */
	if (y + OPT_CAP_H + MODE_H + below > qtop - 4) below = 56 + 12, seg = 0;
	if (y + OPT_CAP_H + MODE_H + below > qtop - 4) return;
	y = opt_caption(y, "Conversational modes");
	y = draw_modes(y, qtop - 4 - below) + 16;
	option_check(HOT_O_SHORT, MARGIN + 8, y, w - 16, 56, "Terse replies", sh);
	y += 56 + 12;
	if (seg) {
		llm_setting("bookmode", v, sizeof(v));
		ag_segmented(MARGIN, y, w, 60, BOOK_L, 2, s_index(v, BOOK_V, 2, 1), HOT_O_BOOK0);
	}
}
/* a provider's models on a card (agentopts.c): Claude's ("claude-…") or the Studio's, as `rossini agent-models` lists
 * them (the cached list at once; the server's comes in behind) */
static void model_picked(const char *id) { pick_model(id); }
static void models_card(int studio) {
	const char *ids[MD_MAX], *names[MD_MAX];
	int n = 0;
	if (!md_busy) models_fetch();
	for (int i = 0; i < md_n; i++)
		if ((!llm_is_claude(md_ids[i])) == studio) ids[n] = md_ids[i], names[n++] = md_label(i);
	model_card_open(studio ? "Your Studio" : "Anthropic", studio ? "Answered by your ABVStudio." : "Claude, with the key in claude.env.",
			ids, names, n, cur_model, model_picked);
}
static void options_tap(int h) {
	char v[16];
	llm_chat_set("");
	if (h == HOT_O_MODEL || h == HOT_O_STUDIO) { models_card(h == HOT_O_STUDIO); return; }
	if (h == HOT_O_THINK) { push(&agent_think_screen); return; }
	if (h == HOT_O_MORE) { modes_card(); return; }
	if (h >= HOT_O_THINK0 && h < HOT_O_THINK0 + t_n) {   /* (a segment: the model's effort, kept) */
		llm_next_setting("thinking", t_val[h - HOT_O_THINK0]), logm("bookchat: thinking %s", t_val[h - HOT_O_THINK0]);
		redraw(RD_FAST);
		return;
	}
	if (h >= HOT_O_MODE0 && h < HOT_O_MODE0 + 16) {   /* (toggle one mode at a time; apply its default thinking/length visibly so they remain editable) */
		char cur[40];
		load_skills();
		int i = h - HOT_O_MODE0;
		if (i >= nskills) return;
		const Skill *k = &skills[i];
		llm_setting("mode", cur, sizeof(cur));
		int on = strcmp(cur, k->name) != 0;
		llm_next_setting("mode", on ? k->name : "");
		if (on && k->thinking[0]) llm_next_setting("thinking", k->thinking);
		if (on && k->length[0]) llm_next_setting("short_replies", !strcmp(k->length, "short") ? "on" : "off");
		logm("bookchat: the mode %s", on ? k->name : "none");
		redraw(RD_FAST);
		return;
	}
	if (h == HOT_O_SHORT) {
		llm_setting("short_replies", v, sizeof(v));
		llm_next_setting("short_replies", strcmp(v, "on") ? "on" : "off"), logm("bookchat: short replies %s", strcmp(v, "on") ? "on" : "off");
	} else if (h >= HOT_O_SET0 && h < HOT_O_SET0 + OPT_NSETS) {   /* (one-off chat tools: web & views only; calendar/todo live in Assistant) */
		static const char *const K[OPT_NSETS] = {"tools_web", "tools_views"};
		int m = llm_tool_sets() ^ OPT_SET_BIT[h - HOT_O_SET0];
		for (int k = 0; k < OPT_NSETS; k++) llm_next_setting(K[k], m & OPT_SET_BIT[k] ? "on" : "off");
		llm_next_setting("tools", "on");
		logm("bookchat: tools %s %s", K[h - HOT_O_SET0] + 6, m & OPT_SET_BIT[h - HOT_O_SET0] ? "on" : "off");
	} else if (h == HOT_O_BOOK0 || h == HOT_O_BOOK0 + 1) {
		llm_next_setting("bookmode", BOOK_V[h - HOT_O_BOOK0]), logm("bookchat: books %s", BOOK_V[h - HOT_O_BOOK0]);
	}
	redraw(RD_FAST);
}
/* Thinking's card: the model's efforts, one tap */
#define TH_H 204.0
static double th_y(void) { return (DH - TH_H) / 2 - 60; }
static Rect think_area(void) { return drect(MARGIN - 8, th_y(), DW - 2 * MARGIN + 16, TH_H); }
static void think_enter(void) {
	llm_chat_set("");
	llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model));
	llm_setting("thinking", s_think, sizeof(s_think));
}
static void think_draw(void) {
	static const char *C[] = {"Answers right away, without reasoning first.", "Reasons very little before it answers.",
				  "Reasons a little before it answers.", "Reasons before it answers: slower.",
				  "Reasons at length: slower, for hard questions.",
				  "Reasons at great length: very slow, for the hardest questions.",
				  "Reasons the most: the slowest of all."};
	double x = MARGIN - 8, y = th_y(), w = DW - 2 * MARGIN + 16;
	round_rect(x, y, w, TH_H, 22, WHITE);
	round_frame(x, y, w, TH_H, 22, 3, BLACK);
	text_box(SEMI, 10, x + 28, y + 14, w - 56, 44, LEFT, BLACK, "Thinking");
	think_opts();
	if (!t_n) { text_wrap(SANS, 9.5, x + 28, y + 80, w - 56, 0, 0, LEFT, DARK, "This model answers without reasoning first."); return; }
	const char *lab[7];
	for (int i = 0; i < t_n; i++) lab[i] = think_label(i);
	int th = think_sel(), r = llm_effort_rank(t_val[th]);
	ag_segmented(x + 24, y + 66, w - 48, S_SEG_H, lab, t_n, th, HOT_S_THINK0);
	text_wrap(SANS, 9, x + 28, y + 66 + S_SEG_H + 16, w - 56, 0, 0, LEFT, DARK, r == 4 && t_n == 2 ? "Reasons before it answers: slower." : (r >= 0 && r < 7 ? C[r] : ""));
}
static void think_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot >= HOT_S_THINK0 && e->hot < HOT_S_THINK0 + t_n) {
		snprintf(s_think, sizeof(s_think), "%s", t_val[e->hot - HOT_S_THINK0]);
		llm_next_setting("thinking", s_think), logm("bookchat: thinking %s (this new chat)", s_think);
	}
	pop();
}
Screen agent_think_screen = {
	.name = "bookchat_think", .enter = think_enter, .draw = think_draw, .event = think_event, .overlay = 1, .area = think_area, .blur = 1,
};
static void more_resume(void) { llm_models(def_model, sizeof(def_model), cur_model, sizeof(cur_model)); }   /* (back from All models) */
Screen agent_more_screen = {
	.name = "bookchat_more", .enter = more_enter, .draw = more_draw, .event = more_event, .resume = more_resume,
};
/* Display name of the active/default model and Chat settings entry point for Apps › hold Agent. */
void agent_model_label(char *o, size_t n) {
	char def[200], cur[200];
	LlmModel m;
	o[0] = 0;
	if (llm_models(def, sizeof(def), cur, sizeof(cur)) != 0 || !cur[0]) return;
	llm_model_meta(cur, &m);
	snprintf(o, n, "%s", m.name[0] ? m.name : cur);
}
void agent_settings_from_apps(void) { s_from_apps = 1, push(&agent_more_screen); }

/* the program is closing: a running turn stops as with Stop, and we wait for it (up to 2 s): what came is
 * kept ("[stopped]"), a message nothing answered yet goes back in the box, so into the draft */
void agent_stop_turn(void) {   /* (every chat's: what came is kept in each) */
	if (!ag_turns_running()) return;
	logm("bookchat: closing: %d turns stop", ag_turns_running());
	if (turn_pid > 0) stopped = 1;
	for (int i = 0; i < AG_MAX_JOBS; i++)
		if (jobs[i].pid > 0) jobs[i].stopped = 1, kill_tree(jobs[i].pid, SIGTERM);
	for (int i = 0; i < 20 && ag_turns_running(); i++) ui_run_jobs(100);
}



/* Switch the chat's attached book/item, archiving any previous chat; when RESTORE is set, restore the newest chat about DIR. */
static void set_book(const char *dir, const char *title, int restore) {
	ag_paths();
	char cur[700];
	snprintf(cur, sizeof(cur), "%s", book_dir);
	if (strcmp(cur, dir ? dir : "")) {
		ag_archive_chat();
		if (dir && restore) restore_chat_for(dir);
	}
	if (dir) {
		char b[1200];
		snprintf(b, sizeof(b), "%s\t%s\n", dir, title);
		write_file(ag_book_file, b);
	} else unlink(ag_book_file);
	ag_load_book_choice();
	ag_follow = 1, ag_pin = -1, ag_off = 0, ag_err_msg[0] = 0;
}

/* (agent.h) Start a new chat with TEXT as its first message and send it (or keep it in the box if offline), archiving
 * any current chat first (e.g. Journal's "Send to Agent"). If a turn is running, opens that chat with TEXT in its box. */
void agent_start(const char *text) {
	ag_paths();
	if (turn_pid <= 0) {
		edit_end(0);
		ag_archive_chat();
		unlink(ag_book_file), unlink(src_file);
		ag_load_book_choice();
		ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
		logm("bookchat: a new chat, its first message handed over (%zu characters)", strlen(text));
	}
	char *d = strdup(text);
	if (d) set_draft(d);
	if (top() != &agent_screen) push(&agent_screen);
	if (turn_pid <= 0) send_or_note();
}
/* (agent.h) Open a new chat pre-seeded with an initial USER/ANSWER exchange (e.g. Journal's "Continue with Agent"),
 * tagged with optional source KEY for resuming later, on the Studio default model. Nothing is sent until the user writes. */
void agent_seed(const char *user, const char *answer, const char *key) {
	ag_paths();
	if (turn_pid > 0) { toast("The Agent is still answering: try again in a moment"); return; }
	edit_end(0);
	ag_archive_chat();
	unlink(ag_book_file);
	ag_load_book_choice();
	ag_err_msg[0] = 0, ag_follow = 1, ag_pin = -1, ag_off = 0;
	char *o = NULL;
	size_t l = 0, c = 0;
	const char *h1 = "{\"role\":\"user\",\"content\":", *h2 = "}\n{\"role\":\"assistant\",\"content\":";
	json_put(&o, &l, &c, h1, strlen(h1));
	json_quote(&o, &l, &c, user, strlen(user));
	json_put(&o, &l, &c, h2, strlen(h2));
	json_quote(&o, &l, &c, answer, strlen(answer));
	json_put(&o, &l, &c, "}\n", 2);
	if (!o || write_file(ag_conv, o) != 0) { free(o); toast("The chat couldn't be made"); return; }
	free(o);
	if (key && *key) write_file(src_file, key);
	else unlink(src_file);
	set_keep();   /* (its settings: what a new chat starts with, the Studio's default model) */
	ag_load_transcript();
	logm("bookchat: a chat begun by an app (%zu + %zu characters)", strlen(user), strlen(answer));
	if (top() != &agent_screen) push(&agent_screen);
	else redraw(RD_FAST);
}
static int src_matches(const char *path, const char *key) {
	char b[256] = "";
	if (read_file(path, b, sizeof(b)) <= 0) return 0;
	b[strcspn(b, "\r\n")] = 0;
	return !strcmp(b, key);
}
/* First follow-up user message (skipping the 1st seeded user message) + total line count */
static void seeded_summary(const char *path, char *out, size_t n, int *turns) {
	if (out && n) out[0] = 0;
	int cnt = 0, ucount = 0;
	char *all = ag_slurp(path, 1 << 20);
	static jtok t[64];
	for (char *line = all ? strtok(all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		if (!*line) continue;
		cnt++;
		if (is_user_line(line)) {
			ucount++;
			if (ucount == 2 && out && n && !out[0]) {
				int nt = json_parse(line, strlen(line), t, 64), k = nt > 0 ? json_get(line, t, 0, "content") : -1;
				if (k >= 0 && t[k].type == J_STR) json_str(line, t, k, out, n);
			}
		}
	}
	free(all);
	if (turns) *turns = cnt;
	if (out && n) {
		for (char *c = out; *c; c++)
			if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	}
}
static int by_seeded_when(const void *a, const void *b) {
	long x = ((const AgentSeededRef *)a)->when, y = ((const AgentSeededRef *)b)->when;
	return x < y ? 1 : x > y ? -1 : 0;
}
int agent_seeded_list(const char *key, AgentSeededRef *out, int max) {
	if (!key || !*key) return 0;
	ag_paths();
	AgentSeededRef *all = NULL;
	int n = 0, cap = 0, has_cur = 0;
	struct stat st;
	if (src_matches(src_file, key) && stat(ag_conv, &st) == 0 && st.st_size > 0) {
		all = realloc(all, (size_t)(cap = 8) * sizeof(AgentSeededRef));
		if (all) {
			memset(&all[n], 0, sizeof(AgentSeededRef));
			all[n].name[0] = 0, all[n].when = (long)st.st_mtime, all[n].voice = ag_conv_voice ? 1 : 0;
			seeded_summary(ag_conv, all[n].title, sizeof(all[n].title), &all[n].turns);
			n++, has_cur = 1;
		}
	}
	char d[600];
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	DIR *dd = opendir(d);
	struct dirent *de;
	while (dd && (de = readdir(dd))) {
		size_t dl = strlen(de->d_name);
		if (dl < 5 || strcmp(de->d_name + dl - 4, ".src") || !strcmp(de->d_name, "current.src")) continue;
		char sp[700], jp[700], vp[720], jn[40];
		snprintf(sp, sizeof(sp), "%s/%s", d, de->d_name);
		if (!src_matches(sp, key)) continue;
		if (dl - 4 + 6 >= sizeof(jn)) continue;
		snprintf(jn, sizeof(jn), "%.*s.jsonl", (int)(dl - 4), de->d_name);
		snprintf(jp, sizeof(jp), "%s/%s", d, jn);
		if (stat(jp, &st) != 0 || st.st_size <= 0) { unlink(sp); continue; }   /* orphan .src */
		if (has_cur && same_file(jp, ag_conv)) continue;
		if (n == cap) {
			AgentSeededRef *tmp = realloc(all, (size_t)(cap = cap ? cap * 2 : 8) * sizeof(AgentSeededRef));
			if (!tmp) break;
			all = tmp;
		}
		memset(&all[n], 0, sizeof(AgentSeededRef));
		snprintf(all[n].name, sizeof(all[n].name), "%s", jn);
		all[n].when = (long)st.st_mtime;
		ag_voice_path(jp, vp, sizeof(vp));
		all[n].voice = exists(vp) ? 1 : 0;
		seeded_summary(jp, all[n].title, sizeof(all[n].title), &all[n].turns);
		n++;
	}
	if (dd) closedir(dd);
	if (n > 1) qsort(all, (size_t)n, sizeof(AgentSeededRef), by_seeded_when);
	if (out && max > 0)
		for (int i = 0; i < n && i < max; i++) out[i] = all[i];
	free(all);
	return n;
}
int agent_seeded_find(const char *key, char *out, size_t n) {
	if (out && n) out[0] = 0;
	AgentSeededRef top1;
	int count = agent_seeded_list(key, &top1, 1);
	if (count > 0 && out && n) snprintf(out, n, "%s", top1.name);
	return count;
}
int agent_seeded_resume(const char *key, const char *name) {
	if (!key || !*key) return 0;
	ag_paths();
	char pick[40] = "";
	if (!name) {
		if (!agent_seeded_find(key, pick, sizeof(pick))) return 0;
	} else if (!name[0]) {
		struct stat st;
		if (!src_matches(src_file, key) || stat(ag_conv, &st) != 0 || st.st_size <= 0) return 0;
	} else {
		size_t nl = strlen(name);
		if (strchr(name, '/') || name[0] == '.' || nl < 7 || strcmp(name + nl - 6, ".jsonl")) return 0;
		char jp[700], sp[720];
		snprintf(jp, sizeof(jp), "%s/chats/%s", cs_home, name);
		ag_src_of(jp, sp, sizeof(sp));
		if (!src_matches(sp, key) || ag_fsize(jp) <= 0) return 0;
		snprintf(pick, sizeof(pick), "%s", name);
	}
	if (pick[0]) {
		if (turn_pid > 0) { toast("The Agent is still answering: try again in a moment"); return 1; }
		edit_end(0);
		if (!ag_reopen_name(pick)) return 0;
	}
	ag_load_transcript();
	logm("bookchat: resumed chat for %s (%s)", key, pick[0] ? pick : "current");
	if (top() != &agent_screen) push(&agent_screen);
	else redraw(RD_FAST);
	return 1;
}
/* (agent.h) Open a chat about DIR from the Reader, resuming the newest chat about it unless a turn is running; Back
 * returns to the page. Reading position comes from the Reader's state (booktools.c). */
void agent_ask(const char *dir, const char *title) {
	ag_paths();
	ag_load_book_choice();
	if (turn_pid <= 0 && strcmp(book_dir, dir)) set_book(dir, title, 1);
	int from_reader = top() == &reader_screen;
	push(&agent_screen);
	chat_over_reader = from_reader;   /* (after push: chat_enter doesn't touch it) */
	chat_over_app = 0;
}
/* (agent.h) Open the Agent over an app for a cached article (kind=article, paper.md), restoring the last chat about
 * it; Read › and ‹ return to the app. */
void agent_article(const char *dir, const char *title) {
	agent_ask(dir, title);
	chat_over_app = 1;
}
/* (agent.h) Open a fresh chat about an article (e.g. Journal's "Share with Agent") with editable settings, starters,
 * and content bar before anything is sent. */
void agent_article_new(const char *dir, const char *title) {
	agent_open(dir, title, NULL);
	chat_over_app = 0;   /* (not begun: its × and the add bar shown, as a chat from the home's New chat; ‹ back to the app) */
}
/* (agent.h) Open a fresh chat about an audio recording (from the players' AI button), starting transcription
 * immediately (~25 s per hour of audio) so settings can be chosen while it runs; Send waits until ready. */
void (*agent_listen_at)(const char *dir, double s);
void agent_listen_new(const char *dir, const char *title) {
	if (transcript_state(dir, NULL, NULL, 0) != TR_DONE) {
		int r = transcript_start(dir);
		if (r == TR_START_NOKEY) toast("Transcripts need ABVStudio's key");
		else if (r == TR_START_BUSY) toast("Another recording is being transcribed: this one waits for it");
	}
	agent_article_new(dir, title);
}

/* Papers: open a chat about DIR: NAME "" the current one, a filed one's <date-time>, or NULL a new one. The
 * conversation there was is filed away (with its book) first. While an answer is coming, the chat just opens. */
void agent_open(const char *dir, const char *title, const char *name) {
	ag_paths();
	ag_load_book_choice();
	if (!(name && !*name && !strcmp(book_dir, dir))) {   /* (a turn running: it goes on in the filed chat) */
		edit_end(0);
		ag_archive_chat();
		char from[700], side[720], b[1200];
		if (name && *name) {
			snprintf(from, sizeof(from), "%s/chats/%s.jsonl", cs_home, name);
			ag_sidecar_path(from, side, sizeof(side));
			if (ag_bring_in(from)) unlink(side), ag_versions_move(from, ag_conv), ag_set_move(from, ag_conv), ag_src_move(from, ag_conv);
			else logm("bookchat: can't reopen %s", from);
		}
		snprintf(b, sizeof(b), "%s\t%s\n", dir, title);
		write_file(ag_book_file, b);
		ag_load_book_choice();
		ag_follow = 1, ag_pin = -1, ag_off = 0, ag_err_msg[0] = 0;
	}
	int from_reader = top() == &reader_screen;
	push(&agent_screen);
	chat_over_reader = from_reader, chat_over_app = 0;
}
/* a chat file's first question (one line) and total message count */
static void first_question_and_turns(const char *path, char *out, size_t n, int *turns) {
	if (out && n) out[0] = 0;
	int cnt = 0;
	char *all = ag_slurp(path, 1 << 20);
	static jtok t[64];
	for (char *line = all ? strtok(all, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		if (!*line) continue;
		cnt++;
		if (out && n && !out[0] && is_user_line(line)) {
			int nt = json_parse(line, strlen(line), t, 64), k = nt > 0 ? json_get(line, t, 0, "content") : -1;
			if (k >= 0 && t[k].type == J_STR) json_str(line, t, k, out, n);
		}
	}
	free(all);
	if (turns) *turns = cnt;
	if (out && n) {
		for (char *c = out; *c; c++)
			if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	}
}
void ag_first_question(const char *path, char *out, size_t n) { first_question_and_turns(path, out, n, NULL); }
static int by_ref_when(const void *a, const void *b) {
	long x = ((const AgentChatRef *)a)->when, y = ((const AgentChatRef *)b)->when;
	return x < y ? 1 : x > y ? -1 : 0;
}
/* the chats about DIR, the last active first: the current one (name "") if it's about DIR and has begun, then the
 * filed ones; at most MAX in OUT; returns how many there are */
int agent_chats_about(const char *dir, AgentChatRef *out, int max) {
	ag_paths();
	AgentChatRef *all = NULL;
	int n = 0, cap = 0, has_cur = 0;
	size_t dl = strlen(dir);
	char b[1100], d[600];
	struct stat st;
	if (read_file(ag_book_file, b, sizeof(b)) > 0 && !strncmp(b, dir, dl) && b[dl] == '\t' && stat(ag_conv, &st) == 0 && st.st_size > 0) {
		all = realloc(all, (cap = 8) * sizeof(AgentChatRef));
		memset(&all[n], 0, sizeof(AgentChatRef));
		all[n].name[0] = 0, all[n].when = (long)st.st_mtime, all[n].voice = ag_conv_voice ? 1 : 0;
		first_question_and_turns(ag_conv, all[n].title, sizeof(all[n].title), &all[n].turns);
		n++, has_cur = 1;
	}
	snprintf(d, sizeof(d), "%s/chats", cs_home);
	DIR *dd = opendir(d);
	struct dirent *de;
	while (dd && (de = readdir(dd))) {
		if (strlen(de->d_name) != 22 || strcmp(de->d_name + 17, ".book")) continue;
		char p[700], j[700], vp[720];
		snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
		snprintf(j, sizeof(j), "%s/%.17s.jsonl", d, de->d_name);
		if (read_file(p, b, sizeof(b)) <= 0 || strncmp(b, dir, dl) || b[dl] != '\t' || stat(j, &st) != 0) continue;
		if (has_cur && same_file(j, ag_conv)) continue;
		if (n == cap) all = realloc(all, (cap = cap ? cap * 2 : 8) * sizeof(AgentChatRef));
		memset(&all[n], 0, sizeof(AgentChatRef));
		snprintf(all[n].name, sizeof(all[n].name), "%.17s", de->d_name);
		all[n].when = (long)st.st_mtime;
		ag_voice_path(j, vp, sizeof(vp));
		all[n].voice = exists(vp) ? 1 : 0;
		first_question_and_turns(j, all[n].title, sizeof(all[n].title), &all[n].turns);
		n++;
	}
	if (dd) closedir(dd);
	if (n) qsort(all, n, sizeof(AgentChatRef), by_ref_when);
	for (int i = 0; i < n && i < max; i++) out[i] = all[i];
	free(all);
	return n;
}

/* ---- Book chats popup card (Read Along › Chat): existing chats about this book + "+ New chat" (like Journal) ----- */
#define BC_MAX 60
#define BC_PER 5
#define BC_W 644.0
#define BC_HEAD 96.0
#define BC_ROW 98.0
enum { HOT_BC_CARD = 1, HOT_BC_NEW, HOT_BC_PREV, HOT_BC_NEXT, HOT_BC_ROW0 = 100 };
static char bc_dir[700], bc_title[256];
static AgentChatRef bc_refs[BC_MAX];
static int bc_n, bc_page;
static int bc_pages(void) { return bc_n ? (bc_n + BC_PER - 1) / BC_PER : 1; }
static int bc_shown(void) {
	int rem = bc_n - bc_page * BC_PER;
	return rem > BC_PER ? BC_PER : rem > 0 ? rem : 0;
}
static void bc_geom(double *cx, double *cy, double *ch) {
	int pages = bc_pages(), shown = bc_shown();
	double foot = pages > 1 ? 70.0 : 20.0;
	*ch = BC_HEAD + shown * BC_ROW + foot;
	*cx = (DW - BC_W) / 2;
	*cy = (DH - *ch) / 2;
	if (*cy < HEADER_H + 24) *cy = HEADER_H + 24;
}
static Rect bc_area(void) {
	double cx, cy, ch;
	bc_geom(&cx, &cy, &ch);
	return drect(cx - 8, cy - 8, BC_W + 20, ch + 20);
}
static void bc_when(long ts, char *o, size_t n) {
	if (!ts) { o[0] = 0; return; }
	time_t t = (time_t)ts, now_t = time(NULL);
	struct tm lt, nt;
	localtime_r(&t, &lt), localtime_r(&now_t, &nt);
	int hr = lt.tm_hour % 12;
	if (!hr) hr = 12;
	const char *ap = lt.tm_hour >= 12 ? "PM" : "AM";
	if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) snprintf(o, n, "Today \xc2\xb7 %d:%02d %s", hr, lt.tm_min, ap);
	else {
		char m[16];
		strftime(m, sizeof(m), "%b", &lt);
		snprintf(o, n, "%s %d \xc2\xb7 %d:%02d %s", m, lt.tm_mday, hr, lt.tm_min, ap);
	}
}
static void bc_draw(void) {
	int pages = bc_pages();
	if (bc_page >= pages) bc_page = pages - 1;
	if (bc_page < 0) bc_page = 0;
	double cx, cy, ch;
	bc_geom(&cx, &cy, &ch);
	card_frame(cx, cy, BC_W, ch);
	hot_plain(HOT_BC_CARD, cx, cy, BC_W, ch);
	double nw = 204.0;
	text_box(BOLD, 13, cx + 28, cy + 18, BC_W - nw - 68, 60, LEFT, BLACK, "Book chats");
	small_button(HOT_BC_NEW, cx + BC_W - 28 - nw, cy + 18, nw, 60, "+ New chat", 1);
	hline(cx + 24, cx + BC_W - 24, cy + BC_HEAD - 4, 1.5, LIGHT);
	double y = cy + BC_HEAD;
	int i0 = bc_page * BC_PER, shown = bc_shown();
	for (int k = 0; k < shown; k++) {
		const AgentChatRef *c = &bc_refs[i0 + k];
		if (k) hline(cx + 28, cx + BC_W - 28, y, 1, LIGHT);
		char ttl[200], w[48], sub[140];
		snprintf(ttl, sizeof(ttl), "%s", c->title[0] ? c->title : c->voice ? "Voice chat" : "(no question yet)");
		fit_text(ttl, sizeof(ttl), SEMI, 10.5, BC_W - 92);
		bc_when(c->when, w, sizeof(w));
		size_t sl = 0;
		sub[0] = 0;
		if (w[0]) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s", w);
		if (c->voice && c->title[0]) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%sVoice", sl ? " \xc2\xb7 " : "");
		if (c->turns > 0) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s%d msg%s", sl ? " \xc2\xb7 " : "", c->turns, c->turns == 1 ? "" : "s");
		if (!c->name[0]) snprintf(sub + sl, sizeof(sub) - sl, "%sCurrent", sl ? " \xc2\xb7 " : "");
		text_box(SEMI, 10.5, cx + 30, y + 12, BC_W - 92, 42, LEFT, BLACK, ttl);
		text_box(SANS, 8.5, cx + 30, y + 54, BC_W - 92, 32, LEFT, GRAY, sub);
		text_box(SEMI, 12, cx + BC_W - 54, y, 32, BC_ROW, CENTRE, GRAY, "\xe2\x80\xba");
		hot(HOT_BC_ROW0 + k, cx + 14, y + 4, BC_W - 28, BC_ROW - 8, 16);
		y += BC_ROW;
	}
	if (pages > 1) {
		hline(cx + 24, cx + BC_W - 24, y, 1, LIGHT);
		double fy = y + 8;
		if (bc_page > 0) small_button(HOT_BC_PREV, cx + 28, fy, 136, 52, "\xe2\x80\xb9 Prev", 0);
		char pg[24];
		snprintf(pg, sizeof(pg), "%d / %d", bc_page + 1, pages);
		text_box(SANS, 9, cx + 170, fy, BC_W - 340, 52, CENTRE, GRAY, pg);
		if (bc_page + 1 < pages) small_button(HOT_BC_NEXT, cx + BC_W - 28 - 136, fy, 136, 52, "Next \xe2\x80\xba", 0);
	}
}
static void bc_event(const Ev *e) {
	int pages = bc_pages();
	if (e->type == EV_SWIPE) {
		if (e->dir == 'd') { pop(); return; }
		if (e->dir == 'l' && bc_page + 1 < pages) { bc_page++; redraw(RD_FAST); return; }
		if (e->dir == 'r' && bc_page > 0) { bc_page--; redraw(RD_FAST); return; }
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BC_CARD) return;
	if (e->hot == HOT_BC_PREV && bc_page > 0) { bc_page--; redraw(RD_FAST); return; }
	if (e->hot == HOT_BC_NEXT && bc_page + 1 < pages) { bc_page++; redraw(RD_FAST); return; }
	if (e->hot == HOT_BC_NEW) {
		char dir[700], title[256];
		snprintf(dir, sizeof(dir), "%s", bc_dir), snprintf(title, sizeof(title), "%s", bc_title);
		pop();
		agent_open(dir, title, NULL);
		return;
	}
	if (e->hot >= HOT_BC_ROW0 && e->hot < HOT_BC_ROW0 + BC_PER) {
		int idx = bc_page * BC_PER + (e->hot - HOT_BC_ROW0);
		if (idx >= 0 && idx < bc_n) {
			char dir[700], title[256], name[24];
			snprintf(dir, sizeof(dir), "%s", bc_dir), snprintf(title, sizeof(title), "%s", bc_title);
			snprintf(name, sizeof(name), "%s", bc_refs[idx].name);
			pop();
			agent_open(dir, title, name);
			return;
		}
	}
	pop();   /* (tap outside card or back: close) */
}
Screen agent_book_chats_screen = {.name = "book_chats", .draw = bc_draw, .event = bc_event, .overlay = 1, .blur = 1, .area = bc_area};

/* (agent.h) Open a book's chat picker (like Journal): jump straight into a new chat when none exist yet, or show the
 * Book chats card listing existing chats for DIR alongside "+ New chat". */
void agent_book_chats(const char *dir, const char *title) {
	if (!dir || !*dir) return;
	snprintf(bc_dir, sizeof(bc_dir), "%s", dir);
	snprintf(bc_title, sizeof(bc_title), "%s", title && *title ? title : "Book");
	bc_n = agent_chats_about(bc_dir, bc_refs, BC_MAX);
	if (bc_n > BC_MAX) bc_n = BC_MAX;
	if (bc_n <= 0) { agent_open(bc_dir, bc_title, NULL); return; }
	bc_page = 0;
	push(&agent_book_chats_screen);
}
