/*
 * reader_tts.c — Read Along TTS engine (cyberslate-tts IPC, Expressive prosody,
 * sentence highlighting, and background offline Studio chapter saver).
 */
#include "reader_int.h"

/* ---- Listen (reader_tts_cmd: the Kindle Basic 2024's cyberslate-tts) --------------------------------------------- */
const char *reader_tts_cmd;
Helper rd_tts_h = HELPER_INIT;   /* the voice program (cyberslate-tts): helper.c */
int rd_tts_ready;
char rd_tts_err[160];
typedef struct { int id, a, b, *off; } Unit;   /* words a..b-1, each one's byte offset in the text sent (-1: not said) */
#define MAXSENT 3
static Unit sent[MAXSENT];
static int nsent, next_word = -1, serial, unit_k;
int rd_cur_a = -1, rd_cur_b = -1;   /* the sentence being heard: underlined */

/* the layout whose words are cut into pieces: the open chapter's, or (wlay) a chapter being saved for offline */
static Layout *wlay;
static Layout *wl(void) { return wlay ? wlay : rd_rlay; }
int rd_lw(int i, LayoutWord *w) { return layout_word(wl(), i, w); }
int rd_said(const LayoutWord *w) { return !w->caption && !w->sup && w->s[0]; }
void rd_tts_send(const char *fmt, ...) {
	if (rd_tts_h.wfd < 0) return;
	char b[6000];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	helper_send(&rd_tts_h, b, (size_t)n);
}
/* Studio speech endpoint and key (voice.env, falling back to llm.env only when it points at ABVStudio) */
char rd_st_url[300], rd_st_key[200];
int rd_st_up = -1;      /* cloud status: -1 unknown, 0 unreachable, 1 ok */
int rd_studio_here(void) {
	if (rd_st_known >= 0) return rd_st_known && reader_tts_cmd;
	rd_st_url[0] = rd_st_key[0] = 0;
	abv_studio_key(rd_st_key, sizeof(rd_st_key));
	if (!secret_get("voice.env", "VOICE_URL", rd_st_url, sizeof(rd_st_url))) snprintf(rd_st_url, sizeof(rd_st_url), "https://api.abvstudio.net/v1/audio/speech");
	rd_st_known = rd_st_key[0] != 0;
	if (getenv("CYBERSLATE_READER_STUDIO")) rd_st_known = atoi(getenv("CYBERSLATE_READER_STUDIO"));
	return rd_st_known && reader_tts_cmd;
}
int rd_studio_on(void) { return rd_stv.on && rd_studio_here(); }
static void ofl_voice_gone(void);
void rd_tts_kill(void) {
	ofl_voice_gone();   /* (the book's saver: its queue went with the program) */
	rd_st_up = -1;
	helper_stop(&rd_tts_h);
	rd_tts_ready = 0, rd_out_state = -1;
}
/* the built-in voices: on the Basic, Joanna is Amazon's own and Salli is copied to CYBERSLATE_DIR/voices/english/ (her
 * .mpa, json and lex load in the Basic's engine); on the Oasis 3 it is the other way round (speak.c's voice_files
 * finds either). Selected by rs.voice (reader.conf's `voice` key). */
const char *const RD_VOICE_NAME[2] = {"Joanna", "Salli"};
int rd_salli_here(void) {   /* both voices, so a choice */
	char j[700], m[700];
	return voice_files(1, j, sizeof(j), m, sizeof(m)) && voice_files(0, j, sizeof(j), m, sizeof(m));
}
const char *rd_voice_name(void) { return rd_studio_on() ? rd_st_name(rd_stv.nar) : RD_VOICE_NAME[rd_rs.voice == 1 && rd_salli_here()]; }
int rd_narrator(void) { return rd_rs.voice == 1 && rd_salli_here(); }   /* 0 Joanna, 1 Salli */
/* the characters' voice (rs.chr: 0 Joanna, 1 Salli), and whether cyberslate-tts needs it loaded as its voice 1 (not the
 * narrator's). Either can be Deep (rs.ndeep, rs.cdeep): lowered by resampling to sound male, with Salli lowered
 * further because her base pitch is higher (0.78 still sounds female) */
int rd_chr_base(void) { return rd_rs.chr == 1 && rd_salli_here(); }   /* 0 Joanna, 1 Salli */
static const float DEEP[] = {0.78f, 0.70f};
int rd_dialog_voice2(void) { return rd_rs.expr && rd_salli_here() && rd_chr_base() != rd_narrator(); }
int rd_tts_spawn(void) {   /* the voice program, with a pipe each way (its stderr: our log's) */
	if (helper_running(&rd_tts_h)) return 1;
	rd_tts_kill();
	char vd[1400] = "";
	if (rd_studio_on()) {   /* (the book's saved audio: CYBERSLATE_HOME/voice/SHA/VOICE/HH/HASH.mp3, cyberslate-tts's) */
		snprintf(vd, sizeof(vd), "%s/voice", cs_home);
		mkdir(vd, 0755);
		snprintf(vd, sizeof(vd), "%s/voice/%s", cs_home, rd_rsha);
	}
	char sv[700], sa[700], jv[700], ja[700];
	voice_files(1, sv, sizeof(sv), sa, sizeof(sa));
	int n = rd_narrator(), k = 0;
	if (!voice_files(0, jv, sizeof(jv), ja, sizeof(ja))) n = 1;   /* (no Joanna here: Salli, whatever was picked) */
	const char *env[16];   /* (the voice program's settings: its environment) */
	env[k++] = "TTS_VOICE", env[k++] = n ? sv : jv, env[k++] = "TTS_ADDON", env[k++] = n ? sa : ja;
	if (rd_dialog_voice2()) env[k++] = "TTS_VOICE2", env[k++] = n ? jv : sv, env[k++] = "TTS_ADDON2", env[k++] = n ? ja : sa;
	if (vd[0]) env[k++] = "TTS_CLOUD_URL", env[k++] = rd_st_url, env[k++] = "TTS_CLOUD_KEY", env[k++] = rd_st_key, env[k++] = "TTS_CLOUD_DIR", env[k++] = vd;
	env[k] = NULL;
	char *const av[] = {(char *)reader_tts_cmd, NULL};
	if (!helper_start(&rd_tts_h, av, env)) return 0;
	helper_watch(&rd_tts_h, rd_tts_poll);
	logm("listen: %s started (pid %d)%s", reader_tts_cmd, (int)rd_tts_h.pid, vd[0] ? ", the Studio's voices" : "");
	return 1;
}

