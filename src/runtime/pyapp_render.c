/*
 * pyapp_render.c — Markdown layout cache, image cache & preloader, draw-op renderer,
 * incremental scene layers, native scroll view, and Screen callbacks.
 */
#include "bookdirs.h"
#include "pod.h"
#include "pyapp_internal.h"
#include "pixcache.h"
#include "vault.h"

PyApp *pa_sc_app;
int pa_kb_quiet;
static int pa_was_vg;

/* ---- Markdown layout cache for Python apps (slate's d.rich, app.rich_cuts): caches rich.c layouts by text hash,
 * width, font size, and style so repeated draws reuse the same layout. */
#define RC_N 32
static struct { uint64_t h; double w, pt; int style; Rich *r; unsigned used; } rc[RC_N];
static unsigned rc_tick;
/* STYLE bitmask (slate's RICH_*): 1 serif, 2 justified, 4 tight lines, 8 loose; bits 4..6 carry text_bold (0–4),
 * applied only at draw time since advance widths are unchanged. */
static const double RC_SPACING[] = {1.18, 1.05, 1.4, 1.18};
Rich *pa_rich(const char *md, double w, double pt, int style) {
	uint64_t h = 1469598103934665603ULL;
	for (const char *p = md; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ULL;
	int old = 0;
	style &= 15;
	for (int i = 0; i < RC_N; i++) {
		if (rc[i].r && rc[i].h == h && rc[i].w == w && rc[i].pt == pt && rc[i].style == style) return rc[i].used = ++rc_tick, rc[i].r;
		if (rc[i].used < rc[old].used) old = i;
	}
	rich_free(rc[old].r);
	RichOpts o = {.markdown = 1, .pt = pt, .x = 0, .w = w, .first_top = 0, .top = 0, .bottom = 1e7,   /* (one page) */
		      .serif = style & 1, .justify = (style >> 1) & 1, .spacing = RC_SPACING[(style >> 2) & 3]};
	rc[old].r = rich_layout(md, &o), rc[old].h = h, rc[old].w = w, rc[old].pt = pt, rc[old].style = style, rc[old].used = ++rc_tick;
	return rc[old].r;
}

/* ---- pictures: ["image", path, x, y, w, h, mode, missing] decoded here (image_load: fitted into the box, dithered at
 * the draw), kept by path and size and mtime (the decode is the slow part: ~30 ms a thumbnail), at most CACHE_MB.
 * mode 0: centred in the box (design units, as Photos' cells); 1: centred on the screen (its viewer). No picture (no
 * file, or it can't be read): a pale box with MISSING in it ("": none) */
#define CACHE_N 96
#define CACHE_MB 48
#ifdef __APPLE__
#define pa_mt_sec(st) ((long long)(st).st_mtimespec.tv_sec)
#define pa_mt_nsec(st) ((long)(st).st_mtimespec.tv_nsec)
#else
#define pa_mt_sec(st) ((long long)(st).st_mtim.tv_sec)
#define pa_mt_nsec(st) ((long)(st).st_mtim.tv_nsec)
#endif
typedef struct { char path[600]; int w, h, turn; dev_t dev; ino_t ino; off_t size; long long mt_sec; long mt_nsec; Gray g; double used; } Pic;
static Pic pics[CACHE_N];
#define PRELOAD_N 64   /* (a screen of thumbnails and the next: Images' Home ~26) */
static char preload_app[PRELOAD_N][32];
static char preload_q[PRELOAD_N][600];
static int preload_wh[PRELOAD_N][2], npreload;
/* Open an app-supplied path strictly beneath one of the app's allowed read roots (its data dir, its code dir, vibe/ +
 * examples/ for core builders, and reads= grants) without following symlinks or blocking on FIFOs. */
int pa_open_app_file(const PyApp *a, const char *path, struct stat *st) {
	if (!a || !path || !path[0]) return -1;
	char roots[JP_MAX][700];
	int nr = 0;
	pa_data(a->id, roots[nr++], sizeof(roots[0]));
	if (a->dir[0] && nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s", a->dir);
	if (!a->vibe && pa_builder(a->id)) {
		if (nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s/vibe", pa_root());
		if (nr < JP_MAX) snprintf(roots[nr++], sizeof(roots[0]), "%s/examples", pa_root());
	}
	char g[800], reads[300] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), a->id);
	cfg_get(g, "reads", reads, sizeof(reads));
	char *save = NULL;
	for (char *r = strtok_r(reads, " ,", &save); r && nr < JP_MAX; r = strtok_r(NULL, " ,", &save)) {
		char rd[700], m[720];
		struct stat mst;
		if (strchr(r, '/') || r[0] == '.') continue;
		pa_data(r, rd, sizeof(rd));
		snprintf(m, sizeof(m), "%s/.pyapp", rd);
		if (!lstat(m, &mst)) snprintf(roots[nr++], sizeof(roots[0]), "%s", rd);
	}
	for (int i = 0; i < nr; i++) {
		int fd = open_beneath(roots[i], path, O_RDONLY | O_NONBLOCK, 0);
		if (fd < 0) continue;
		if (fstat(fd, st) == 0 && S_ISREG(st->st_mode)) return fd;
		close(fd);
		return -1;
	}
	if (!a->vibe && !pa_sandboxed() && path[0] == '/' && !strstr(path, "..")) {
		const char *allowed[4] = {cs_home, audiobooks_dir(), pod_root(), NULL};
		for (int i = 0; allowed[i]; i++) {
			size_t al = strlen(allowed[i]);
			if (!al || strncmp(path, allowed[i], al) || path[al] != '/') continue;
			int fd = open_beneath(allowed[i], path, O_RDONLY | O_NONBLOCK, 0);
			if (fd >= 0) {
				if (fstat(fd, st) == 0 && S_ISREG(st->st_mode)) return fd;
				close(fd);
			}
			break;
		}
	}
	return -1;
}
Gray *pa_pic_get(const PyApp *a, const char *path, int w, int h) { return pa_pic_get_turned(a, path, w, h, 0); }
Gray *pa_pic_get_turned(const PyApp *a, const char *path, int w, int h, int turn) {   /* TURN: 0, 90, 180, 270 degrees clockwise, as it is drawn */
	turn = ((turn % 360) + 360) % 360;
	if (turn % 90) turn = 0;
	if (w < 1 || h < 1) return NULL;
	struct stat st;
	int fd = pa_open_app_file(a, path, &st);
	if (fd < 0) return NULL;
	int free_i = -1, old = 0;
	size_t bytes = 0;
	for (int i = 0; i < CACHE_N; i++) {
		Pic *p = &pics[i];
		if (!p->g.px) { if (free_i < 0) free_i = i; continue; }
		bytes += (size_t)p->g.w * (size_t)p->g.h * (p->g.rgb ? 4u : 1u);
		if (p->w == w && p->h == h && p->turn == turn && p->dev == st.st_dev && p->ino == st.st_ino && p->size == st.st_size &&
		    p->mt_sec == pa_mt_sec(st) && p->mt_nsec == pa_mt_nsec(st) && !strcmp(p->path, path)) {
			close(fd);
			p->used = now_ms();
			return &p->g;
		}
		if (pics[old].g.px && p->used < pics[old].used) old = i;
	}
	while (bytes > (size_t)CACHE_MB << 20 || free_i < 0) {   /* (room: the least recently drawn let go) */
		int o = -1;
		for (int i = 0; i < CACHE_N; i++)
			if (pics[i].g.px && (o < 0 || pics[i].used < pics[o].used)) o = i;
		if (o < 0) break;
		bytes -= (size_t)pics[o].g.w * (size_t)pics[o].g.h * (pics[o].g.rgb ? 4u : 1u);
		gray_free(&pics[o].g);
		if (free_i < 0) free_i = o;
	}
	(void)old;
	Pic *p = &pics[free_i];
	if (!pixcache_get_stat(path, &st, w, h, turn, &p->g)) {   /* (decoded by an earlier process: kept, pixcache.c) */
		double t0 = now_ms();
		p->g = turn == 90 || turn == 270 ? image_load_fd(fd, h, w) : image_load_fd(fd, w, h);   /* (on its side: fitted the other way) */
		if (!p->g.px) { close(fd); return NULL; }
		if (turn) p->g = gray_turn(p->g, turn);
		if (now_ms() - t0 > 8) pixcache_put_stat(path, &st, w, h, turn, &p->g);   /* (only what was slow to make) */
	}
	close(fd);
	snprintf(p->path, sizeof(p->path), "%s", path);
	p->w = w, p->h = h, p->turn = turn, p->dev = st.st_dev, p->ino = st.st_ino, p->size = st.st_size;
	p->mt_sec = pa_mt_sec(st), p->mt_nsec = pa_mt_nsec(st), p->used = now_ms();
	return &p->g;
}
void pa_preload_add(const char *app_id, const char *path, int w, int h) {
	if (w < 1 || h < 1) return;
	for (int i = 0; i < npreload; i++)
		if (!strcmp(preload_app[i], app_id) && !strcmp(preload_q[i], path) && preload_wh[i][0] == w && preload_wh[i][1] == h) return;
	if (npreload == PRELOAD_N) return;
	snprintf(preload_app[npreload], sizeof(preload_app[0]), "%s", app_id);
	snprintf(preload_q[npreload], sizeof(preload_q[0]), "%s", path);
	preload_wh[npreload][0] = w, preload_wh[npreload][1] = h, npreload++;
}
void pa_preload_tick(void) {
	if (!npreload || redraw_pending()) return;   /* (the tick, when no redraw waits: the pictures asked for ahead) */
	double t0 = now_ms();
	int n = 0;
	for (int i = 0; i < npreload && !redraw_pending() && now_ms() - t0 < 600; i++, n++) {
		PyApp *a = pa_by_id(preload_app[i]);
		if (a) pa_pic_get(a, preload_q[i], preload_wh[i][0], preload_wh[i][1]);
	}
	memmove(preload_app, preload_app + n, (size_t)(npreload - n) * sizeof(preload_app[0]));
	memmove(preload_q, preload_q + n, (size_t)(npreload - n) * sizeof(preload_q[0]));
	memmove(preload_wh, preload_wh + n, (size_t)(npreload - n) * sizeof(preload_wh[0]));
	npreload -= n;
}
static void draw_image(const PyApp *a, const char *path, double x, double y, double w, double h, int mode, const char *missing, int turn) {
	Gray *g = path[0] ? pa_pic_get_turned(a, path, px(w), px(h), turn) : NULL;
	if (g && g->px) {
		double iw = g->w / U, ih = g->h / U;
		if (mode == 1) image_draw(g, (int)((X(x + w) - X(x) - g->w) / 2 + X(x)), (int)((Y(y + h) - Y(y) - g->h) / 2 + Y(y)));
		else if (mode == 2) image_draw(g, (int)lround(X(x + (w - iw) / 2)), (int)lround(Y(y)));   /* (top, centred across) */
		else if (mode == 3 || mode == 4) {
			/* Framed book cover hugging exact natural aspect ratio (ZERO white letterbox bars):
			 * mode 3 = bottom-aligned on shelf baseline; mode 4 = centered in BookSheet panel. */
			double dx = x + (w - iw) / 2.0;
			double dy = mode == 3 ? (y + h - ih) : (y + (h - ih) / 2.0);
			double sh = mode == 4 ? 4.0 : 3.0;
			fill_rect(dx + sh, dy + sh, iw, ih, LIGHT);
			image_draw(g, (int)lround(X(dx)), (int)lround(Y(dy)));
			round_frame(dx, dy, iw, ih, 0.0, 1.5, DARK);
		} else {
			image_draw(g, (int)(X(x + (w - iw) / 2) + 0.5), (int)(Y(y + (h - ih) / 2) + 0.5));
		}
	} else if (missing) {
		round_rect(x, y, w, h, 4, PALE);
		if (missing[0]) text_box(SANS, 8, x + 4, y, w - 8, h, CENTRE, GRAY, missing);
	}
}


/* ---- the Screen ---------------------------------------------------------------------------------------------------- */
static void kb_changed(int on) {
	PyApp *a = pa_by_screen(top_base());
	if (!a || pa_kb_quiet) return;
	char b[64];
	snprintf(b, sizeof(b), "{\"ev\":\"kb\",\"kb\":%d}", on);
	unsigned f0 = a->frames;
	pa_send_json(a, b);
	pa_wait(a, f0, PA_SYNC_MS);
	redraw(RD_FAST);
}
#define N(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
#define S(k, buf) (json_at(t, 0, k) >= 0 && t[json_at(t, 0, k)].type == J_STR ? (json_str(l, t, json_at(t, 0, k), buf, sizeof(buf)), buf) : NULL)
static void draw_op_in(PyApp *a, const char *l, jtok *t, int cap, int depth);
static Rect clips[8];   /* (["clip", x, y, w, h] … ["unclip"]: slate's `with d.clip()`) */
static int nclips;
static void pa_draw_op_d(PyApp *a, const char *l, int depth) {
	if (depth > 8) return;
	size_t len = strlen(l);
	int cap = 300;
	if (len > 200) {
		int c = 16;
		for (const char *q = l; *q; q++) c += *q == ',';
		if (c > cap) cap = c;
	}
	jtok st[300], *t = cap > 300 ? malloc(sizeof(jtok) * (size_t)cap) : st;
	if (!t) return;
	draw_op_in(a, l, t, cap, depth);
	if (t != st) free(t);
}
void pa_draw_op(PyApp *a, const char *l) { pa_draw_op_d(a, l, 0); }
static void draw_op_in(PyApp *a, const char *l, jtok *t, int cap, int depth) {
	int nt = json_parse(l, strlen(l), t, cap);
	if (nt < 2 || t[0].type != J_ARR) return;
	char op[24], s2[256];
	static char s1[ED_CAP + 1];   /* sized to ED_CAP so long text_wrap ops (e.g. full transcripts) don't truncate */
	if (!S(0, op)) return;
	switch (op[0]) {
	case 'i':   /* ["if", "empty"|"text"|"kb_on"|"kb_off", [op…]]: drawn only while it holds (slate's d.when) */
		if (!strcmp(op, "image")) {
			char ip[700], miss[200];
			if (!S(1, ip)) break;
			int k = json_at(t, 0, 7);   /* (missing: its 8th; turn, degrees clockwise: its 9th) */
			draw_image(a, ip, N(2), N(3), N(4), N(5), (int)N(6), k >= 0 && t[k].type == J_STR ? (json_str(l, t, k, miss, sizeof(miss)), miss) : NULL,
				   json_at(t, 0, 8) >= 0 ? (int)N(8) : 0);
		} else if (!strcmp(op, "if") && depth < 8) {
			char c[16];
			int k = json_at(t, 0, 2);
			if (!S(1, c) || k < 0 || t[k].type != J_ARR) break;
			int n, on = a->ed_on && ed_kb_on();
			int empty = !a->ed_on || (ed_text(&n), n == 0);
			if (!strcmp(c, "text") || !strcmp(c, "empty") || !strcmp(c, "empty_kb_off")) a->ed_texted = !empty;
			int ok = !strcmp(c, "empty") ? empty : !strcmp(c, "text") ? !empty : !strcmp(c, "kb_on") ? on : !strcmp(c, "kb_off") ? !on
			       : !strcmp(c, "empty_kb_off") ? empty && !on : 0;
			if (!ok) break;
			char *sub = strndup(l + t[k].start, (size_t)(t[k].end - t[k].start));
			if (sub) pa_draw_op_d(a, sub, depth + 1), free(sub);
		}
		break;
	case 'a':
		if (!strcmp(op, "arc")) arc(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		else if (!strcmp(op, "app_head")) apps_page_head(a->id, (int)N(1));   /* (the top row of its page in Apps: a page it draws itself) */
		break;
	case 'b':
		if (!strcmp(op, "button")) button((int)N(1), N(2), N(3), N(4), N(5), S(6, s1) ? s1 : "", (int)N(7));
		else if (!strcmp(op, "bubble")) dotted_bubble(N(1), N(2), N(3), N(4), N(5));   /* (the chats' own-words bubble, its tail under it) */
		else if (!strcmp(op, "backdrop")) {   /* ["backdrop"]: the blurred screen it came over, or white */
			if (a->backdrop) blur_put(a->backdrop);
			else clear_screen(WHITE);
		}
		break;
	case 'c':
		if (!strcmp(op, "clear")) clear_screen((int)N(1));
		else if (!strcmp(op, "clip") && nclips < 8) clips[nclips++] = current_clip(), set_clip(drect(N(1), N(2), N(3), N(4)));
		break;
	case 'u':
		if (!strcmp(op, "unclip") && nclips > 0) set_clip(clips[--nclips]);
		else if (!strcmp(op, "untint")) draw_tint_end();
		break;
	case 'd':
		if (!strcmp(op, "disc")) disc(N(1), N(2), N(3), (int)N(4));
		else if (!strcmp(op, "dashed_line")) dashed_line(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		else if (!strcmp(op, "dock_pages")) dock_pages((int)N(1), (int)N(2), S(3, s1) ? s1 : NULL);   /* (os.h: the marks of a screen with pages) */
		else if (!strcmp(op, "dock_media")) dock_player((int)N(1), (int)N(2), (int)N(3), NULL);
		else if (!strcmp(op, "dock")) {   /* ["dock", [left's 3 places], [right's 3], between]; a place: [label, icon, now, key] | null (os.h) */
			DockSpec c[2][3];
			static char lab[2][3][24], key[2][3][16];
			memset(c, 0, sizeof(c));
			for (int w = 0; w < 2; w++) {
				int side = json_at(t, 0, 1 + w);
				for (int n = 0; side >= 0 && t[side].type == J_ARR && n < 3 && n < t[side].size; n++) {
					int e = json_at(t, side, n);
					if (e < 0 || t[e].type != J_ARR || t[e].size < 3) continue;
					int e0 = json_at(t, e, 0), e1 = json_at(t, e, 1), e2 = json_at(t, e, 2), e3 = t[e].size > 3 ? json_at(t, e, 3) : -1;
					char ic[8] = "";
					json_str(l, t, e0, lab[w][n], sizeof(lab[w][n]));
					if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, ic, sizeof(ic));
					key[w][n][0] = 0;
					if (e3 >= 0 && t[e3].type == J_STR) json_str(l, t, e3, key[w][n], sizeof(key[w][n]));
					c[w][n] = (DockSpec){lab[w][n], ic[0], (char)strtol(l + t[e2].start, NULL, 10), key[w][n][0] ? key[w][n] : NULL};
				}
			}
			dock_cells(c, S(3, s1) ? s1 : NULL);
		}
		break;
	case 'e':
		if (!strcmp(op, "editor") && a->ed_on) ed_draw();   /* (opened by frame_editor) */
		else if (!strcmp(op, "end_pill")) end_pill((int)N(1), N(2), N(3), N(4), S(5, s1) ? s1 : "");   /* (‹ Stop: what listens ends) */
		break;
	case 'f':
		if (!strcmp(op, "fill_rect")) fill_rect(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "footer_note")) footer_note(S(1, s1) ? s1 : "");
		else if (!strcmp(op, "font_specimen") && S(1, s1) && S(9, s2))
			font_specimen_box(s1, N(2), N(3), N(4), N(5), N(6), (int)N(7), (int)N(8), s2);
		break;
	case 'g':   /* ["glyph", name, cx, cy, s, g]: draw a built-in system icon glyph */
		if (!strcmp(op, "glyph") && S(1, s1)) {
			static const struct { const char *n; void (*fn)(double, double, double, int); } G[] = {
				{"speaking_head", icon_speaking_head}, {"agent", icon_agent}, {"bot_head", icon_bot_head}, {"paper", icon_paper},
				{"kindle", icon_kindle}, {"chat", icon_chat}, {"bubble", icon_bubble},
			};
			for (size_t k = 0; k < sizeof(G) / sizeof(G[0]); k++)
				if (!strcmp(G[k].n, s1)) G[k].fn(N(2), N(3), N(4), (int)N(5));
		}
		break;
	case 'v':   /* ["vglyph", x, y, rows, cols]: the call's glyph (its frames from the call's `wave` lines, here) */
		if (!strcmp(op, "vglyph")) {
			double gx = N(1), gy = N(2);
			int rows = (int)N(3), cols = (int)N(4);
			if (rows < 1) rows = 3;
			if (rows > 24) rows = 24;
			if (cols < 0) cols = 0;
			if (cols > VG_COLS) cols = VG_COLS;
			int same = pa_was_vg && pa_vg.x == gx && pa_vg.y == gy && pa_vg.rows == rows && pa_vg.cols == cols;
			pa_vg.x = gx, pa_vg.y = gy, pa_vg.rows = rows, pa_vg.cols = cols;
			if (same) vglyph_draw_shown(&pa_vg);
			else vglyph_draw(&pa_vg);
			pa_vg_app = a, pa_vg_on = 1;
		}
		break;
	case 'h':
		if (!strcmp(op, "hot")) hot((int)N(1), N(2), N(3), N(4), N(5), N(6));
		else if (!strcmp(op, "hline")) hline(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "header")) header(S(1, s1) ? s1 : "", S(2, s2), (int)N(3));
		else if (!strcmp(op, "header_end")) header_end(S(1, s1) ? s1 : "End");   /* (the next header's ‹ as ‹ LABEL in a bold pill) */
		else if (!strcmp(op, "header_n")) {
			int b = json_at(t, 0, 2);
			HeaderBtn hb[4];
			char lab[4][32];
			int n = 0;
			for (int i = 0; b >= 0 && t[b].type == J_ARR && i < t[b].size && n < 4; i++) {
				int e = json_at(t, b, i), e0 = e >= 0 ? json_at(t, e, 0) : -1, e1 = e >= 0 ? json_at(t, e, 1) : -1;
				if (e0 < 0 || e1 < 0) continue;
				json_str(l, t, e0, lab[n], sizeof(lab[n]));
				hb[n] = (HeaderBtn){lab[n], (int)strtol(l + t[e1].start, NULL, 10)};
				n++;
			}
			header_n(S(1, s1) ? s1 : "", hb, n);
		} else if (!strcmp(op, "hot_plain")) hot_plain((int)N(1), N(2), N(3), N(4), N(5));
		else if (!strcmp(op, "hot_shape")) hot_shape((int)N(1), N(2), N(3), N(4), N(5), N(6), N(7), N(8), N(9), N(10));
		break;
	case 'l': if (!strcmp(op, "line")) line(N(1), N(2), N(3), N(4), N(5), (int)N(6)); break;
	case 'p':
		if (!strcmp(op, "pager")) pager(N(1), (int)N(2), (int)N(3));
		else if (!strcmp(op, "ptransport")) {   /* the players' ⏮ 15 ⏯ 15 ⏭ (player_ui.c): cy, playing, next's grey, the five hots, the skips' s */
			PlayerHots h = {(int)N(4), (int)N(5), (int)N(6), (int)N(7), (int)N(8), (int)N(9), (int)N(10)};
			player_transport(N(1), (int)N(2), (int)N(3), &h);
		} else if (!strcmp(op, "ptransport_small")) {   /* 15 ⏯ 15 in x0…x1 (player_ui.c): x0, x1, cy, playing, the three hots, the skips' s */
			PlayerHots h = {0, (int)N(5), (int)N(6), (int)N(7), 0, (int)N(8), (int)N(9)};
			player_transport_small(N(1), N(2), N(3), (int)N(4), &h);
		} else if (!strcmp(op, "pspeed")) {   /* the players' − 1.2× + : x, the row's centre y, the rate's index, the two hots */
			int r = (int)N(3);
			player_speed(N(1), N(2), r < 0 ? 0 : r >= PLAYER_NRATES ? PLAYER_NRATES - 1 : r, (int)N(4), (int)N(5));
		} else if (!strcmp(op, "pvolume")) {   /* ["pvolume", x, ry, w, vol, hot_down, hot_up] */
			player_volume_at(N(1), N(2), N(3), os_vol_now((int)N(4)), (int)N(5), (int)N(6));
		} else if (!strcmp(op, "picon") && S(1, s1)) {   /* ["picon", "contents"|"bookmark"|"headphones"|"voice"|"moon", x, y, hot] */
			if (!strcmp(s1, "contents")) player_contents_icon(N(2), N(3), (int)N(4));
			else if (!strcmp(s1, "bookmark")) player_bookmark_icon(N(2), N(3), (int)N(4));
			else if (!strcmp(s1, "headphones")) player_icon_headphones(N(2), N(3), N(4), BLACK);
			else if (!strcmp(s1, "voice")) {
				double x = N(2), y = N(3), s = N(4) > 0 ? N(4) : 72.0;
				double cx = x + s / 2.0, cy = y + s / 2.0, rr = s / 2.0;
				round_rect(x, y, s, s, rr, WHITE);
				round_frame(x, y, s, s, rr, 2.5, BLACK);
				line(cx - 12, cy - 6, cx - 12, cy + 6, 3.2, BLACK);
				line(cx - 4, cy - 13, cx - 4, cy + 13, 3.2, BLACK);
				line(cx + 4, cy - 9, cx + 4, cy + 9, 3.2, BLACK);
				line(cx + 12, cy - 4, cx + 12, cy + 4, 3.2, BLACK);
				if ((int)N(5) >= 0) hot((int)N(5), x, y, s, s, rr);
			} else if (!strcmp(s1, "moon")) {
				double cx = N(2), cy = N(3), s = N(4) > 0 ? N(4) : 34.0;
				double rr = s * 0.44;
				disc(cx, cy, rr, BLACK);
				disc(cx + rr * 0.46, cy - rr * 0.24, rr * 0.86, WHITE);
				if ((int)N(5) >= 0) hot((int)N(5), cx - s, cy - s, s * 2, s * 2, s);
			}
		}
		else if (!strcmp(op, "progress_bar")) progress_bar(N(1), N(2), N(3), N(4), N(5));
		else if (!strcmp(op, "paper_grid") && S(1, s1)) {   /* ["paper_grid", "dot"|"grid"|"lined", x, y, w, h] */
			double gx = N(2), gy = N(3), gw = N(4), gh = N(5);
			if (!strcmp(s1, "dot")) {
				for (double y = gy + 28.0; y < gy + gh - 8.0; y += 28.0)
					for (double x = gx + 28.0; x < gx + gw - 8.0; x += 28.0)
						disc(x, y, 1.35, LIGHT);
			} else if (!strcmp(s1, "grid")) {
				for (double y = gy + 28.0; y < gy + gh - 4.0; y += 28.0)
					hline(gx + 2.0, gx + gw - 2.0, y, 1.0, PALE);
				for (double x = gx + 28.0; x < gx + gw - 4.0; x += 28.0)
					line(x, gy + 2.0, x, gy + gh - 2.0, 1.0, PALE);
			} else if (!strcmp(s1, "lined")) {
				line(gx + 74.0, gy + 2.0, gx + 74.0, gy + gh - 2.0, 1.4, LIGHT);
				for (double y = gy + 52.0; y < gy + gh - 12.0; y += 36.0)
					hline(gx + 2.0, gx + gw - 2.0, y, 1.2, LIGHT);
			} else if (!strcmp(s1, "cornell")) {
				double top_y = gy + 78.0, sum_y = gy + gh - 118.0, cue_x = gx + gw * 0.28;
				hline(gx + 16.0, gx + gw - 16.0, top_y, 1.8, GRAY);
				hline(gx + 16.0, gx + gw - 16.0, sum_y, 1.8, GRAY);
				line(cue_x, top_y, cue_x, sum_y, 1.6, GRAY);
				for (double y = top_y + 34.0; y < sum_y - 8.0; y += 34.0)
					hline(cue_x + 10.0, gx + gw - 16.0, y, 1.0, LIGHT);
				for (double y = sum_y + 34.0; y < gy + gh - 10.0; y += 34.0)
					hline(gx + 16.0, gx + gw - 16.0, y, 1.0, LIGHT);
			} else if (!strcmp(s1, "iso")) {
				double dx = 32.0, dy = 27.7128;
				int row = 0;
				for (double y = gy + 24.0; y < gy + gh - 8.0; y += dy, row++) {
					double ox = (row & 1) ? dx * 0.5 : 0.0;
					for (double x = gx + 24.0 + ox; x < gx + gw - 8.0; x += dx)
						disc(x, y, 1.4, LIGHT);
				}
			} else if (!strcmp(s1, "music")) {
				double st_gap = 12.0, staff_h = st_gap * 4.0;
				for (double sy = gy + 54.0; sy + staff_h < gy + gh - 24.0; sy += staff_h + 56.0)
					for (int k = 0; k < 5; k++)
						hline(gx + 32.0, gx + gw - 32.0, sy + k * st_gap, 1.2, GRAY);
			} else if (!strcmp(s1, "daily")) {
				double mid_x = gx + gw * 0.54, hdr_y = gy + 66.0;
				hline(gx + 18.0, gx + gw - 18.0, hdr_y, 1.8, GRAY);
				line(mid_x, hdr_y, mid_x, gy + gh - 18.0, 1.6, GRAY);
				for (double y = hdr_y + 42.0; y < gy + gh - 18.0; y += 42.0) {
					hline(gx + 18.0, mid_x - 14.0, y, 1.0, LIGHT);
					hline(mid_x + 14.0, gx + gw - 18.0, y, 1.0, LIGHT);
					round_frame(mid_x + 18.0, y - 28.0, 18.0, 18.0, 4.0, 1.3, GRAY);
				}
			}
		} else if (!strcmp(op, "polygon")) {
			int v = json_at(t, 0, 2);
			if (v < 0 || t[v].type != J_ARR || t[v].size < 6) break;
			int n = t[v].size / 2;
			double *xy = malloc((size_t)n * 2 * sizeof(double));
			if (!xy) break;
			int ok_p = 1;
			for (int i = 0; i < n * 2; i++) {
				int e = json_at(t, v, i);
				if (e < 0) { ok_p = 0; break; }
				xy[i] = strtod(l + t[e].start, NULL);
			}
			if (ok_p) polygon(xy, n, (int)N(1));
			free(xy);
		}
		break;
	case 'q':
		if (!strcmp(op, "qr") && S(4, s1)) draw_qr_box(N(1), N(2), N(3), s1, json_at(t, 0, 5) >= 0 && (int)N(5));
		break;
	case 'r':
		if (!strcmp(op, "reader_page"))
			pa_reader_draw_page((int)N(1), (int)N(2), (int)N(3), json_at(t, 0, 4) >= 0 ? (int)N(4) : 0);
		else if (!strcmp(op, "round_rect")) round_rect(N(1), N(2), N(3), N(4), N(5), (int)N(6));
		else if (!strcmp(op, "round_frame")) round_frame(N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7));
		else if (!strcmp(op, "ring")) ring(N(1), N(2), N(3), N(4), (int)N(5));
		else if (!strcmp(op, "rich")) {   /* ["rich", x, y, w, pt, y0, y1, md, style]: render Markdown slice [y0, y1]
						   * at y. Buffer is PA_LINE_MAX (not s1's ED_CAP) so long articles don't truncate. */
			static char md[PA_LINE_MAX];
			int st = json_at(t, 0, 8) >= 0 ? (int)N(8) : 0, tb = text_bold;
			text_bold = (st >> 4) & 7;
			if (text_bold > 4) text_bold = 4;
			if (S(7, md)) rich_draw_slice(pa_rich(md, N(3), N(4), st), N(1), N(2) - N(5), N(5), N(6));
			text_bold = tb;
		}
		break;
	case 's':
		if (!strcmp(op, "standby_dock")) { standby_dock(S(1, s1), S(2, s2)); break; }   /* ["standby_dock", turn, act] (os.h) */
		if (!strcmp(op, "stroke")) {   /* ["stroke", mode(0=ink,1=hl,2=pencil), r, g, b, [x0,y0,w0,...]] */
			int mode = (int)N(1), rr = (int)N(2), gg = (int)N(3), bb = (int)N(4);
			int pk = json_at(t, 0, 5);
			if (pk < 0 || t[pk].type != J_ARR || t[pk].size < 3) break;
			int np = t[pk].size / 3;
			int chroma = (rr != gg || gg != bb);
			int ink_g = chroma ? BLACK : rr;
			if (mode == 1) draw_hl_begin(rr, gg, bb);
			else if (chroma) draw_tint_begin(rr, gg, bb);
			double px0 = 0, py0 = 0, pw0 = 0;
			for (int i = 0; i < np; i++) {
				int ex = json_at(t, pk, 3 * i), ey = json_at(t, pk, 3 * i + 1), ew = json_at(t, pk, 3 * i + 2);
				if (ex < 0 || ey < 0 || ew < 0) break;
				double x = strtod(l + t[ex].start, NULL);
				double y = strtod(l + t[ey].start, NULL);
				double w = strtod(l + t[ew].start, NULL);
				if (w < 0.8) w = 0.8;
				if (w > 80.0) w = 80.0;
				if (mode == 2) {
					/* Broad tilted side-shading strokes stay airy; crisp upright points catch richer graphite. */
					double dens = w > 11.0 ? 0.54 : w > 6.5 ? 0.70 : 0.84;
					if (i == 0 && np == 1) stroke_seg_pencil(x, y, w * 0.5, x, y, w * 0.5, ink_g, dens);
					else if (i > 0) stroke_seg_pencil(px0, py0, pw0 * 0.5, x, y, w * 0.5, ink_g, dens);
				} else {
					if (i == 0 && np == 1) stroke_seg(x, y, w * 0.5, x, y, w * 0.5, ink_g);
					else if (i > 0) stroke_seg(px0, py0, pw0 * 0.5, x, y, w * 0.5, ink_g);
				}
				px0 = x, py0 = y, pw0 = w;
			}
			if (mode == 1 || chroma) draw_tint_end();
		} else if (!strcmp(op, "segmented_pill")) {
			int v = json_at(t, 0, 6);
			const char *lab[8];
			char lb[8][64];
			int n = 0;
			for (int i = 0; v >= 0 && t[v].type == J_ARR && i < t[v].size && n < 8; i++)
				json_str(l, t, json_at(t, v, i), lb[n], sizeof(lb[n])), lab[n] = lb[n], n++;
			segmented_pill((int)N(1), N(2), N(3), N(4), N(5), lab, NULL, n, (int)N(7));
		} else if (!strcmp(op, "small_button")) small_button((int)N(1), N(2), N(3), N(4), N(5), S(6, s1) ? s1 : "", (int)N(7));
		else if (!strcmp(op, "switch_pill")) switch_pill(N(1), N(2), (int)N(3), (int)N(4));
		else if (!strcmp(op, "status_slot")) {
			double sx = N(1), sy = N(2), sw = N(3), sh = N(4);
			status_slot(sx, sy, sw, sh);   /* (the header's: Wi-Fi, BT, battery, light) */
			header_extra_mark(sx - 6, 0, DW - sx + 6, sy + sh + 10);
			hot_shape(HOT_HEADER_EXTRA, sx - 6, 0, DW - sx + 6, HEADER_H - 2, sx, sy, sw + 16, sh, sh / 2);
		}
		break;
	case 'T':
		if (!strcmp(op, "T_tabs")) {   /* ["T_tabs", hot0, [labels], sel] (text_tabs) */
			int v = json_at(t, 0, 2);
			const char *lab[8];
			char lb[8][64];
			int n = 0;
			for (int i = 0; v >= 0 && t[v].type == J_ARR && i < t[v].size && n < 8; i++)
				json_str(l, t, json_at(t, v, i), lb[n], sizeof(lb[n])), lab[n] = lb[n], n++;
			text_tabs((int)N(1), lab, n, (int)N(3));
		}
		break;
	case 't':
		if (!strcmp(op, "text")) text((int)N(1), N(2), N(3), N(4), (int)N(5), S(6, s1) ? s1 : "");
		else if (!strcmp(op, "text_box")) text_box((int)N(1), N(2), N(3), N(4), N(5), N(6), (int)N(7), (int)N(8), S(9, s1) ? s1 : "");
		else if (!strcmp(op, "text_wrap"))
			text_wrap((int)N(1), N(2), N(3), N(4), N(5), (int)N(6), N(7), (int)N(8), (int)N(9), S(10, s1) ? s1 : "");
		else if (!strcmp(op, "tint")) draw_tint_begin((int)N(1), (int)N(2), (int)N(3));
		break;
	}
}
#undef N
#undef S
/* a frame's editor op (id x w pt y bottom bottom_kb kb text fx fw page_keys plain single suggest numpad): a new id opens one (with its text,
 * the keyboard up if kb); a frame without one closes it. At a frame's end, never inside a draw */
