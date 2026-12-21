/*
 * app_podcasts.c — Podcasts app (Episodes | Shows | Bookmarks): iTunes search / RSS feed sync,
 * resumable background downloads, clipped bookmarks, and playback hosted by app_audiobooks.c.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "ab_int.h"
#include "abook.h"
#include "apps.h"
#include "editor.h"
#include "icons.h"
#include "json.h"
#include "keyboard.h"
#include "player_ui.h"
#include "pod.h"
#include "reader/xml.h"

void (*podcasts_wifi_on)(void);   /* Wi-Fi on, if it's off (rossini's wifi_auto_on); NULL: never turned on from here */
void (*podcasts_wifi_user)(void); /* Wi-Fi for user-initiated actions (download, search); NULL: podcasts_wifi_on */
Screen podcasts_screen, podcast_show_screen, podcast_search_screen, podcast_notes_screen, podcast_actions_screen;
static const AbHost HOST;

#define UA "KindlePodcasts/1.0 (a personal e-reader)"
/* a feed is auto-refreshed after 6 h, matching the shared sync's AUTO_SYNC_S (statusrow.c), so opening Podcasts with
 * Wi-Fi on doesn't re-fetch recently checked feeds. Explicit sync (podcasts_sync) checks feeds ≥ 1 h old; Refresh checks all. */
#define CHECK_S (6 * 3600)
#define SYNC_CHECK_S 3600
#define NEW_MAX 3         /* new episodes of a show put in Episodes at one check */
#define ROOM_MB 300LL     /* left free on the Kindle by a download */

static Pods P;
static int bg_feeds;   /* (the background reads the feeds too: podcasts_sync) */
static void wifi_user(void) {
	if (podcasts_wifi_user) podcasts_wifi_user();
	else if (podcasts_wifi_on) podcasts_wifi_on();
}
static int pod_open, pod_bg, pod_gen;   /* (pod_bg: closed, the downloads going on: P still loaded) */   /* (pod_gen: a child's answer from before the app closed is dropped) */
static PodShow *show_by(const char *id) {
	for (int i = 0; i < P.n; i++)
		if (!strcmp(P.s[i].id, id)) return &P.s[i];
	return NULL;
}
static PodEp *ep_by(PodShow *s, const char *id) {
	for (int i = 0; s && i < s->nep; i++)
		if (!strcmp(s->ep[i].id, id)) return &s->ep[i];
	return NULL;
}
static PodShow *ep_find(const char *eid, PodEp **e) {
	for (int i = 0; i < P.n; i++)
		if ((*e = ep_by(&P.s[i], eid))) return &P.s[i];
	*e = NULL;
	return NULL;
}
static const char *show_name(const PodShow *s) { return s->title[0] ? s->title : s->feed; }
static void fmt_len(double ms, char *o, size_t n) {   /* 1 h 12 min, 45 min */
	long m = (long)(ms / 60000 + 0.5);
	if (ms <= 0) o[0] = 0;
	else if (m >= 60) snprintf(o, n, m % 60 ? "%ld h %ld min" : "%ld h", m / 60, m % 60);
	else snprintf(o, n, "%ld min", m < 1 ? 1 : m);
}
static void fmt_day(long t, char *o, size_t n) {   /* Today, Yesterday, Nov 7, Nov 7, 2025 */
	if (t <= 0) { o[0] = 0; return; }
	time_t now = time(NULL), tt = (time_t)t;
	struct tm a, b;
	localtime_r(&now, &a), localtime_r(&tt, &b);
	long days = (long)((now - a.tm_hour * 3600 - a.tm_min * 60 - a.tm_sec - tt + 86399) / 86400);
	char mon[8];
	strftime(mon, sizeof(mon), "%b", &b);
	if (days <= 0) snprintf(o, n, "Today");
	else if (days == 1) snprintf(o, n, "Yesterday");
	else if (b.tm_year == a.tm_year) snprintf(o, n, "%s %d", mon, b.tm_mday);
	else snprintf(o, n, "%s %d, %d", mon, b.tm_mday, b.tm_year + 1900);
}
static void fmt_mb(long long b, char *o, size_t n) { snprintf(o, n, "%lld MB", (b + (1 << 19)) >> 20); }
static char note[160];
static double note_until;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(note, sizeof(note), fmt, ap);
	va_end(ap);
	note_until = now_ms() + 5000;
}
static int ours_on_top(void) {
	Screen *t = top();
	return t == &podcasts_screen || t == &podcast_show_screen || t == &podcast_search_screen || t == &audio_screen;
}
static void pod_redraw(void) { if (ours_on_top()) redraw(RD_FAST); }

/* ---- Episodes: what's new or begun, newest first --------------------------------------------------------------- */
typedef struct { PodShow *s; PodEp *e; } Ref;
static Ref *refs;
static int nref, cref;
static int ref_cmp(const void *a, const void *b) {
	long x = ((const Ref *)a)->e->pub, y = ((const Ref *)b)->e->pub;
	return (x < y) - (x > y);
}
static void build_eps(void) {   /* (pointers into P: built again after anything changes it) */
	nref = 0;
	for (int i = 0; i < P.n; i++)
		for (int k = 0; k < P.s[i].nep; k++) {
			PodEp *e = &P.s[i].ep[k];
			if (!e->added || e->played) continue;
			if (nref == cref) cref = cref ? cref * 2 : 64, refs = realloc(refs, sizeof(Ref) * (size_t)cref);
			refs[nref++] = (Ref){&P.s[i], e};
		}
	qsort(refs, (size_t)nref, sizeof(Ref), ref_cmp);
}