/* where a sentence ends: after a word ending in . ! ? or … (closing quotes and brackets after it don't count), not an
 * abbreviation or an initial, and not when the next word begins in lowercase (e.g., i.e.) */
int rd_ends_sentence(const char *s, const char *next) {
	size_t n = strlen(s);
	while (n > 0) {   /* closers: " ' ) ] and the curly quotes ” ’ » */
		unsigned char c = (unsigned char)s[n - 1];
		if (c == '"' || c == '\'' || c == ')' || c == ']') { n--; continue; }
		if (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 &&
		    ((unsigned char)s[n - 1] == 0x9D || (unsigned char)s[n - 1] == 0x99)) { n -= 3; continue; }
		if (n >= 2 && (unsigned char)s[n - 2] == 0xC2 && c == 0xBB) { n -= 2; continue; }
		break;
	}
	if (!n) return 0;
	int ell = n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0xA6;
	char c = s[n - 1];
	if (c != '.' && c != '!' && c != '?' && !ell) return 0;
	if (next && *next >= 'a' && *next <= 'z') return 0;
	if (c == '.') {
		static const char *ABBR[] = {"mr", "mrs", "ms", "dr", "st", "jr", "sr", "prof", "mt", "vs", "etc", "no", "vol", "ch",
					     "pp", "fig", "cf", "gen", "col", "capt", "lt", "sgt", "rev", "hon", NULL};
		size_t k = n - 1, b = 0;
		while (b < k && !((s[b] >= 'A' && s[b] <= 'Z') || (s[b] >= 'a' && s[b] <= 'z'))) b++;   /* (an opening quote) */
		if (k - b == 1 && s[b] >= 'A' && s[b] <= 'Z') return 0;   /* an initial: J. */
		char w[8];
		if (k - b < sizeof(w)) {
			for (size_t i = b; i < k; i++) w[i - b] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
			w[k - b] = 0;
			for (int i = 0; ABBR[i]; i++)
				if (!strcmp(w, ABBR[i])) return 0;
		}
	}
	return 1;
}
static int ends_clause(const char *s) {   /* , ; : or a dash at the end: where a long sentence may be cut */
	size_t n = strlen(s);
	if (!n) return 0;
	char c = s[n - 1];
	return c == ',' || c == ';' || c == ':' ||
	       (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0x94);
}
/* ---- Expressive: each piece read with its own pace, loudness, pitch and pause.
 * The engine's neural voice takes only pace and loudness (pitch_factor and SSML prosody are ignored), so pitch is
 * cyberslate-tts's own resampling (`sayx`). Dialogue is split from its tags at quotation marks and read in the characters'
 * voice or spoken tone (expr_of); headings are slower with a long pause; pauses: 0.09 s at a quote's edge, 0.22 s
 * between sentences, 0.55 s between paragraphs, 0.9 s after a heading, 1.1 s at a scene break (a skipped wordless
 * block), 1.2 s at a chapter's end; speech with "!" is louder, quicker and higher, "?" louder and higher. Off: plain
 * `say`. */
static int is_open_q(const char *s) {   /* the word starts a quotation: " “ « */
	return s[0] == '"' || ((unsigned char)s[0] == 0xE2 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x9C) ||
	       ((unsigned char)s[0] == 0xC2 && (unsigned char)s[1] == 0xAB);
}
static int is_close_q(const char *s) {   /* the word ends one (punctuation after the mark allowed): " ” » */
	size_t n = strlen(s);
	while (n && strchr(".,;:!?)", s[n - 1])) n--;
	if (!n) return 0;
	if (s[n - 1] == '"') return n > 1 || !is_open_q(s);
	return (n >= 3 && (unsigned char)s[n - 3] == 0xE2 && (unsigned char)s[n - 2] == 0x80 && (unsigned char)s[n - 1] == 0x9D) ||
	       (n >= 2 && (unsigned char)s[n - 2] == 0xC2 && (unsigned char)s[n - 1] == 0xBB);
}
static int in_quote_at(int a) {   /* inside a quotation at word A (its block read from the start) */
	LayoutWord w;
	if (!rd_lw(a, &w)) return 0;
	int blk = w.blk, i = a, q = 0;
	while (i > 0 && rd_lw(i - 1, &w) && w.blk == blk) i--;
	for (; i < a && rd_lw(i, &w); i++) {
		if (is_open_q(w.s)) q = 1;
		if (is_close_q(w.s)) q = 0;
	}
	return q;
}
typedef struct { float rate, vol, pitch; int pause, voice, speech, head; } Expr;   /* voice: 0 the narrator's, 1 the second
										    * loaded; speech: inside quotation marks; head: a heading */
/* the piece's settings. Narration stays steady (per-sentence pitch/pace jitter sounds unnatural over long passages).
 * Speech (inside quotation marks) uses the Voice panel's Characters voice (Joanna | Salli, Deep or not), or when that
 * matches the narrator, a spoken tone (~6% deeper, slightly slower; uniform since speaker identity isn't known
 * reliably). Only speech lifts for "!" and "?". Deep uses resampling (DEEP[]). */