void pa_frame_editor(PyApp *a) {
	const char *l = NULL;
	for (int i = 0; i < a->nframe && !l; i++)
		if (!strncmp(a->frame[i], "[\"editor\"", 9)) l = a->frame[i];
	if (!l) {
		if (a->ed_on) ed_close(), a->ed_on = 0;
		return;
	}
	static jtok t[64];
	if (json_parse(l, strlen(l), t, 64) < 14 || t[0].type != J_ARR || t[0].size < 14) return;
	char id[64];
	static char s1[ED_CAP + 1];   /* sized to ED_CAP so opening a long entry doesn't truncate its text on save */
#define N(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
	int ki = json_at(t, 0, 1), kt = json_at(t, 0, 9);
	if (ki < 0 || kt < 0) return;
	json_str(l, t, ki, id, sizeof(id));
	if (a->ed_on && !strcmp(id, a->ed_id)) return;
	static EdOpts o;
	o = (EdOpts){.screen = a->screen, .x = N(2), .w = N(3), .pt = N(4), .y = N(5), .bottom = N(6), .bottom_kb = N(7), .fx = N(10),
		     .fw = N(11), .page_keys = (int)N(12), .plain = (int)N(13), .kb_changed = kb_changed};
	if (json_at(t, 0, 16) >= 0) o.nostrip = (int)N(15) == 0, o.numpad = (int)N(16);   /* optional suggest & numpad flags */
	if (a->ed_on) ed_close();
	json_str(l, t, kt, s1, sizeof(s1));
	ed_open(&o, s1, (int)strlen(s1), 0);
	a->ed_on = 1;
	a->ed_single = json_at(t, 0, 14) >= 0 && (int)N(14);
	a->ed_texted = -1;   /* (no empty-dependent d.when op drawn yet) */
	snprintf(a->ed_id, sizeof(a->ed_id), "%s", id);
	pa_kb_quiet = 1;
	if (N(8)) ed_set_kb(1);
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_TYPE")) ed_type(getenv("CYBERSLATE_TYPE"));
	pa_kb_quiet = 0;
#undef N
}
/* ---- incremental layer: ops redrawn independently during motion (slate's `with d.layer()`).
 * ["L", op] lines are drawn last over a saved snapshot of the base frame (`scene`). A layer update restores the union
 * of the old and new layer bounds from `scene`, draws the new layer ops, refreshes with A2, waits for ink, and replies
 * with {"ev":"layer"} timing.
 * {"l":"end","nowait":1} skips waiting for ink (for continuous animations like recording meters that must not block
 * the loop ~160 ms per frame) and drops frames that would collide with wet ink, LAYER_PACE, or a pending redraw,
 * replying with "drawn":0. */
