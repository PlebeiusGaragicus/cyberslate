/*
 * ab_ai.c — Audio AI card (transcription status, Agent threads) and synced transcript viewer.
 */
#include "ab_int.h"

/* ---- the AI button ---------------------------------------------------------------------------------------------------
 * Prepares the recording's transcript (transcript.c) and opens a new Agent chat about it; once a transcript exists,
 * tapping shows a card to either Ask the Agent or Read the transcript (where tapping a sentence jumps playback there). */
void (*audiobooks_ai)(const char *dir, const char *title, const char *chat_name);
int wifi_held(void);   /* (cyberslate.h: Wi-Fi is held off; nothing turns it on automatically) */
/* B's transcript folder made (its meta and files: each file once, at where it starts in the whole; an M4B's parts are
 * one file). KEY podcast:ID or abook:ID; URL its address ("" none) */
static int prep_book(const AbBook *b, const char *key, const char *url, char *dir, size_t n) {
	TrFile *f = calloc((size_t)(b->nf ? b->nf : 1), sizeof(TrFile));
	if (!f) return 0;
	int nf = 0;
	double cum = 0;
	for (int i = 0; i < b->nf; i++) {
		if (!nf || strcmp(f[nf - 1].path, b->f[i].path)) f[nf++] = (TrFile){b->f[i].path, (cum - b->f[i].start) / 1000};
		cum += b->f[i].ms;
	}
	int ok = transcript_prepare(key, b->title, b->author, !strncmp(key, "podcast:", 8) ? "podcasts" : "audiobooks", nf == 1 && url ? url : "",
				    f, nf, b->ms / 1000, dir, n) == 0;
	free(f);
	return ok;
}
int ab_ai_dir(char *dir, size_t n, int prepare) {   /* the player's recording's transcript folder; PREPARE: its meta and files */
	if (!ab_pb_open) return 0;
	char key[64];
	snprintf(key, sizeof(key), "%s:%s", ab_host ? "podcast" : "abook", ab_pb.id);
	if (!prepare) { transcript_dir_of(key, dir, n); return 1; }
	char url[1200] = "";
	if (ab_host && ab_host->url) ab_host->url(&ab_pb, url, sizeof(url));
	return prep_book(&ab_pb, key, url, dir, n);
}
/* (abook.h) the recordings on the Kindle for the Agent's picker (Listening): Podcasts' downloaded episodes, then the
 * audiobooks; ADD(key, title, sub, when) each */
void audio_recordings(void (*add)(const char *key, const char *title, const char *sub, long when)) {
	Pods P = {0};
	char key[64], sub[300];
	pod_load(&P);
	for (int i = 0; i < P.n; i++)
		for (int j = 0; j < P.s[i].nep; j++) {
			PodEp *e = &P.s[i].ep[j];
			if (!pod_have(&P.s[i], e)) continue;
			snprintf(key, sizeof(key), "podcast:%s", e->id);
			snprintf(sub, sizeof(sub), "%s \xc2\xb7 podcast", P.s[i].title && *P.s[i].title ? P.s[i].title : "Podcasts");
			add(key, e->title ? e->title : "Episode", sub, e->when ? e->when : e->pub);
		}
	pod_free(&P);
	AbBook *b = NULL;
	int n = abook_load(&b);
	for (int i = 0; i < n; i++) {
		snprintf(key, sizeof(key), "abook:%s", b[i].id);
		snprintf(sub, sizeof(sub), "%s%saudiobook", b[i].author && *b[i].author ? b[i].author : "", b[i].author && *b[i].author ? " \xc2\xb7 " : "");
		add(key, b[i].title, sub, b[i].when);
	}
	if (b) abook_free(b, n);
}
/* (abook.h) KEY's transcript folder made, for the Agent's picker: 0 when it isn't on the Kindle */
int audio_transcript_dir(const char *key, char *dir, size_t n) {
	int ok = 0;
	if (!strncmp(key, "podcast:", 8)) {
		Pods P = {0};
		pod_load(&P);
		for (int i = 0; i < P.n && !ok; i++)
			for (int j = 0; j < P.s[i].nep && !ok; j++) {
				PodEp *e = &P.s[i].ep[j];
				if (strcmp(e->id, key + 8) || !pod_have(&P.s[i], e)) continue;
				char path[1200];
				pod_file(&P.s[i], e, path, sizeof(path));
				AbFile f = {path, e->title, e->ms > 0 ? e->ms : 0, 0};
				AbBook b = {.f = &f, .nf = 1, .ms = f.ms, .title = e->title, .author = P.s[i].title};
				ok = prep_book(&b, key, e->url, dir, n);
			}
		pod_free(&P);
		return ok;
	}
	AbBook *b = NULL;
	int nb = abook_load(&b);
	for (int i = 0; i < nb && !ok; i++)
		if (!strncmp(key, "abook:", 6) && !strcmp(b[i].id, key + 6)) ok = prep_book(&b[i], key, "", dir, n);
	if (b) abook_free(b, nb);
	return ok;
}
static void ai_go(const char *chat_name) {   /* open Agent chat about this recording (chat_name NULL = new chat) */
	char d[800];
	if (!ab_ai_dir(d, sizeof(d), 1)) { toast("Its transcript couldn't be set up"); return; }
	logm("audiobooks: AI: %s (%s%s%s)", ab_pb.title, d, chat_name ? ", thread " : "", chat_name ? (chat_name[0] ? chat_name : "current") : "");
	char title[300];
	snprintf(title, sizeof(title), "%s", ab_pb.title);
	audiobooks_ai(d, title, chat_name);
}