static void expr_of(int a, int b, Expr *e) {
	LayoutWord w, first, last, nx;
	int nw = layout_nwords(wl()), fi = -1, li = -1;
	for (int i = a; i < b && rd_lw(i, &w); i++) if (rd_said(&w)) { if (fi < 0) fi = i; li = i; }
	*e = (Expr){1, 1, 1, 220, 0, 0, 0};
	if (fi < 0 || !rd_lw(fi, &first) || !rd_lw(li, &last)) return;
	int head = first.kind >= BK_H1 && first.kind <= BK_H6, q = in_quote_at(fi) || is_open_q(first.s);
	int chap_end = b >= nw || !rd_lw(b, &nx), blk_end = chap_end || nx.blk != first.blk;
	int skipped = !chap_end && nx.blk > first.blk + 1, sent_end = rd_ends_sentence(last.s, blk_end ? NULL : nx.s);
	const char *t = last.s + strlen(last.s);
	int excl = 0, ques = 0;
	for (const char *c = last.s; c < t; c++) excl |= *c == '!', ques |= *c == '?';
	float np = rd_rs.ndeep ? DEEP[rd_narrator()] : 1, nr = rd_rs.ndeep ? 0.97f : 1;   /* (the narrator's pitch and pace) */
	e->pitch = np, e->rate = nr;
	e->head = head, e->speech = q && !head;
	if (head) e->rate = 0.88f * nr;
	else if (q) {
		int c = rd_chr_base();
		e->voice = rd_dialog_voice2();
		if (c == rd_narrator() && rd_rs.cdeep == rd_rs.ndeep) e->pitch = 0.94f * np, e->rate = 0.98f * nr;   /* its spoken tone */
		else e->pitch = rd_rs.cdeep ? DEEP[c] : 1, e->rate = rd_rs.cdeep ? 0.97f : 1;                    /* another voice */
		if (excl) e->vol = 1.15f, e->rate *= 1.03f, e->pitch *= 1.04f;
		else if (ques) e->vol = 1.05f, e->pitch *= 1.02f;
	}
	e->pause = chap_end ? 1200 : skipped ? 1100 : head ? 900 : blk_end ? 550 : sent_end ? 220 : 90;
}

/* the next sentence from word A: its end (exclusive), the text in OUT, each word's offset in OFF (b - a of them).
 * Expressive: a quotation's edges end a piece too (the dialogue apart from its "she said": its own tone or voice) */
static int unit_build(int a, char *out, size_t on, int **off) {
	int nw = layout_nwords(wl()), b = a, said_n = 0;
	LayoutWord w, wn;
	if (!rd_lw(a, &w)) return a;
	int blk = w.blk;
	for (; b < nw && rd_lw(b, &w) && w.blk == blk; b++) {
		int has_next = rd_lw(b + 1, &wn) && wn.blk == blk;
		if (rd_rs.expr && b > a && said_n && is_open_q(w.s)) break;   /* (a quotation starts) */
		if (rd_said(&w)) said_n++;
		if (rd_rs.expr && rd_said(&w) && is_close_q(w.s) && has_next) { b++; break; }   /* (and ends) */
		if (rd_said(&w) && rd_ends_sentence(w.s, has_next ? wn.s : NULL)) { b++; break; }
		if (said_n >= 45 && ends_clause(w.s)) { b++; break; }   /* (a long one in parts: the voice starts sooner) */
		if (said_n >= 80) { b++; break; }
	}
	*off = malloc(sizeof(int) * (size_t)(b - a + 1));
	size_t k = 0;
	out[0] = 0;
	for (int i = a; i < b; i++) {
		(*off)[i - a] = -1;
		if (!rd_lw(i, &w) || !rd_said(&w)) continue;
		size_t len = strlen(w.s);
		if (k + len + 3 >= on) break;
		if (k && w.gap) out[k++] = ' ';
		(*off)[i - a] = (int)k;
		for (size_t j = 0; j < len; j++) out[k++] = w.s[j] == '\n' || w.s[j] == '\t' ? ' ' : w.s[j];
	}
	/* a heading or a list item without its own full stop: one, so the voice pauses after it */
	if (k && !strchr(".!?:;", out[k - 1]) && (b >= nw || !rd_lw(b, &wn) || wn.blk != blk)) out[k++] = '.';
	out[k] = 0;
	return b;
}
static void unit_drop(int i) {
	free(sent[i].off);
	memmove(&sent[i], &sent[i + 1], sizeof(Unit) * (size_t)(nsent - i - 1));
	nsent--;
}
/* a piece in the Studio's voices: the characters' inside quotation marks (Expressive), else the narrator's; headings a
 * little slower. The rest of the Expr is the Kindle's own voice's, should the Studio not answer */
static const char *studio_voice(const Expr *e) { return rd_rs.expr && e->speech ? rd_stv.chr : rd_stv.nar; }
static void studio_expr(int a, int b, Expr *e) {
	expr_of(a, b, e);
	if (!rd_rs.expr) e->voice = 0, e->rate = e->vol = e->pitch = 1;   /* (as the engine reads; the pauses stay) */
}
/* the read-ahead (the Studio's voices): the FA_PIECES pieces after those with the voice are asked for ahead of it
 * (cyberslate-tts's `fetch`: saved, not played), so a gap in the Wi-Fi or a slow answer is not heard, and the radio works
 * in bursts. fa_word: the first word not asked for yet; fa_n: pieces asked for and not yet with the voice */