/* ---- the artwork: a grey JPEG per show (pod_art), drawn from a few decoded at the sizes shown -------------------- */
typedef struct { char id[17]; double size; Gray g; } Thumb;
static Thumb th[40];
static int nth;
static void thumbs_free(void) {
	for (int i = 0; i < nth; i++) gray_free(&th[i].g);
	nth = 0;
}
static void thumb_drop(const char *id) {   /* one show's (its artwork just arrived): the others stay decoded */
	int k = 0;
	for (int i = 0; i < nth; i++) {
		if (!strcmp(th[i].id, id)) { gray_free(&th[i].g); continue; }
		th[k++] = th[i];
	}
	nth = k;
}
static const Gray *thumb(const PodShow *s, double size) {
	for (int i = 0; i < nth; i++)
		if (!strcmp(th[i].id, s->id) && th[i].size == size) return th[i].g.px ? &th[i].g : NULL;
	char p[1200];
	pod_art(s, p, sizeof(p));
	if (!exists(p)) return NULL;   /* (not cached: it may come) */
	if (nth == 40) thumbs_free();
	Thumb *t = &th[nth++];
	snprintf(t->id, sizeof(t->id), "%s", s->id);
	t->size = size, t->g = image_load(p, px(size), px(size));
	return t->g.px ? &t->g : NULL;
}
static void glyph_pod(double cx, double cy, double s, int g) {   /* a dot sending out waves, on a stem */
	disc(cx, cy - s * 0.1, s * 0.11, g);
	arc(cx, cy - s * 0.1, s * 0.25, s * 0.07, 205, 335, g);
	arc(cx, cy - s * 0.1, s * 0.42, s * 0.07, 210, 330, g);
	line(cx, cy + s * 0.04, cx, cy + s * 0.42, s * 0.1, g);
}
static void art_draw(const PodShow *s, double x, double y, double size) {
	const Gray *g = s ? thumb(s, size) : NULL;
	if (g) {
		double cw = g->w / U, ch = g->h / U, cx = x + (size - cw) / 2, cy = y + (size - ch) / 2;
		image_draw(g, (int)lround(X(cx)), (int)lround(Y(cy)));
		round_frame(cx - 1, cy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else {
		round_rect(x, y, size, size, 8, BLACK);
		glyph_pod(x + size / 2, y + size / 2, size * 0.6, WHITE);
	}
}

/* ---- the network: feeds, artwork and downloads, one of each at a time, while the app is open ------------------------ */
static int rf_busy, art_busy, dl_busy, dl_plain, dl_stopping;
static pid_t dl_pid;
static char rf_sid[17], art_sid[17], dl_sid[17], dl_eid[17];
static double net_since, net_asked;   /* waiting for Wi-Fi since (0: not); last asked for it */
#define RETRY_MS 60000.0   /* a download a lost connection cut: again after this (from where it stopped) */
#define RETRY_MAX 8        /* … this many times in a row, then "Download stopped" (Refresh tries again) */
static double dl_retry_at;  /* 0: nothing waiting */
static int dl_tries;
static char dl_last[17];    /* the episode the tries count for */
static struct { char id[17], why[64]; } fails[32];
static int nfails;
static char art_tried[64][17];
static int nart_tried;
static int offline(void) { return getenv("CYBERSLATE_PREVIEW") && !getenv("CYBERSLATE_POD_NET"); }   /* (previews: no network, unless
	CYBERSLATE_POD_NET=1: the Mac's test of the checks and downloads) */
static const char *failed(const char *eid) {
	for (int i = 0; i < nfails; i++)
		if (!strcmp(fails[i].id, eid)) return fails[i].why;
	return NULL;
}
static void fail_set(const char *eid, const char *why) {
	int i = 0;
	while (i < nfails && strcmp(fails[i].id, eid)) i++;
	if (i == nfails) {
		if (nfails == 32) memmove(fails, fails + 1, sizeof(fails[0]) * 31), i = 31;
		else nfails++;
	}
	snprintf(fails[i].id, sizeof(fails[i].id), "%s", eid);
	snprintf(fails[i].why, sizeof(fails[i].why), "%s", why);
}
static void fail_clear(const char *eid) {
	for (int i = 0; i < nfails; i++)
		if (!strcmp(fails[i].id, eid)) { memmove(&fails[i], &fails[i + 1], sizeof(fails[0]) * (size_t)(nfails - i - 1)), nfails--; return; }
}
static int is_dl(const PodShow *s, const PodEp *e) { return dl_busy && !strcmp(dl_sid, s->id) && !strcmp(dl_eid, e->id); }
static int wants_dl(const PodShow *s, const PodEp *e) { return e->added && !e->played && !failed(e->id) && !pod_have(s, e); }
static int art_color_cached(const char *id, const char *path) {
	static struct { char id[17]; long sig; int color; } cache[64];
	static int ncache;
	struct stat st;
	if (stat(path, &st) != 0) return 0;
	long sig = ((long)st.st_mtime ^ (long)(st.st_size * 131L)) | 1L;
	for (int i = 0; i < ncache; i++)
		if (!strcmp(cache[i].id, id)) {
			if (cache[i].sig == sig) return cache[i].color;
			cache[i].sig = sig;
			return cache[i].color = image_is_color(path);
		}
	int c = image_is_color(path);
	if (ncache < 64) {
		snprintf(cache[ncache].id, sizeof(cache[ncache].id), "%s", id);
		cache[ncache].sig = sig, cache[ncache].color = c, ncache++;
	}
	return c;
}
static int art_due(const PodShow *s) {   /* 1: no artwork yet; 2: big one missing; 3: greyscale cached on color panel */
	char p[1200], bp[1200];
	if (!s->art[0]) return 0;
	for (int i = 0; i < nart_tried; i++)
		if (!strcmp(art_tried[i], s->id)) return 0;
	pod_art(s, p, sizeof(p));
	if (!exists(p)) return 1;
	pod_art_big(s, bp, sizeof(bp));
	if (!exists(bp)) return 2;
	if (fb_color && !offline() && !art_color_cached(s->id, p)) return 3;
	return 0;
}
static int have_ip(void) {
	char ip[40];
	return wifi_ip(ip, sizeof(ip));
}
static void podcasts_dir(void) {
	char p[1200];
	snprintf(p, sizeof(p), "%s/podcasts", cs_home);
	mkdir(p, 0755);
}
static void rf_done(int st, const char *out, void *ctx);
static void art_done(int st, const char *out, void *ctx);
static void dl_done(int st, const char *out, void *ctx);
static void rf_start(PodShow *s) {
	char tmp[1200], name[40], q1[1300], q2[2100], q3[700], cmd[4600];
	podcasts_dir();
	snprintf(name, sizeof(name), "%s.rss", s->id);
	pod_path(tmp, sizeof(tmp), name);
	sh_quote(q1, sizeof(q1), tmp), sh_quote(q2, sizeof(q2), s->feed), sh_quote(q3, sizeof(q3), self_exe);
	snprintf(cmd, sizeof(cmd), "curl -sS -f -L --compressed -m 90 -A '%s' -o %s %s 2>&1 && %s pod-feed %s %s; s=$?; rm -f %s; exit $s",
		 UA, q1, q2, q3, s->id, q1, q1);
	s->checked = (long)time(NULL);   /* (tried: not again this hour, however it goes) */
	snprintf(rf_sid, sizeof(rf_sid), "%s", s->id);
	rf_busy = 1;
	logm("podcasts: checking %s", show_name(s));
	if (spawn(cmd, rf_done, (void *)(intptr_t)pod_gen) <= 0) rf_busy = 0;
}
static void art_start(PodShow *s) {
	char dst[1200], big[1200], dl[1300], q1[1400], q2[2100], q3[700], q4[1300], q5[1300], cmd[7200];
	podcasts_dir();
	pod_art(s, dst, sizeof(dst));
	pod_art_big(s, big, sizeof(big));
	snprintf(dl, sizeof(dl), "%s.dl", dst);
	sh_quote(q1, sizeof(q1), dl), sh_quote(q2, sizeof(q2), s->art), sh_quote(q3, sizeof(q3), self_exe);
	sh_quote(q4, sizeof(q4), dst), sh_quote(q5, sizeof(q5), big);
	/* (fetched, then decoded and saved at both sizes by `pod-art`, all in the child: the rows' 360 DU one and the
	 * sleep screen's, as wide as the panel) */
	snprintf(cmd, sizeof(cmd), "curl -sS -f -L -m 60 -A '%s' -o %s %s 2>&1 && %s pod-art %s %s %s %d %d%s; s=$?; rm -f %s; exit $s", UA, q1,
		 q2, q3, q1, q4, q5, px(360), px(DW), fb_color ? " color" : "", q1);
	if (nart_tried < 64) snprintf(art_tried[nart_tried++], 17, "%s", s->id);
	snprintf(art_sid, sizeof(art_sid), "%s", s->id);
	art_busy = 1;
	if (spawn(cmd, art_done, (void *)(intptr_t)pod_gen) <= 0) art_busy = 0;
}
static void dl_start(PodShow *s, PodEp *e) {
	char f[1200], part[1300], dir[1100], q1[1400], q2[2100], q3[1300], cmd[5200];
	pod_file(s, e, f, sizeof(f));
	snprintf(part, sizeof(part), "%s.part", f);
	mkdir(pod_root(), 0755);
	snprintf(dir, sizeof(dir), "%s/%s", pod_root(), s->id);
	mkdir(dir, 0755);
	struct statvfs v;
	long long got = pod_part(s, e), need = (e->size > 0 ? e->size : 150LL << 20) - (got > 0 ? got : 0) + (ROOM_MB << 20);
	if (statvfs(pod_root(), &v) == 0 && (long long)v.f_bavail * (long long)v.f_frsize < need) {
		fail_set(e->id, "Not enough room on the Kindle");
		logm("podcasts: no room for %s (%lld MB free)", e->title, (long long)v.f_bavail * (long long)v.f_frsize >> 20);
		return;
	}
	sh_quote(q1, sizeof(q1), part), sh_quote(q2, sizeof(q2), e->url), sh_quote(q3, sizeof(q3), f);
	snprintf(cmd, sizeof(cmd), "curl -sS -f -L --connect-timeout 30 --speed-limit 1 --speed-time 60 -m 14400 -A '%s' %s-o %s %s 2>&1 && mv %s %s", UA,
		 dl_plain ? "" : "-C - ", q1, q2, q1, q3);
	snprintf(dl_sid, sizeof(dl_sid), "%s", s->id), snprintf(dl_eid, sizeof(dl_eid), "%s", e->id);
	if (strcmp(dl_last, e->id)) snprintf(dl_last, sizeof(dl_last), "%s", e->id), dl_tries = 0;
	dl_busy = 1, dl_stopping = 0;
	logm("podcasts: downloading %s (%s%s)", e->title, got > 0 ? "resumed, " : "", e->size > 0 ? "size known" : "size unknown");
	dl_pid = spawn(cmd, dl_done, (void *)(intptr_t)pod_gen);
	if (dl_pid <= 0) dl_busy = 0, dl_pid = 0;
}
static void bg_end(const char *why);
static void net_kick(void) {   /* the next thing to fetch, if Wi-Fi has an address (else turned on, and waited for) */
	if (!(pod_open || pod_bg) || offline()) return;
	PodShow *fs = NULL, *as = NULL, *bs = NULL, *ds = NULL;
	PodEp *de = NULL;
	long now = (long)time(NULL);
	for (int i = 0; i < P.n; i++) {
		PodShow *s = &P.s[i];
		int a = art_due(s);
		if (!fs && now - s->checked >= CHECK_S) fs = s;
		if (!as && a == 1) as = s;
		if (!bs && (a == 2 || a == 3)) bs = s;
		for (int k = 0; k < s->nep; k++)   /* (the newest first) */
			if (wants_dl(s, &s->ep[k]) && (!de || s->ep[k].pub > de->pub)) ds = s, de = &s->ep[k];
	}
	if (ds && dl_retry_at && now_ms() < dl_retry_at) ds = NULL, de = NULL;   /* (cut: again in a minute) */
	if (pod_bg && bg_feeds && !have_ip()) bg_feeds = 0;   /* (the sync's feeds: only while it's online) */
	if (pod_bg && !bg_feeds) fs = as = bs = NULL;   /* (closed: only the downloads go on; the sync's: the feeds too) */
	int work = (fs && !rf_busy) || (as && !art_busy) || (ds && !dl_busy);
	if (pod_bg && !work && !dl_busy && !rf_busy && !art_busy && !dl_retry_at) { bg_end("nothing left to download"); return; }
	if (!work) {   /* (missing full-width sleep-screen artwork: backfill only while Wi-Fi is already on) */
		net_since = 0;
		if (bs && !art_busy && have_ip()) art_start(bs);
		return;
	}
	if (!have_ip()) {
		if (!net_since) net_since = now_ms(), net_asked = 0, logm("podcasts: waiting for Wi-Fi");
		if (now_ms() - net_asked >= 30000) {   /* (asked again every 30 s: the host says no while the Kindle sleeps) */
			net_asked = now_ms();
			if (podcasts_wifi_on) podcasts_wifi_on();
		}
		return;   /* (the tick asks again) */
	}
	net_since = 0;
	if (fs && !rf_busy) rf_start(fs);
	if (as && !art_busy) art_start(as);
	else if (bs && !art_busy) art_start(bs);
	if (ds && !dl_busy) dl_start(ds, de);
}
static void rf_done(int st, const char *out, void *ctx) {
	if ((intptr_t)ctx != pod_gen) return;
	rf_busy = 0;
	PodShow *s = show_by(rf_sid);
	const char *ok = out ? strstr(out, "ok ") : NULL;
	if (s && st == 0 && ok) {
		long before = s->latest, newest = 0, now = (long)time(NULL);
		pod_read_eps(s);
		pod_info(s);
		int added = 0;
		for (int i = 0; i < s->nep; i++) {   /* (newest first: a new show gets its newest one) */
			PodEp *e = &s->ep[i];
			if (e->pub > newest) newest = e->pub;
			if (!e->added && !e->played && added < (before ? NEW_MAX : 1) && (before ? e->pub > before : 1)) e->added = now, added++;
		}
		s->latest = newest > before ? newest : before ? before : 1;
		pod_write_eps(s);
		logm("podcasts: %s: %d episodes, %d new", show_name(s), s->nep, added);
		if (added && before) say("%d new from %s", added, show_name(s));
		pod_save(&P);
	} else if (s) {
		s->checked = (long)time(NULL) - CHECK_S + 600;   /* (again in 10 minutes) */
		char why[120] = "";
		if (out) snprintf(why, sizeof(why), "%s", out), why[strcspn(why, "\n")] = 0;
		logm("podcasts: %s: the feed failed (%d): %s", show_name(s), st, why);
		say("Couldn't check %s", show_name(s));
		pod_save(&P);
	}
	pod_redraw();
	net_kick();
}
static void art_done(int st, const char *out, void *ctx) {
	(void)out;
	if ((intptr_t)ctx != pod_gen) return;
	art_busy = 0;
	PodShow *s = show_by(art_sid);
	if (s) {   /* (the child made both JPEGs: art_start. Drop this show's thumbnails and any cached player cover) */
		if (st == 0) thumb_drop(s->id), ab_cover_refresh();
		else logm("podcasts: %s: no artwork (%d)", show_name(s), st);
	}
	pod_redraw();
	net_kick();
}
static void dl_done(int st, const char *out, void *ctx) {
	if ((intptr_t)ctx != pod_gen) return;
	dl_busy = 0, dl_pid = 0;
	PodShow *s = show_by(dl_sid);
	PodEp *e = ep_by(s, dl_eid);
	char why[160] = "";
	if (out) snprintf(why, sizeof(why), "%s", out), why[strcspn(why, "\n")] = 0;
	int lost = st == 6 || st == 7 || st == 18 || st == 28 || st == 35 || st == 52 || st == 55 || st == 56;   /* (curl: no
		connection, cut, or stalled: the Wi-Fi went, a sleep) */
	if (st == 0) {
		dl_plain = 0, dl_tries = 0, dl_retry_at = 0;
		if (e) e->have = 0;
		logm("podcasts: downloaded %s", e ? e->title : dl_eid);
	} else if (dl_stopping) {
		dl_stopping = 0;
		logm("podcasts: download stopped");
	} else if (e && !dl_plain && (st == 33 || strstr(why, "416"))) {   /* (no ranges: from the start, once) */
		logm("podcasts: %s: can't resume (%d), from the start", e->title, st);
		pod_drop_file(s, e);
		dl_plain = 1;
	} else if (e && lost && ++dl_tries < RETRY_MAX) {
		dl_retry_at = now_ms() + RETRY_MS;
		logm("podcasts: %s: the connection went (%d, try %d): on from %lld KB in a minute", e->title, st, dl_tries,
		     pod_part(s, e) > 0 ? pod_part(s, e) >> 10 : 0);
	} else {
		dl_plain = 0, dl_tries = 0;
		logm("podcasts: %s: download failed (%d): %s", e ? e->title : dl_eid, st, why);
		if (e) fail_set(e->id, st == 23 ? "Not enough room on the Kindle" : "Download stopped");
	}
	pod_redraw();
	net_kick();
}
static void dl_stop(void) {
	if (!dl_busy || dl_pid <= 0) return;
	dl_stopping = 1;
	kill_tree(dl_pid, SIGTERM);
}
static void status_text(char *o, size_t n) {
	if (now_ms() < note_until) { snprintf(o, n, "%s", note); return; }
	if (net_since) {
		snprintf(o, n, "%s", wifi_mode_held() ? wifi_off_say("") : now_ms() - net_since > 60000 ? "No Wi-Fi to check and download \xc2\xb7 Turn on" : "Waiting for Wi-Fi…");
		return;
	}
	if (dl_busy) {
		PodShow *s = show_by(dl_sid);
		PodEp *e = ep_by(s, dl_eid);
		long long got = s && e ? pod_part(s, e) : -1;
		char a[24] = "", b[24] = "";
		if (got > 0) fmt_mb(got, a, sizeof(a));
		if (e && e->size > 0) fmt_mb(e->size, b, sizeof(b));
		if (e && e->size > 0 && got > 0) snprintf(o, n, "Downloading %d%% of %s", (int)(got * 100 / e->size), b);
		else snprintf(o, n, "Downloading%s%s", a[0] ? " · " : "", a);
		return;
	}
	if (rf_busy) {
		PodShow *s = show_by(rf_sid);
		snprintf(o, n, "Checking %s…", s ? show_name(s) : "a feed");
		return;
	}
	long last = 0;
	for (int i = 0; i < P.n; i++) if (P.s[i].checked > last) last = P.s[i].checked;
	if (!P.n) o[0] = 0;
	else if (!last) snprintf(o, n, "Not checked yet · Refresh");
	else {
		long m = ((long)time(NULL) - last) / 60;
		if (m < 1) snprintf(o, n, "Checked just now · Refresh");
		else if (m < 60) snprintf(o, n, "Checked %ld min ago · Refresh", m);
		else if (m < 48 * 60) snprintf(o, n, "Checked %ld h ago · Refresh", m / 60);
		else snprintf(o, n, "Checked %ld days ago · Refresh", m / 1440);
	}
}
static void refresh_all(void) {
	for (int i = 0; i < P.n; i++) P.s[i].checked = 0;
	nart_tried = 0;
	for (int i = 0; i < nfails; i++) fails[i].id[0] = 0;
	nfails = 0, dl_retry_at = 0, dl_tries = 0;
	logm("podcasts: refresh");
	net_kick();
}

/* ---- the player's host -------------------------------------------------------------------------------------------- */
static void ep_book(AbBook *b, AbFile *f, PodShow *s, PodEp *e, char *path, size_t pn, char *art, size_t an, char *day, size_t dn) {
	pod_file(s, e, path, pn);
	pod_art(s, art, an);
	fmt_day(e->pub, day, dn);
	memset(b, 0, sizeof(*b));
	snprintf(b->id, sizeof(b->id), "%s", e->id);
	b->dir = (char *)pod_root(), b->title = e->title, b->author = (char *)show_name(s), b->cover = art;
	f->path = path, f->name = day, f->ms = e->ms > 0 ? e->ms : 0, f->start = 0;
	b->f = f, b->nf = 1, b->ms = f->ms, b->at = e->played ? 0 : e->at, b->when = e->when;
	b->nch = id3_chapters(path, &b->ch);   /* (its ID3 chapters, if any: the player's Contents) */
}
static void play_ep(PodShow *s, PodEp *e) {
	AbBook b;
	AbFile f;
	char path[1200], art[1200], day[40];
	ep_book(&b, &f, s, e, path, sizeof(path), art, sizeof(art), day, sizeof(day));
	if (e->played) e->played = 0, e->added = e->added ? e->added : (long)time(NULL);
	logm("podcasts: play %s (%s) at %.0f s%s", e->title, show_name(s), e->at / 1000, b.nch ? ", chapters" : "");
	ab_play(&b);
	abook_chaps_free(b.ch, b.nch);   /* (the player has its copy) */
}
static void cue_ep(PodShow *s, PodEp *e) {   /* in the player, not playing: the header's pill, ▶ to go on */
	AbBook b;
	AbFile f;
	char path[1200], art[1200], day[40];
	ep_book(&b, &f, s, e, path, sizeof(path), art, sizeof(art), day, sizeof(day));
	logm("podcasts: in the player: %s (%s) at %.0f s%s", e->title, show_name(s), e->at / 1000, b.nch ? ", chapters" : "");
	ab_cue(&b);
	abook_chaps_free(b.ch, b.nch);
}
/* (apps.h) open episode ID at MS in the player, keeping its prior position as the return target (ab_play_at). If the
 * episode isn't on the Kindle (e.g. already played and deleted), re-queue it to download with its place set to MS.
 * Returns NULL on success (or queued download), else an error message. */
const char *podcasts_open_at(const char *id, double ms) {
	PodEp *e;
	PodShow *s = ep_find(id, &e);
	if (!s || !e) return "That episode isn't in Podcasts any more";
	if (!pod_have(s, e)) {
		logm("podcasts: a bookmark: %s isn't here: wanted again from %.0f s (was %.0f s%s)", e->title, ms / 1000, e->at / 1000,
		     e->played ? ", played" : "");
		e->played = 0, e->added = e->added ? e->added : (long)time(NULL), e->at = ms;
		fail_clear(e->id);
		pod_save(&P);
		build_eps();
		net_kick();
		say("Downloading it: it plays from the bookmark once it's here");
		return NULL;
	}
	AbBook b;
	AbFile f;
	char path[1200], art[1200], day[40];
	ep_book(&b, &f, s, e, path, sizeof(path), art, sizeof(art), day, sizeof(day));
	if (e->played) e->played = 0, e->added = e->added ? e->added : (long)time(NULL);
	logm("podcasts: a bookmark: %s (%s) from %.0f s", e->title, show_name(s), ms / 1000);
	ab_play_at(&b, 0, ms);
	abook_chaps_free(b.ch, b.nch);
	return NULL;
}
/* (apps.h) the last played, again (the control center's play row, the headphones' Play): episode ID from its place,
 * PLAY or just in the player; the player shown. NULL done; else why not */
static int playing_this(const PodEp *e);
const char *podcasts_resume(const char *id, int play) {
	PodEp *e;
	PodShow *s = ep_find(id, &e);
	if (!s || !e) return "That episode isn't in Podcasts any more";
	if (!pod_have(s, e)) return "That episode isn't on the Kindle any more";
	if (ab_host != &HOST) {
		ab_save_place(1);
		ab_use(&HOST);
	}
	if (play && playing_this(e) && ab_state() == 2) ab_toggle_play();   /* (paused in the player: on) */
	else if (play && (!playing_this(e) || !ab_state())) play_ep(s, e);
	else if (!play && !playing_this(e)) cue_ep(s, e);
	if (top() != &audiobook_screen && top() != &audio_screen) push(&audiobook_screen);
	return NULL;
}
/* cue the most recently played unfinished downloaded episode when the app opens, so it appears in the top bar for
 * quick resumption */
static void cue_last(void) {
	PodShow *cs = NULL;
	PodEp *ce = NULL;
	for (int i = 0; i < P.n; i++)
		for (int k = 0; k < P.s[i].nep; k++) {
			PodEp *e = &P.s[i].ep[k];
			if (e->when > 0 && !e->played && (!ce || e->when > ce->when) && pod_have(&P.s[i], e)) cs = &P.s[i], ce = e;
		}
	if (ce) cue_ep(cs, ce);
}
static int playing_this(const PodEp *e) {
	const AbBook *b = ab_now();
	return b && !strcmp(b->id, e->id);
}
static void h_place(const AbBook *b) {
	PodEp *e;
	ep_find(b->id, &e);
	if (!e) return;
	e->at = b->finished ? 0 : b->at, e->when = b->when;
	if (b->nf && b->f[0].ms > 0) e->ms = b->f[0].ms;
	pod_save_state(&P);   /* (every 10 s while it plays: the places only) */
}
/* played to the end: mark played, delete the file, clear last-played (via ab's `end`: player_last_clear), and stop
 * playback without auto-advancing to the next episode */
static void h_ended(const AbBook *b) {
	PodEp *e;
	PodShow *s = ep_find(b->id, &e);
	if (!e) {   /* (not an episode: a bookmark's clip, or one that left its feed) */
		ab_close();
		if (top() == &audiobook_screen) pop();
		pod_redraw();
		return;
	}
	e->played = 1, e->at = 0;
	pod_drop_file(s, e);
	logm("podcasts: finished %s: stopped (nothing next)", e->title);
	pod_save(&P);
	ab_close();
	if (ab_dozing()) ab_sleep_kindle("podcast sleep: the episode ended");   /* (its sleep screen closed first) */
	if (top() == &audiobook_screen) pop();   /* (Episodes; the wake shows it) */
	pod_redraw();
}
static char nt_sid[17], nt_eid[17];
static void h_notes(void) {
	const AbBook *b = ab_now();
	PodEp *e;
	PodShow *s = b ? ep_find(b->id, &e) : NULL;
	if (!s) return;
	snprintf(nt_sid, sizeof(nt_sid), "%s", s->id), snprintf(nt_eid, sizeof(nt_eid), "%s", e->id);
	push(&podcast_notes_screen);
}
static void h_doze_art(const AbBook *b, char *o, size_t n) {   /* the show's big artwork */
	PodEp *e;
	PodShow *s = ep_find(b->id, &e);
	o[0] = 0;
	if (s) pod_art_big(s, o, n);
}
static void h_saved(double ms) { P.saved += ms; }
static double h_saved_all(void) { return P.saved; }
static void h_tick(void) {
	if (!pod_open) return;
	if (dl_retry_at && now_ms() >= dl_retry_at) dl_retry_at = 0, net_kick();
	else if (net_since) net_kick();
	if (dl_busy || rf_busy) keep_awake();   /* (nothing touched while it downloads: powerd mustn't think we're idle) */
}
/* closed, downloading (podcasts_background): the host's tick, each second, whatever is in front */
void podcasts_bg_tick(void) {
	if (!pod_bg) return;
	if (dl_retry_at && now_ms() >= dl_retry_at) dl_retry_at = 0, net_kick();
	else if (net_since) net_kick();
	if (pod_bg && (dl_busy || rf_busy)) keep_awake();
}
int podcasts_bg_busy(void) { return pod_bg && (dl_busy || dl_retry_at || net_since); }
int podcasts_net_busy(void) { return (pod_open || pod_bg) && (dl_busy || rf_busy || art_busy); }   /* (fetching now) */
/* called by the shared sync: check due feeds and download their new episodes, whether open or closed (when closed,
 * enters background mode for feeds and downloads until done). Returns 0 when offline. */
int podcasts_sync(void) {
	if (offline()) return 0;
	if (!pod_open && !pod_bg) pod_load(&P), pod_gen++, pod_bg = 1, logm("podcasts: the sync: %d shows, closed", P.n);
	if (pod_bg) bg_feeds = 1;
	long now = (long)time(NULL);
	for (int i = 0; i < P.n; i++)   /* (the sync of everything: every feed not read in the last hour) */
		if (now - P.s[i].checked >= SYNC_CHECK_S) P.s[i].checked = 0;
	net_kick();
	return 1;
}
static int h_busy(void) { return dl_busy || rf_busy; }
/* Import: Overcast's OPML (every outline with an xmlUrl; its episodes' outlines have none), or a text of
 * addresses. Imported shows put nothing in Episodes until a new episode comes (latest = now): an import of fifty shows
 * mustn't download fifty episodes. */
static void h_add_dir(char *o, size_t n) { snprintf(o, n, "%s/podcasts/import", cs_home); }
static int imp_new, imp_had;
static void imp_one(const char *url, const char *title) {
	char id[17];
	pod_id(url, id);
	if (show_by(id)) { imp_had++; return; }
	int i = pod_add(&P, url, title ? title : "", "", "");
	P.s[i].checked = 0, P.s[i].latest = (long)time(NULL);
	imp_new++;
}
static void imp_walk(const XNode *n) {
	if (!n->tag) return;
	const char *u = !strcasecmp(n->tag, "outline") ? xml_attr(n, "xmlUrl") : NULL, *sub = u ? xml_attr(n, "subscribed") : NULL;
	if (u && (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) && (!sub || !strcmp(sub, "1"))) {   /* (Overcast's
		full export also has the shows of episodes kept, subscribed="0") */
		const char *t = xml_attr(n, "title") ? xml_attr(n, "title") : xml_attr(n, "text");
		imp_one(u, t);
	}
	for (int i = 0; i < n->nkids; i++) imp_walk(n->kids[i]);
}
static const char *h_added(const char *path) {
	static char line[200];
	char *b = malloc(4 << 20 | 1);
	int n = b ? read_file(path, b, 4 << 20 | 1) : -1;
	imp_new = imp_had = 0;
	if (n > 0 && (strstr(b, "<opml") || strstr(b, "<outline"))) {
		XNode *d = xml_parse(b, (size_t)n);
		if (d) imp_walk(d), xml_free(d);
	} else if (n > 0) {   /* (addresses, one a line, or anywhere in it) */
		for (char *c = b; (c = strstr(c, "http"));) {
			size_t k = strcspn(c, " \t\r\n\"'<>,");
			char u[1200];
			snprintf(u, sizeof(u), "%.*s", (int)k, c);
			if (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) imp_one(u, "");
			c += k ? k : 4;
		}
	}
	free(b);
	unlink(path);
	const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	if (imp_new) pod_save(&P), net_kick();
	snprintf(line, sizeof(line), "%s: %d show%s added%s", name, imp_new, imp_new == 1 ? "" : "s",
		 imp_had ? ", some already here" : "");
	logm("podcasts: import %s: %d new, %d already", name, imp_new, imp_had);
	return line;
}
static void h_url(const AbBook *b, char *o, size_t n) {   /* (the AI button: the Studio fetches the episode itself) */
	PodEp *e;
	o[0] = 0;
	if (ep_find(b->id, &e) && e && e->url) snprintf(o, n, "%s", e->url);
}
static const AbHost HOST = {.name = "Podcasts", .url = h_url, .conf = "podcasts", .dir = "podcasts", .clips = 1, .place = h_place, .ended = h_ended,
			    .notes = h_notes, .saved = h_saved, .saved_all = h_saved_all, .tick = h_tick, .busy = h_busy,
			    .add_title = "Import podcasts",
			    .add_hint = "On that page, choose Overcast's OPML export (overcast.fm › Account) or paste feed addresses.",
			    .add_dir = h_add_dir, .added = h_added, .doze = 1, .doze_art = h_doze_art};

/* ---- shared drawing: tabs, the status line, rows ---------------------------------------------------------------------- */
#define TAB_Y (HEADER_H + 14)
#define TAB_H 60.0
#define ST_Y (TAB_Y + TAB_H + 6)
#define ST_H 46.0
#define LIST_Y (ST_Y + ST_H + 2)
#define ROW_H 146.0
#define SH_ROW 140.0   /* (a show's page: no artwork) */
#define ART 108.0
#define PAGER_H 64.0
enum {
	HOT_TAB0 = 10, HOT_STATUS = 13, HOT_ADD, HOT_MORE, HOT_GO, HOT_IMPORT, HOT_CLEAR, HOT_ROW0 = 1000, HOT_HIT0 = 2000,
	HOT_DL0 = 10000, HOT_EP0 = 20000,   /* (an episode's row: its download button, its ›; + the row's index) */
};
static double list_bottom(void) { return DH - PAGER_H; }
static int per_page(double top, double rowh) {
	int n = (int)((list_bottom() - top) / rowh);
	return n < 1 ? 1 : n;
}
static char st_shown[200];
static void status_draw(double y) {
	char s[200];
	status_text(s, sizeof(s));
	snprintf(st_shown, sizeof(st_shown), "%s", s);
	fill_rect(0, y, DW, ST_H, WHITE);
	text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN, ST_H, CENTRE, now_ms() < note_until ? BLACK : GRAY, s);
	/* make only the action word ("Refresh" or "Turn on") tappable, not the whole status line right under the tabs,
	 * to avoid accidental refreshes */
	const char *act = strstr(s, "\xc2\xb7 Refresh") ? strstr(s, "Refresh") : strstr(s, "\xc2\xb7 Turn on") ? strstr(s, "Turn on") : NULL;
	if (act) {
		double tw = text_w(SANS, 9, s), rw = text_w(SANS, 9, act), rx = DW / 2 + tw / 2 - rw;   /* (the line's end: Refresh, or Turn on) */
		hot_plain(HOT_STATUS, rx - 16, y, rw + 32, ST_H);
	}
}
static void status_repaint(double y) {   /* (a tick) the line, if what it says changed */
	char s[200];
	status_text(s, sizeof(s));
	if (!strcmp(s, st_shown) || redraw_pending()) return;
	status_draw(y);
	update(drect(0, y, DW, ST_H), WF_GL16, 0);
}
/* ---- an episode's row ------------------------------------------------------------------------------------------------
 *   the title, grey once played (or marked not interested);
 *   under it a status mark (ep_mark), then the date · length (or time left once begun);
 *   on the right two matching circular buttons: download/play (dl_button) and › (the episode's action card, also
 *     opened by holding the row). Each is tappable across its column while inverting only its circle (hot_shape). */
#define EB 72.0   /* each of the row's two buttons: tap column width */
#define BR 28.0   /* … drawn circle radius */
static int ep_new(const PodShow *s, const PodEp *e) {
	return !e->played && e->at <= 1000 && !playing_this(e) && (e->added || (s->since > 0 && e->pub >= s->since));
}
static double ep_heard(const PodEp *e) {   /* how much was listened to, 0–1 (-1: not begun) */
	if (playing_this(e)) {
		const AbBook *pb = ab_now();
		double len = pb->ms > 0 ? pb->ms : e->ms;
		return len > 0 ? pb->at / len : 0;
	}
	return e->at > 1000 && e->ms > 0 ? e->at / e->ms : -1;
}
static void dl_arrow(double cx, double cy, double r, double t, int g) {
	line(cx, cy - r * 0.5, cx, cy + r * 0.38, t, g);
	line(cx - r * 0.38, cy, cx, cy + r * 0.4, t, g), line(cx + r * 0.38, cy, cx, cy + r * 0.4, t, g);
}
static void play_glyph(double cx, double cy, double r, int g) {   /* ▶, centred by eye */
	double tri[] = {cx - r * 0.3, cy - r * 0.5, cx + r * 0.55, cy, cx - r * 0.3, cy + r * 0.5};
	polygon(tri, 3, g);
}
static double new_tag(double x, double cy) {   /* NEW in a black pill at X: its width */
	double w = text_w(SEMI, 7.5, "NEW") + 18;
	round_rect(x, cy - 14, w, 28, 14, BLACK);
	text_box(SEMI, 7.5, x, cy - 14, w, 28, CENTRE, WHITE, "NEW");
	return w;
}
/* the row's status mark at X: speaking head while playing, ✓ when played, a short progress bar once begun, NEW pill
 * for unplayed new episodes, or nothing for older unplayed episodes. Returns its width (0: none) */
static double ep_mark(const PodShow *s, const PodEp *e, double x, double cy) {
	double h = ep_heard(e);
	if (playing_this(e) && ab_state() == 1) { icon_speaking_head(x + 13, cy, 26, BLACK); return 30; }
	if (e->played) { line(x + 2, cy, x + 9, cy + 7, 3.5, GRAY), line(x + 9, cy + 7, x + 22, cy - 7, 3.5, GRAY); return 24; }
	if (h >= 0) {
		double bw = 64, f = h > 1 ? 1 : h;
		round_rect(x, cy - 4, bw, 8, 4, LIGHT);
		round_rect(x, cy - 4, bw * f < 8 ? 8 : bw * f, 8, 4, BLACK);
		return bw;
	}
	if (ep_new(s, e)) return new_tag(x, cy);
	return 0;
}
/* the download/play circle (radius BR, matching ›): ▶ on black when downloaded (tap plays it); filling arc + ↓ while
 * downloading; ! when failed (tap retries); outlined ↓ (grey when queued or played, black otherwise) to download */
static void dl_button(const PodShow *s, const PodEp *e, double cx, double cy) {
	double r = BR;
	if (pod_have(s, e)) { disc(cx, cy, r, BLACK), play_glyph(cx + 2, cy, r, WHITE); return; }
	if (is_dl(s, e)) {
		long long got = pod_part(s, e);
		double f = e->size > 0 && got > 0 ? (double)got / (double)e->size : 0;
		ring(cx, cy, r - 1.5, 3, LIGHT);
		if (f > 0) arc(cx, cy, r - 3, 6, 270, 270 + 360 * (f > 1 ? 1 : f), BLACK);
		dl_arrow(cx, cy, r, 4, BLACK);
		return;
	}
	if (e->added && failed(e->id)) {
		ring(cx, cy, r - 1.5, 3, BLACK);
		text_box(BOLD, 13, cx - r, cy - r, 2 * r, 2 * r, CENTRE, BLACK, "!");
		return;
	}
	int dim = wants_dl(s, e) || e->played;
	ring(cx, cy, r - 1.5, 3, dim ? GRAY : BLACK);
	dl_arrow(cx, cy, r, 4, dim ? GRAY : BLACK);
}
static void ep_go(double cx, double cy) {   /* › in a circle, as the download button */
	ring(cx, cy, BR - 1.5, 3, BLACK);
	line(cx - 5, cy - 11, cx + 6, cy, 4, BLACK), line(cx + 6, cy, cx - 5, cy + 11, 4, BLACK);
}
/* a row with artwork: apply tap highlight (DU invert) only over the text up to RIGHT, never over the artwork (inverting
 * a grey image with DU right before a screen transition leaves a picture-shaped ghost). The artwork column gets a plain
 * non-inverting hot region with the same id. */
static void art_row_hot(int id, double y, double h, double text_x, double right) {
	hot_plain(id, 0, y, text_x - 12, h);
	hot(id, text_x - 12, y, right - text_x + 12, h, 0);
}
static void ep_row(int i, PodShow *s, PodEp *e, double y, int with_art, int last) {
	double tx = with_art ? MARGIN + ART + 22 : MARGIN, bx0 = DW - MARGIN - 2 * EB, tw = bx0 - 10 - tx, h = with_art ? ROW_H : SH_ROW;
	if (with_art) art_draw(s, MARGIN, y + 16, ART);
	int grey = e->played;
	double ty = text_wrap(SEMI, 11, tx, y + 12, tw, 2, 0, LEFT, grey ? GRAY : BLACK, e->title);
	double sy = y + h - 44;
	if (with_art && ty < sy - 30) text_box(SANS, 9, tx, ty, tw, 34, LEFT, DARK, show_name(s));   /* (a title of one line) */
	char d[40], len[40], st[120];
	fmt_day(e->pub, d, sizeof(d));
	double hd = ep_heard(e);
	if (hd >= 0) {   /* (begun: what's left) */
		double l = playing_this(e) && ab_now()->ms > 0 ? ab_now()->ms : e->ms;
		fmt_len(l - (playing_this(e) ? ab_now()->at : e->at), len, sizeof(len));
		if (len[0]) strncat(len, " left", sizeof(len) - strlen(len) - 1);
	} else fmt_len(e->ms, len, sizeof(len));
	snprintf(st, sizeof(st), "%s%s%s", d, d[0] && len[0] ? " \xc2\xb7 " : "", len);
	double mw = ep_mark(s, e, tx, sy + 20), mx = tx + (mw > 0 ? mw + 12 : 0);
	text_box(SANS, 9, mx, sy, bx0 - mx, 40, LEFT, grey ? GRAY : DARK, st);
	double cy = y + h / 2 - 2;
	dl_button(s, e, bx0 + EB / 2, cy);
	ep_go(bx0 + EB + EB / 2, cy);
	if (!last) hline(tx, DW - MARGIN, y + h - 1, 1, LIGHT);
	if (with_art) art_row_hot(HOT_ROW0 + i, y, h - 2, tx, bx0);
	else hot(HOT_ROW0 + i, 0, y, bx0, h - 2, 0);
	/* (each a tap anywhere in its column of the row; the press inverts just its circle: hot_shape's rule) */
	hot_shape(HOT_DL0 + i, bx0, y, EB, h - 2, bx0 + EB / 2 - BR, cy - BR, 2 * BR, 2 * BR, BR);
	hot_shape(HOT_EP0 + i, bx0 + EB, y, DW - bx0 - EB, h - 2, bx0 + EB + EB / 2 - BR, cy - BR, 2 * BR, 2 * BR, BR);
}
/* the row's download button tapped: fetch it, try again, or (here) play it */
static void dl_tap(PodShow *s, PodEp *ep) {
	if (pod_have(s, ep)) {
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		push(&audiobook_screen);
		return;
	}
	if (is_dl(s, ep)) {
		long long got = pod_part(s, ep);
		if (ep->size > 0 && got >= 0) say("Downloading: %d%%", (int)(got * 100 / ep->size));
		else say("Downloading…");
	} else if (wants_dl(s, ep)) say("It downloads after the ones before it");
	else {
		ep->added = ep->added ? ep->added : (long)time(NULL), ep->played = 0;   /* (into Episodes, downloading) */
		fail_clear(ep->id);
		pod_save(&P);
		if (!have_ip()) wifi_user();   /* (explicit user action: turn Wi-Fi on even if held off) */
		logm("podcasts: download asked: %s", ep->title);
		net_kick();
	}
	redraw(RD_FAST);
}
/* Shows: 3 × 3 grid of cards, with artwork as large as three rows allow, a single-line title underneath, and a black
 * corner badge showing how many episodes are in Episodes (omitted when 0). Author and latest episode date appear on
 * the show's page. Tap opens the show; hold opens its actions. */
#define G_COLS 3
#define G_ROWS 3
#define G_T 44.0   /* the title's line under the artwork */
static double g_pitch(void) { return (list_bottom() - LIST_Y) / G_ROWS; }
static double g_art(void) { double a = g_pitch() - G_T - 20; return a > 210 ? 210 : a; }
static void show_card(int hot_id, PodShow *s, int k) {
	double cw = (DW - 2 * MARGIN) / G_COLS, a = g_art(), x = MARGIN + k % G_COLS * cw, y = LIST_Y + 6 + k / G_COLS * g_pitch();
	double ax = x + (cw - a) / 2;
	art_draw(s, ax, y, a);
	int inn = 0;
	for (int i = 0; i < s->nep; i++) inn += s->ep[i].added && !s->ep[i].played;
	if (inn) {   /* (the badge: over the artwork's top right corner) */
		char b[12];
		snprintf(b, sizeof(b), "%d", inn);
		double bw = text_w(SEMI, 9.5, b) + 26, bh = 40, bx = ax + a - bw + 8, by = y - 8;
		round_rect(bx - 3, by - 3, bw + 6, bh + 6, (bh + 6) / 2, WHITE);
		round_rect(bx, by, bw, bh, bh / 2, BLACK);
		text_box(SEMI, 9.5, bx, by, bw, bh, CENTRE, WHITE, b);
	}
	char t[200];
	snprintf(t, sizeof(t), "%s", s->title[0] ? s->title : "Checking the feed\xe2\x80\xa6");
	fit_text(t, sizeof(t), SEMI, 9.5, cw - 12);
	text_box(SEMI, 9.5, x + 6, y + a + 4, cw - 12, G_T - 6, CENTRE, BLACK, t);
	/* (no tap highlight over the artwork: inverting a grey image with DU leaves a ghost; art_row_hot's rule) */
	hot_plain(hot_id, x, y - 6, cw, g_pitch());
}
static int list_per(int shows) { return shows ? G_COLS * G_ROWS : per_page(LIST_Y, ROW_H); }
static int shows_order[512];
static int show_cmp(const void *a, const void *b) {   /* (the newest episode first) */
	const PodShow *x = &P.s[*(const int *)a], *y = &P.s[*(const int *)b];
	long nx = x->nep ? x->ep[0].pub : x->since, ny = y->nep ? y->ep[0].pub : y->since;
	return (nx < ny) - (nx > ny);
}
static int build_shows(void) {
	int n = P.n < 512 ? P.n : 512;
	for (int i = 0; i < n; i++) shows_order[i] = i;
	qsort(shows_order, (size_t)n, sizeof(int), show_cmp);
	return n;
}

/* ---- the actions card: an episode's, or a show's ----------------------------------------------------------------------- */
enum { A_PLAY = 1, A_DOWNLOAD, A_STOPDL, A_PLAYED, A_UNPLAYED, A_REMOVE, A_NOTES, A_SHOW, A_CHECK, A_UNSUB };
static int ac_show_only;
static char ac_sid[17], ac_eid[17];
static struct { const char *label; int code; } ac[8];
static int nac;
static void ac_open(const PodShow *s, const PodEp *e) {
	snprintf(ac_sid, sizeof(ac_sid), "%s", s->id);
	snprintf(ac_eid, sizeof(ac_eid), "%s", e ? e->id : "");
	ac_show_only = !e;
	push(&podcast_actions_screen);
}
static void ac_build(void) {
	PodShow *s = show_by(ac_sid);
	PodEp *e = ep_by(s, ac_eid);
	nac = 0;
#define ADD(l, c) (ac[nac].label = (l), ac[nac].code = (c), nac++)
	if (!s) return;
	if (ac_show_only) {
		ADD("Check for new episodes", A_CHECK), ADD("Unsubscribe", A_UNSUB);
		return;
	}
	if (!e) return;
	int have = pod_have(s, e);
	if (have) ADD(playing_this(e) ? "Open the player" : "Play", A_PLAY);
	else if (is_dl(s, e)) ADD("Stop downloading", A_STOPDL);
	else ADD("Download", A_DOWNLOAD);
	if (e->played) ADD("Mark as unplayed", A_UNPLAYED);
	else ADD(e->at <= 1000 && !playing_this(e) ? "Not interested" : "Mark as played", A_PLAYED);   /* (unstarted episodes
		are labeled "Not interested", stored the same as played) */
	if (e->added && !e->played) ADD(have ? "Remove from Episodes (deletes it)" : "Remove from Episodes", A_REMOVE);
	ADD("Notes", A_NOTES);
	if (top_drawn() != &podcast_show_screen && top_drawn() != &audio_screen) ADD("Go to the show", A_SHOW);
	else if (top_drawn() == &audio_screen) ADD("Go to the show", A_SHOW);
#undef ADD
}
#define AC_BH 76.0
#define AC_GAP 14.0
static void ac_title(char *t, size_t n) {
	PodShow *s = show_by(ac_sid);
	PodEp *e = ep_by(s, ac_eid);
	snprintf(t, n, "%s", e ? e->title : s ? show_name(s) : "");
}
static double ac_top(void) {   /* the buttons' top, under the title's lines (≤ 3) */
	char t[400];
	ac_title(t, sizeof(t));
	int l = text_lines(SEMI, 11.5, DW - 2 * MARGIN - 60, t);
	return 24 + (l < 1 ? 1 : l > 3 ? 3 : l) * line_h(SEMI, 11.5) + 22;
}
static double ac_h(void) { return ac_top() + nac * (AC_BH + AC_GAP) + 16; }
static double ac_y(void) { return (DH - ac_h()) / 2; }
static Rect ac_area(void) { ac_build(); return drect(MARGIN - 10, ac_y() - 10, DW - 2 * MARGIN + 20, ac_h() + 20); }
static void ac_draw(void) {
	ac_build();
	double x = MARGIN, y = ac_y(), w = DW - 2 * MARGIN, h = ac_h(), by = y + ac_top();
	card_frame(x, y, w, h);
	hot_plain(99, x, y, w, h);
	char t[400];
	ac_title(t, sizeof(t));
	text_wrap(SEMI, 11.5, x + 30, y + 24, w - 60, 3, 0, LEFT, BLACK, t);
	for (int i = 0; i < nac; i++)
		button(100 + i, x + 30, by + i * (AC_BH + AC_GAP), w - 60, AC_BH, ac[i].label, i == 0);
}
static void open_show(const char *sid);
static void ac_played_do(PodShow *s, PodEp *ep) {
	logm("podcasts: %s: %s", ep->at <= 1000 && !playing_this(ep) ? "not interested" : "marked played", ep->title);
	if (playing_this(ep)) ab_close();
	ep->played = 1, ep->at = 0;
	if (!is_dl(s, ep)) pod_drop_file(s, ep);
	else dl_stop();
	pod_save(&P);
}
static void ac_played_yes(void *ctx) {
	(void)ctx;
	PodShow *s = show_by(ac_sid);
	PodEp *ep = ep_by(s, ac_eid);
	if (s && ep) ac_played_do(s, ep);
	if (top() == &podcast_actions_screen) pop();
	redraw(RD_FAST);
}
static void ac_remove_do(PodShow *s, PodEp *ep) {
	if (playing_this(ep)) ab_close();
	if (is_dl(s, ep)) dl_stop();
	ep->added = 0;
	pod_drop_file(s, ep);
	pod_save(&P);
}
static void ac_remove_yes(void *ctx) {
	(void)ctx;
	PodShow *s = show_by(ac_sid);
	PodEp *ep = ep_by(s, ac_eid);
	if (s && ep) ac_remove_do(s, ep);
	if (top() == &podcast_actions_screen) pop();
	redraw(RD_FAST);
}
static void ac_unsub_yes(void *ctx) {
	(void)ctx;
	PodShow *s = show_by(ac_sid);
	if (s) {
		const AbBook *b = ab_now();
		PodEp *pe;
		if (b && ep_find(b->id, &pe) == s) ab_close();
		if (dl_busy && !strcmp(dl_sid, s->id)) dl_stop();
		logm("podcasts: unsubscribed from %s", show_name(s));
		pod_remove(&P, (int)(s - P.s));
		thumbs_free();
		pod_save(&P);
	}
	if (top() == &podcast_actions_screen) pop();
	if (top() == &podcast_show_screen) pop();
	redraw(RD_FAST);
}
static void ac_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == 99) return;
	if (e->hot < 100 || e->hot >= 100 + nac) { pop(); return; }
	int code = ac[e->hot - 100].code;
	PodShow *s = show_by(ac_sid);
	PodEp *ep = ep_by(s, ac_eid);
	if (!s || (!ep && code != A_CHECK && code != A_UNSUB)) { pop(); return; }
	switch (code) {
	case A_PLAY:
		pop();
		if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		if (top() != &audio_screen) push(&audiobook_screen);
		else redraw(RD_FAST);
		return;
	case A_DOWNLOAD:
		ep->added = ep->added ? ep->added : (long)time(NULL), ep->played = 0;
		fail_clear(ep->id);
		pod_save(&P);
		if (!have_ip()) wifi_user();   /* (explicit user action: turn Wi-Fi on even if held off) */
		net_kick();
		break;
	case A_STOPDL: dl_stop(); break;
	case A_PLAYED:   /* (deleting a downloaded file requires confirmation) */
		if (pod_have(s, ep)) {
			ui_confirm(e->y, ep->at <= 1000 && !playing_this(ep) ? "Mark not interested?" : "Mark as played?",
				   "Its downloaded audio file is deleted.", "Delete", ac_played_yes, NULL);
			return;
		}
		ac_played_do(s, ep);
		break;
	case A_UNPLAYED: ep->played = 0, ep->at = 0, pod_save(&P); break;
	case A_REMOVE:   /* (deleting a downloaded file requires confirmation) */
		if (pod_have(s, ep)) {
			ui_confirm(e->y, "Remove this episode?", "Its downloaded audio file is deleted.", "Remove", ac_remove_yes, NULL);
			return;
		}
		ac_remove_do(s, ep);
		break;
	case A_NOTES:
		snprintf(nt_sid, sizeof(nt_sid), "%s", s->id), snprintf(nt_eid, sizeof(nt_eid), "%s", ep->id);
		pop();
		push(&podcast_notes_screen);
		return;
	case A_SHOW:
		pop();
		if (top() == &audio_screen) audio_open_show(s->id);
		else open_show(s->id);
		return;
	case A_CHECK: s->checked = 0, net_kick(); break;
	case A_UNSUB:
		ui_confirm(e->y, "Unsubscribe from this show?",
			   "Its downloaded episodes are deleted.", "Unsubscribe", ac_unsub_yes, NULL);
		return;
	default: break;
	}
	pop();
}
static void ac_enter(void) {
	if (!getenv("CYBERSLATE_PREVIEW") || ac_sid[0]) return;
	build_eps();   /* (previews: the first episode in Episodes) */
	if (nref) snprintf(ac_sid, sizeof(ac_sid), "%s", refs[0].s->id), snprintf(ac_eid, sizeof(ac_eid), "%s", refs[0].e->id);
}
static void pc_tick(void);
Screen podcast_actions_screen = {.name = "podcast_actions", .enter = ac_enter, .draw = ac_draw, .event = ac_event, .overlay = 1, .blur = 1,
				 .area = ac_area, .tick = pc_tick};