/* the AI card (always shown on AI button tap): transcript status/action (Transcribe, live progress, or Read + Redo)
 * above the episode/book's Agent chat threads with "+ New chat". */
#define AI_W 644.0
#define AI_TR_H 186.0
#define AI_CH_HEAD 84.0
#define AI_CROW 92.0
#define AI_EMPTY_H 74.0
#define AI_CPER (DH < 900 ? 2 : 4)
#define AI_CMAX 60
enum { HOT_AI_CARD = 1, HOT_AI_TRANSCRIBE, HOT_AI_READ, HOT_AI_REDO, HOT_AI_NEW, HOT_AI_PREV, HOT_AI_NEXT, HOT_AI_CHAT0 = 100 };
static char ai_d[800];
static ChatRef ai_chats[AI_CMAX];
static int ai_nchats, ai_cpage, ai_last_st = -1, ai_last_pct = -1;
static int ai_pages(void) { return ai_nchats ? (ai_nchats + AI_CPER - 1) / AI_CPER : 1; }
static int ai_shown(void) {
	int rem = ai_nchats - ai_cpage * AI_CPER;
	return rem > AI_CPER ? AI_CPER : rem > 0 ? rem : 0;
}
static void ai_geom(double *cx, double *cy, double *ch) {
	int pages = ai_pages(), shown = ai_shown();
	double list_h = ai_nchats > 0 ? shown * AI_CROW : AI_EMPTY_H;
	double foot = pages > 1 ? 70.0 : 16.0;
	*ch = AI_TR_H + AI_CH_HEAD + list_h + foot;
	*cx = (DW - AI_W) / 2;
	*cy = (DH - *ch) / 2;
	if (*cy < HEADER_H + 24) *cy = HEADER_H + 24;
}
static Rect ai_area(void) {
	double cx, cy, ch;
	ai_geom(&cx, &cy, &ch);
	return drect(cx - 8, cy - 8, AI_W + 20, ch + 20);
}
static void ai_when(long ts, char *o, size_t n) {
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
static void ai_refresh(void) {
	if (!ab_ai_dir(ai_d, sizeof(ai_d), 0)) ai_d[0] = 0;
	char key[900];
	chat_key_of(ai_d, key, sizeof(key));
	ai_nchats = ai_d[0] ? chat_list(key, ai_chats, AI_CMAX) : 0;
	if (ai_nchats > AI_CMAX) ai_nchats = AI_CMAX;
	if (ai_cpage >= ai_pages()) ai_cpage = ai_pages() - 1;
	if (ai_cpage < 0) ai_cpage = 0;
	int pct = 0;
	ai_last_st = ai_d[0] ? transcript_state(ai_d, &pct, NULL, 0) : TR_NONE;
	ai_last_pct = pct;
}
static void ai_enter(void) { ai_cpage = 0; ai_refresh(); }
static void ai_resume(void) { ai_refresh(); }
static void ai_tick(void) {
	ab_tick();
	if (!ai_d[0]) return;
	int pct = 0, st = transcript_state(ai_d, &pct, NULL, 0);
	if (st != ai_last_st || pct != ai_last_pct) {
		ai_last_st = st, ai_last_pct = pct;
		redraw(RD_FAST);
	}
}
static void ai_draw(void) {
	int pages = ai_pages();
	if (ai_cpage >= pages) ai_cpage = pages - 1;
	if (ai_cpage < 0) ai_cpage = 0;
	double cx, cy, ch;
	ai_geom(&cx, &cy, &ch);
	card_frame(cx, cy, AI_W, ch);
	hot_plain(HOT_AI_CARD, cx, cy, AI_W, ch);

	double tx = cx + 28, tw = AI_W - 56;
	char why[64] = "";
	int pct = 0, st = ai_d[0] ? transcript_state(ai_d, &pct, why, sizeof(why)) : TR_NONE;
	ai_last_st = st, ai_last_pct = pct;

	/* ---- Transcript section ---- */
	if (st == TR_DONE) {
		double rw = 104.0, rx = cx + AI_W - 28 - rw, ry = cy + 22;
		text_box(BOLD, 12.5, tx, ry, tw - rw - 16, 46, LEFT, BLACK, "Transcript");
		round_frame(rx, ry, rw, 44, 14, 2, BLACK);
		text_box(SEMI, 9, rx, ry, rw, 44, CENTRE, BLACK, "Redo");
		hot_shape(HOT_AI_REDO, rx - 8, ry - 8, rw + 16, 60, rx, ry, rw, 44, 14);
		button(HOT_AI_READ, tx, cy + 84, tw, 76, "Read transcript", 0);
	} else if (st == TR_RUNNING) {
		char head[96];
		if (pct > 0) snprintf(head, sizeof(head), "%s \xc2\xb7 %d%%", why[0] ? why : "Transcribing", pct);
		else snprintf(head, sizeof(head), "%s\xe2\x80\xa6", why[0] ? why : "Transcribing");
		text_box(BOLD, 12.5, tx, cy + 22, tw, 46, LEFT, BLACK, head);
		double py = cy + 88, fw = fmax(24.0, tw * (pct > 100 ? 100 : pct < 0 ? 0 : pct) / 100.0);
		round_rect(tx, py, tw, 16, 8, LIGHT);
		round_rect(tx, py, fw, 16, 8, BLACK);
		text_box(SANS, 9.5, tx, cy + 120, tw, 42, LEFT, DARK, "Working in the background \xe2\x80\x94 keep listening.");
	} else {
		text_box(BOLD, 12.5, tx, cy + 22, 220, 46, LEFT, BLACK, "Transcript");
		if (st == TR_FAILED) {
			char err[96];
			snprintf(err, sizeof(err), "%s", why[0] ? why : "Last attempt failed");
			fit_text(err, sizeof(err), SANS, 9, tw - 220);
			text_box(SANS, 9, tx + 220, cy + 24, tw - 220, 42, RIGHT, DARK, err);
		}
		button(HOT_AI_TRANSCRIBE, tx, cy + 84, tw, 76, "Transcribe", 0);
	}

	/* ---- Chats section ---- */
	double y0 = cy + AI_TR_H;
	hline(cx + 24, cx + AI_W - 24, y0, 1.5, LIGHT);
	double nw = 204.0;
	text_box(BOLD, 12.5, tx, y0 + 14, tw - nw - 16, 56, LEFT, BLACK, "Chats");
	small_button(HOT_AI_NEW, cx + AI_W - 28 - nw, y0 + 14, nw, 56, "+ New chat", 1);
	hline(cx + 24, cx + AI_W - 24, y0 + AI_CH_HEAD - 4, 1, LIGHT);

	double y = y0 + AI_CH_HEAD;
	if (ai_nchats == 0) {
		text_box(SANS, 9.5, tx, y + 8, tw, AI_EMPTY_H - 16, LEFT, GRAY,
			 ab_host ? "No chats about this episode yet" : "No chats about this book yet");
	} else {
		int i0 = ai_cpage * AI_CPER, shown = ai_shown();
		for (int k = 0; k < shown; k++) {
			const ChatRef *c = &ai_chats[i0 + k];
			if (k) hline(cx + 28, cx + AI_W - 28, y, 1, LIGHT);
			char ttl[200], w[48], sub[140];
			snprintf(ttl, sizeof(ttl), "%s", c->title[0] ? c->title : "(no question yet)");
			fit_text(ttl, sizeof(ttl), SEMI, 10.5, AI_W - 92);
			ai_when(c->when, w, sizeof(w));
			size_t sl = 0;
			sub[0] = 0;
			if (w[0]) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s", w);
			if (c->turns > 0) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s%d msg%s", sl ? " \xc2\xb7 " : "", c->turns, c->turns == 1 ? "" : "s");
			if (!strcmp(c->id, "held")) snprintf(sub + sl, sizeof(sub) - sl, "%sCurrent", sl ? " \xc2\xb7 " : "");
			text_box(SEMI, 10.5, cx + 30, y + 10, AI_W - 92, 40, LEFT, BLACK, ttl);
			text_box(SANS, 8.5, cx + 30, y + 50, AI_W - 92, 32, LEFT, GRAY, sub);
			text_box(SEMI, 12, cx + AI_W - 54, y, 32, AI_CROW, CENTRE, GRAY, "\xe2\x80\xba");
			hot(HOT_AI_CHAT0 + k, cx + 14, y + 4, AI_W - 28, AI_CROW - 8, 16);
			y += AI_CROW;
		}
		if (pages > 1) {
			hline(cx + 24, cx + AI_W - 24, y, 1, LIGHT);
			double fy = y + 8;
			if (ai_cpage > 0) small_button(HOT_AI_PREV, cx + 28, fy, 136, 52, "\xe2\x80\xb9 Prev", 0);
			char pg[24];
			snprintf(pg, sizeof(pg), "%d / %d", ai_cpage + 1, pages);
			text_box(SANS, 9, cx + 170, fy, AI_W - 340, 52, CENTRE, GRAY, pg);
			if (ai_cpage + 1 < pages) small_button(HOT_AI_NEXT, cx + AI_W - 28 - 136, fy, 136, 52, "Next \xe2\x80\xba", 0);
		}
	}
}
static void ai_start_transcribe(int redo) {
	if (wifi_held()) { toast("Wi-Fi is off: transcribing needs it"); return; }
	if (transcript_busy()) { toast("Another recording is being transcribed"); return; }
	char d[800], p[900];
	if (!ab_ai_dir(d, sizeof(d), 1)) { toast("Its transcript couldn't be set up"); return; }
	if (redo) {
		snprintf(p, sizeof(p), "%s/paper.md", d), unlink(p);
		snprintf(p, sizeof(p), "%s/sentences.tsv", d), unlink(p);
		snprintf(p, sizeof(p), "%s/status", d), unlink(p);
	}
	int r = transcript_start(d);
	if (r == TR_START_NOKEY) toast("Transcripts need ABVStudio's key");
	else if (r == TR_START_BUSY) toast("Another recording is being transcribed");
	ai_refresh();
	redraw(RD_FAST);
}
static void ai_event(const Ev *e) {
	int pages = ai_pages();
	if (e->type == EV_SWIPE) {
		if (e->dir == 'd') { pop(); return; }
		if (e->dir == 'l' && ai_cpage + 1 < pages) { ai_cpage++; redraw(RD_FAST); return; }
		if (e->dir == 'r' && ai_cpage > 0) { ai_cpage--; redraw(RD_FAST); return; }
		return;
	}
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_AI_CARD) return;
	if (h == HOT_AI_PREV && ai_cpage > 0) { ai_cpage--; redraw(RD_FAST); return; }
	if (h == HOT_AI_NEXT && ai_cpage + 1 < pages) { ai_cpage++; redraw(RD_FAST); return; }
	if (h == HOT_AI_TRANSCRIBE) { ai_start_transcribe(0); return; }
	if (h == HOT_AI_REDO) { ai_start_transcribe(1); return; }
	if (h == HOT_AI_READ) { pop(); push(&ab_transcript_screen); return; }
	if (h == HOT_AI_NEW) {
		if (wifi_held()) { toast("Wi-Fi is off: the AI needs it"); return; }
		pop();
		ai_go(NULL);
		return;
	}
	if (h >= HOT_AI_CHAT0 && h < HOT_AI_CHAT0 + AI_CPER) {
		int idx = ai_cpage * AI_CPER + (h - HOT_AI_CHAT0);
		if (idx >= 0 && idx < ai_nchats) {
			char name[40];
			snprintf(name, sizeof(name), "%s", ai_chats[idx].id);
			pop();
			ai_go(name);
			return;
		}
	}
	pop();
}
Screen ab_ai_screen = {.name = "audiobook_ai", .enter = ai_enter, .resume = ai_resume, .draw = ai_draw, .event = ai_event,
		       .tick = ai_tick, .overlay = 1, .area = ai_area, .blur = 1};