#define FA_PIECES 24
static int fa_word = -1, fa_n;
static void fetch_ahead(void) {
	if (!rd_studio_on() || next_word < 0) return;
	int nw = layout_nwords(rd_rlay);
	if (fa_word < next_word) fa_word = next_word, fa_n = 0;
	static char text[5000];
	while (fa_n < FA_PIECES && fa_word < nw) {
		int *off, b = unit_build(fa_word, text, sizeof(text), &off);
		free(off);
		if (b <= fa_word) break;
		if (text[0]) {
			Expr e;
			studio_expr(fa_word, b, &e);
			rd_tts_send("fetch %s %s", studio_voice(&e), text);
		}
		fa_word = b, fa_n++;
	}
}
static void listen_fill(void) {   /* keep MAXSENT sentences with the voice */
	if (!rd_tts_ready || rd_listening == 0 || !rd_rlay) return;
	static char text[5000];
	while (nsent < MAXSENT && next_word >= 0 && next_word < layout_nwords(rd_rlay)) {
		Unit *u = &sent[nsent];
		u->a = next_word;
		u->b = unit_build(next_word, text, sizeof(text), &u->off);
		if (u->b <= u->a) { free(u->off); next_word = -1; break; }
		next_word = u->b < layout_nwords(rd_rlay) ? u->b : -1;
		int any = 0;
		for (int i = 0; i < u->b - u->a; i++) any |= u->off[i] >= 0;
		if (!any) { free(u->off); continue; }   /* (nothing to say: a note mark alone) */
		u->id = serial * 10000 + (unit_k++ % 10000);
		nsent++;
		if (fa_n > 0 && u->a < fa_word) fa_n--;   /* (one of the read-ahead's is with the voice now) */
		Expr e;
		if (rd_studio_on()) {
			studio_expr(u->a, u->b, &e);
			rd_tts_send("sayc %d %d %.3f %.2f %.3f %d %s %.2f %s", u->id, e.voice, e.rate, e.vol, e.pitch, e.pause, studio_voice(&e),
				 rd_rs.expr && e.head ? 0.88 : 1.0, text);
		} else if (rd_rs.expr) {
			expr_of(u->a, u->b, &e);
			rd_tts_send("sayx %d %d %.3f %.2f %.3f %d %s", u->id, e.voice, e.rate, e.vol, e.pitch, e.pause, text);
		} else rd_tts_send("say %d %s", u->id, text);
	}
	fetch_ahead();
}
int rd_page_first_word(int page) {   /* the first word said on PAGE (1-based), else the next after it */
	LayoutWord w;
	for (int i = 0; rd_lw(i, &w); i++)
		if (w.page >= page && rd_said(&w)) return i;
	return -1;
}
void rd_lp_set(int word) {   /* Listen's place := the sentence beginning at WORD */
	LayoutWord w, x;
	if (word < 0 || !rd_lw(word, &w)) return;
	int i = word, k = 0;
	while (i > 0 && rd_lw(i - 1, &x) && x.blk == w.blk) i--, k++;
	rd_lp_ch = rd_rchapter, rd_lp_blk = w.blk, rd_lp_wi = k;
}
int rd_lp_word(void) {   /* Listen's place in this layout (-1: none, or another chapter) */
	if (rd_lp_ch != rd_rchapter || rd_lp_blk < 0 || rd_lp_wi < 0) return -1;
	LayoutWord w;
	int k = 0;
	for (int i = 0; rd_lw(i, &w); i++) {
		if (w.blk > rd_lp_blk) break;
		if (w.blk == rd_lp_blk && k++ == rd_lp_wi) return i;
	}
	return -1;
}
void rd_listen_restart(int word) {   /* forget what the voice has and read from WORD */
	rd_tts_send("stop");
	if (rd_studio_on()) rd_tts_send("fetchstop");
	fa_word = -1, fa_n = 0;
	while (nsent) unit_drop(0);
	serial++, unit_k = 0, next_word = word, rd_cur_a = rd_cur_b = -1;
	if (rd_listening == 2) rd_tts_send("pause");   /* `stop` unpauses cyberslate-tts; re-pause so page turns, skips or
						 * speed/voice changes while paused wait for Play */
	rd_pl_light_sync();
	listen_fill();
}
void rd_listen_from_page(void) { rd_listen_restart(rd_page_first_word(rd_rpage + 1)); }
void rd_listen_start(void) {
	if (!reader_tts_cmd || !rd_rlay) return;
	audio_claim("reader", AUDIO_READER);
	rd_set_foot(1);   /* (before listening: the same paragraph on a page with room for the footer's controls) */
	rd_tts_err[0] = 0;
	if (!rd_tts_spawn()) { snprintf(rd_tts_err, sizeof(rd_tts_err), "The voice didn't start"); return; }
	rd_listening = 1;
	rd_rz_sess.kindle_sleeping = 0;
	player_now_playing("reader", rd_rsha, rd_rtitle, reader_author, reader_cover);   /* (the last played: the control center, the headphones) */
	rd_ofl_listen();   /* (the voice program is Listen's now: it stays when a saving ends) */
	reader_screen.tick_ms = 100;
	rd_pl_light_sync();
	/* resume where Listen stopped if that sentence is on this page; otherwise start from this page's top */
	int w = rd_lp_word();
	LayoutWord x;
	/* also allow a sentence that began on the preceding page if the view hasn't moved since stopping */
	int here = w >= 0 && rd_lw(w, &x) && (x.page == rd_rpage + 1 || (rd_lp_view == rd_rpage + 1 && x.page == rd_rpage));
	if (here) rd_listen_restart(w);
	else rd_listen_from_page();
	logm("listen: from chapter %d page %d (%s) at %.2fx", rd_rchapter + 1, rd_rpage + 1, here ? "where it stopped" : "its top",
	     PLAYER_RATES[rd_rs.rate]);
	if (rd_out_state == 0) {   /* (no headphones, known already: ready and paused, the card says why) */
		rd_tts_send("pause");
		rd_listening = 2, rd_out_want = 1;
		rd_pl_light_sync();
		rd_out_card(0);
	}
}
void rd_listen_stop(void) {
	if (!rd_listening) return;
	rd_tts_send("stop");
	if (rd_studio_on()) rd_tts_send("fetchstop");
	fa_word = -1, fa_n = 0;
	while (nsent) unit_drop(0);
	rd_listening = 0, rd_cur_a = rd_cur_b = -1, next_word = -1, rd_out_want = 0;
	reader_screen.tick_ms = 0;
	rd_lp_view = rd_rpage + 1;
	rd_pl_light_sync();
	logm("listen: stopped");
}
/* (cyberslate.h) a call or a recording is about to use the headset: Listen stops (its place kept so Listen can resume
 * from it) and the voice program ends to close its audio stream (an open stream keeps A2DP active, blocking SCO) */
void reader_release(void) {
	if (!helper_running(&rd_tts_h)) return;
	logm("listen: let go of the audio (a call or a recording)");
	if (rd_listening) rd_listen_stop();
	rd_tts_kill();
}
void rd_listen_pause(int on) {
	if (!rd_listening || (rd_listening == 2) == on) return;
	if (!on && rd_out_state == 0) { rd_out_want = 1; rd_out_card(0); return; }   /* (nothing to hear it with: the card) */
	if (!on) audio_claim("reader", AUDIO_READER);
	rd_tts_send(on ? "pause" : "resume");
	rd_listening = on ? 2 : 1;
	if (!on) rd_rz_sess.kindle_sleeping = 0;
	rd_pl_light_sync();
}
void rd_listen_rate(int d) {   /* a step slower or faster; re-read from the word being heard */
	int r = rd_rs.rate + d;
	if (r < 0 || r >= PLAYER_NRATES) return;
	rd_rs.rate = r;
	rd_save_settings();
	rd_tts_send("rate %.2f", PLAYER_RATES[rd_rs.rate]);
	if (rd_listening) rd_listen_restart(rd_cur_a >= 0 ? rd_cur_a : rd_page_first_word(rd_rpage + 1));
}