/* ---- Bookmarks tab ---------------------------------------------------------------------------------------------------
 * All episode bookmarks (CYBERSLATE_HOME/podcasts/EPID.marks), newest first. A tap plays the episode from that timestamp if
 * it is still on the Kindle, otherwise plays the saved 60 s clip around the bookmark (podcasts/clips/) so finished and
 * deleted episodes stay listenable; with neither, re-queues the episode download. × opens a delete confirmation for
 * the bookmark and its clip. */
#define BM_ROW 104.0
#define BM_MAX 300
enum { HOT_BM0 = 30000, HOT_BMDEL0 = 31000 };
typedef struct { char id[17], note[300], label[420], clip[96]; double ms; long when; } PodMark;
static PodMark bm[BM_MAX];
static int nbm, bm_page;
static int bm_cmp(const void *a, const void *b) {
	long x = ((const PodMark *)a)->when, y = ((const PodMark *)b)->when;
	return x < y ? 1 : x > y ? -1 : 0;
}
static int bm_per(void) { return per_page(LIST_Y, BM_ROW); }
static int bm_pages(void) { return nbm ? (nbm + bm_per() - 1) / bm_per() : 1; }
static void bm_clip_path(const char *name, char *p, size_t n) { snprintf(p, n, "%s/podcasts/clips/%s", cs_home, name); }
static void bm_load(void) {
	char d[1200], p[1500], line[1200], *f[6];
	nbm = 0;
	snprintf(d, sizeof(d), "%s/podcasts", cs_home);
	DIR *dir = opendir(d);
	struct dirent *de;
	while (dir && (de = readdir(dir))) {
		size_t l = strlen(de->d_name);
		if (l < 7 || l > 22 || strcmp(de->d_name + l - 6, ".marks")) continue;
		snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
		FILE *fp = fopen(p, "r");
		while (fp && nbm < BM_MAX && fgets(line, sizeof(line), fp)) {
			int n = player_mark_fields(line, f, 6);
			if (n < 3) continue;
			PodMark *m = &bm[nbm++];
			snprintf(m->id, sizeof(m->id), "%.*s", (int)(l - 6), de->d_name);
			m->ms = atof(f[1]), m->when = atol(f[2]);
			snprintf(m->note, sizeof(m->note), "%s", n > 3 ? f[3] : "");
			snprintf(m->label, sizeof(m->label), "%s", n > 4 ? f[4] : "");
			snprintf(m->clip, sizeof(m->clip), "%s", n > 5 ? f[5] : "");
			if (!m->label[0]) {   /* (marks files written before the label column existed: fall back to the episode's name) */
				PodEp *e;
				PodShow *s = ep_find(m->id, &e);
				if (s && e) snprintf(m->label, sizeof(m->label), "%.200s \xe2\x80\x94 %.200s", show_name(s), e->title);
				else snprintf(m->label, sizeof(m->label), "An episode no longer in Podcasts");
			}
		}
		if (fp) fclose(fp);
	}
	if (dir) closedir(dir);
	qsort(bm, (size_t)nbm, sizeof(bm[0]), bm_cmp);
	if (bm_page >= bm_pages()) bm_page = bm_pages() - 1;
}
/* what a tap on it will do: 2 play the episode from there, 1 play its clip, 0 ask for the episode again, -1 nothing */
static int bm_way(const PodMark *m) {
	PodEp *e;
	PodShow *s = ep_find(m->id, &e);
	char cp[1500];
	if (s && e && pod_have(s, e)) return 2;
	if (m->clip[0] && !strchr(m->clip, '/') && (bm_clip_path(m->clip, cp, sizeof(cp)), exists(cp))) return 1;
	return s && e ? 0 : -1;
}
static void bm_draw(void) {
	if (!nbm) {
		text_box(SEMI, 14, MARGIN, 360, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No bookmarks yet");
		text_wrap(SANS, 10.5, MARGIN + 30, 440, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			  "The ribbon with a + on the player keeps the place, and the minute around it as a clip you can still "
			  "hear once the episode is gone.");
		return;
	}
	int per = bm_per();
	for (int k = 0; k < per && bm_page * per + k < nbm; k++) {
		int i = bm_page * per + k;
		const PodMark *m = &bm[i];
		double y = LIST_Y + k * BM_ROW, tw = DW - 2 * MARGIN - 90;
		char t[24], d[32], l1[420], l2[500];
		static const char *const WAY[] = {"", " \xc2\xb7 its clip", ""};
		int way = bm_way(m);
		fmt_clock(m->ms, t, sizeof(t));
		time_t w = (time_t)m->when;
		strftime(d, sizeof(d), "%b %d", localtime(&w));
		snprintf(l1, sizeof(l1), "%s", m->label);
		fit_text(l1, sizeof(l1), SEMI, 10, tw);
		snprintf(l2, sizeof(l2), "%s \xc2\xb7 %s%s%s%s", t, d, way < 0 ? " \xc2\xb7 not kept" : way == 0 ? " \xc2\xb7 not on this Kindle" : WAY[way],
			 m->note[0] ? "  \xc2\xb7  " : "", m->note);
		fit_text(l2, sizeof(l2), SANS, 9, tw);
		text_box(SEMI, 10, MARGIN, y + 8, tw, 42, LEFT, BLACK, l1);
		text_box(SANS, 9, MARGIN, y + 52, tw, 38, LEFT, DARK, l2);
		text_box(SEMI, 13, DW - MARGIN - 60, y, 60, BM_ROW - 8, CENTRE, BLACK, "\xc3\x97");
		hot(HOT_BMDEL0 + i, DW - MARGIN - 70, y, 80, BM_ROW - 6, 12);
		hot(HOT_BM0 + i, MARGIN - 10, y, DW - 2 * MARGIN - 70, BM_ROW - 6, 12);
		hline(MARGIN, DW - MARGIN, y + BM_ROW - 3, 1, LIGHT);
	}
	if (bm_pages() > 1) pager(list_bottom(), bm_page, bm_pages());
}
static void bm_open(const PodMark *m) {
	int way = bm_way(m);
	if (way == 1) {   /* its clip: a book of one file in the player, from its start */
		static char title[460], file[1500];
		AbBook b;
		AbFile f;
		memset(&b, 0, sizeof(b)), memset(&f, 0, sizeof(f));
		bm_clip_path(m->clip, file, sizeof(file));
		snprintf(title, sizeof(title), "Clip \xc2\xb7 %.400s", m->label);
		snprintf(b.id, sizeof(b.id), "c%.15s", m->id);   /* (not the episode's own: its place isn't the clip's) */
		b.dir = (char *)pod_root(), b.title = title, b.author = (char *)"A bookmark's minute", b.cover = (char *)"";
		f.path = file, f.name = (char *)"Clip";
		b.f = &f, b.nf = 1;
		logm("podcasts: a bookmark's clip: %s", m->clip);
		ab_play_at(&b, 0, 0);
		push(&audiobook_screen);
		return;
	}
	if (way < 0) { say("That episode isn't in Podcasts any more, and no clip of it was kept"); redraw(RD_FAST); return; }
	const char *why = podcasts_open_at(m->id, m->ms);   /* (here: plays from there; not here: asked for again, said) */
	if (why) say("%s", why);
	else if (way == 2) { push(&audiobook_screen); return; }
	redraw(RD_FAST);
}
static int bm_del_idx = -1;
static void bm_del_yes(void *ctx) {
	(void)ctx;
	int i = bm_del_idx;
	if (i < 0 || i >= nbm) return;
	char p[1500], pre[48];
	snprintf(p, sizeof(p), "%s/podcasts/%s.marks", cs_home, bm[i].id);
	snprintf(pre, sizeof(pre), "0\t%.0f\t", bm[i].ms);
	logm("podcasts: a bookmark deleted (%s at %.0f s): %s", bm[i].id, bm[i].ms / 1000, player_marks_drop(p, pre) ? "done" : "not found");
	if (bm[i].clip[0] && !strchr(bm[i].clip, '/')) {
		bm_clip_path(bm[i].clip, p, sizeof(p)), unlink(p);
		strncat(p, ".part", sizeof(p) - strlen(p) - 1), unlink(p);
	}
	bm_load();
	redraw(RD_FAST);
}
static void bm_event(const Ev *e) {   /* (a tap on a row or its ×) */
	int h = e->hot;
	if (h >= HOT_BM0 && h < HOT_BM0 + nbm) { bm_open(&bm[h - HOT_BM0]); return; }
	if (h >= HOT_BMDEL0 && h < HOT_BMDEL0 + nbm) {
		bm_del_idx = h - HOT_BMDEL0;
		ui_confirm(e->y, "Delete this bookmark?", "Its note and clip go with it.", "Delete", bm_del_yes, NULL);
	}
}

/* ---- Episodes | Shows | Bookmarks ------------------------------------------------------------------------------------ */
static int tab, lpage;
static void list_draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{"+", HOT_ADD}};
	header_n("Podcasts", hb, 1);
	ab_draw_now("Podcasts");
	static const char *TL[] = {"Episodes", "Shows", "Bookmarks"};
	segmented_pill(HOT_TAB0, MARGIN, TAB_Y, DW - 2 * MARGIN, TAB_H, TL, NULL, 3, tab);
	status_draw(ST_Y);
	if (tab == 2) { bm_draw(); return; }
	int per = list_per(tab), n;
	if (!tab) {
		build_eps();
		n = nref;
	} else n = build_shows();
	int pages = n ? (n + per - 1) / per : 1;
	if (lpage >= pages) lpage = pages - 1;
	if (!n) {
		const char *t = !P.n ? "No podcasts yet" : !tab ? "Nothing new" : "No shows";
		const char *s = P.n && !tab ? "New episodes of your shows come here and download by themselves. A show's "
					      "page has all its episodes."
					    : "Tap + to find shows in Apple's podcast directory, or to type a feed's address.";
		text_box(SEMI, 14, MARGIN, 360, DW - 2 * MARGIN, 60, CENTRE, BLACK, t);
		text_wrap(SANS, 10.5, MARGIN + 30, 440, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, s);
		return;
	}
	for (int i = lpage * per, k = 0; i < n && k < per; i++, k++) {
		double y = LIST_Y + k * ROW_H;
		int last = i + 1 == n || k + 1 == per;
		if (!tab) ep_row(i, refs[i].s, refs[i].e, y, 1, last);
		else show_card(HOT_ROW0 + i, &P.s[shows_order[i]], k);
	}
	if (pages > 1) pager(list_bottom(), lpage, pages);
}
static void open_show(const char *sid);
static void list_event(const Ev *e) {
	int per = tab == 2 ? bm_per() : list_per(tab), n = tab == 2 ? nbm : tab ? P.n : (build_eps(), nref), pages = n ? (n + per - 1) / per : 1;
	if (pager_event(e, tab == 2 ? &bm_page : &lpage, pages, PG_WRAP | PG_POP)) return;
	if (tab == 1) build_shows();
	if (tab != 2 && e->type == EV_HOLD && e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + n) {
		int i = e->hot - HOT_ROW0;
		if (!tab) ac_open(refs[i].s, refs[i].e);
		else ac_open(&P.s[shows_order[i]], NULL);
		return;
	}
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_BACK: pop(); return;
	case HOT_ADD: push(&podcast_search_screen); return;
	case HOT_TAB0: case HOT_TAB0 + 1: case HOT_TAB0 + 2:
		tab = e->hot - HOT_TAB0, lpage = bm_page = 0;
		if (tab == 2) bm_load();
		redraw(RD_FAST);
		return;
	case HOT_STATUS: if (!rf_busy && !dl_busy) refresh_all(), wifi_user(); redraw(RD_FAST); return;   /* (explicit Refresh tap) */
	case AB_HOT_MINI: push(&audiobook_screen); return;
	case AB_HOT_MINI_PLAY: ab_toggle_play_tap(); redraw(RD_FAST); return;
	default: break;
	}
	if (tab == 2) { bm_event(e); return; }
	if (!tab && e->hot >= HOT_DL0 && e->hot < HOT_DL0 + n) { dl_tap(refs[e->hot - HOT_DL0].s, refs[e->hot - HOT_DL0].e); return; }
	if (!tab && e->hot >= HOT_EP0 && e->hot < HOT_EP0 + n) { ac_open(refs[e->hot - HOT_EP0].s, refs[e->hot - HOT_EP0].e); return; }
	if (e->hot < HOT_ROW0 || e->hot >= HOT_ROW0 + n) return;
	int i = e->hot - HOT_ROW0;
	if (tab) { open_show(P.s[shows_order[i]].id); return; }
	PodShow *s = refs[i].s;
	PodEp *ep = refs[i].e;
	if (pod_have(s, ep)) {
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		push(&audiobook_screen);
	} else if (failed(ep->id)) {
		fail_clear(ep->id);
		net_kick();
		redraw(RD_FAST);
	} else say(is_dl(s, ep) ? "Downloading: it plays once it's here" : "It downloads once the ones before it are done"), redraw(RD_FAST);
}
static void pc_tick(void) {   /* every Podcasts screen's: the player's lines, the network, the status line */
	ab_tick_all();
	Screen *t = top();
	if (!t) return;
	t->tick_ms = ab_tick_ms();
	if (t == &podcasts_screen) status_repaint(ST_Y);
}
static void list_resume(void) {
	build_eps();
	if (tab == 2) bm_load();   /* (back from the player: a bookmark made or deleted there) */
}
static void list_enter(void) {
	bg_feeds = 0;
	if (pod_bg) pod_bg = 0, pod_have_reset(&P), logm("podcasts: open again (its downloads went on)");   /* (P, the children: as they are) */
	else pod_load(&P), pod_gen++;
	pod_open = 1, tab = 0, lpage = 0;
	ab_use(&HOST);
	for (int i = 0; i < P.n; i++)   /* (a played episode's file left behind: gone) */
		for (int k = 0; k < P.s[i].nep; k++)
			if (P.s[i].ep[k].played) pod_drop_file(&P.s[i], &P.s[i].ep[k]);
	cue_last();
	if (getenv("CYBERSLATE_POD_TAB")) tab = atoi(getenv("CYBERSLATE_POD_TAB"));   /* (previews) */
	if (tab == 2) bm_load();
	if (getenv("CYBERSLATE_POD_NOW")) {   /* (previews: the header's pill, the first downloaded episode) */
		build_eps();
		for (int i = 0; i < nref; i++)
			if (pod_have(refs[i].s, refs[i].e)) { play_ep(refs[i].s, refs[i].e); break; }
	}
	if (getenv("CYBERSLATE_POD_IMPORT")) say("%s", h_added(getenv("CYBERSLATE_POD_IMPORT")));   /* (tests: a file imported) */
	logm("podcasts: %d shows, %.0f min saved by Smart Speed", P.n, P.saved / 60000);
	net_kick();
}
static int bg_wanted(void) {   /* a download going, waiting for Wi-Fi or a retry, or one in Episodes not here yet */
	if (dl_busy || rf_busy || dl_retry_at) return 1;
	for (int i = 0; i < P.n; i++)
		for (int k = 0; k < P.s[i].nep; k++)
			if (wants_dl(&P.s[i], &P.s[i].ep[k])) return 1;
	return 0;
}
static void pod_stop(void) {   /* the children stopped (a .part kept: the next download goes on from it), P freed */
	dl_stop();
	pod_save(&P);
	pod_free(&P);
	pod_open = pod_bg = bg_feeds = 0, pod_gen++, rf_busy = art_busy = dl_busy = 0, net_since = 0, nfails = 0, nart_tried = 0;
	dl_retry_at = 0, dl_tries = 0;
}
static void bg_end(const char *why) {
	logm("podcasts: background downloads end: %s", why);
	pod_stop();
}
void podcasts_quit(void) { if (pod_bg) bg_end("the app is closing"); }   /* (the host, on its way out) */
static void list_leave(void) {   /* (the app closes: the sound stops, the places kept, the children stopped, or on: below) */
	ab_close();
	pod_save(&P);
	thumbs_free();
	free(refs), refs = NULL, nref = cref = 0;
	ab_use(NULL);
	pod_open = 0;
	if (!offline() && bg_wanted()) {
		pod_bg = 1;
		logm("podcasts: closed; the downloads go on%s", dl_busy ? "" : " (waiting)");
		return;
	}
	pod_stop();
}
Screen podcasts_screen = {.name = "podcasts", .enter = list_enter, .draw = list_draw, .event = list_event, .tick = pc_tick,
			  .resume = list_resume, .leave = list_leave, .moves = 1};