#define LAYER_PACE 95.0
static double layer_next;   /* no unwaited frame before this */
static unsigned char *scene, *scene_tag, *scene_luma, *scene_rgb;
static size_t scene_size, scene_npix;
static int scene_has_rgb;
int pa_is_layer(const char *l) { return !strncmp(l, "[\"L\",", 5); }
static Rect op_box(const char *l) {   /* the device rect an op of the layer draws in (empty: unknown) */
	jtok t[64];
	if (json_parse(l, strlen(l), t, 64) < 3 || t[0].type != J_ARR) return (Rect){0, 0, 0, 0};
	int o = json_at(t, 0, 1);
	if (o < 0 || t[o].type != J_ARR) return (Rect){0, 0, 0, 0};
	char op[24];
	json_str(l, t, json_at(t, o, 0), op, sizeof(op));
#define V(k) (json_at(t, o, k) >= 0 ? strtod(l + t[json_at(t, o, k)].start, NULL) : 0)
	double x0, y0, x1, y1, pad;
	if (!strcmp(op, "line") || !strcmp(op, "dashed_line"))
		x0 = fmin(V(1), V(3)), y0 = fmin(V(2), V(4)), x1 = fmax(V(1), V(3)), y1 = fmax(V(2), V(4)), pad = V(5);
	else if (!strcmp(op, "fill_rect") || !strcmp(op, "round_rect") || !strcmp(op, "round_frame"))
		x0 = V(1), y0 = V(2), x1 = V(1) + V(3), y1 = V(2) + V(4), pad = 1;
	else if (!strcmp(op, "bubble")) x0 = V(1), y0 = V(2), x1 = V(1) + V(3), y1 = V(2) + V(4) + 20, pad = 4;
	else if (!strcmp(op, "disc") || !strcmp(op, "ring") || !strcmp(op, "arc"))
		x0 = V(1) - V(3), y0 = V(2) - V(3), x1 = V(1) + V(3), y1 = V(2) + V(3), pad = !strcmp(op, "disc") ? 1 : V(4);
	else if (!strcmp(op, "hline")) x0 = V(1), x1 = V(2), y0 = y1 = V(3), pad = V(4);
	else if (!strcmp(op, "text") || !strcmp(op, "text_box") || !strcmp(op, "text_wrap"))
		x0 = 0, y0 = HEADER_H, x1 = DW, y1 = DH, pad = 0;   /* (text in a layer: the whole page, cheap enough to be safe) */
	else return (Rect){0, 0, 0, 0};
#undef V
	Rect r = drect(x0, y0, x1 - x0, y1 - y0);
	int p = px(pad) + 3;
	r.x -= p, r.y -= p, r.w += 2 * p + 1, r.h += 2 * p + 1;
	return r;
}
static Rect layer_box(char **v, int n) {
	Rect r = {0, 0, 0, 0};
	for (int i = 0; i < n; i++) {
		if (!pa_is_layer(v[i])) continue;
		Rect b = op_box(v[i]);
		if (!rect_empty(b)) r = rect_empty(r) ? b : rect_union(r, b);
	}
	return r;
}
static void draw_layer_ops(PyApp *a, char **v, int n) {
	for (int i = 0; i < n; i++) {
		if (!pa_is_layer(v[i])) continue;
		const char *in = v[i] + 5;   /* (the op inside: ["L",[op…]]) */
		size_t k = strlen(in);
		while (k && in[k - 1] != ']') k--;
		char *sub = k ? strndup(in, k - 1) : NULL;
		if (sub) pa_draw_op(a, sub), free(sub);
	}
}
void pa_layer_update(PyApp *a, long cs, int nowait) {
	char **nl = a->build;
	int nn = a->nbuild;
	a->build = NULL, a->nbuild = a->capbuild = a->building = 0;
	int ok = a->visible && top() == a->screen && scene && scene_size == (size_t)stride * H && a->state == PA_RUNNING;
	Rect r = layer_box(a->frame, a->nframe), rn = layer_box(nl, nn);
	r = rect_empty(r) ? rn : rect_empty(rn) ? r : rect_union(r, rn);
	r = rect_clamp(r);
	if (nowait && ok && !rect_empty(r) && (redraw_pending() || now_ms() < layer_next || ink_busy(r))) {
		pa_lines_free(nl, nn);   /* (not this one: the frame keeps the layer the panel shows) */
		pa_send_json(a, "{\"ev\":\"layer\",\"drawn\":0}");
		return;
	}
	/* the frame keeps the new layer (a later redraw draws it where it is now) */
	int k = 0;
	for (int i = 0; i < a->nframe; i++)
		if (pa_is_layer(a->frame[i])) free(a->frame[i]);
		else a->frame[k++] = a->frame[i];
	char **f = realloc(a->frame, (size_t)(k + nn + 1) * sizeof(char *));
	if (f) {
		a->frame = f;
		for (int i = 0; i < nn; i++) a->frame[k + i] = nl[i];
		a->nframe = k + nn;
		free(nl);
	} else a->nframe = k, pa_lines_free(nl, nn);
	if (!ok || rect_empty(r)) return;
	double t0 = now_ms();
	for (int y = r.y; y < r.y + r.h; y++) memcpy(fb + (size_t)y * stride + r.x, scene + (size_t)y * stride + r.x, (size_t)r.w);
	if (scene_has_rgb && scene_tag && scene_luma && scene_rgb && fb_rgb_tag && fb_rgb_luma && fb_rgb && scene_npix == (size_t)W * H) {
		for (int y = r.y; y < r.y + r.h; y++) {
			size_t off = (size_t)y * (size_t)W + (size_t)r.x;
			memcpy(fb_rgb_tag + off, scene_tag + off, (size_t)r.w);
			memcpy(fb_rgb_luma + off, scene_luma + off, (size_t)r.w);
			memcpy(fb_rgb + off * 3u, scene_rgb + off * 3u, (size_t)r.w * 3u);
		}
		fb_rgb_on = 1;
	} else if (fb_rgb_on && fb_rgb_tag) {
		draw_rgb_clear_rect(r);
	}
	set_clip(r);
	draw_layer_ops(a, a->frame, a->nframe);
	clear_clip();
	double t1 = now_ms();
	update(r, WF_A2, 0);
	if (nowait) layer_next = now_ms() + LAYER_PACE;
	else wait_ink_rect(r);
	double t2 = now_ms(), lag = cs ? (boot_cs() - cs) * 10.0 : 0;
	if (lag < 0 || lag > 60000) lag = 0;   /* (a touch not stamped by the kernel's clock: tools/drive.py's) */
	char b[160];
	snprintf(b, sizeof(b), "{\"ev\":\"layer\",\"drawn\":1,\"draw\":%.1f,\"ink\":%.1f,\"lag\":%.0f}", t1 - t0, t2 - t1, lag);
	pa_send_json(a, b);
}