void rd_voice_changed(void) {   /* the voices changed (narrator, dialogue): a new voice program, from the sentence heard */
	rd_save_settings();
	logm("listen: expressive %d, narrator %s%s, characters %s%s", rd_rs.expr, rd_voice_name(), rd_rs.ndeep ? " deep" : "",
	     RD_VOICE_NAME[rd_chr_base()], rd_rs.cdeep ? " deep" : "");
	int was = rd_listening, w = rd_cur_a >= 0 ? rd_cur_a : rd_page_first_word(rd_rpage + 1);
	if (rd_listening) rd_listen_stop();
	rd_tts_kill();
	rd_ofl_load();   /* (the saved chapters are per choice of voices) */
	if (was) {
		rd_lp_set(w), rd_lp_view = rd_rpage + 1;
		rd_listen_start();
	}
}

/* ---- saving a book for offline playback -------------------------------------------------------------------------
 * The Voice panel's Save this book: every chapter, from the one being read and round, is laid out (its own layout: the
 * open chapter's changes under the reader's hands), cut into the very pieces Listen would say (unit_build: a piece's
 * saved audio is found by its voice and its text) and handed to cyberslate-tts's `save` queue, 120 pieces at a time; its
 * `saved DONE REFUSED LEFT` lines say how far it is. A chapter whose pieces are all in is marked in books/SHA.voice, a
 * line per choice of voices: "NARRATOR CHARACTERS EXPRESSIVE WANT 0110…" (a character per chapter). WANT: asked for
 * and not finished, so it goes on by itself whenever the voice runs for this book (Listen); alone it runs while the
 * book stays open, the Kindle kept awake, and the voice program ends with it. The audio is CYBERSLATE_HOME/voice/SHA/
 * (all voices; ~16 kB a second of speech); Delete removes it all */