/* ---- a show's page ---------------------------------------------------------------------------------------------------- */
#define SH_ART 120.0
#define SH_LIST (HEADER_H + SH_ART + 44)
static char sh_sid[17];
static int sh_page;
static void open_show(const char *sid) {
	snprintf(sh_sid, sizeof(sh_sid), "%s", sid);
	sh_page = 0;
	push(&podcast_show_screen);
}
static void sh_draw(void) {
	clear_screen(WHITE);
	PodShow *s = show_by(sh_sid);
	HeaderBtn hb[] = {{"…", HOT_MORE}};
	header_n("", hb, 1);
	if (!s) return;
	ab_draw_now("");
	double y = HEADER_H + 20, tx = MARGIN + SH_ART + 24, tw = DW - MARGIN - tx;
	art_draw(s, MARGIN, y, SH_ART);
	double ty = text_wrap(BOLD, 13, tx, y, tw, 2, 0, LEFT, BLACK, s->title[0] ? s->title : "Checking the feed…");
	if (s->author[0] && ty + 32 <= y + SH_ART - 30) text_box(SANS, 10, tx, ty, tw, 32, LEFT, DARK, s->author);
	char l[120];
	if (rf_busy && !strcmp(rf_sid, s->id)) snprintf(l, sizeof(l), "Checking…");
	else snprintf(l, sizeof(l), "%d episode%s", s->nep, s->nep == 1 ? "" : "s");
	text_box(SANS, 9, tx, y + SH_ART - 30, tw, 32, LEFT, GRAY, l);
	int nnew = 0, nhere = 0;   /* (counts of new and downloaded episodes, matching the row icons) */
	for (int i = 0; i < s->nep; i++) nnew += ep_new(s, &s->ep[i]), nhere += pod_have(s, &s->ep[i]);
	double cx = tx + text_w(SANS, 9, l) + 26, cy = y + SH_ART - 14;
	char c[16];
	if (nnew) {
		cx += new_tag(cx, cy) + 8;
		snprintf(c, sizeof(c), "%d", nnew);
		text_box(SEMI, 9, cx, cy - 16, 80, 32, LEFT, BLACK, c);
		cx += text_w(SEMI, 9, c) + 24;
	}
	if (nhere) {
		disc(cx + 13, cy, 13, BLACK), play_glyph(cx + 14, cy, 13, WHITE);   /* (on the Kindle: ▶, as the rows) */
		snprintf(c, sizeof(c), "%d", nhere);
		text_box(SEMI, 9, cx + 32, cy - 16, 80, 32, LEFT, BLACK, c);
	}
	/* transient status note (e.g. "Downloading: it plays once it's here"), drawn over the counts */
	if (note[0] && now_ms() < note_until) {
		fill_rect(tx - 2, y + SH_ART - 32, DW - MARGIN - tx + 2, 36, WHITE);
		char nt[200];
		snprintf(nt, sizeof(nt), "%s", note);
		text_box(SEMI, 9, tx, y + SH_ART - 30, tw, 32, LEFT, BLACK, nt);
	}
	hline(MARGIN, DW - MARGIN, SH_LIST - 10, 2, BLACK);
	int per = per_page(SH_LIST, SH_ROW), pages = s->nep ? (s->nep + per - 1) / per : 1;
	if (sh_page >= pages) sh_page = pages - 1;
	for (int i = sh_page * per, k = 0; i < s->nep && k < per; i++, k++)
		ep_row(i, s, &s->ep[i], SH_LIST + k * SH_ROW, 0, i + 1 == s->nep || k + 1 == per);
	if (pages > 1) pager(list_bottom(), sh_page, pages);
}
static void sh_event(const Ev *e) {
	PodShow *s = show_by(sh_sid);
	if (!s) { if (e->type == EV_TAP) pop(); return; }
	int per = per_page(SH_LIST, SH_ROW), pages = s->nep ? (s->nep + per - 1) / per : 1;
	if (pager_event(e, &sh_page, pages, PG_WRAP | PG_POP)) return;
	if (e->type == EV_HOLD && e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + s->nep) { ac_open(s, &s->ep[e->hot - HOT_ROW0]); return; }
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_BACK: pop(); return;
	case HOT_MORE: ac_open(s, NULL); return;
	case AB_HOT_MINI: push(&audiobook_screen); return;
	case AB_HOT_MINI_PLAY: ab_toggle_play_tap(); redraw(RD_FAST); return;
	default: break;
	}
	if (e->hot >= HOT_DL0 && e->hot < HOT_DL0 + s->nep) { dl_tap(s, &s->ep[e->hot - HOT_DL0]); return; }
	if (e->hot >= HOT_EP0 && e->hot < HOT_EP0 + s->nep) { ac_open(s, &s->ep[e->hot - HOT_EP0]); return; }
	if (e->hot < HOT_ROW0 || e->hot >= HOT_ROW0 + s->nep) return;
	PodEp *ep = &s->ep[e->hot - HOT_ROW0];
	if (pod_have(s, ep)) {   /* (here: play it) */
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		push(&audiobook_screen);
		return;
	}
	if (is_dl(s, ep)) { say("Downloading: it plays once it's here"); redraw(RD_FAST); return; }
	ep->added = (long)time(NULL), ep->played = 0;   /* (not here: into Episodes, downloading) */
	fail_clear(ep->id);
	pod_save(&P);
	if (!have_ip()) wifi_user();
	logm("podcasts: download asked: %s", ep->title);
	net_kick();
	redraw(RD_FAST);
}
static void sh_enter(void) {
	if (getenv("CYBERSLATE_PREVIEW") && !sh_sid[0] && P.n) snprintf(sh_sid, sizeof(sh_sid), "%s", P.s[0].id);   /* (previews) */
}
Screen podcast_show_screen = {.name = "podcast_show", .enter = sh_enter, .draw = sh_draw, .event = sh_event, .tick = pc_tick,
			      .moves = 1};