static void failed_draw(PyApp *a) {   /* it isn't running: what failed, where, and the way on */
	clear_screen(WHITE);
	header(a->name, NULL, 0);
	double y = HEADER_H + 40;
	char s[700];
	snprintf(s, sizeof(s), "%s stopped", a->name);
	text(SEMI, 16, MARGIN, y, BLACK, s);
	y += 70;
	y = text_wrap(SANS, 12, MARGIN, y, DW - 2 * MARGIN, 6, 0, LEFT, BLACK, a->err[0] ? a->err : "It isn't running.") + 20;
	if (a->where[0]) y = text_wrap(MONO, 9, MARGIN, y, DW - 2 * MARGIN, 4, 0, LEFT, DARK, a->where) + 20;
	snprintf(s, sizeof(s), "The details are in logs/pyapp-%s.txt.", a->id);
	text_wrap(SANS, 11, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, GRAY, s);
	button(HOT_RETRY, MARGIN, DH - 30 - 84, DW - 2 * MARGIN, 84, "Open it again", 1);
}
/* ---- the scroll view: ["scroll", y, h, content_h, max_off, off, rule, [stops…]] and its rows ["R", y, h, op] (content
 * coordinates). Drawn here at its offset, clipped to its band; under the finger it scrolls by itself in pops (ui.h's
 * Scroller, as the C lists do), and the app hears the offset where it came to rest ({"ev":"scroll"}) and draws again
 * (the hotspots where the rows are now). Rows outside the band aren't drawn; a hot_plain in a row is cut to the band */