void ab_ai_tap(void) {
	char d[800];
	if (!audiobooks_ai || !ab_ai_dir(d, sizeof(d), 0)) return;
	push(&ab_ai_screen);
}
/* read-along transcript screen: groups sentences from sentences.tsv (falling back to paper.md) into timestamped
 * paragraphs (roughly every TR_PARA_S seconds), paged to fit. Underlines the active sentence with a partial refresh
 * and auto-advances pages while playing unless turned away manually. Tapping any sentence jumps playback there
 * (keeping the prior position as a return target). The header shows the now-playing pill with ⏯ and cover-to-player. */
#define TR_TOP (HEADER_H + 18)
#define PAGER_H_TR 74.0
#define TR_BOT (DH - PAGER_H_TR - 6)
#define TR_W (DW - 2 * MARGIN)
#define TR_PT 10.0
#define TR_PARA_S 45.0
#define TR_TIME_H 40.0
#define TR_GAP 18.0
#define HOT_TR_TEXT 900
typedef struct { double s; char *text; } TrSent;
typedef struct { int page; float x, y, w; int sent; const char *s; int n; } TrWord;   /* (S, N: its letters in the sentence) */
typedef struct { int page; float y; int sent; } TrHead;   /* a paragraph's time, over its first sentence */
static TrSent *trs;
static TrWord *trw;
static TrHead *trh;
static int ntrs, ntrw, ntrh, tr_page, tr_npages, tr_cur = -1, tr_follow = 1;
static void tr_free(void) {
	for (int i = 0; i < ntrs; i++) free(trs[i].text);
	free(trs), free(trw), free(trh);
	trs = NULL, trw = NULL, trh = NULL, ntrs = ntrw = ntrh = tr_npages = 0, tr_cur = -1;
}
static void tr_add_sent(double st, const char *t, int *cap) {
	if (ntrs == *cap) *cap = *cap ? *cap * 2 : 256, trs = realloc(trs, (size_t)*cap * sizeof(TrSent));
	trs[ntrs++] = (TrSent){st, strdup(t)};
}
static void tr_load(void) {   /* sentences.tsv (else paper.md's paragraphs, a sentence each), then the layout */
	tr_free();
	char d[800], p[900], line[4096];
	if (!ab_ai_dir(d, sizeof(d), 0)) return;
	int cap = 0;
	snprintf(p, sizeof(p), "%s/sentences.tsv", d);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if (t2 && t2[1]) tr_add_sent(atof(line), t2 + 1, &cap);
	}
	if (f) fclose(f);
	if (!ntrs) {
		snprintf(p, sizeof(p), "%s/paper.md", d);
		f = fopen(p, "r");
		while (f && fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\n")] = 0;
			char *e = strchr(line, ']');
			double st = line[0] == '[' && e ? transcript_time_of(line + 1) : -1;
			if (st >= 0) tr_add_sent(st, e[1] == ' ' ? e + 2 : e + 1, &cap);
		}
		if (f) fclose(f);
	}
	/* the layout: words in lines across the pages (a paragraph may go on over a page); each paragraph's time first */
	int wcap = 0, hcap = 0;
	double y = TR_TOP, lh = line_h(SANS, TR_PT) * 1.3, sp = text_w(SANS, TR_PT, " "), para = -1e9;
	int page = 0;
	for (int k = 0; k < ntrs; k++) {
		int head = trs[k].s - para >= TR_PARA_S;
		double x;
		if (head) {
			para = trs[k].s;
			if (k) y += TR_GAP;
			if (y + TR_TIME_H + lh > TR_BOT) page++, y = TR_TOP;
			if (ntrh == hcap) hcap = hcap ? hcap * 2 : 64, trh = realloc(trh, (size_t)hcap * sizeof(TrHead));
			trh[ntrh++] = (TrHead){page, (float)y, k};
			y += TR_TIME_H;
			x = MARGIN;
		} else x = ntrw && trw[ntrw - 1].sent == k - 1 ? trw[ntrw - 1].x + trw[ntrw - 1].w + sp : MARGIN, y = ntrw ? trw[ntrw - 1].y : y;
		if (!head && ntrw && trw[ntrw - 1].page != page) page = trw[ntrw - 1].page;
		for (const char *c = trs[k].text; *c;) {
			while (*c == ' ') c++;
			if (!*c) break;
			int n = (int)strcspn(c, " ");
			char w[256];
			snprintf(w, sizeof(w), "%.*s", n < 255 ? n : 255, c);
			double ww = text_w(SANS, TR_PT, w);
			if (x > MARGIN && x + ww > MARGIN + TR_W) x = MARGIN, y += lh;
			if (y + lh > TR_BOT) page++, y = TR_TOP;
			if (ntrw == wcap) wcap = wcap ? wcap * 2 : 1024, trw = realloc(trw, (size_t)wcap * sizeof(TrWord));
			trw[ntrw++] = (TrWord){page, (float)x, (float)y, (float)ww, k, c, n};
			x += ww + sp, c += n;
		}
		if (head || ntrw) y = ntrw ? trw[ntrw - 1].y : y;
		if (k + 1 < ntrs && trs[k + 1].s - para >= TR_PARA_S) y += lh;   /* (the paragraph ends: below its last line) */
	}
	tr_npages = ntrs ? page + 1 : 0;
}
static int tr_now(void) {   /* the sentence playing */
	double now = abook_elapsed(&ab_pb) / 1000;
	int k = 0;
	for (int i = 0; i < ntrs; i++) if (trs[i].s <= now + 0.05) k = i;
	return ntrs ? k : -1;
}
static int tr_page_of(int sent) {
	for (int i = 0; i < ntrw; i++) if (trw[i].sent == sent) return trw[i].page;
	return 0;
}
static void tr_enter(void) {
	tr_load();
	tr_cur = tr_now(), tr_follow = 1;
	tr_page = tr_cur >= 0 ? tr_page_of(tr_cur) : 0;
	ab_transcript_screen.tick_ms = 500;
}
static void tr_sent_box(int sent, double *y0, double *y1) {   /* its lines on this page (none: y1 < y0) */
	*y0 = 1e9, *y1 = -1e9;
	double lh = line_h(SANS, TR_PT) * 1.3;
	for (int i = 0; i < ntrw; i++)
		if (trw[i].sent == sent && trw[i].page == tr_page) {
			if (trw[i].y < *y0) *y0 = trw[i].y;
			if (trw[i].y + lh > *y1) *y1 = trw[i].y + lh;
		}
}
static void tr_draw(void) {
	clear_screen(WHITE);
	header("Transcript", NULL, 0);
	ab_draw_now("Transcript");   /* (⏯ in the top bar; its cover: the player) */
	if (!ntrs) { text_box(SANS, 10.5, MARGIN, TR_TOP + 60, TR_W, 50, CENTRE, DARK, "No transcript yet"); return; }
	for (int i = 0; i < ntrh; i++) {
		if (trh[i].page != tr_page) continue;
		char c[24];
		transcript_clock(trs[trh[i].sent].s, c, sizeof(c));
		text_box(SEMI, 9, MARGIN, trh[i].y, TR_W, TR_TIME_H, LEFT, DARK, c);
	}
	double asc = ascent(SANS, TR_PT), em = TR_PT * DDPI / 72.0;
	for (int i = 0; i < ntrw; i++) {
		if (trw[i].page != tr_page) continue;
		char w[256];
		snprintf(w, sizeof(w), "%.*s", trw[i].n < 255 ? trw[i].n : 255, trw[i].s);
		text(SANS, TR_PT, trw[i].x, trw[i].y, BLACK, w);
		if (trw[i].sent == tr_cur) {   /* the sentence playing: underlined, joined across the spaces on a line */
			double x1 = trw[i].x + trw[i].w;
			if (i + 1 < ntrw && trw[i + 1].sent == tr_cur && trw[i + 1].page == tr_page && trw[i + 1].y == trw[i].y) x1 = trw[i + 1].x;
			hline(trw[i].x, x1, trw[i].y + asc + em * 0.16, 2.5, BLACK);
		}
	}
	hot_plain(HOT_TR_TEXT, 0, TR_TOP, DW, TR_BOT - TR_TOP);
	pager(DH - PAGER_H_TR, tr_page, tr_npages);
}
static int tr_hit(double x, double y) {   /* the sentence under a tap on this page (-1 none) */
	double lh = line_h(SANS, TR_PT) * 1.3;
	int best = -1;
	double bd = 1e9;
	for (int i = 0; i < ntrw; i++) {
		if (trw[i].page != tr_page || y < trw[i].y - 6 || y > trw[i].y + lh + 6) continue;
		double dx = x < trw[i].x ? trw[i].x - x : x > trw[i].x + trw[i].w ? x - trw[i].x - trw[i].w : 0;
		if (dx < bd) bd = dx, best = trw[i].sent;
	}
	for (int i = 0; i < ntrh; i++)   /* (a paragraph's time: its first sentence) */
		if (trh[i].page == tr_page && y >= trh[i].y && y < trh[i].y + TR_TIME_H) return trh[i].sent;
	return bd < 60 ? best : -1;
}
static void tr_tick(void) {
	ab_tick_all();
	if (top() != &ab_transcript_screen || !ntrs) return;
	int now = tr_now();
	if (now == tr_cur) return;
	int was = tr_cur, followed = was < 0 || tr_page_of(was) == tr_page;
	tr_cur = now;
	if (tr_follow && followed && tr_page_of(now) != tr_page) {   /* (it read on past this page: the next one) */
		tr_page = tr_page_of(now);
		redraw(RD_FAST);
		return;
	}
	if (redraw_pending()) return;
	double a0, a1, b0, b1;   /* (only the old and the new sentence's lines refreshed, as Read Along's) */
	tr_sent_box(was, &a0, &a1), tr_sent_box(now, &b0, &b1);
	if (b0 < a0) a0 = b0;
	if (b1 > a1) a1 = b1;
	if (a1 < a0) return;
	ui_draw_now();
	update(drect(0, a0 - 4, DW, a1 - a0 + 8), WF_GL16, 0);
}
static void tr_event(const Ev *e) {
	int was = tr_page;
	if (pager_event(e, &tr_page, tr_npages, PG_WRAP | PG_POP)) {
		if (tr_page != was) tr_follow = tr_page == tr_page_of(tr_cur);   /* (turned away: it stops following; back: it follows) */
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK || e->hot == HOT_MINI) { pop(); return; }
	if (e->hot == HOT_MINI_PLAY) { ab_toggle_play_tap(); redraw(RD_FAST); return; }
	if (e->hot != HOT_TR_TEXT) return;
	int k = tr_hit(e->x, e->y);
	if (k < 0) return;
	logm("audiobooks: the transcript: from %.0f s", trs[k].s);
	tr_cur = k, tr_follow = 1;
	ab_play_at_s(&ab_pb, trs[k].s);   /* (stays here: read along) */
	redraw(RD_FAST);
}
static void tr_leave(void) { tr_free(); }
Screen ab_transcript_screen = {.name = "audiobook_transcript", .enter = tr_enter, .draw = tr_draw, .event = tr_event, .tick = tr_tick,
			       .leave = tr_leave};