RdOfl rd_ofl = {.ch = -1, .kb = -1};
static void ofl_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.voice", cs_home, rd_rsha); }
static void ofl_key(char *k, size_t n) { snprintf(k, n, "%s %s %d ", rd_stv.nar, rd_stv.chr, rd_rs.expr); }
static char *ofl_file(size_t *cap) {   /* the .voice file (malloc'd, "" if none): a few lines of nchapters + ~60 */
	*cap = 8 * ((size_t)rd_nchapters + 200) + 1;
	char p[1400], *b = malloc(*cap);
	ofl_path(p, sizeof(p));
	if (b && read_file(p, b, *cap) <= 0) b[0] = 0;
	return b;
}
void rd_ofl_load(void) {   /* this book's line for the voices chosen */
	free(rd_ofl.done);
	rd_ofl.done = malloc((size_t)rd_nchapters + 1);
	rd_ofl.want = 0;
	if (!rd_ofl.done) return;
	memset(rd_ofl.done, '0', (size_t)rd_nchapters);
	rd_ofl.done[rd_nchapters] = 0;
	char key[160];
	size_t cap, kl;
	ofl_key(key, sizeof(key));
	kl = strlen(key);
	char *b = ofl_file(&cap);
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		if (!strncmp(l, key, kl)) {
			rd_ofl.want = l[kl] == '1';
			const char *m = l[kl] && l[kl + 1] == ' ' ? l + kl + 2 : "";
			for (int i = 0; i < rd_nchapters && (m[i] == '0' || m[i] == '1'); i++) rd_ofl.done[i] = m[i];
		}
		l = e ? e + 1 : NULL;
	}
	free(b);
}
static void ofl_store(void) {   /* our line rewritten, the other voices' kept (the newest 6) */
	if (!rd_ofl.done || !rd_rsha[0]) return;
	rd_books_dir();
	char key[160], p[1400];
	size_t cap, kl, k = 0;
	ofl_key(key, sizeof(key));
	kl = strlen(key);
	char *b = ofl_file(&cap), *o = malloc(cap + (size_t)rd_nchapters + 200);
	if (!b || !o) { free(b), free(o); return; }
	int lines = 0;
	for (char *l = b; *l; l++) lines += *l == '\n';
	for (char *l = b; l && *l;) {
		char *e = strchr(l, '\n');
		size_t n = e ? (size_t)(e - l) + 1 : strlen(l);
		if (strncmp(l, key, kl) && lines-- <= 6 && e) memcpy(o + k, l, n), k += n;
		l = e ? e + 1 : NULL;
	}
	k += (size_t)sprintf(o + k, "%s%d %s\n", key, rd_ofl.want, rd_ofl.done);
	o[k] = 0;
	ofl_path(p, sizeof(p));
	write_file(p, o);
	free(b), free(o);
}
int rd_ofl_all(void) {   /* every chapter with text is saved */
	if (!rd_ofl.done || !rd_csize) return 0;
	for (int i = 0; i < rd_nchapters; i++)
		if (rd_csize[i] > 0 && rd_ofl.done[i] != '1') return 0;
	return rd_nchapters > 0;
}
double rd_ofl_frac(void) {   /* how much of the book is saved, by the chapters' sizes */
	if (!rd_ofl.done || !rd_csize || !rd_ctotal) return 0;
	double d = 0;
	for (int i = 0; i < rd_nchapters; i++)
		if (rd_ofl.done[i] == '1') d += rd_csize[i];
	if (rd_ofl.on && rd_ofl.lay && rd_ofl.pieces > 0 && rd_ofl.done[rd_ofl.ch] != '1') {
		double g = (double)(rd_ofl.count - rd_ofl.base) / rd_ofl.pieces;
		d += rd_csize[rd_ofl.ch] * (g < 0 ? 0 : g > 1 ? 1 : g);
	}
	return d / rd_ctotal;
}
static void ofl_unfeed(void) {   /* nothing is with the voice program (any more): the chapter is fed again from its start */
	layout_free(rd_ofl.lay), rd_ofl.lay = NULL;
	rd_ofl.synced = 0;
	rd_ofl.word = rd_ofl.nw = rd_ofl.pieces = rd_ofl.fed = rd_ofl.base = rd_ofl.count = rd_ofl.left = 0;
}
static void ofl_voice_gone(void) {   /* (tts_kill) it goes on, if still wanted, when the voice next says `ready` */
	ofl_unfeed();
	rd_ofl.on = rd_ofl.own = 0;
}
void rd_ofl_listen(void) { rd_ofl.own = 0; }
static void ofl_savestop(void) {   /* the voice's save queue emptied; its counts are ours again from its answer on */
	ofl_unfeed();
	rd_tts_send("savestop");
}
static void ofl_step(void) {   /* what's next: a chapter finished, the next laid out, more pieces fed */
	if (!rd_ofl.on || !rd_tts_ready || !rd_ofl.done) return;
	static char text[5000];
	for (;;) {
		if (rd_ofl.lay && rd_ofl.word >= rd_ofl.nw && rd_ofl.count >= rd_ofl.fed) {   /* all of the chapter's pieces are in */
			rd_ofl.done[rd_ofl.ch] = '1';
			logm("listen: offline: chapter %d of %d saved (%d pieces)", rd_ofl.ch + 1, rd_nchapters, rd_ofl.pieces);
			layout_free(rd_ofl.lay), rd_ofl.lay = NULL;
			ofl_store();
		}
		if (rd_ofl.lay) break;
		int ch = -1;
		for (int k = 0; k < rd_nchapters && ch < 0; k++) {   /* from the chapter being read (then the one last fed), round */
			int c = ((rd_ofl.ch >= 0 ? rd_ofl.ch : rd_rchapter) + k) % rd_nchapters;
			if (rd_csize[c] > 0 && rd_ofl.done[c] != '1') ch = c;
		}
		if (ch < 0) {   /* the book is saved */
			rd_ofl.on = rd_ofl.want = 0, rd_ofl.kill_due = 1, rd_ofl.kb = -1;
			snprintf(rd_ofl.note, sizeof(rd_ofl.note), "Saved");
			ofl_savestop();
			ofl_store();
			logm("listen: offline: the book is saved (%s, %s)", rd_stv.nar, rd_stv.chr);
			return;
		}
		char p[1400];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rd_rdir, ch + 1);
		Chapter *c = chapter_load(p);
		LayoutOpts o;
		rd_layout_opts(&o);
		rd_ofl.ch = ch, rd_ofl.lay = c ? layout_chapter(c, &o) : NULL;
		chapter_free(c);
		if (!rd_ofl.lay) { rd_ofl.done[ch] = '1'; continue; }   /* (unreadable: nothing of it to save) */
		rd_ofl.word = rd_ofl.pieces = 0, rd_ofl.nw = layout_nwords(rd_ofl.lay), rd_ofl.base = rd_ofl.fed;
		wlay = rd_ofl.lay;
		for (int a = 0; a < rd_ofl.nw;) {
			int *off, b = unit_build(a, text, sizeof(text), &off);
			free(off);
			if (b <= a) break;
			rd_ofl.pieces += text[0] != 0, a = b;
		}
		wlay = NULL;
	}
	if (rd_ofl.left > 40) return;   /* (enough with the voice program for now) */
	int n = 0;
	wlay = rd_ofl.lay;
	while (n < 120 && rd_ofl.word < rd_ofl.nw) {
		int *off, b = unit_build(rd_ofl.word, text, sizeof(text), &off);
		free(off);
		if (b <= rd_ofl.word) { rd_ofl.word = rd_ofl.nw; break; }
		if (text[0]) {
			Expr e;
			studio_expr(rd_ofl.word, b, &e);
			rd_tts_send("save %s %s", studio_voice(&e), text);
			n++;
		}
		rd_ofl.word = b;
	}
	wlay = NULL;
	rd_ofl.fed += n, rd_ofl.left += n;
}
void rd_ofl_start(void) {   /* Save this book */
	if (!rd_studio_on() || !rd_ofl.done || rd_ofl.on) return;
	int own = rd_tts_h.rfd < 0 || rd_ofl.own;
	if (!rd_tts_spawn()) { snprintf(rd_ofl.note, sizeof(rd_ofl.note), "The voice didn't start"); return; }
	rd_ofl.on = rd_ofl.want = 1, rd_ofl.own = own, rd_ofl.note[0] = 0, rd_ofl.kill_due = 0;
	ofl_store();
	reader_screen.tick_ms = 100;   /* (the voice's lines are read on the tick, listening or not) */
	ofl_savestop();
	logm("listen: offline: saving the book (%s, %s; %.0f%% so far)", rd_stv.nar, rd_stv.chr, rd_ofl_frac() * 100);
	ofl_step();
}
void rd_ofl_stop(int forget) {   /* stop saving (FORGET clears ofl.want so it won't auto-resume), e.g. on pause or voice change */
	if (rd_ofl.on) logm("listen: offline: stopped at %.0f%%", rd_ofl_frac() * 100), ofl_savestop();
	ofl_unfeed();
	rd_ofl.on = 0, rd_ofl.kill_due = 1;
	if (forget && rd_ofl.want) rd_ofl.want = 0, ofl_store();
}
void rd_ofl_delete(void) {   /* the book's saved audio, every voice's */
	rd_ofl_stop(1);
	char c[1500];
	snprintf(c, sizeof(c), "rm -rf '%s/voice/%s'", cs_home, rd_rsha);
	run_bg(c);
	ofl_path(c, sizeof(c));
	unlink(c);
	if (rd_ofl.done) memset(rd_ofl.done, '0', (size_t)rd_nchapters);
	rd_ofl.kb = 0, rd_ofl.note[0] = 0;
	logm("listen: offline: the book's saved audio deleted");
}
void rd_ofl_close(void) {   /* the book is closed */
	ofl_unfeed();
	free(rd_ofl.done), rd_ofl.done = NULL;
	rd_ofl.on = rd_ofl.want = rd_ofl.own = rd_ofl.kill_due = 0, rd_ofl.ch = -1, rd_ofl.kb = -1, rd_ofl.note[0] = 0;
}
void rd_ofl_tick(void) {   /* (the page's and the panels' ticks, after the voice's lines) */
	if (rd_ofl.kill_due) {
		rd_ofl.kill_due = 0;
		if (rd_ofl.own && !rd_listening && !rd_ofl.on && rd_tts_h.rfd >= 0) rd_tts_kill(), logm("listen: offline: the voice program ended");
	}
	if (!rd_ofl.on) return;
	keep_awake();   /* (it may run for half an hour untouched) */
	ofl_step();
}
void rd_stv_changed(void) {   /* another of the Studio's voices: read on in it from the sentence heard */
	rd_save_stv();
	rd_ofl_stop(0);   /* (a book is saved in the voices it was asked in) */
	rd_ofl_load();
	logm("listen: the Studio's voices: narrator %s, characters %s", rd_stv.nar, rd_stv.chr);
	if (rd_listening) rd_listen_restart(rd_cur_a >= 0 ? rd_cur_a : rd_page_first_word(rd_rpage + 1));
}