static Scroller pa_sc;
int pa_is_row(const char *l) { return !strncmp(l, "[\"R\",", 5); }
static double sc_stop(double o, int dir) {   /* (a row's top at the band's top: the nearest, or the next either way) */
	PyApp *a = pa_sc_app;
	double m = a->sc_max, best = 0;
	for (int i = 0; i < a->sc_nstops && a->sc_stops[i] <= m + 0.5; i++) {
		double y = a->sc_stops[i];
		if (dir > 0 && y >= o - 0.5) return y;
		if (dir < 0 && y > o + 0.5) break;
		if (dir || fabs(y - o) < fabs(best - o)) best = y;
	}
	return dir > 0 ? m : best;
}
static void sc_rows(PyApp *a, int with_hots) {   /* the band at its offset */
	Rect old = current_clip();
	set_clip(drect(0, a->sc_y, DW, a->sc_h));
	fill_rect(0, a->sc_y, DW, a->sc_h, WHITE);
	double shift = a->sc_y - a->sc_off, oy = OY;
	for (int i = 0; i < a->nframe; i++) {
		const char *l = a->frame[i];
		if (!pa_is_row(l)) continue;
		double ry = strtod(l + 5, NULL);
		const char *p = strchr(l + 5, ',');
		double rh = p ? strtod(p + 1, NULL) : 0;
		const char *in = p ? strchr(p + 1, ',') : NULL;
		if (!in || !isfinite(ry) || !isfinite(rh) || ry + rh + shift <= a->sc_y || ry + shift >= a->sc_y + a->sc_h) continue;
		in++;
		size_t k = strlen(in);
		while (k && in[k - 1] != ']') k--;
		char *sub = k ? strndup(in, k - 1) : NULL;
		if (!sub) continue;
		if (!strncmp(sub, "[\"hot", 5)) {   /* (a row's hotspot: in the band only, 20 units of it at least) */
			if (with_hots && !strncmp(sub, "[\"hot_plain\",", 13)) {
				double v[5] = {0};
				const char *q = sub + 13;
				int got = 0;
				for (int j = 0; j < 5 && q && *q; j++) {
					char *end = NULL;
					v[j] = strtod(q, &end);
					if (end == q || !isfinite(v[j])) break;
					got++;
					q = strchr(end, ',');
					q = q ? q + 1 : NULL;
				}
				if (got == 5) {
					double y0 = v[2] + shift, y1 = y0 + v[4];
					if (y0 < a->sc_y) y0 = a->sc_y;
					if (y1 > a->sc_y + a->sc_h) y1 = a->sc_y + a->sc_h;
					if (y1 - y0 >= 20) hot_plain((int)v[0], v[1], y0, v[3], y1 - y0);
				}
			}
			free(sub);
			continue;
		}
		OY = oy + shift * U;
		pa_draw_op(a, sub);
		OY = oy;
		free(sub);
	}
	if (a->sc_rule && a->sc_off > 0) hline(0, DW, a->sc_y, 1.5, LIGHT);   /* (scrolled: the rows go on above) */
	pa_sc.y = a->sc_y, pa_sc.h = a->sc_h;
	scroller_bar(&pa_sc, a->sc_content, a->sc_max);
	set_clip(old);
}
static void sc_draw_cb(int with_hots) { if (pa_sc_app) sc_rows(pa_sc_app, with_hots); }
void pa_sc_take(PyApp *a, const char *l) {   /* the frame's scroll op: the band, the stops, the offset */
	jtok t[2100];
	int nt = json_parse(l, strlen(l), t, 2100);
	if (nt < 9 || t[0].type != J_ARR || t[0].size < 7) return;
#define V(k) (json_at(t, 0, k) >= 0 ? strtod(l + t[json_at(t, 0, k)].start, NULL) : 0)
	double sy = V(1), sh = V(2), sc = V(3), sm = V(4), so = V(5);
	int sr = (int)V(6);
#undef V
	if (!isfinite(sy) || !isfinite(sh) || !isfinite(sc) || !isfinite(sm) || !isfinite(so)) return;
	a->sc_y = sy, a->sc_h = sh, a->sc_content = sc, a->sc_max = sm, a->sc_off = so, a->sc_rule = sr;
	int st = json_at(t, 0, 7);
	free(a->sc_stops), a->sc_stops = NULL, a->sc_nstops = 0;
	if (st >= 0 && t[st].type == J_ARR && t[st].size > 0 && (a->sc_stops = malloc((size_t)t[st].size * sizeof(double)))) {
		for (int i = 0; i < t[st].size; i++) {
			int e = json_at(t, st, i);
			if (e < 0) break;
			double y = strtod(l + t[e].start, NULL);
			if (isfinite(y)) a->sc_stops[a->sc_nstops++] = y;
		}
	}
	a->sc_on = 1;
	pa_sc_app = a;
	if (!pa_sc.scrolling) pa_sc.want = a->sc_off;
	pa_sc.screen = a->screen, pa_sc.off = &a->sc_off, pa_sc.stop = sc_stop, pa_sc.draw = sc_draw_cb;
}
static void sc_tell(PyApp *a) {   /* (the app: where it came to rest) */
	char b[80];
	snprintf(b, sizeof(b), "{\"ev\":\"scroll\",\"off\":%.3f}", a->sc_off);
	unsigned f0 = a->frames;
	pa_send_json(a, b);
	pa_wait(a, f0, PA_SYNC_MS);
}