/* ---- Add a podcast: Apple's search, or a feed's address ------------------------------------------------------------- */
#define F_Y (HEADER_H + 20)
#define F_H 66.0
#define HIT_Y (F_Y + F_H + 20)
#define HIT_H 118.0
#define HIT_ART 92.0
typedef struct { char title[200], author[160], feed[700], art[500], small[500]; } Hit;
static Hit hits[20];
static Gray hit_th[20];
static int nhits = -1, searching, s_go, s_page;
static char s_dir[1100], q[600];
static void s_thumbs_free(void) {
	for (int i = 0; i < 20; i++) gray_free(&hit_th[i]);
}
static int is_url(const char *s) { return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8) || strstr(s, "://"); }
static int subscribed(const Hit *h) {
	char id[17];
	pod_id(h->feed, id);
	return show_by(id) != NULL;
}
static void hits_read(void) {   /* s_dir/results.json → hits */
	char p[1200];
	snprintf(p, sizeof(p), "%s/results.json", s_dir);
	struct stat st;
	nhits = 0;
	if (stat(p, &st) || st.st_size <= 0 || st.st_size > 4 << 20) return;
	char *b = malloc((size_t)st.st_size + 1);
	int n = b ? read_file(p, b, (size_t)st.st_size + 1) : -1;
	jtok *t = malloc(sizeof(jtok) * 8000);
	int nt = n > 0 && t ? json_parse(b, (size_t)n, t, 8000) : -1;
	int arr = nt > 0 ? json_get(b, t, 0, "results") : -1;
	for (int i = 0; arr >= 0 && nhits < 20; i++) {
		int o = json_at(t, arr, i);
		if (o < 0) break;
		Hit *h = &hits[nhits];
		memset(h, 0, sizeof(*h));
		int k;
		if ((k = json_get(b, t, o, "collectionName")) >= 0) json_str(b, t, k, h->title, sizeof(h->title));
		if ((k = json_get(b, t, o, "artistName")) >= 0) json_str(b, t, k, h->author, sizeof(h->author));
		if ((k = json_get(b, t, o, "feedUrl")) >= 0) json_str(b, t, k, h->feed, sizeof(h->feed));
		if ((k = json_get(b, t, o, "artworkUrl600")) >= 0) json_str(b, t, k, h->art, sizeof(h->art));
		if ((k = json_get(b, t, o, "artworkUrl100")) >= 0) json_str(b, t, k, h->small, sizeof(h->small));
		if (h->title[0] && h->feed[0]) nhits++;   /* (no feed: Apple's own, not to be had) */
	}
	free(t), free(b);
}
static void thumbs_done(int st, const char *out, void *ctx) {
	(void)st, (void)out;
	if ((intptr_t)ctx != pod_gen) return;
	s_thumbs_free();
	if (top() == &podcast_search_screen) redraw(RD_FAST);
}
static void search_done(int st, const char *out, void *ctx) {
	if ((intptr_t)ctx != pod_gen) return;
	searching = 0;
	hits_read();
	s_page = 0;
	logm("podcasts: search \"%s\": %d (%d)", q, nhits, st);
	if (st) {
		char why[120] = "";
		if (out) snprintf(why, sizeof(why), "%s", out), why[strcspn(why, "\n")] = 0;
		logm("podcasts: search failed: %s", why);
		say("%s", have_ip() ? "The search didn't answer" : wifi_off_say("No Wi-Fi: turn it on to search"));
	}
	if (nhits > 0) {   /* the pictures, small, in one child */
		char cmd[16000], d[1200];
		sh_quote(d, sizeof(d), s_dir);
		int n = snprintf(cmd, sizeof(cmd), "cd %s && rm -f t*.jpg;", d);
		for (int i = 0; i < nhits && n < (int)sizeof(cmd) - 700; i++) {
			char u[600];
			sh_quote(u, sizeof(u), hits[i].small);
			if (hits[i].small[0]) n += snprintf(cmd + n, sizeof(cmd) - (size_t)n, " curl -sS -f -m 15 -o t%d.jpg %s;", i, u);
		}
		snprintf(cmd + n, sizeof(cmd) - (size_t)n, " true");
		spawn(cmd, thumbs_done, (void *)(intptr_t)pod_gen);
	}
	s_thumbs_free();
	if (top() == &podcast_search_screen) redraw(RD_FAST);
}
static void url_enc(const char *s, char *o, size_t n) {
	size_t k = 0;
	for (; *s && k + 4 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o[k++] = (char)c;
		else if (c == ' ') o[k++] = '+';
		else k += (size_t)snprintf(o + k, n - k, "%%%02X", c);
	}
	o[k] = 0;
}
static void subscribe(const char *feed, const char *title, const char *author, const char *art) {
	int i = pod_add(&P, feed, title, author, art);
	PodShow *s = &P.s[i];
	s->checked = 0;
	pod_save(&P);
	logm("podcasts: subscribed to %s (%s)", show_name(s), feed);
	net_kick();
}
static EdOpts s_opts;
static void search_go(void) {
	int n;
	const char *t = ed_text(&n);
	char b[600];
	snprintf(b, sizeof(b), "%.*s", n, t);
	for (char *c = b; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	char *a = b;
	while (*a == ' ') a++;
	size_t k = strlen(a);
	while (k && a[k - 1] == ' ') a[--k] = 0;
	snprintf(q, sizeof(q), "%s", a);
	if (strcmp(q, b) || memchr(t, '\n', (size_t)n)) ed_close(), ed_open(&s_opts, q, (int)strlen(q), 0);   /* (the Enter out of it) */
	ed_set_kb(0);
	if (!q[0]) return;
	if (is_url(q)) {   /* a feed's address: subscribed, its title from the feed */
		subscribe(q, "", "", "");
		pop();
		tab = 1, lpage = 0;
		say("Subscribed: reading the feed…");
		redraw(RD_FAST);
		return;
	}
	char enc[1800], url[2000], qu[2100], qd[1300], cmd[4000];
	url_enc(q, enc, sizeof(enc));
	snprintf(url, sizeof(url), "https://itunes.apple.com/search?media=podcast&entity=podcast&limit=20&term=%s", enc);
	mkdir(s_dir, 0755);
	char res[1200];
	snprintf(res, sizeof(res), "%s/results.json", s_dir);
	unlink(res);
	sh_quote(qu, sizeof(qu), url), sh_quote(qd, sizeof(qd), res);
	snprintf(cmd, sizeof(cmd), "curl -sS -f -m 30 -A '%s' -o %s %s 2>&1", UA, qd, qu);
	searching = 1, nhits = -1;
	if (!have_ip()) wifi_user();   /* (explicit search action) */
	spawn(cmd, search_done, (void *)(intptr_t)pod_gen);
	redraw(RD_FAST);
}
static int s_had;   /* (the field had words when last drawn: its × shows) */
static int s_changed(void) {
	int n;
	const char *t = ed_text(&n);
	if (memchr(t, '\n', (size_t)n)) s_go = 1;   /* (the keyboard's Enter: search, after this batch) */
	if ((n > 0) != s_had) { redraw(RD_FAST); return 1; }   /* (the × comes or goes) */
	return 0;
}
/* clear button (×) at the right end of the search box whenever non-empty; tapping clears it and keeps the keyboard up */
#define CLR_R 22.0
static void s_clear_x(void) {
	int n;
	ed_text(&n);
	s_had = n > 0;
	if (!s_had) return;
	double cx = DW - MARGIN - 28, cy = F_Y + F_H / 2;
	disc(cx, cy, CLR_R, DARK);
	line(cx - 8, cy - 8, cx + 8, cy + 8, 3.5, WHITE), line(cx - 8, cy + 8, cx + 8, cy - 8, 3.5, WHITE);
	hot_shape(HOT_CLEAR, cx - 34, F_Y, 68, F_H, cx - CLR_R, cy - CLR_R, 2 * CLR_R, 2 * CLR_R, CLR_R);
}
static void s_kb(int on) { (void)on, redraw(RD_FAST); }
static int s_enter(void) { s_go = 1; return 1; }
static int hits_per(void) {
	double bottom = ed_osk() ? KB_TOP - 10 : DH - PAGER_H;
	int n = (int)((bottom - HIT_Y) / HIT_H);
	return n < 1 ? 1 : n;
}
static void s_draw(void) {
	clear_screen(WHITE);
	header("Add a podcast", "Search", HOT_GO);
	round_frame(MARGIN - 6, F_Y, DW - 2 * MARGIN + 12, F_H, 14, 2, GRAY);
	ed_draw();
	s_clear_x();
	double y = HIT_Y;
	if (searching) { text_box(SANS, 10.5, MARGIN, y + 20, DW - 2 * MARGIN, 50, CENTRE, DARK, "Searching…"); return; }
	if (now_ms() < note_until) text_box(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 44, CENTRE, BLACK, note), y += 50;
	if (nhits < 0) {
		double hy = text_wrap(SANS, 10, MARGIN + 10, y + 10, DW - 2 * MARGIN - 20, 0, 0, LEFT, DARK,
				      "Type a show's name to search Apple's podcast directory, or a feed's address (https://…) to "
				      "subscribe to it.");
		if ((audiobooks_wifi_on || getenv("CYBERSLATE_PREVIEW")) && (!ed_osk() || hy + 110 < KB_TOP))   /* (Overcast OPML
			or feed list import over Wi-Fi) */
			button(HOT_IMPORT, MARGIN + 10, hy + 24, DW - 2 * MARGIN - 20, 72, "Import from a computer or phone", 0);
		return;
	}
	if (!nhits) { text_box(SANS, 10.5, MARGIN, y + 20, DW - 2 * MARGIN, 50, CENTRE, DARK, "Nothing found"); return; }
	int per = hits_per(), pages = (nhits + per - 1) / per;
	if (s_page >= pages) s_page = pages - 1;
	for (int i = s_page * per, k = 0; i < nhits && k < per; i++, k++) {
		Hit *h = &hits[i];
		double ry = y + k * HIT_H, tx = MARGIN + HIT_ART + 20, tw = DW - MARGIN - 90 - tx;
		char p[1300];
		snprintf(p, sizeof(p), "%s/t%d.jpg", s_dir, i);
		if (!hit_th[i].px && exists(p)) hit_th[i] = image_load(p, px(HIT_ART), px(HIT_ART));
		if (hit_th[i].px) {
			image_draw(&hit_th[i], (int)lround(X(MARGIN)), (int)lround(Y(ry + 12)));
			round_frame(MARGIN - 1, ry + 11, hit_th[i].w / U + 2, hit_th[i].h / U + 2, 3, 1.5, BLACK);
		} else round_rect(MARGIN, ry + 12, HIT_ART, HIT_ART, 8, BLACK), glyph_pod(MARGIN + HIT_ART / 2, ry + 12 + HIT_ART / 2, HIT_ART * 0.6, WHITE);
		double ty = text_wrap(SEMI, 11, tx, ry + 10, tw, 2, 0, LEFT, BLACK, h->title);
		if (ty + 34 <= ry + HIT_H - 4) text_box(SANS, 9, tx, ty, tw, 34, LEFT, DARK, h->author);
		double cx = DW - MARGIN - 36, cy = ry + HIT_H / 2;
		if (subscribed(h)) {
			disc(cx, cy, 30, BLACK);
			line(cx - 13, cy + 1, cx - 3, cy + 11, 5, WHITE), line(cx - 3, cy + 11, cx + 14, cy - 10, 5, WHITE);
		} else {
			ring(cx, cy, 28, 3, BLACK);
			line(cx - 13, cy, cx + 13, cy, 4, BLACK), line(cx, cy - 13, cx, cy + 13, 4, BLACK);
		}
		if (k + 1 < per && i + 1 < nhits) hline(tx, DW - MARGIN, ry + HIT_H - 1, 1, LIGHT);
		art_row_hot(HOT_HIT0 + i, ry, HIT_H - 2, tx, DW);
	}
	if (pages > 1 && !ed_osk()) pager(DH - PAGER_H, s_page, pages);
}
static void s_event(const Ev *e) {
	if (ed_event(e)) return;
	if (e->type == EV_SWIPE && nhits > 0) {
		int per = hits_per(), pages = (nhits + per - 1) / per;
		if (pages > 1) s_page = (s_page + (e->dir == 'l' || e->dir == 'u' ? 1 : -1) + pages) % pages, redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_GO) { search_go(); return; }
	if (e->hot == HOT_CLEAR) { ed_clear(), ed_set_kb(1), redraw(RD_FAST); return; }
	if (e->hot == HOT_IMPORT) { ed_set_kb(0); push(&ab_add_screen); return; }
	if (e->hot == HOT_PREV || e->hot == HOT_NEXT) {
		int per = hits_per(), pages = nhits > 0 ? (nhits + per - 1) / per : 1;
		s_page = (s_page + (e->hot == HOT_NEXT ? 1 : -1) + pages) % pages;
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= HOT_HIT0 && e->hot < HOT_HIT0 + nhits) {
		Hit *h = &hits[e->hot - HOT_HIT0];
		char id[17];
		pod_id(h->feed, id);
		if (show_by(id)) { open_show(id); return; }
		subscribe(h->feed, h->title, h->author, h->art);
		say("Subscribed to %s", h->title);
		redraw(RD_FAST);
	}
}
static void s_tick(void) {
	ed_tick();
	pc_tick();
	Screen *t = top();
	if (t == &podcast_search_screen && (t->tick_ms == 0 || t->tick_ms > 250)) t->tick_ms = 250;   /* (the editor's backspace repeat) */
}
static void s_flush(void) {
	ed_flush();
	if (s_go) s_go = 0, search_go();
}
static void s_enter_screen(void) {
	snprintf(s_dir, sizeof(s_dir), "%s/podcasts/search", cs_home);
	podcasts_dir();
	s_opts = (EdOpts){.screen = &podcast_search_screen, .x = MARGIN + 10, .w = DW - 2 * MARGIN - 84, .pt = 12, .y = F_Y + 10,
			  .bottom = F_Y + F_H - 6, .bottom_kb = F_Y + F_H - 6, .fx = MARGIN - 4, .fw = DW - 2 * MARGIN - 56,   /* (the × right of it) */
			  .changed = s_changed, .kb_changed = s_kb, .plain = 1, .enter = s_enter};
	nhits = -1, searching = 0, s_page = 0;
	const char *pre = getenv("CYBERSLATE_POD_SEARCH");   /* (previews: a query whose results.json is in s_dir) */
	ed_open(&s_opts, pre ? pre : "", pre ? (int)strlen(pre) : 0, 0);
	if (pre) snprintf(q, sizeof(q), "%s", pre), hits_read();
	else ed_set_kb(1);
}
static void s_leave(void) {
	ed_close();
	s_thumbs_free();
}
Screen podcast_search_screen = {.name = "podcast_search", .enter = s_enter_screen, .draw = s_draw, .event = s_event,
				.tick = s_tick, .flush = s_flush, .leave = s_leave, .moves = 1};

/* ---- an episode's notes ------------------------------------------------------------------------------------------- */
#define NT_PT 10.5
static char **nt_line;
static int nt_n, nt_page;
static double nt_top0;   /* the first page's text starts under the title */
static void nt_free(void) {
	for (int i = 0; i < nt_n; i++) free(nt_line[i]);
	free(nt_line), nt_line = NULL, nt_n = 0;
}
static void nt_push(const char *s, size_t n) {
	nt_line = realloc(nt_line, sizeof(char *) * (size_t)(nt_n + 1));
	nt_line[nt_n++] = strndup(s, n);
}
static void nt_layout(const char *text, double w) {   /* the paragraphs in lines of width W (a blank line between) */
	nt_free();
	for (const char *p = text; *p;) {
		size_t plen = strcspn(p, "\n");
		const char *l = p, *end = p + plen;
		while (l < end) {
			const char *best = NULL, *c = l;
			char tmp[2000];
			while (c < end) {   /* (as many words as fit) */
				const char *nx = c;
				while (nx < end && *nx == ' ') nx++;
				while (nx < end && *nx != ' ') nx++;
				size_t k = (size_t)(nx - l) < sizeof(tmp) - 1 ? (size_t)(nx - l) : sizeof(tmp) - 1;
				memcpy(tmp, l, k), tmp[k] = 0;
				if (text_w(SANS, NT_PT, tmp) > w) break;
				best = nx, c = nx;
			}
			if (!best) {   /* (one word wider than the line: cut by characters) */
				const char *x = l;
				char t2[2000];
				size_t k = 0;
				while (x < end && k < sizeof(t2) - 8) {
					const char *y = x;
					utf8_decode(&y);
					memcpy(t2 + k, x, (size_t)(y - x)), t2[k + (size_t)(y - x)] = 0;
					if (text_w(SANS, NT_PT, t2) > w && k) break;
					k += (size_t)(y - x), x = y;
				}
				best = x;
			}
			nt_push(l, (size_t)(best - l));
			l = best;
			while (l < end && *l == ' ') l++;
		}
		p = *end ? end + 1 : end;
		if (*p) nt_push("", 0);
	}
}
static int nt_per(int page) {
	double lh = line_h(SANS, NT_PT) * 1.15, top = page ? HEADER_H + 24 : nt_top0;
	int n = (int)((DH - 80 - top) / lh);
	return n < 1 ? 1 : n;
}
static int nt_first(int page) {
	int i = 0;
	for (int p = 0; p < page; p++) i += nt_per(p);
	return i;
}
static int nt_pages(void) {
	int p = 0, i = 0;
	while (i < nt_n || p == 0) i += nt_per(p), p++;
	return p;
}
static void nt_draw(void) {
	clear_screen(WHITE);
	header("Notes", NULL, 0);
	PodShow *s = show_by(nt_sid);
	PodEp *e = ep_by(s, nt_eid);
	if (!e) return;
	double lh = line_h(SANS, NT_PT) * 1.15, y;
	if (nt_page == 0) {
		y = text_wrap(BOLD, 13, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 3, 0, LEFT, BLACK, e->title);
		char d[40], l[300], len[40];
		fmt_day(e->pub, d, sizeof(d));
		fmt_len(e->ms, len, sizeof(len));
		snprintf(l, sizeof(l), "%s%s%s%s%s", show_name(s), d[0] ? " · " : "", d, len[0] ? " · " : "", len);
		text_box(SANS, 9.5, MARGIN, y + 4, DW - 2 * MARGIN, 36, LEFT, DARK, l);
		hline(MARGIN, DW - MARGIN, y + 52, 1, LIGHT);
	}
	if (!nt_n) { text_box(SANS, 11, MARGIN, 460, DW - 2 * MARGIN, 60, CENTRE, DARK, "No notes for this episode"); return; }
	y = nt_page ? HEADER_H + 24 : nt_top0;
	for (int i = nt_first(nt_page), k = 0; i < nt_n && k < nt_per(nt_page); i++, k++)
		text(SANS, NT_PT, MARGIN, y + k * lh, BLACK, nt_line[i]);
	if (nt_pages() > 1) pager(DH - 70, nt_page, nt_pages());
}
static void nt_event(const Ev *e) {
	int pages = nt_pages();
	if (pager_event(e, &nt_page, pages, PG_WRAP | PG_POP)) return;
	if (e->type == EV_KEY) { nt_page = (nt_page + (!strcmp(e->key, "pageup") ? -1 : 1) + pages) % pages; redraw(RD_FAST); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
}
static void nt_enter(void) {
	PodShow *s = show_by(nt_sid);
	PodEp *e = ep_by(s, nt_eid);
	if (!e && getenv("CYBERSLATE_PREVIEW") && P.n && P.s[0].nep)   /* (previews: the first show's newest) */
		s = &P.s[0], e = &s->ep[0], snprintf(nt_sid, sizeof(nt_sid), "%s", s->id), snprintf(nt_eid, sizeof(nt_eid), "%s", e->id);
	nt_page = 0;
	nt_top0 = HEADER_H + 24;
	if (e) {   /* (under the title as nt_draw wraps it, ≤ 3 lines, and its line of facts) */
		int nl = text_lines(BOLD, 13, DW - 2 * MARGIN, e->title);
		nt_top0 = HEADER_H + 20 + (nl > 3 ? 3 : nl) * line_h(BOLD, 13) + 72;
	}
	char *t = e ? pod_notes(s, e) : NULL;
	nt_layout(t ? t : "", DW - 2 * MARGIN);
	free(t);
}
static void nt_leave(void) { nt_free(); }
Screen podcast_notes_screen = {.name = "podcast_notes", .enter = nt_enter, .draw = nt_draw, .event = nt_event,
			       .leave = nt_leave, .tick = pc_tick};

/* ---- Unified Audio app bridges (ab_int.h) ------------------------------------------------------------------------ */
const AbHost *podcasts_host(void) { return &HOST; }
Pods *podcasts_state(void) { return &P; }
void podcasts_lib_enter(int cue) {
	bg_feeds = 0;
	if (pod_bg) pod_bg = 0, pod_have_reset(&P), logm("podcasts: open again (its downloads went on)");
	else pod_load(&P), pod_gen++;
	pod_open = 1;
	for (int i = 0; i < P.n; i++)
		for (int k = 0; k < P.s[i].nep; k++)
			if (P.s[i].ep[k].played) pod_drop_file(&P.s[i], &P.s[i].ep[k]);
	if (cue) {
		ab_use(&HOST);
		cue_last();
	}
	if (getenv("CYBERSLATE_POD_NOW")) {
		ab_use(&HOST);
		build_eps();
		for (int i = 0; i < nref; i++)
			if (pod_have(refs[i].s, refs[i].e)) { play_ep(refs[i].s, refs[i].e); break; }
	}
	if (getenv("CYBERSLATE_POD_IMPORT")) say("%s", h_added(getenv("CYBERSLATE_POD_IMPORT")));
	net_kick();
}
void podcasts_lib_leave(void) {
	pod_save(&P);
	thumbs_free();
	free(refs), refs = NULL, nref = cref = 0;
	pod_open = 0;
	if (!offline() && bg_wanted()) {
		pod_bg = 1;
		logm("podcasts: closed; the downloads go on%s", dl_busy ? "" : " (waiting)");
		return;
	}
	pod_stop();
}
void podcasts_lib_tick(void) { h_tick(); }
void podcasts_status_line(char *out, size_t n, int *is_note) {
	status_text(out, n);
	if (is_note) *is_note = (now_ms() < note_until);
}
void podcasts_refresh_tap(void) {
	if (!rf_busy && !dl_busy) refresh_all(), wifi_user();
}
int podcasts_ep_count(void) {
	build_eps();
	return nref;
}
PodShow *podcasts_ep_at(int i, PodEp **ep_out) {
	if (i < 0 || i >= nref) { if (ep_out) *ep_out = NULL; return NULL; }
	if (ep_out) *ep_out = refs[i].e;
	return refs[i].s;
}
int podcasts_shows_build(int **order_out) {
	int n = build_shows();
	if (order_out) *order_out = shows_order;
	return n;
}
void podcasts_art_draw(const PodShow *s, double x, double y, double size) { art_draw(s, x, y, size); }
int podcasts_ep_new(const PodShow *s, const PodEp *e) { return ep_new(s, e); }
double podcasts_ep_heard(const PodEp *e) { return ep_heard(e); }
int podcasts_ep_is_dl(const PodShow *s, const PodEp *e) { return is_dl(s, e); }
int podcasts_ep_wants_dl(const PodShow *s, const PodEp *e) { return wants_dl(s, e); }
const char *podcasts_ep_failed(const char *eid) { return failed(eid); }
void podcasts_ep_play(PodShow *s, PodEp *e) {
	if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
	play_ep(s, e);
}
void podcasts_ep_cue(PodShow *s, PodEp *e) {
	if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
	cue_ep(s, e);
}
void podcasts_ep_dl_tap(PodShow *s, PodEp *ep, int stay_here) {
	if (pod_have(s, ep)) {
		if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		if (!stay_here) push(&audiobook_screen);
		else redraw(RD_FAST);
		return;
	}
	dl_tap(s, ep);
}
void podcasts_ep_row_tap(PodShow *s, PodEp *ep, int stay_here) {
	if (pod_have(s, ep)) {
		if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
		if (!playing_this(ep) || !ab_state()) play_ep(s, ep);
		if (!stay_here) push(&audiobook_screen);
		else redraw(RD_FAST);
		return;
	}
	if (is_dl(s, ep)) say("Downloading: it plays once it's here");
	else if (failed(ep->id)) fail_clear(ep->id), net_kick();
	else if (wants_dl(s, ep)) say("It downloads once the ones before it are done");
	else {
		ep->added = (long)time(NULL), ep->played = 0;
		fail_clear(ep->id);
		pod_save(&P);
		if (!have_ip()) wifi_user();
		logm("podcasts: download asked: %s", ep->title);
		net_kick();
	}
	redraw(RD_FAST);
}
void podcasts_actions_open(const PodShow *s, const PodEp *e) { ac_open(s, e); }
int podcasts_bm_reload(void) { bm_load(); return nbm; }
int podcasts_bm_info(int i, const char **label, const char **nt, double *ms, long *when, int *way) {
	if (i < 0 || i >= nbm) return 0;
	if (label) *label = bm[i].label;
	if (nt) *nt = bm[i].note;
	if (ms) *ms = bm[i].ms;
	if (when) *when = bm[i].when;
	if (way) *way = bm_way(&bm[i]);
	return 1;
}
void podcasts_bm_tap(int i, int stay_here) {
	if (i < 0 || i >= nbm) return;
	const PodMark *m = &bm[i];
	int way = bm_way(m);
	if (ab_host != &HOST) { ab_save_place(1); ab_use(&HOST); }
	if (way == 1) {
		static char title[460], file[1500];
		AbBook b;
		AbFile f;
		memset(&b, 0, sizeof(b)), memset(&f, 0, sizeof(f));
		bm_clip_path(m->clip, file, sizeof(file));
		snprintf(title, sizeof(title), "Clip \xc2\xb7 %.400s", m->label);
		snprintf(b.id, sizeof(b.id), "c%.15s", m->id);
		b.dir = (char *)pod_root(), b.title = title, b.author = (char *)"Saved 60s bookmark clip", b.cover = (char *)"";
		f.path = file, f.name = (char *)"Clip";
		b.f = &f, b.nf = 1;
		logm("podcasts: a bookmark's clip: %s", m->clip);
		ab_play_at(&b, 0, 0);
		if (!stay_here && top() != &audiobook_screen) push(&audiobook_screen);
		else redraw(RD_FAST);
		return;
	}
	if (way < 0) { say("That episode isn't in Podcasts any more, and no clip was kept"); redraw(RD_FAST); return; }
	const char *why = podcasts_open_at(m->id, m->ms);
	if (why) say("%s", why);
	else if (way == 2 && !stay_here && top() != &audiobook_screen) { push(&audiobook_screen); return; }
	redraw(RD_FAST);
}
void podcasts_bm_ask_delete(int i, double tap_y) {
	if (i < 0 || i >= nbm) return;
	bm_del_idx = i;
	ui_confirm(tap_y, "Delete this bookmark?", "Its note and saved clip go with it.", "Delete", bm_del_yes, NULL);
}