/* the underline: under each word of the sentence on this page, joined across the spaces on a line */
static void unit_box(int a, int b, double *x0, double *y0, double *x1, double *y1) {   /* its extent on this page */
	LayoutWord w;
	*x0 = *y0 = 1e9, *x1 = *y1 = -1e9;
	for (int i = a; i < b && rd_lw(i, &w); i++) {
		if (w.page != rd_rpage + 1) continue;
		double tw = text_w(w.font, w.pt, w.s), lh = line_h(w.font, w.pt) * 1.25;
		if (w.x < *x0) *x0 = w.x;
		if (w.x + tw > *x1) *x1 = w.x + tw;
		if (w.y < *y0) *y0 = w.y;
		if (w.y + lh > *y1) *y1 = w.y + lh;
	}
}
void rd_draw_underline(void) {
	if (rd_cur_a < 0) return;
	LayoutWord w, n;
	for (int i = rd_cur_a; i < rd_cur_b && rd_lw(i, &w); i++) {
		if (w.page != rd_rpage + 1 || !rd_said(&w)) continue;
		double em = w.pt * DDPI / 72.0, y = w.y + ascent(w.font, w.pt) + em * 0.16, x1 = w.x + text_w(w.font, w.pt, w.s);
		if (i + 1 < rd_cur_b && rd_lw(i + 1, &n) && n.page == w.page && fabs(n.y - w.y) < 1 && n.x > x1) x1 = n.x;   /* (the space) */
		hline(w.x, x1, y, 2.5, BLACK);
	}
}
static void listen_show(int old_a, int old_b) {   /* the underline moved: refresh its lines (old and new) only */
	if (top() != &reader_screen || redraw_pending()) return;
	double x0, y0, x1, y1, a0, b0, a1, b1;
	unit_box(rd_cur_a, rd_cur_b, &x0, &y0, &x1, &y1);
	unit_box(old_a, old_b, &a0, &b0, &a1, &b1);
	if (a0 < x0) x0 = a0;
	if (b0 < y0) y0 = b0;
	if (a1 > x1) x1 = a1;
	if (b1 > y1) y1 = b1;
	if (x1 < x0) return;   /* (neither is on this page) */
	ui_draw_now();
	update(drect(0, y0 - 4, DW, y1 - y0 + 8), WF_GL16, 0);
}
static int unit_of(int id) {
	for (int i = 0; i < nsent; i++)
		if (sent[i].id == id) return i;
	return -1;
}
static void show_page_of(int word) {   /* the voice reached a word on another page: that page */
	LayoutWord w;
	if (!rd_lw(word, &w) || w.page == rd_rpage + 1) return;
	rd_set_page(w.page - 1);
	rd_save_state();
	if (top() == &reader_screen) redraw(RD_FAST);   /* (behind the player: the page just follows, for Read) */
	else rd_player_dirty = 1;
}
/* `out 0` / `out 1 NAME`: the headphones gone or connected (at the voice's start, then on every change). Gone while
 * playing: paused, and the card. Connected: the card goes, and it plays if that was asked for (out_want) */