void pa_draw(PyApp *a) {
	if (a->state != PA_RUNNING) { failed_draw(a); return; }
	if (!a->nframe) {   /* (its first frame not here yet) */
		clear_screen(WHITE);
		header(a->name, NULL, 0);
		text_box(SANS, 12, MARGIN, 400, DW - 2 * MARGIN, 60, CENTRE, GRAY, "Opening…");
		return;
	}
	int layered = 0;
	pa_was_vg = (pa_vg_app == a && pa_vg_on);
	if (pa_vg_app == a) pa_vg_on = 0;   /* (on again if this frame draws the glyph) */
	for (int i = 0; i < a->nframe; i++)
		if (pa_is_layer(a->frame[i])) layered = 1;
		else if (pa_is_row(a->frame[i])) continue;
		else if (!strncmp(a->frame[i], "[\"scroll\",", 10)) { if (a->sc_on) sc_rows(a, 1); }
		else pa_draw_op(a, a->frame[i]);
	while (nclips > 0) set_clip(clips[--nclips]);   /* (a clip left open: none past the frame) */
	if (!layered) return;
	if (scene_size != (size_t)stride * H) {
		free(scene), free(scene_tag), free(scene_luma), free(scene_rgb);
		scene = scene_tag = scene_luma = scene_rgb = NULL;
		scene_size = scene_npix = 0;
	}
	if (!scene && (scene = malloc((size_t)stride * H))) scene_size = (size_t)stride * H;
	if (scene) memcpy(scene, fb, scene_size);
	scene_has_rgb = 0;
	if (fb_rgb_on && fb_rgb && fb_rgb_tag && fb_rgb_luma) {
		size_t np = (size_t)W * (size_t)H;
		if (scene_npix != np) {
			free(scene_tag), free(scene_luma), free(scene_rgb);
			scene_tag = malloc(np), scene_luma = malloc(np), scene_rgb = malloc(np * 3u);
			scene_npix = (scene_tag && scene_luma && scene_rgb) ? np : 0;
		}
		if (scene_npix == np) {
			memcpy(scene_tag, fb_rgb_tag, np);
			memcpy(scene_luma, fb_rgb_luma, np);
			memcpy(scene_rgb, fb_rgb, np * 3u);
			scene_has_rgb = 1;
		}
	}
	draw_layer_ops(a, a->frame, a->nframe);
}
static PyApp *pa_sb_app(void) {
	Screen *t = top();
	Screen *u = (t == &standby_screen) ? screen_under(&standby_screen) : t;
	for (int i = 0; i < pa_npa(); i++) {
		PyApp *a = pa_at(i);
		if (a->screen == u && pa_alive(a) && a->sb_on && a->nsb_frame > 0) return a;
	}
	return NULL;
}
static int pa_sb_on(void) { return pa_sb_app() != NULL; }
static void pa_sb_draw(void) {
	PyApp *a = pa_sb_app();
	if (!a) return;
	Rect prev = current_clip();
	set_clip(drect(0, 0, DW, standby_face_h()));
	for (int i = 0; i < a->nsb_frame; i++)
		if (a->sb_frame[i][0] == '[') pa_draw_op(a, a->sb_frame[i]);
	while (nclips > 0) set_clip(clips[--nclips]);
	set_clip(prev);
}
static long pa_sb_look(void) {
	PyApp *a = pa_sb_app();
	return a ? a->sb_look : 0;
}
static void pa_sb_skips(int *back_s, int *fwd_s) {
	PyApp *a = pa_sb_app();
	if (back_s) *back_s = a ? a->sb_back_s : 0;
	if (fwd_s) *fwd_s = a ? a->sb_fwd_s : 0;
}
static const StandbyFace pa_sb_face = {pa_sb_on, pa_sb_draw, pa_sb_look, pa_sb_skips};
const StandbyFace *pyapp_standby_face(void) { return &pa_sb_face; }
void pyapp_standby_setup(void) { standby_face(&pa_sb_face); }
static void send_ev(PyApp *a, const Ev *e, const char *type) {
	char *o = NULL, b[300];
	size_t ol = 0, oc = 0;
	snprintf(b, sizeof(b), "{\"ev\":\"%s\",\"hot\":%d,\"x\":%.2f,\"y\":%.2f,\"x0\":%.1f,\"y0\":%.1f,\"cs\":%ld,\"dir\":\"%c\",\"kb\":%d,\"finger\":%d,\"sb\":%d,\"key\":",
		 type, e->hot, e->x, e->y, e->x0, e->y0, e->cs, e->dir ? e->dir : ' ', a->ed_on ? ed_kb_on() : 0, e->finger, slate_standby());
	json_put(&o, &ol, &oc, b, strlen(b));
	json_quote(&o, &ol, &oc, e->key, strlen(e->key));
	if (a->ed_on) {
		int n;
		const char *s = ed_text(&n);
		json_put(&o, &ol, &oc, ",\"text\":", 8), json_quote(&o, &ol, &oc, s, (size_t)n);
	}
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
/* ---- native C fast-ink stylus paper surface (Kobo Libra Colour HWTCON A2/DU wet ink + color preservation) ---- */
#define PEN_FLUSH_MS 14.0
#define PEN_ERASE_MS 75.0
#define PEN_MAX_PTS  8192
#define PEN_TILE_MAX 48

static int pa_in_ui_rects(const PyApp *a, double x, double y) {
	for (int i = 0; i < a->pen_nui_rects; i++) {
		double rx = a->pen_ui_rects[i][0], ry = a->pen_ui_rects[i][1];
		double rw = a->pen_ui_rects[i][2], rh = a->pen_ui_rects[i][3];
		if (x >= rx && x <= rx + rw && y >= ry && y <= ry + rh) return 1;
	}
	return 0;
}

void pa_pen_reset(PyApp *a) {
	free(a->pen_pts);
	a->pen_pts = NULL;
	a->pen_npts = a->pen_cap = a->pen_active = a->pen_sent_erase = a->pen_has_mid = 0;
	a->pen_dirty = (Rect){0, 0, 0, 0};
	a->pen_wet_union = (Rect){0, 0, 0, 0};
	if (a->screen) a->screen->tick_ms = 0;
}

void pa_paper_cmd(PyApp *a, const char *l, const jtok *t) {
	int rk = json_get(l, t, 0, "rect");
	if (rk < 0 || t[rk].type != J_ARR || t[rk].size != 4) {
		a->paper_on = 0;
		a->pen_nui_rects = 0;
		pa_pen_reset(a);
		return;
	}
	double v[4] = {0};
	for (int i = 0; i < 4; i++) {
		int e = json_at(t, rk, i);
		if (e >= 0) v[i] = strtod(l + t[e].start, NULL);
	}
	a->paper_x = v[0], a->paper_y = v[1], a->paper_w = v[2], a->paper_h = v[3];
	a->paper_on = (a->paper_w > 4 && a->paper_h > 4);

	a->pen_nui_rects = 0;
	int uk = json_get(l, t, 0, "ui_rects");
	if (uk >= 0 && t[uk].type == J_ARR) {
		for (int i = 0; i < t[uk].size && a->pen_nui_rects < 16; i++) {
			int el = json_at(t, uk, i);
			if (el < 0 || t[el].type != J_ARR || t[el].size != 4) continue;
			for (int j = 0; j < 4; j++) {
				int vj = json_at(t, el, j);
				a->pen_ui_rects[a->pen_nui_rects][j] = vj >= 0 ? strtod(l + t[vj].start, NULL) : 0.0;
			}
			a->pen_nui_rects++;
		}
	}

	int tk = json_get(l, t, 0, "tool"), sk = json_get(l, t, 0, "size"), ck = json_get(l, t, 0, "color");
	int mk = json_get(l, t, 0, "min_p"), gk = json_get(l, t, 0, "gamma"), cvk = json_get(l, t, 0, "curve");
	int b1 = json_get(l, t, 0, "btn1"), b2 = json_get(l, t, 0, "btn2");
	snprintf(a->pen_tool, sizeof(a->pen_tool), "fountain");
	if (tk >= 0 && t[tk].type == J_STR) json_str(l, t, tk, a->pen_tool, sizeof(a->pen_tool));
	snprintf(a->pen_curve, sizeof(a->pen_curve), "smooth");
	if (cvk >= 0 && t[cvk].type == J_STR) json_str(l, t, cvk, a->pen_curve, sizeof(a->pen_curve));
	a->pen_size = sk >= 0 ? strtod(l + t[sk].start, NULL) : 4.0;
	if (a->pen_size < 1.0) a->pen_size = 1.0;
	if (a->pen_size > 64.0) a->pen_size = 64.0;
	a->pen_min_p = mk >= 0 ? strtod(l + t[mk].start, NULL) : 0.30;
	if (a->pen_min_p < 0.05) a->pen_min_p = 0.05;
	if (a->pen_min_p > 1.0) a->pen_min_p = 1.0;
	a->pen_gamma = gk >= 0 ? strtod(l + t[gk].start, NULL) : 1.15;
	if (a->pen_gamma < 0.2) a->pen_gamma = 0.2;
	if (a->pen_gamma > 4.0) a->pen_gamma = 4.0;
	a->pen_r = a->pen_g = a->pen_b = 0;
	if (ck >= 0 && t[ck].type == J_ARR && t[ck].size == 3) {
		int e0 = json_at(t, ck, 0), e1 = json_at(t, ck, 1), e2 = json_at(t, ck, 2);
		if (e0 >= 0) a->pen_r = (int)json_int(l, t, e0);
		if (e1 >= 0) a->pen_g = (int)json_int(l, t, e1);
		if (e2 >= 0) a->pen_b = (int)json_int(l, t, e2);
	}
	snprintf(a->pen_btn1, sizeof(a->pen_btn1), "highlighter");
	snprintf(a->pen_btn2, sizeof(a->pen_btn2), "erase_stroke");
	if (b1 >= 0 && t[b1].type == J_STR) json_str(l, t, b1, a->pen_btn1, sizeof(a->pen_btn1));
	if (b2 >= 0 && t[b2].type == J_STR) json_str(l, t, b2, a->pen_btn2, sizeof(a->pen_btn2));
}

static double pen_curve_eval(const char *curve, double p, double gamma) {
	if (p < 0.0) p = 0.0;
	if (p > 1.0) p = 1.0;
	if (!strcmp(curve, "linear")) return p;
	if (!strcmp(curve, "soft")) return sqrt(p);
	if (!strcmp(curve, "firm")) return p * p;
	/* smooth (default): Kobo-style smoothstep blended with gamma */
	double s = p * p * (3.0 - 2.0 * p);
	return 0.5 * s + 0.5 * pow(p, gamma);
}

static double pen_width_dir(const PyApp *a, const char *tool, double size, double p, double dx, double dy, int tilt_x, int tilt_y) {
	if (p < 0.0) p = 0.0;
	if (p > 1.0) p = 1.0;
	if (!strcmp(tool, "lasso")) return 2.2;
	if (!strcmp(tool, "highlighter") || !strcmp(tool, "erase_area") || !strcmp(tool, "erase_stroke")) return size;
	double f = pen_curve_eval(a->pen_curve, p, a->pen_gamma);
	if (!strcmp(tool, "pen")) return size * (0.82 + 0.36 * f);
	if (!strcmp(tool, "brush")) return size * (0.30 + 1.55 * f);
	if (!strcmp(tool, "marker")) return size * (0.72 + 0.56 * pow(p, 0.9));
	if (!strcmp(tool, "pencil")) {
		/* iPad-style graphite / colored pencil: upright = crisp toothy tip; tilted (>22 deg) = broad side shading! */
		double tilt = hypot((double)tilt_x, (double)tilt_y);
		double shade = tilt > 22.0 ? fmin(1.0, (tilt - 22.0) / 40.0) : 0.0;
		double w = size * (0.72 + 0.45 * f) * (1.0 + 2.2 * shade);
		return w > 34.0 ? 34.0 : w;
	}
	if (!strcmp(tool, "calligraphy")) {
		/* Chisel nib: responds to stroke direction relative to nib angle (tilt-derived when pen is tilted, else 40 deg). */
		double nib = 0.6981317;   /* 40 deg */
		if (tilt_x * tilt_x + tilt_y * tilt_y >= 64) nib = atan2((double)tilt_y, (double)tilt_x);
		double proj = 0.65;
		double dlen = hypot(dx, dy);
		if (dlen > 0.5) {
			double ang = atan2(dy, dx);
			proj = 0.24 + 0.76 * fabs(sin(ang - nib));
		}
		return size * proj * (0.68 + 0.55 * f);
	}
	/* fountain / default pressure pen: Kobo-style min_p floor + shaped curve */
	return size * (a->pen_min_p + (1.45 - a->pen_min_p) * f);
}

static void pen_push_pt(PyApp *a, double x, double y, double w) {
	if (a->pen_npts >= PEN_MAX_PTS) return;
	if (a->pen_npts >= a->pen_cap) {
		int nc = a->pen_cap ? a->pen_cap * 2 : 256;
		if (nc > PEN_MAX_PTS) nc = PEN_MAX_PTS;
		double *np = realloc(a->pen_pts, (size_t)nc * 3u * sizeof(double));
		if (!np) return;
		a->pen_pts = np, a->pen_cap = nc;
	}
	a->pen_pts[a->pen_npts * 3] = x;
	a->pen_pts[a->pen_npts * 3 + 1] = y;
	a->pen_pts[a->pen_npts * 3 + 2] = w;
	a->pen_npts++;
	double pad = w * 0.5 + 2.0;
	if (x - pad < a->pen_minx) a->pen_minx = x - pad;
	if (y - pad < a->pen_miny) a->pen_miny = y - pad;
	if (x + pad > a->pen_maxx) a->pen_maxx = x + pad;
	if (y + pad > a->pen_maxy) a->pen_maxy = y + pad;
}

static int pen_wet_wfm(const PyApp *a) {
	/* Match Kobo IInkNotePadWidget: pure-black crisp pens use A2 (94 ms; auto-promoted to color DU in xfbink.c
	 * whenever the tile overlaps nearby colors), while colored/shaded/highlighter/brush/area-erase use DU. */
	int chroma = (a->pen_eff_r != a->pen_eff_g || a->pen_eff_g != a->pen_eff_b);
	int grey = (!chroma && a->pen_eff_r > 24 && a->pen_eff_r < 240);
	if (chroma || grey || !strcmp(a->pen_eff_tool, "highlighter") || !strcmp(a->pen_eff_tool, "brush") ||
	    !strcmp(a->pen_eff_tool, "pencil") || !strcmp(a->pen_eff_tool, "marker") || !strcmp(a->pen_eff_tool, "erase_area"))
		return WF_DU;
	return WF_A2;
}

void pa_pen_flush(PyApp *a, int force) {
	if (!a->visible || top() != a->screen || rect_empty(a->pen_dirty)) return;
	double now = now_ms();
	if (!force && (now - a->pen_last_flush) < PEN_FLUSH_MS) return;
	a->pen_wet_union = rect_empty(a->pen_wet_union) ? a->pen_dirty : rect_union(a->pen_wet_union, a->pen_dirty);
	update(a->pen_dirty, pen_wet_wfm(a), 0);
	a->pen_dirty = (Rect){0, 0, 0, 0};
	a->pen_last_flush = now;
}

static void pen_wet_seg(PyApp *a, double x0, double y0, double w0, double x1, double y1, double w1) {
	int is_hl = !strcmp(a->pen_eff_tool, "highlighter");
	int is_er = !strcmp(a->pen_eff_tool, "erase_area");
	int is_ls = !strcmp(a->pen_eff_tool, "lasso");
	int is_pc = !strcmp(a->pen_eff_tool, "pencil");
	Rect cl = rect_clamp(drect(a->paper_x, a->paper_y, a->paper_w, a->paper_h));
	Rect old = current_clip();
	set_clip(cl);
	if (is_ls) {
		if ((a->pen_npts & 3) < 2) stroke_seg(x0, y0, 1.2, x1, y1, 1.2, DARK);
	} else if (is_hl) {
		draw_hl_begin(a->pen_eff_r, a->pen_eff_g, a->pen_eff_b);
		stroke_seg(x0, y0, w0 * 0.5, x1, y1, w1 * 0.5, BLACK);
		draw_tint_end();
	} else if (is_er) {
		stroke_seg(x0, y0, w0 * 0.5, x1, y1, w1 * 0.5, WHITE);
	} else if (is_pc) {
		int chroma = (a->pen_eff_r != a->pen_eff_g || a->pen_eff_g != a->pen_eff_b);
		int g = chroma ? BLACK : a->pen_eff_r;
		double wm = 0.5 * (w0 + w1);
		double dens = wm > 11.0 ? 0.54 : wm > 6.5 ? 0.70 : 0.84;
		if (chroma) draw_tint_begin(a->pen_eff_r, a->pen_eff_g, a->pen_eff_b);
		stroke_seg_pencil(x0, y0, w0 * 0.5, x1, y1, w1 * 0.5, g, dens);
		if (chroma) draw_tint_end();
	} else {
		int chroma = (a->pen_eff_r != a->pen_eff_g || a->pen_eff_g != a->pen_eff_b);
		int g = chroma ? BLACK : a->pen_eff_r;
		if (chroma) draw_tint_begin(a->pen_eff_r, a->pen_eff_g, a->pen_eff_b);
		stroke_seg(x0, y0, w0 * 0.5, x1, y1, w1 * 0.5, g);
		if (chroma) draw_tint_end();
	}
	set_clip(old);

	double rmax = is_ls ? 2.5 : (w0 > w1 ? w0 : w1) * 0.5;
	double bx0 = (x0 < x1 ? x0 : x1) - rmax, by0 = (y0 < y1 ? y0 : y1) - rmax;
	double bx1 = (x0 > x1 ? x0 : x1) + rmax, by1 = (y0 > y1 ? y0 : y1) + rmax;
	Rect dr = drect(bx0, by0, bx1 - bx0, by1 - by0);
	dr.x -= 3, dr.y -= 3, dr.w += 6, dr.h += 6;
	int rx0 = dr.x > cl.x ? dr.x : cl.x, ry0 = dr.y > cl.y ? dr.y : cl.y;
	int rx1 = (dr.x + dr.w) < (cl.x + cl.w) ? (dr.x + dr.w) : (cl.x + cl.w);
	int ry1 = (dr.y + dr.h) < (cl.y + cl.h) ? (dr.y + dr.h) : (cl.y + cl.h);
	if (rx1 > rx0 && ry1 > ry0) {
		Rect seg_r = {rx0, ry0, rx1 - rx0, ry1 - ry0};
		if (!rect_empty(a->pen_dirty)) {
			/* Keep wet-ink tiles tight around diagonal strokes so we never refresh huge empty squares over nearby art. */
			Rect u = rect_union(a->pen_dirty, seg_r);
			if (u.w > PEN_TILE_MAX && u.h > PEN_TILE_MAX &&
			    (long)u.w * (long)u.h > ((long)a->pen_dirty.w * (long)a->pen_dirty.h + (long)seg_r.w * (long)seg_r.h) * 2L)
				pa_pen_flush(a, 1);
		}
		a->pen_dirty = rect_empty(a->pen_dirty) ? seg_r : rect_union(a->pen_dirty, seg_r);
	}
}

static void pen_send_erase_batch(PyApp *a) {
	if (a->pen_npts <= a->pen_sent_erase) return;
	int start = a->pen_sent_erase > 0 ? a->pen_sent_erase - 1 : 0;
	char *o = NULL, hd[96];
	size_t ol = 0, oc = 0;
	int hl = snprintf(hd, sizeof(hd), "{\"ev\":\"pen_erase\",\"size\":%.2f,\"pts\":[", a->pen_eff_size);
	json_put(&o, &ol, &oc, hd, (size_t)hl);
	for (int i = start; i < a->pen_npts; i++) {
		char num[48];
		int nl = snprintf(num, sizeof(num), "%s%.1f,%.1f", i > start ? "," : "", a->pen_pts[i * 3], a->pen_pts[i * 3 + 1]);
		json_put(&o, &ol, &oc, num, (size_t)nl);
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
	a->pen_sent_erase = a->pen_npts;
	a->pen_last_erase_ms = now_ms();
}

static void pen_send_lasso(PyApp *a) {
	if (a->pen_npts <= 0) return;
	char *o = NULL, hd[160];
	size_t ol = 0, oc = 0;
	int hl = snprintf(hd, sizeof(hd), "{\"ev\":\"pen_lasso\",\"bbox\":[%.1f,%.1f,%.1f,%.1f],\"pts\":[",
			  a->pen_minx, a->pen_miny, a->pen_maxx, a->pen_maxy);
	json_put(&o, &ol, &oc, hd, (size_t)hl);
	for (int i = 0; i < a->pen_npts; i++) {
		char num[48];
		int nl = snprintf(num, sizeof(num), "%s%.1f,%.1f", i ? "," : "", a->pen_pts[i * 3], a->pen_pts[i * 3 + 1]);
		json_put(&o, &ol, &oc, num, (size_t)nl);
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
}

static void pen_send_stroke(PyApp *a) {
	if (a->pen_npts <= 0) return;
	double wx0 = a->pen_minx, wy0 = a->pen_miny, wx1 = a->pen_maxx, wy1 = a->pen_maxy;
	if (!rect_empty(a->pen_wet_union)) {
		double u0 = ux(a->pen_wet_union.x), v0 = uy(a->pen_wet_union.y);
		double u1 = ux(a->pen_wet_union.x + a->pen_wet_union.w), v1 = uy(a->pen_wet_union.y + a->pen_wet_union.h);
		if (u0 < wx0) wx0 = u0;
		if (v0 < wy0) wy0 = v0;
		if (u1 > wx1) wx1 = u1;
		if (v1 > wy1) wy1 = v1;
	}
	a->pen_wet_union = (Rect){0, 0, 0, 0};
	char *o = NULL, hd[320];
	size_t ol = 0, oc = 0;
	int hl = snprintf(hd, sizeof(hd),
		"{\"ev\":\"pen_stroke\",\"tool\":\"%s\",\"size\":%.2f,\"color\":[%d,%d,%d],\"btns\":%d,"
		"\"bbox\":[%.1f,%.1f,%.1f,%.1f],\"wet_box\":[%.1f,%.1f,%.1f,%.1f],\"pts\":[",
		a->pen_eff_tool, a->pen_eff_size, a->pen_eff_r, a->pen_eff_g, a->pen_eff_b, a->pen_eff_btns,
		a->pen_minx, a->pen_miny, a->pen_maxx, a->pen_maxy, wx0, wy0, wx1, wy1);
	json_put(&o, &ol, &oc, hd, (size_t)hl);
	for (int i = 0; i < a->pen_npts; i++) {
		char num[64];
		int nl = snprintf(num, sizeof(num), "%s%.1f,%.1f,%.2f", i ? "," : "",
				  a->pen_pts[i * 3], a->pen_pts[i * 3 + 1], a->pen_pts[i * 3 + 2]);
		json_put(&o, &ol, &oc, num, (size_t)nl);
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
}

static void pen_wet_quad(PyApp *a, double x0, double y0, double w0, double cx, double cy, double cw,
			 double x1, double y1, double w1) {
	/* Midpoint quadratic Bezier curve from (x0,y0) through control (cx,cy) to (x1,y1). */
	double len = hypot(cx - x0, cy - y0) + hypot(x1 - cx, y1 - cy);
	int steps = len > 18.0 ? 4 : len > 8.0 ? 3 : len > 3.0 ? 2 : 1;
	double px_ = x0, py_ = y0, pw_ = w0;
	for (int i = 1; i <= steps; i++) {
		double t = (double)i / (double)steps, u = 1.0 - t;
		double nx = u * u * x0 + 2.0 * u * t * cx + t * t * x1;
		double ny = u * u * y0 + 2.0 * u * t * cy + t * t * y1;
		double nw = u * u * w0 + 2.0 * u * t * cw + t * t * w1;
		pen_wet_seg(a, px_, py_, pw_, nx, ny, nw);
		pen_push_pt(a, nx, ny, nw);
		px_ = nx, py_ = ny, pw_ = nw;
	}
}

static void pa_pen_event(PyApp *a, const Ev *e) {
	if (!a->paper_on) return;
	if (e->type == EV_PEN_DOWN) {
		if (e->x < a->paper_x || e->x > a->paper_x + a->paper_w ||
		    e->y < a->paper_y || e->y > a->paper_y + a->paper_h ||
		    pa_in_ui_rects(a, e->x, e->y)) return;
		a->pen_active = 1;
		a->pen_npts = a->pen_sent_erase = a->pen_has_mid = 0;
		a->pen_dirty = (Rect){0, 0, 0, 0};
		a->pen_wet_union = (Rect){0, 0, 0, 0};
		a->pen_eff_btns = e->pen_btns;
		if ((e->pen_btns & 2) && a->pen_btn2[0]) {
			snprintf(a->pen_eff_tool, sizeof(a->pen_eff_tool), "%s", a->pen_btn2);
			a->pen_eff_size = !strcmp(a->pen_btn2, "erase_stroke") ? 14.0 : 22.0;
			a->pen_eff_r = a->pen_eff_g = a->pen_eff_b = 0;
		} else if ((e->pen_btns & 1) && a->pen_btn1[0]) {
			snprintf(a->pen_eff_tool, sizeof(a->pen_eff_tool), "%s", a->pen_btn1);
			a->pen_eff_size = !strcmp(a->pen_btn1, "highlighter") ? 24.0 : a->pen_size;
			a->pen_eff_r = 255, a->pen_eff_g = 232, a->pen_eff_b = 76;
		} else {
			snprintf(a->pen_eff_tool, sizeof(a->pen_eff_tool), "%s", a->pen_tool);
			a->pen_eff_size = a->pen_size;
			a->pen_eff_r = a->pen_r, a->pen_eff_g = a->pen_g, a->pen_eff_b = a->pen_b;
		}
		a->pen_p_smooth = e->pressure;
		double w = pen_width_dir(a, a->pen_eff_tool, a->pen_eff_size, a->pen_p_smooth, 0.0, 0.0, e->tilt_x, e->tilt_y);
		a->pen_minx = e->x - w, a->pen_miny = e->y - w;
		a->pen_maxx = e->x + w, a->pen_maxy = e->y + w;
		pen_push_pt(a, e->x, e->y, w);
		a->pen_last_x = e->x, a->pen_last_y = e->y, a->pen_last_w = w;
		a->pen_mid_x = e->x, a->pen_mid_y = e->y, a->pen_mid_w = w;
		a->pen_last_flush = 0;
		a->pen_last_erase_ms = now_ms();
		if (a->screen) a->screen->tick_ms = 16;
		pa_send_json(a, "{\"ev\":\"pen_down\"}");
		if (strcmp(a->pen_eff_tool, "erase_stroke") != 0) {
			pen_wet_seg(a, e->x, e->y, w, e->x, e->y, w);
			pa_pen_flush(a, 1);
		}
		return;
	}
	if (!a->pen_active) return;
	if (e->type == EV_PEN_MOVE) {
		double cx = e->x < a->paper_x ? a->paper_x : e->x > a->paper_x + a->paper_w ? a->paper_x + a->paper_w : e->x;
		double cy = e->y < a->paper_y ? a->paper_y : e->y > a->paper_y + a->paper_h ? a->paper_y + a->paper_h : e->y;
		a->pen_p_smooth = 0.6 * e->pressure + 0.4 * a->pen_p_smooth;
		double dx = cx - a->pen_last_x, dy = cy - a->pen_last_y;
		double w = pen_width_dir(a, a->pen_eff_tool, a->pen_eff_size, a->pen_p_smooth, dx, dy, e->tilt_x, e->tilt_y);
		if (hypot(dx, dy) < 1.1 && fabs(w - a->pen_last_w) < 0.4) return;
		if (strcmp(a->pen_eff_tool, "erase_stroke") != 0) {
			double mx = 0.5 * (a->pen_last_x + cx);
			double my = 0.5 * (a->pen_last_y + cy);
			double mw = 0.5 * (a->pen_last_w + w);
			if (!a->pen_has_mid) {
				pen_wet_seg(a, a->pen_last_x, a->pen_last_y, a->pen_last_w, mx, my, mw);
				pen_push_pt(a, mx, my, mw);
				a->pen_has_mid = 1;
			} else {
				pen_wet_quad(a, a->pen_mid_x, a->pen_mid_y, a->pen_mid_w,
					     a->pen_last_x, a->pen_last_y, a->pen_last_w, mx, my, mw);
			}
			a->pen_mid_x = mx, a->pen_mid_y = my, a->pen_mid_w = mw;
			pa_pen_flush(a, 0);
		} else {
			pen_push_pt(a, cx, cy, w);
			if (now_ms() - a->pen_last_erase_ms >= PEN_ERASE_MS) pen_send_erase_batch(a);
		}
		a->pen_last_x = cx, a->pen_last_y = cy, a->pen_last_w = w;
		return;
	}
	if (e->type == EV_PEN_UP) {
		a->pen_active = 0;
		if (a->screen) a->screen->tick_ms = 0;
		if (!strcmp(a->pen_eff_tool, "lasso")) {
			pa_pen_flush(a, 1);
			pen_send_lasso(a);
		} else if (strcmp(a->pen_eff_tool, "erase_stroke") != 0) {
			if (a->pen_has_mid && hypot(a->pen_last_x - a->pen_mid_x, a->pen_last_y - a->pen_mid_y) > 0.3) {
				pen_wet_seg(a, a->pen_mid_x, a->pen_mid_y, a->pen_mid_w,
					    a->pen_last_x, a->pen_last_y, a->pen_last_w);
				pen_push_pt(a, a->pen_last_x, a->pen_last_y, a->pen_last_w);
			}
			pa_pen_flush(a, 1);
			pen_send_stroke(a);
		} else {
			pen_send_erase_batch(a);
			pen_send_stroke(a);
		}
		a->pen_npts = 0;
		a->pen_has_mid = 0;
	}
}

void pa_event(PyApp *a, const Ev *e) {
	if (e->type == EV_PEN_DOWN || e->type == EV_PEN_MOVE || e->type == EV_PEN_UP) {
		if (a->state == PA_RUNNING && a->stylus) pa_pen_event(a, e);
		return;
	}
	if (a->state != PA_RUNNING) {
		if (e->type != EV_TAP) return;
		if (e->hot == HOT_BACK) cyberslate_close_app();
		else if (e->hot == HOT_RETRY) {   /* (the newest version again, whatever failed before) */
			char p[700];
			pa_bad_file(a, p, sizeof(p));
			unlink(p);
			pa_log(a, "Open it again tapped");
			pa_start(a, NULL);
			redraw(RD_FAST);
		}
		return;
	}
	if (a->ed_on && ed_event(e)) {
		int n;
		const char *s = ed_text(&n);
		if (a->ed_single && memchr(s, '\n', (size_t)n)) {   /* (Enter in a one-line field: the app decides) */
			char *o = NULL;
			size_t ol = 0, oc = 0;
			json_put(&o, &ol, &oc, "{\"ev\":\"enter\",\"text\":", 21), json_quote(&o, &ol, &oc, s, (size_t)n), json_put(&o, &ol, &oc, "}", 1);
			unsigned f0 = a->frames;
			if (o) pa_send_json(a, o);
			free(o);
			pa_wait(a, f0, PA_SYNC_MS);
			return;
		}
		if (e->type == EV_TAP) pa_send_json(a, "{\"ev\":\"editor_tap\"}");   /* (a tap in the text: an armed Delete disarms) */
		if (a->ed_texted >= 0 && a->ed_texted != (n > 0)) redraw(RD_FAST);   /* (an empty/text d.when op comes or goes) */
		return;
	}
	if (e->type == EV_FDOWN || e->type == EV_FMOVE || e->type == EV_FUP) {   /* (each finger: no wait, as a drag's) */
		if (a->fingers) send_ev(a, e, e->type == EV_FDOWN ? "finger_down" : e->type == EV_FMOVE ? "finger_move" : "finger_up");
		return;
	}
	if (a->sc_on) {   /* the scroll view first, as a C list's scroller_event */
		if (a->moves && (e->type == EV_DOWN || e->type == EV_UP)) send_ev(a, e, e->type == EV_DOWN ? "down" : "up");
		double was = a->sc_off;
		int scrolled_before = pa_sc.scrolled, up = e->type == EV_UP;
		if (scroller_event(&pa_sc, e, a->sc_nstops > 0)) {
			if ((up && scrolled_before) || (e->type == EV_KEY && a->sc_off != was)) sc_tell(a);
			return;
		}
	}
	const char *type = e->type == EV_TAP ? "tap" : e->type == EV_SWIPE ? "swipe" : e->type == EV_HOLD ? "hold" : e->type == EV_KEY ? "key"
			 : e->type == EV_TYPE ? "type" : !a->moves ? NULL : e->type == EV_DOWN ? "down" : e->type == EV_MOVE ? "move"
			 : e->type == EV_UP ? "up" : NULL;
	if (!type) return;
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP) { send_ev(a, e, type); return; }   /* (no wait: a drag
		goes at the finger's pace; the app draws its layer when it has caught up) */
	if (a->capturing && (e->type == EV_HOLD || e->type == EV_SWIPE || (e->type == EV_TAP && e->hot < 0))) {
		/* While actively capturing touch/voice (e.g. PTT hold), never stall the touch loop for PA_SYNC_MS on
		 * swallowed gestures: a 400 ms wait would delay an EV_DOWN after a capacitive touch dropout past debounce. */
		send_ev(a, e, type);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_BACK && !a->back_at) a->back_at = now_ms();
	unsigned f0 = a->frames;
	send_ev(a, e, type);
	pa_wait(a, f0, PA_SYNC_MS);
}

/* the trampolines: one set a Python app (PYAPP_SCREEN) */
static void pa_enter(PyApp *a) {
	a->visible = 1, a->hidden_at = 0;
	if (a->color_ref) warmth_ref(1, a->name);
	/* If pushed over another screen rather than Apps (e.g. Screensaver opening Photos), mark `over` so closing pops
	 * back to the caller instead of returning to Apps. */
	Screen *under = screen_under(a->screen);
	if (under && !prog_is_apps(under)) a->over = 1;
	const char *g = a->goto_first[0] ? a->goto_first : NULL;
	if (a->mode != PA_APP && pa_alive(a)) pa_stop(a, "opened: its background run stopped (the app syncs as it opens)");
	a->mode = PA_APP;
	if (a->state == PA_RUNNING && pa_alive(a)) {   /* (still up: closed while it worked) */
		pa_log(a, "opened again (it was still running%s%s)", g ? ", goto " : "", g ? g : "");
		unsigned f0 = a->frames;
		pa_send_show(a, g);
		pa_wait(a, f0, PA_SYNC_MS * 2);
		if (a->state != PA_RUNNING || !pa_alive(a)) pa_start(a, g);   /* (it exited on its own just as it was reopened) */
	} else pa_start(a, g);
	a->goto_first[0] = 0;
}
static void pa_leave(PyApp *a) {
	if (a->state == PA_RUNNING) {   /* (with the editor's text as it is: what was typed last, kept by the app's close) */
		char *o = NULL;
		size_t ol = 0, oc = 0;
		json_put(&o, &ol, &oc, "{\"ev\":\"close\"", 13);
		if (a->ed_on) {
			int n;
			const char *t = ed_text(&n);
			json_put(&o, &ol, &oc, ",\"text\":", 8), json_quote(&o, &ol, &oc, t, (size_t)n);
		}
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o);
		free(o);
	}
	if (a->ed_on) ed_close(), a->ed_on = 0;
	a->screen->moves = 0, a->over = 0, a->sc_on = 0;
	a->screen->fingers = a->fingers = 0;
	a->screen->stylus = a->stylus = a->paper_on = 0;
	a->screen->stylus_ui = a->stylus_ui = 0;
	pa_pen_reset(a);
	a->capturing = 0;
	pa_media_leave(a);
	if (a->color_ref) warmth_ref(0, a->name);
	free(a->backdrop), a->backdrop = NULL;
	a->visible = 0, a->hidden_at = now_ms(), a->back_at = 0;
	if (a->state != PA_RUNNING) a->state = PA_OFF;
	if (fb_rotate != 0) ui_set_rotate(0);
}
static void pa_resume(PyApp *a) {
	if (a->state != PA_RUNNING) return;
	unsigned f0 = a->frames;
	if (a->tpicking) {   /* (the time's card closed: sent if Done was tapped) */
		char b[96];
		a->tpicking = 0;
		if (a->tpick >= 0) {
			snprintf(b, sizeof(b), "{\"ev\":\"time\",\"id\":\"%.20s\",\"min\":%d}", a->tpick_id, a->tpick);
			pa_send_json(a, b);
		}
	}
	if (a->picking) {   /* (the month closed: the date, as it is now) */
		char b[64];
		a->picking = 0;
		snprintf(b, sizeof(b), "{\"ev\":\"date\",\"ymd\":\"%.10s\"}", a->pick);
		pa_send_json(a, b);
	}
	pa_send_json(a, slate_standby() ? "{\"ev\":\"show\",\"sb\":1}" : "{\"ev\":\"show\",\"sb\":0}");
	pa_wait(a, f0, PA_SYNC_MS);
}
static void pa_tick_screen(PyApp *a) {
	if (a->pen_active) pa_pen_flush(a, 0);
	if (a->ed_on) ed_tick();
	if (a->sc_on && pa_sc_app == a) scroller_tick(&pa_sc);
}
static void pa_flush(PyApp *a) {
	if (a->pen_active) pa_pen_flush(a, 0);
	if (a->ed_on) ed_flush();
	if (a->sc_on && pa_sc_app == a) scroller_tick(&pa_sc);
}
/* ---- Screen callbacks shared by every PyApp instance (dispatched via ui_active_screen()->ctx) ---- */
static PyApp *pa_cur_screen(void) {
	Screen *s = ui_active_screen();
	return s ? (PyApp *)s->ctx : NULL;
}
static void pa_s_enter(void) { PyApp *a = pa_cur_screen(); if (a) pa_enter(a); }
static void pa_s_draw(void) { PyApp *a = pa_cur_screen(); if (a) pa_draw(a); }
static void pa_s_event(const Ev *e) { PyApp *a = pa_cur_screen(); if (a) pa_event(a, e); }
static void pa_s_leave(void) { PyApp *a = pa_cur_screen(); if (a) pa_leave(a); }
static void pa_s_resume(void) { PyApp *a = pa_cur_screen(); if (a) pa_resume(a); }
static void pa_s_tick(void) { PyApp *a = pa_cur_screen(); if (a) pa_tick_screen(a); }
static void pa_s_flush(void) { PyApp *a = pa_cur_screen(); if (a) pa_flush(a); }
static int pa_s_stylus_on_paper(double x, double y) {
	PyApp *a = pa_by_screen(top());
	return a && a->paper_on && x >= a->paper_x && x <= a->paper_x + a->paper_w &&
	       y >= a->paper_y && y <= a->paper_y + a->paper_h && !pa_in_ui_rects(a, x, y);
}


void pa_screen_init(PyApp *a) {
	a->screen_obj = (Screen){.name = a->id, .enter = pa_s_enter, .draw = pa_s_draw, .event = pa_s_event,
				 .leave = pa_s_leave, .resume = pa_s_resume, .tick = pa_s_tick, .flush = pa_s_flush,
				 .stylus_on_paper = pa_s_stylus_on_paper, .ctx = a};
	a->screen = &a->screen_obj;
}