static void out_line(int on, const char *name) {
	int was = rd_out_state;
	rd_out_state = on;
	logm("listen: headphones %s%s%s", on ? "connected" : "not connected", on && *name ? ": " : "", on ? name : "");
	if (!on) {
		if (rd_listening != 1) return;   /* (paused or stopped: the card when Play is tapped) */
		rd_listen_pause(1);
		rd_out_want = was != 1;   /* (none at Play: it plays when they come; gone mid-book: it waits to be told) */
		if (top() == &reader_screen || top() == &rd_player_screen) redraw(RD_FAST);   /* (paused: drawn under the card) */
		rd_out_card(was == 1);
		return;
	}
	int want = rd_out_want;
	rd_out_want = 0, rd_out_asked = 0, rd_out_card_due = 0;
	if (top() == &rd_audio_screen) pop();
	if (want) {
		if (rd_listening == 2) rd_listen_pause(0);
		else if (!rd_listening) rd_listen_start();
	}
	if (top() == &reader_screen || top() == &rd_player_screen) redraw(RD_FAST);
}
static void tts_line(char *l) {
	int id = -1;
	if (sscanf(l, "button %d", &id) == 1 && !strncmp(l, "button", 6)) { rd_listen_button(id); return; }
	if (!strncmp(l, "out ", 4)) { out_line(l[4] == '1', l[5] == ' ' ? l + 6 : ""); return; }
	unsigned st = 0, en = 0;
	if (!strncmp(l, "ready", 5)) {
		rd_tts_ready = 1;
		logm("listen: the voice is ready (%s)", l + 5);
		rd_tts_send("rate %.2f", PLAYER_RATES[rd_rs.rate]);
		rd_tts_send("gain %.4f", rd_vol_gain());
		listen_fill();
		if (rd_ofl.want && !rd_ofl.on && rd_studio_on() && !rd_ofl_all()) rd_ofl.on = 1, logm("listen: offline: saving goes on (%.0f%%)", rd_ofl_frac() * 100);
		if (rd_ofl.on) ofl_savestop();   /* (a new voice program: its counts start with its answer) */
		ofl_step();
		rd_pk_ready();
		return;
	}
	if (!strncmp(l, "nosay ", 6)) { rd_pk_nosay(); return; }
	if (!strncmp(l, "cloud ", 6)) {   /* the Studio answers, or doesn't (the Kindle's own voice reads meanwhile) */
		rd_st_up = l[6] == '1';
		logm("listen: the Studio %s%s", rd_st_up ? "answers" : "doesn't answer: ", rd_st_up ? "" : l + 8);
		if (top() == &rd_voice_screen) redraw(RD_FAST);
		return;
	}
	if (!strncmp(l, "saved ", 6)) {
		int d = 0, bad = 0, left = 0;
		if (sscanf(l + 6, "%d %d %d", &d, &bad, &left) != 3) return;
		if (!rd_ofl.synced) {   /* (lines from before our last savestop: another queue's counts) */
			if (d + bad + left == 0) rd_ofl.synced = 1;
			return;
		}
		rd_ofl.count = d + bad, rd_ofl.left = left, rd_ofl.note[0] = 0;
		ofl_step();
		return;
	}
	if (!strncmp(l, "savewait ", 9)) { snprintf(rd_ofl.note, sizeof(rd_ofl.note), "waiting for the Studio"); return; }
	if (!strncmp(l, "savefail ", 9)) {
		logm("listen: offline: %s", l + 9);
		rd_ofl_stop(1);
		snprintf(rd_ofl.note, sizeof(rd_ofl.note), "%s", l + 9);
		return;
	}
	if (!strncmp(l, "err ", 4)) {
		logm("listen: voice error: %s", l + 4);
		if (!rd_tts_ready) snprintf(rd_tts_err, sizeof(rd_tts_err), "The voice didn't start"), rd_listening = 0, redraw(RD_FAST);
		return;
	}
	if (sscanf(l, "start %d", &id) == 1 && !strncmp(l, "start", 5)) {
		int u = unit_of(id);
		if (u < 0) return;
		while (u > 0) unit_drop(0), u--;   /* (the ones before it are over) */
		int oa = rd_cur_a, ob = rd_cur_b;
		rd_cur_a = sent[0].a, rd_cur_b = sent[0].b;
		rd_lp_set(rd_cur_a);  /* (listening holds the Kindle awake: awake.c reads reader_listen_state; no keep_awake) */
		  /* (the place Start comes back to; saved with the page below or here) */
		rd_player_dirty = 1;
		rd_save_state();
		LayoutWord w;
		int first = rd_cur_a;   /* (its first word said: a sentence may begin with a note's mark) */
		for (int i = rd_cur_a; i < rd_cur_b && rd_lw(i, &w); i++) if (rd_said(&w)) { first = i; break; }
		if (rd_lw(first, &w) && w.page != rd_rpage + 1) show_page_of(first);
		else listen_show(oa, ob);
		return;
	}
	if (sscanf(l, "word %d %u %u", &id, &st, &en) == 3) {
		int u = unit_of(id);
		if (u < 0) return;
		int word = -1;
		for (int i = 0; i < sent[u].b - sent[u].a; i++)
			if (sent[u].off[i] >= 0 && (unsigned)sent[u].off[i] <= st) word = sent[u].a + i;
		if (word >= 0) show_page_of(word);
		return;
	}
	if (sscanf(l, "end %d", &id) == 1) {
		int u = unit_of(id);
		if (u < 0) return;
		while (u >= 0) unit_drop(0), u--;
		if (!nsent && next_word < 0) {   /* the chapter has been read: the next one, or the end of the book */
			int oa = rd_cur_a, ob = rd_cur_b;
			rd_cur_a = rd_cur_b = -1;
			if (rd_rchapter + 1 < rd_nchapters) {
				rd_open_chapter(rd_rchapter + 1, 0, -1);   /* (open_chapter starts the voice on its first page) */
				rd_save_state();
				redraw(RD_FULL);
			} else {
				logm("listen: the end of the book");
				rd_listen_stop();
				player_last_clear("reader", rd_rsha);   /* (stops there: no last played) */
				listen_show(oa, ob);
				redraw(RD_FAST);
			}
			return;
		}
		listen_fill();
	}
}
void rd_tts_poll(void) {   /* the voice's lines (the loop's watch as they come; the tick, every 100 ms while listening) */
	if (helper_poll(&rd_tts_h, tts_line) < 0) {   /* it died */
		logm("listen: the voice program ended");
		rd_tts_kill();
		if (rd_listening) rd_listening = 0, rd_cur_a = rd_cur_b = -1, snprintf(rd_tts_err, sizeof(rd_tts_err), "The voice stopped"), rd_pl_light_sync(), redraw(RD_FAST);
	}
}
void rd_out_card_check(void) {   /* (the page's or the player's tick: a card held back while a panel was open) */
	if (!rd_out_card_due || (top() != &reader_screen && top() != &rd_player_screen)) return;
	rd_out_card_due = 0;
	if (rd_out_state == 0 && rd_listening == 2) rd_out_card(rd_out_lost);
}
/* how often the page and the player tick while the voice runs. Its lines come by themselves (helper_watch → tts_poll),
 * so once a second (0) suffices; 100 ms only while a finger scrubs (to see it come to rest), a book is being saved
 * (ofl_step feeds on the tick) or text for the voice waits in our buffer (helper_poll sends it on). */
int rd_listen_tick_ms(void) { return rd_scrubbing || rd_ofl.on || rd_tts_h.nout > 0 ? 100 : 0; }

/* (apps.h) Read Along's Listen hooks for the control center's play row and headphone Play; reader_open_at below opens
 * a cached book SHA at chapter CH, paragraph BLK, word WI (returning 0 if not in cache) */
int reader_listen_state(void) { return rd_rdir[0] ? rd_listening : 0; }
int reader_hears_buttons(void) { return rd_rdir[0] && rd_tts_h.rfd >= 0; }   /* (its voice program runs: it hears the headphones) */
const char *reader_open_sha(void) { return rd_rdir[0] && rd_rsha[0] ? rd_rsha : NULL; }
void reader_listen_toggle(void) {
	if (!rd_rdir[0]) return;
	if (!rd_listening) rd_listen_start();
	else rd_listen_pause(rd_listening == 1);
	if (top() == &reader_screen || top() == &rd_player_screen) redraw(RD_FAST);
}
