/*
 * pyapp_rpc.c — Python app JSON protocol line parser, synchronous query answers, and command dispatch.
 */
#include "btstate.h"
#include "os.h"
#include "pyapp_internal.h"
#include "screensaver.h"
#include "tickets.h"

static int pa_tickets_allowed(const PyApp *a) {
	char g[800], v[16] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), a->id);
	return cfg_get(g, "tickets", v, sizeof(v)) && !strcmp(v, "1");
}
/* the answers: {"r":ID,"v":[…]} */
static void answer(PyApp *a, const char *l, const jtok *t) {
	int q = json_get(l, t, 0, "q"), fn = json_get(l, t, 0, "fn"), args = json_get(l, t, 0, "a");
	if (q < 0 || fn < 0 || args < 0 || t[args].type != J_ARR) return;
	char f[24];
	json_str(l, t, fn, f, sizeof(f));
	char *o = NULL, num[64];
	size_t ol = 0, oc = 0;
	snprintf(num, sizeof(num), "{\"r\":%lld,\"v\":[", json_int(l, t, q));
	json_put(&o, &ol, &oc, num, strlen(num));
	for (int i = 0; i < t[args].size; i++) {
		int it = json_at(t, args, i);
		if (i) json_put(&o, &ol, &oc, ",", 1);
		if (it < 0 || t[it].type != J_ARR) { json_put(&o, &ol, &oc, "null", 4); continue; }
		int x0 = json_at(t, it, 0), x1 = json_at(t, it, 1), x2 = json_at(t, it, 2), x3 = json_at(t, it, 3), x4 = json_at(t, it, 4),
		    x5 = json_at(t, it, 5);
#define NUM(k) ((k) >= 0 ? strtod(l + t[k].start, NULL) : 0)
		if (!strcmp(f, "lines") && x3 >= 0) {
			char *s = json_strdup(l, t, x3);
			snprintf(num, sizeof(num), "%d", s ? text_lines((int)NUM(x0), NUM(x1), NUM(x2), s) : 0);
			free(s);
		} else if (!strcmp(f, "line_h")) snprintf(num, sizeof(num), "%.17g", line_h((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "text_w") && x2 >= 0) {
			char *s = json_strdup(l, t, x2);
			snprintf(num, sizeof(num), "%.17g", s ? text_w((int)NUM(x0), NUM(x1), s) : 0);
			free(s);
		} else if (!strcmp(f, "rich_h") && x3 >= 0) {   /* [w, pt, step, md, style]: [its height, then the tops of lines at least
								  * STEP apart: where a tall one can be cut into rows] */
			char *s = json_strdup(l, t, x3);
			double b = 0;
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x4)) : NULL;
			double *ys = r ? malloc(sizeof(double) * ((size_t)rich_pieces(r) + 1)) : NULL;   /* sized to rich_pieces + 1
												 * (at most one break per word) so long articles never truncate */
			int n = ys ? rich_breaks(r, NUM(x2), ys, rich_pieces(r) + 1) : 0;
			rich_extent(r, NULL, &b);
			free(s);
			snprintf(num, sizeof(num), "[%.2f", b), json_put(&o, &ol, &oc, num, strlen(num));
			for (int k = 0; k < n; k++) snprintf(num, sizeof(num), ",%.2f", ys[k]), json_put(&o, &ol, &oc, num, strlen(num));
			json_put(&o, &ol, &oc, "]", 1);
			free(ys);
			continue;
		} else if (!strcmp(f, "rich_text") && x3 >= 0 && t[x3].type == J_ARR) {   /* [w, pt, md, [y0, y1, …], style]: the
								  * words from each y to the next, as plain text: [s0, s1, …] */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x4)) : NULL;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k + 1 < t[x3].size; k++) {
				int a0 = json_at(t, x3, k), a1 = json_at(t, x3, k + 1);
				char *txt = r ? rich_text_between(r, NUM(a0), NUM(a1)) : NULL;
				if (k) json_put(&o, &ol, &oc, ",", 1);
				json_quote(&o, &ol, &oc, txt ? txt : "", txt ? strlen(txt) : 0);
				free(txt);
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "rich_words") && x4 >= 0) {   /* [w, pt, md, y0, y1, style]: words in [y0, y1] for
								     * read-aloud underlining: [[x, y, w, h, sep, text], …] */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x5)) : NULL;
			int cap = r ? rich_pieces(r) + 1 : 0;
			RWordBox *wb = cap ? malloc(sizeof(RWordBox) * (size_t)cap) : NULL;
			int n = wb ? rich_words_between(r, NUM(x3), NUM(x4), wb, cap) : 0;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < n; k++) {
				const char *w = rich_word_text(r, wb[k].i);
				char sep[2] = {wb[k].sep, 0};
				snprintf(num, sizeof(num), "%s[%.2f,%.2f,%.2f,%.2f,", k ? "," : "", wb[k].x, wb[k].y, wb[k].w, wb[k].h);
				json_put(&o, &ol, &oc, num, strlen(num)), json_quote(&o, &ol, &oc, sep, strlen(sep)), json_put(&o, &ol, &oc, ",", 1);
				json_quote(&o, &ol, &oc, w, strlen(w)), json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			free(wb);
			continue;
		} else if (!strcmp(f, "about") && x0 >= 0) {   /* [[name…], voice, whole]: what a model is told about things in the Reader's cache */
			pa_about_json(a, l, t, x0, x1 >= 0 && NUM(x1) != 0, x2 >= 0 && NUM(x2) != 0, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "chat_seeded") && x0 >= 0) {   /* [key]: how many chats begun with this app's KEY are kept */
			char key[160] = "", tag[220];
			json_str(l, t, x0, key, sizeof(key));
			int n = 0;
			if (!pa_sandboxed() && key[0]) {
				snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
				n = chat_list(tag, NULL, 0);
			}
			snprintf(num, sizeof(num), "%d", n);
			json_put(&o, &ol, &oc, num, strlen(num));
			continue;
		} else if (!strcmp(f, "chat_seeded_list") && x0 >= 0) {   /* [key]: [[id, when, title, 0, turns], …], newest first */
			char key[160] = "", tag[220];
			json_str(l, t, x0, key, sizeof(key));
			json_put(&o, &ol, &oc, "[", 1);
			if (!pa_sandboxed() && key[0]) {
				ChatRef refs[32];
				snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
				int n = chat_list(tag, refs, 32);
				for (int k = 0; k < n && k < 32; k++) {
					if (k) json_put(&o, &ol, &oc, ",", 1);
					json_put(&o, &ol, &oc, "[", 1);
					json_quote(&o, &ol, &oc, refs[k].id, strlen(refs[k].id));
					snprintf(num, sizeof(num), ",%ld,", refs[k].when);
					json_put(&o, &ol, &oc, num, strlen(num));
					json_quote(&o, &ol, &oc, refs[k].title, strlen(refs[k].title));
					snprintf(num, sizeof(num), ",0,%d]", refs[k].turns);
					json_put(&o, &ol, &oc, num, strlen(num));
				}
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "voice")) {   /* []: the read-aloud voice (the Agent's): [id, its name, speed step, [speeds…]] */
			const char *id = readaloud_voice(), *nm = voice_label(id);
			json_put(&o, &ol, &oc, "[", 1), json_quote(&o, &ol, &oc, id, strlen(id)), json_put(&o, &ol, &oc, ",", 1);
			json_quote(&o, &ol, &oc, nm, strlen(nm));
			snprintf(num, sizeof(num), ",%d,[", readaloud_rate()), json_put(&o, &ol, &oc, num, strlen(num));
			for (int k = 0; k < readaloud_nrates(); k++) snprintf(num, sizeof(num), "%s%g", k ? "," : "", readaloud_rate_x(k)), json_put(&o, &ol, &oc, num, strlen(num));
			json_put(&o, &ol, &oc, "]]", 2);
			continue;
		} else if (!strcmp(f, "rich_links") && x2 >= 0) {   /* [w, pt, md, style]: [[x, y, w, h, address], …], a box per line
								     * of a link's words (page 0's coordinates), in reading order */
			char *s = json_strdup(l, t, x2);
			Rich *r = s ? pa_rich(s, NUM(x0), NUM(x1), (int)NUM(x3)) : NULL;
			int cap = rich_pieces(r);
			RLinkRect *lr = cap ? malloc(sizeof(RLinkRect) * (size_t)cap) : NULL;
			int n = lr ? rich_link_rects(r, lr, cap) : 0;
			free(s);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < n; k++) {
				const char *u = rich_link_url(r, lr[k].link);
				snprintf(num, sizeof(num), "%s[%.2f,%.2f,%.2f,%.2f,", k ? "," : "", lr[k].x, lr[k].y, lr[k].w, lr[k].h);
				json_put(&o, &ol, &oc, num, strlen(num)), json_quote(&o, &ol, &oc, u, strlen(u)), json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			free(lr);
			continue;
		} else if ((!strcmp(f, "fit") && x3 >= 0) || (!strcmp(f, "date_label") && x0 >= 0)) {
			char s[2000] = "";
			if (!strcmp(f, "fit")) json_str(l, t, x3, s, sizeof(s)), fit_text(s, sizeof(s), (int)NUM(x0), NUM(x1), NUM(x2));
			else {
				char ymd[16];
				json_str(l, t, x0, ymd, sizeof(ymd));
				date_label(ymd, s, sizeof(s));
			}
			json_quote(&o, &ol, &oc, s, strlen(s));
			continue;
		} else if (!strcmp(f, "secret_env") && x1 >= 0) {   /* [file, NAME_URL]: a URL from a key file its row grants (never a key) */
			char file[64], nm[64], v[700] = "";
			json_str(l, t, x0, file, sizeof(file)), json_str(l, t, x1, nm, sizeof(nm));
			size_t nl = strlen(nm);
			if (pa_grant(a) && pa_keys_lists(a->keys, file) && (!strcmp(nm, "URL") || (nl > 4 && !strcmp(nm + nl - 4, "_URL"))))
				pa_env_value(file, nm, v, sizeof(v));
			json_quote(&o, &ol, &oc, v, strlen(v));
			continue;
		} else if (!strcmp(f, "secret_info") && x0 >= 0) {   /* [name]: {"machine","login","password": 0|1}, never the password */
			char nm[64];
			json_str(l, t, x0, nm, sizeof(nm));
			pa_secret_info(a, nm, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "ical") && x1 >= 0) {   /* [from, to, path…]: the events of those iCalendar files (in its data
								* folder, or in a folder granted via SECRETS/grants/ID reads=) that overlap
								* [from, to), repeats expanded, sorted: [[start, end, allday, the file's
								* index, title, location, notes, uid], …] (ical.c) */
			IcList evs = {0};
			char dd[700], gp[800], reads[300] = "";
			int64_t from = (int64_t)NUM(x0), to = (int64_t)NUM(x1);
			pa_data(a->id, dd, sizeof(dd));
			snprintf(gp, sizeof(gp), "%s/grants/%s", secrets_dir(), a->id);
			cfg_get(gp, "reads", reads, sizeof(reads));
			for (int k = 2; k < t[it].size; k++) {
				char ip[700];
				json_str(l, t, json_at(t, it, k), ip, sizeof(ip));
				char *b = pa_slurp_beneath(dd, ip, 16 << 20);
				if (!b && reads[0]) {
					char rc[300], rd[700], *sv = NULL;
					snprintf(rc, sizeof(rc), "%s", reads);
					for (char *r = strtok_r(rc, " ,", &sv); !b && r; r = strtok_r(NULL, " ,", &sv)) {
						if (strchr(r, '/') || r[0] == '.') continue;
						pa_data(r, rd, sizeof(rd));
						b = pa_slurp_beneath(rd, ip, 16 << 20);
					}
				}
				if (b && ical_parse(b, k - 2, from, to, &evs) < 0) pa_log(a, "ical: %s isn't an iCalendar file", ip);
				free(b);
			}
			ical_sort(&evs);
			json_put(&o, &ol, &oc, "[", 1);
			for (int k = 0; k < evs.n; k++) {
				const IcEvent *e = &evs.v[k];
				char hd[96];
				int hl = snprintf(hd, sizeof(hd), "%s[%lld,%lld,%d,%d,", k ? "," : "", (long long)e->start, (long long)e->end, e->allday, e->cal);
				json_put(&o, &ol, &oc, hd, (size_t)hl);
				const char *sv[4] = {e->title, e->loc, e->desc, e->uid};
				for (int m = 0; m < 4; m++) {
					if (m) json_put(&o, &ol, &oc, ",", 1);
					json_quote(&o, &ol, &oc, sv[m] ? sv[m] : "", sv[m] ? strlen(sv[m]) : 0);
				}
				json_put(&o, &ol, &oc, "]", 1);
			}
			json_put(&o, &ol, &oc, "]", 1);
			ical_free(&evs);
			continue;
		} else if (!strcmp(f, "chat_home")) {   /* (core apps only) Assistant front page snapshot: status, default model, online, mtime, chats[] */
			if (a->vibe) { json_put(&o, &ol, &oc, "null", 4); continue; }
			if (x0 >= 0 && json_int(l, t, x0)) os_models_refresh();
			char ast[160] = "", mdl[200] = "", p[700];
			snprintf(p, sizeof(p), "%s/assistant/status.txt", cs_home);
			if (read_file(p, ast, sizeof(ast)) > 0) ast[strcspn(ast, "\r\n")] = 0;
			if (!os_model_default(mdl, sizeof(mdl))) mdl[0] = 0;
			struct stat st;
			snprintf(p, sizeof(p), "%s/%s/chats.tsv", cs_home, CHAT_APP);
			long mt = stat(p, &st) == 0 ? (long)st.st_mtime : 0;
			static ChatRef list[200];
			int nc = chat_list(NULL, list, 200);
			json_put(&o, &ol, &oc, "{\"status\":", 10), json_quote(&o, &ol, &oc, ast, strlen(ast));
			json_put(&o, &ol, &oc, ",\"model\":", 9), json_quote(&o, &ol, &oc, mdl, strlen(mdl));
			snprintf(num, sizeof(num), ",\"online\":%d,\"mtime\":%ld,\"chats\":[", os_net_online() ? 1 : 0, mt);
			json_put(&o, &ol, &oc, num, strlen(num));
			for (int k = 0; k < nc; k++) {
				if (k) json_put(&o, &ol, &oc, ",", 1);
				json_put(&o, &ol, &oc, "{\"id\":", 6), json_quote(&o, &ol, &oc, list[k].id, strlen(list[k].id));
				json_put(&o, &ol, &oc, ",\"title\":", 9), json_quote(&o, &ol, &oc, list[k].title, strlen(list[k].title));
				json_put(&o, &ol, &oc, ",\"about\":", 9), json_quote(&o, &ol, &oc, list[k].about, strlen(list[k].about));
				snprintf(num, sizeof(num), ",\"when\":%ld,\"turns\":%d,\"pending\":%d,\"live\":%d}",
					 list[k].when, list[k].turns, list[k].pending, list[k].live);
				json_put(&o, &ol, &oc, num, strlen(num));
			}
			json_put(&o, &ol, &oc, "]}", 2);
			continue;
		} else if (!strcmp(f, "wifi_scan")) {   /* (core apps only) [freqs_csv]: trigger netd scan (0 ok, 1 busy, -1 unavailable) */
			if (a->vibe || pa_sandboxed()) { snprintf(num, sizeof(num), "-1"); }
			else {
				char fr[128] = "";
				if (x0 >= 0 && t[x0].type == J_STR) json_str(l, t, x0, fr, sizeof(fr));
				snprintf(num, sizeof(num), "%d", os_net_scan(fr[0] ? fr : NULL));
			}
		} else if (!strcmp(f, "wifi_heard")) {   /* (core apps only) [bssids_csv]: {"ssid":..., "bss":[{bssid,ssid,freq,level,age,tsf},...]} */
			if (a->vibe || pa_sandboxed()) { json_put(&o, &ol, &oc, "{\"ssid\":\"\",\"bss\":[]}", 21); continue; }
			char cssid[64] = "", bcsv[640] = "";
			os_net_ssid(cssid, sizeof(cssid));
			if (x0 >= 0 && t[x0].type == J_STR) json_str(l, t, x0, bcsv, sizeof(bcsv));
			OsNetBss *hb = calloc(200, sizeof(OsNetBss));
			int ask = 0, got = 0;
			if (hb) {
				if (bcsv[0]) {
					char *sv = NULL;
					for (char *m = strtok_r(bcsv, ", ", &sv); m && ask < 200; m = strtok_r(NULL, ", ", &sv))
						snprintf(hb[ask++].bssid, sizeof(hb[0].bssid), "%s", m);
				}
				got = os_net_heard(hb, ask, 200);
				if (got < 0) got = 0;
			}
			json_put(&o, &ol, &oc, "{\"ssid\":", 8), json_quote(&o, &ol, &oc, cssid, strlen(cssid));
			json_put(&o, &ol, &oc, ",\"bss\":[", 8);
			int emitted = 0;
			for (int k = 0; hb && k < got; k++) {
				if (!hb[k].bssid[0]) continue;
				if (emitted++) json_put(&o, &ol, &oc, ",", 1);
				json_put(&o, &ol, &oc, "{\"bssid\":", 9), json_quote(&o, &ol, &oc, hb[k].bssid, strlen(hb[k].bssid));
				json_put(&o, &ol, &oc, ",\"ssid\":", 8), json_quote(&o, &ol, &oc, hb[k].ssid, strlen(hb[k].ssid));
				snprintf(num, sizeof(num), ",\"freq\":%d,\"level\":%d,\"age\":%d,\"tsf\":", hb[k].freq, hb[k].level, hb[k].age);
				json_put(&o, &ol, &oc, num, strlen(num));
				json_quote(&o, &ol, &oc, hb[k].tsf, strlen(hb[k].tsf));
				json_put(&o, &ol, &oc, "}", 1);
			}
			json_put(&o, &ol, &oc, "]}", 2);
			free(hb);
			continue;
		} else if (!strcmp(f, "books_scan")) {
			pa_q_books_scan(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_open")) {
			char dir[1200] = "";
			int e0 = json_at(t, it, 0);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, dir, sizeof(dir));
			pa_q_book_open(a, dir, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_fonts")) {
			pa_q_book_fonts(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_layout")) {
			pa_q_book_layout(a, l, t, it, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_words")) {
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1);
			pa_q_book_words(a, e0 >= 0 ? (int)json_int(l, t, e0) : 0, e1 >= 0 ? (int)json_int(l, t, e1) : 500, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_find")) {
			char dir[1200] = "", q[200] = "", ch[200] = "";
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1), e2 = json_at(t, it, 2);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, dir, sizeof(dir));
			if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, q, sizeof(q));
			if (e2 >= 0 && t[e2].type == J_STR) json_str(l, t, e2, ch, sizeof(ch));
			pa_q_book_find(a, dir, q, ch, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "book_voices")) {
			char n1[64] = "", c1[64] = "";
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, n1, sizeof(n1));
			if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, c1, sizeof(c1));
			pa_q_book_voices(a, n1, c1, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "vol_now")) {
			int e0 = json_at(t, it, 0);
			int v = os_vol_now(e0 >= 0 ? (int)json_int(l, t, e0) : 100);
			snprintf(num, sizeof(num), "%d", v), json_put(&o, &ol, &oc, num, strlen(num));
			continue;
		} else if (!strcmp(f, "book_store_get")) {
			char nm[140] = "";
			int e0 = json_at(t, it, 0);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, nm, sizeof(nm));
			pa_q_book_store_get(a, nm, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "abooks_load")) {
			pa_q_abooks_load(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "music_scan")) {
			pa_q_music_scan(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "pods_load")) {
			pa_q_pods_load(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "pod_notes")) {
			char sid[24] = "", eid[24] = "";
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, sid, sizeof(sid));
			if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, eid, sizeof(eid));
			pa_q_pod_notes(a, sid, eid, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "audio_store_list")) {
			char dir[32] = "", suf[32] = "";
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, dir, sizeof(dir));
			if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, suf, sizeof(suf));
			pa_q_audio_store_list(a, dir, suf, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "audio_store_get")) {
			char dir[32] = "", nm[140] = "";
			int e0 = json_at(t, it, 0), e1 = json_at(t, it, 1);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, dir, sizeof(dir));
			if (e1 >= 0 && t[e1].type == J_STR) json_str(l, t, e1, nm, sizeof(nm));
			pa_q_audio_store_get(a, dir, nm, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "ownnet_get")) {
			pa_q_ownnet_get(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "transcript_info")) {
			char key[128] = "";
			int e0 = json_at(t, it, 0);
			if (e0 >= 0 && t[e0].type == J_STR) json_str(l, t, e0, key, sizeof(key));
			pa_q_transcript_info(a, key, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "paper_info")) {   /* (core apps only) [id1, id2, ...]: {id: {opened, html, chats:[...]}} */
			if (a->vibe || pa_sandboxed()) { json_put(&o, &ol, &oc, "{}", 2); continue; }
			json_put(&o, &ol, &oc, "{", 1);
			int emitted = 0;
			for (int k = 0; k < t[it].size && k < 60; k++) {
				int ek = json_at(t, it, k);
				char aid[48] = "";
				if (ek < 0 || t[ek].type != J_STR) continue;
				json_str(l, t, ek, aid, sizeof(aid));
				if (!aid[0] || strchr(aid, '/') || strstr(aid, "..")) continue;
				char d[800], mp[860], mb[1024] = "", ckey[200];
				snprintf(d, sizeof(d), "%s/cache/books/arxiv-%s", cs_home, aid);
				snprintf(mp, sizeof(mp), "%s/meta", d);
				int opened = 0, html = -1;
				if (read_file(mp, mb, sizeof(mb)) > 0) {
					opened = 1;
					const char *hp = strstr(mb, "html=");
					if (hp) html = atoi(hp + 5) ? 1 : 0;
				}
				snprintf(ckey, sizeof(ckey), "about:arxiv-%s", aid);
				ChatRef chs[32];
				int nc = chat_list(ckey, chs, 32);
				if (emitted++) json_put(&o, &ol, &oc, ",", 1);
				json_quote(&o, &ol, &oc, aid, strlen(aid));
				snprintf(num, sizeof(num), ":{\"opened\":%d,\"html\":%d,\"chats\":[", opened, html);
				json_put(&o, &ol, &oc, num, strlen(num));
				for (int m = 0; m < nc; m++) {
					if (m) json_put(&o, &ol, &oc, ",", 1);
					json_put(&o, &ol, &oc, "{\"id\":", 6), json_quote(&o, &ol, &oc, chs[m].id, strlen(chs[m].id));
					json_put(&o, &ol, &oc, ",\"title\":", 9), json_quote(&o, &ol, &oc, chs[m].title, strlen(chs[m].title));
					snprintf(num, sizeof(num), ",\"when\":%ld}", chs[m].when);
					json_put(&o, &ol, &oc, num, strlen(num));
				}
				json_put(&o, &ol, &oc, "]}", 2);
			}
			json_put(&o, &ol, &oc, "}", 1);
			continue;
		} else if (!strcmp(f, "messages_conf")) {   /* (core apps only) read config/messages.conf: {"proto":..., "bitchat":0|1} */
			if (a->vibe) { json_put(&o, &ol, &oc, "{\"proto\":\"\",\"bitchat\":0}", 24); continue; }
			char cp[600], pr[32] = "", bc[16] = "";
			cfg_path(cp, sizeof(cp), "messages.conf");
			cfg_get(cp, "proto", pr, sizeof(pr));
			cfg_get(cp, "bitchat", bc, sizeof(bc));
			int bon = !strcmp(bc, "1");
			if (!strcmp(pr, "bitchat") && !bon) pr[0] = 0;
			json_put(&o, &ol, &oc, "{\"proto\":", 9), json_quote(&o, &ol, &oc, pr, strlen(pr));
			snprintf(num, sizeof(num), ",\"bitchat\":%d}", bon);
			json_put(&o, &ol, &oc, num, strlen(num));
			continue;
		} else if (!strcmp(f, "wnkit_read") && x0 >= 0) {   /* (core apps only) read $WNKIT_RUN/NAME */
			if (a->vibe || pa_sandboxed()) { json_put(&o, &ol, &oc, "null", 4); continue; }
			char nm[96] = "", fp[700];
			json_str(l, t, x0, nm, sizeof(nm));
			int bad = !nm[0] || nm[0] == '.' || strchr(nm, '/') != NULL || strstr(nm, "..") != NULL;
			if (bad) { json_put(&o, &ol, &oc, "null", 4); continue; }
			snprintf(fp, sizeof(fp), "%s/%s", env_or("WNKIT_RUN", "/var/run/wnkit"), nm);
			size_t rlen = 0;
			char *buf = slurp_file(fp, 512 << 10, &rlen);
			if (!buf) { json_put(&o, &ol, &oc, "null", 4); continue; }
			json_quote(&o, &ol, &oc, buf, rlen);
			free(buf);
			continue;
		} else if (!strcmp(f, "about_catalog")) {   /* (books=1 grant) Books/Papers/Articles/Listening picker catalog */
			pa_about_catalog(a, &o, &ol, &oc);
			continue;
		} else if (!strcmp(f, "battery")) {   /* [percent, charging (1 charging, 2 full)], or null: no gauge */
			int cap = 0, chg = 0;
			if (battery_now(&cap, &chg)) snprintf(num, sizeof(num), "[%d,%d]", cap, chg);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "accel")) {   /* [gx, gy, gz] in g, or null when no accelerometer */
			double gx = 0, gy = 0, gz = 0;
			if (os_accel_read(&gx, &gy, &gz) == 0) snprintf(num, sizeof(num), "[%.5f,%.5f,%.5f]", gx, gy, gz);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "accel_raw")) {   /* [rx, ry, rz] in native rotate=0 frame */
			double rx = 0, ry = 0, rz = 0;
			if (os_accel_raw(&rx, &ry, &rz) == 0) snprintf(num, sizeof(num), "[%.5f,%.5f,%.5f]", rx, ry, rz);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "orient")) {   /* [rot, DW, DH, W, H, KB_TOP, KB_Y] */
			snprintf(num, sizeof(num), "[%d,%.2f,%.2f,%d,%d,%.2f,%.2f]",
				 os_display_orient(), (double)DW, (double)DH, W, H, (double)KB_TOP, (double)KB_Y);
		} else if (!strcmp(f, "set_orient")) {   /* [rot] -> [rot, DW, DH, W, H, KB_TOP, KB_Y] */
			int e0 = json_at(t, it, 0);
			if (!a->vibe && !pa_sandboxed() && e0 >= 0) {
				int want = ((int)json_int(l, t, e0)) & 3;
				ui_set_rotate_quiet(want);
			}
			snprintf(num, sizeof(num), "[%d,%.2f,%.2f,%d,%d,%.2f,%.2f]",
				 os_display_orient(), (double)DW, (double)DH, W, H, (double)KB_TOP, (double)KB_Y);
		} else if (!strcmp(f, "mic")) {   /* the headset's microphone: 0 none to be had (no recorder here, our Bluetooth stack
						    * off), 1 no headset connected for calls yet, 2 ready */
			snprintf(num, sizeof(num), "%d", !voice_mic_cmd && !getenv("CYBERSLATE_HEADSET") ? 0 : !headset_stack() ? 0 : headset_calls() ? 2 : 1);
		} else if (!strcmp(f, "headsets")) {   /* connected Bluetooth headsets: [{"slot","addr","name","connected","a2dp","hfp","vol","batt","charging","mic"}, …] */
			json_put(&o, &ol, &oc, "[", 1);
			int emitted = 0;
			BtdSlot sl[2];
			int route = 3, sco = 0;
			if (btd_active() && btd_read_slots(sl, &route, &sco) == 0) {
				for (int si = 0; si < 2; si++) {
					if (!sl[si].connected) continue;
					if (emitted++) json_put(&o, &ol, &oc, ",", 1);
					int vpct = sl[si].vol >= 0 ? (sl[si].vol * 100 + 63) / 127 : -1;
					char hd[160];
					int hl = snprintf(hd, sizeof(hd), "{\"slot\":%d,\"addr\":", si + 1);
					json_put(&o, &ol, &oc, hd, (size_t)hl);
					json_quote(&o, &ol, &oc, sl[si].addr, strlen(sl[si].addr));
					json_put(&o, &ol, &oc, ",\"name\":", 8);
					json_quote(&o, &ol, &oc, sl[si].name[0] ? sl[si].name : "Headset", strlen(sl[si].name[0] ? sl[si].name : "Headset"));
					hl = snprintf(hd, sizeof(hd), ",\"connected\":true,\"a2dp\":%s,\"hfp\":%s,\"vol\":%d,\"batt\":%d,\"charging\":%s,\"mic\":%s}",
						      sl[si].a2dp ? "true" : "false", sl[si].hfp ? "true" : "false", vpct, sl[si].batt,
						      sl[si].chg ? "true" : "false", sco == si + 1 ? "true" : "false");
					json_put(&o, &ol, &oc, hd, (size_t)hl);
				}
			} else if (bt_state() == 2 || headset_calls()) {
				const char *nm = bt_name();
				char hd[160];
				json_put(&o, &ol, &oc, "{\"slot\":1,\"addr\":\"\",\"name\":", 29);
				json_quote(&o, &ol, &oc, nm && nm[0] ? nm : "Headset", strlen(nm && nm[0] ? nm : "Headset"));
				int hl = snprintf(hd, sizeof(hd), ",\"connected\":true,\"a2dp\":%s,\"hfp\":%s,\"vol\":%d,\"batt\":%d,\"charging\":%s,\"mic\":false}",
						  bt_state() == 2 ? "true" : "false", headset_calls() ? "true" : "false",
						  headset_volume(), headset_battery(), headset_battery_charging() ? "true" : "false");
				json_put(&o, &ol, &oc, hd, (size_t)hl);
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "ascent")) snprintf(num, sizeof(num), "%.17g", ascent((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "cap_h")) snprintf(num, sizeof(num), "%.17g", cap_h((int)NUM(x0), NUM(x1)));
		else if (!strcmp(f, "image_size") && x0 >= 0) {
			char ip[700];
			int w = 0, h = 0;
			struct stat st;
			json_str(l, t, x0, ip, sizeof(ip));
			int fd = pa_open_app_file(a, ip, &st);
			int ok_sz = fd >= 0 && !image_size_fd(fd, &w, &h) && w > 0 && h > 0;
			if (fd >= 0) close(fd);
			if (ok_sz) snprintf(num, sizeof(num), "[%d,%d]", w, h);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "search_key")) {   /* 1: the system has a web search key (search.env); never the key */
			char key[700];
			snprintf(num, sizeof(num), "%d", pa_env_value("search.env", "TAVILY_API_KEY", key, sizeof(key)));
			memset(key, 0, sizeof(key));
		} else if (!strcmp(f, "image_fit") && x2 >= 0) {   /* [path, w, h]: the picture as it's drawn in that box: [w, h] units */
			char ip[700];
			json_str(l, t, x0, ip, sizeof(ip));
			Gray *g = pa_pic_get(a, ip, px(NUM(x1)), px(NUM(x2)));
			if (g && g->px) snprintf(num, sizeof(num), "[%.17g,%.17g]", g->w / U, g->h / U);
			else snprintf(num, sizeof(num), "null");
		} else if (!strcmp(f, "wifi")) {   /* [state (0 off, 1 on, 2 connected, 3 no internet), online, held by ("": none)] */
			const char *held = wifi_mode_held();
			snprintf(num, sizeof(num), "[%d,%d,", wifi_state(), wifi_online());
			json_put(&o, &ol, &oc, num, strlen(num));
			json_quote(&o, &ol, &oc, held ? held : "", held ? strlen(held) : 0);
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "piggyback")) {   /* 1: a phone's page is linked (Piggyback): a transcript can go through it */
			snprintf(num, sizeof(num), "%d", piggyback_linked());
		} else if (!strcmp(f, "app_free") && x0 >= 0) {   /* [id]: 1 if a new vibe-coded app may take this id: a word no app
			has (C or Python), not a system folder name, no existing folder, and no uid collision */
			char id[64], dp[700];
			json_str(l, t, x0, id, sizeof(id));
			pa_data(id, dp, sizeof(dp));
			snprintf(num, sizeof(num), "%d", pa_id_ok(id) && !pa_reserved(id) && !pa_by_id(id) && !rapp(id) && !exists(dp) && !pa_uid_taken(id));
		} else if (!strcmp(f, "wifi_off_say") || !strcmp(f, "screensaver_mode")) {
			char s[700] = "";
			if (!strcmp(f, "wifi_off_say")) {
				if (x0 >= 0) json_str(l, t, x0, s, sizeof(s));
				snprintf(s, sizeof(s), "%s", wifi_off_say(s));
			} else snprintf(s, sizeof(s), "%s", screensaver_mode());
			json_quote(&o, &ol, &oc, s, strlen(s));
			continue;
		} else if (!strcmp(f, "add_audiobook") && x1 >= 0) {   /* [file, name]: FILE (in its data folder's top) moved into the
			* audiobooks as a book of its own: AUDIOBOOKS/<the app's name>/NAME/NAME.ext; the new path, "" if not */
			char fn[200], nm[120], dst[1400] = "";
			json_str(l, t, x0, fn, sizeof(fn)), json_str(l, t, x1, nm, sizeof(nm));
			pa_add_audiobook(a, fn, nm, dst, sizeof(dst));
			json_quote(&o, &ol, &oc, dst, strlen(dst));
			continue;
		} else if (!strcmp(f, "device_books")) {   /* []: [[rel_path, size], …] of .epub/.txt/.md in books/documents (core only) */
			json_put(&o, &ol, &oc, "[", 1);
			if (!a->vibe && !pa_sandboxed()) {
				char roots[4][700];
				int nr = pa_book_scan_roots(roots, 4);
				DevBook *list = calloc(200, sizeof(DevBook));
				int nb = 0;
				if (list) {
					for (int r = 0; r < nr; r++) pa_scan_books_dir(roots[r], r, "", list, &nb, 200, 0);
					if (nb > 1) qsort(list, (size_t)nb, sizeof(DevBook), pa_dev_book_cmp);
					for (int k = 0; k < nb; k++) {
						if (k) json_put(&o, &ol, &oc, ",", 1);
						json_put(&o, &ol, &oc, "[", 1);
						json_quote(&o, &ol, &oc, list[k].rel, strlen(list[k].rel));
						snprintf(num, sizeof(num), ",%lld]", list[k].size);
						json_put(&o, &ol, &oc, num, strlen(num));
					}
					free(list);
				}
			}
			json_put(&o, &ol, &oc, "]", 1);
			continue;
		} else if (!strcmp(f, "import_book") && x0 >= 0) {   /* [rel_path]: copies one chosen book into app.data/imports/ */
			char rel[400], dst[300] = "";
			json_str(l, t, x0, rel, sizeof(rel));
			pa_import_device_book(a, rel, dst, sizeof(dst));
			json_quote(&o, &ol, &oc, dst, strlen(dst));
			continue;
		} else if (!strcmp(f, "tickets_read")) {   /* [status, limit]: read-only list of system tickets (requires grant tickets=1) */
			if (!pa_tickets_allowed(a)) {
				pa_log(a, "tickets_read refused (no tickets grant)");
				json_put(&o, &ol, &oc, "{\"error\":\"not permitted\"}", 25);
				continue;
			}
			char st[16] = "all";
			if (x0 >= 0) json_str(l, t, x0, st, sizeof(st));
			int lim = x1 >= 0 ? (int)NUM(x1) : 0;
			tickets_json(&o, &ol, &oc, st, lim);
			continue;
		} else if (!strcmp(f, "ticket_create") && x0 >= 0) {   /* [text]: create a new open ticket (never edits/deletes; grant tickets=1) */
			if (!pa_tickets_allowed(a)) {
				pa_log(a, "ticket_create refused (no tickets grant)");
				json_put(&o, &ol, &oc, "{\"error\":\"not permitted\"}", 25);
				continue;
			}
			char *txt = json_strdup(l, t, x0);
			char id[32] = "";
			int n = txt ? tickets_create_text(a->id, txt, id, sizeof(id)) : -1;
			free(txt);
			if (n > 0) {
				char hd[80];
				int hl = snprintf(hd, sizeof(hd), "{\"number\":%d,\"id\":", n);
				json_put(&o, &ol, &oc, hd, (size_t)hl);
				json_quote(&o, &ol, &oc, id, strlen(id));
				json_put(&o, &ol, &oc, "}", 1);
			} else {
				json_put(&o, &ol, &oc, "{\"error\":\"could not create ticket\"}", 35);
			}
			continue;
		} else snprintf(num, sizeof(num), "null");
#undef NUM
		json_put(&o, &ol, &oc, num, strlen(num));
	}
	json_put(&o, &ol, &oc, "]}", 2);
	if (o) pa_send_json(a, o);
	free(o);
}



/* a picture of the app's as the sleep screen's (Screensaver's Photo mode: config/sleep-photo.jpg, which no app can
 * write): read beneath its data folder, a regular file of 32 MB at most, copied whole (a temp file renamed) */
static int sleep_picture(PyApp *a, const char *src) {
	char d[700], dst[700], tmp[720];
	static char b[65536];
	struct stat st;
	pa_data(a->id, d, sizeof(d));
	int in = open_beneath(d, src, O_RDONLY | O_NONBLOCK, 0);
	if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode) || st.st_size > (32 << 20)) {
		if (in >= 0) close(in);
		pa_log(a, "the sleep screen's picture not taken: %s isn't a file in its data folder", src);
		return 0;
	}
	screensaver_photo_path(dst, sizeof(dst));
	snprintf(tmp, sizeof(tmp), "%s.new", dst);
	int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644), ok = out >= 0;
	ssize_t r;
	while (ok && (r = read(in, b, sizeof(b))) > 0) ok = write(out, b, (size_t)r) == r;
	close(in);
	if (out >= 0 && close(out)) ok = 0;
	if (ok && rename(tmp, dst)) ok = 0;
	if (!ok) unlink(tmp), pa_log(a, "the sleep screen's picture couldn't be written (%s)", dst);
	return ok;
}


void pa_on_line(PyApp *a, char *l) {
	if (!a) { logm("pyapp: a line with no app to read it (dropped): %.80s", l); return; }
	if (l[0] == '[') {   /* an op of the frame being sent */
		if (!a->building || a->nbuild >= 32768) return;
		if (a->nbuild == a->capbuild) {
			int c = a->capbuild ? a->capbuild * 2 : 64;
			char **n = realloc(a->build, (size_t)c * sizeof(char *));
			if (!n) return;
			a->build = n, a->capbuild = c;
		}
		if ((a->build[a->nbuild] = strdup(l))) a->nbuild++;
		return;
	}
	static jtok t[512];
	int nt = json_parse(l, strlen(l), t, 512);
	if (nt < 1 || t[0].type != J_OBJ) { pa_log(a, "a line it sent isn't JSON: %.120s", l); return; }
	if (json_get(l, t, 0, "q") >= 0) { answer(a, l, t); return; }
	int f = json_get(l, t, 0, "f"), c = json_get(l, t, 0, "c");
	if (f >= 0) {
		if (json_eq(l, t, f, "begin")) {
			pa_lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0;
			a->building = 1;
		} else if (json_eq(l, t, f, "end") && a->building == 1) {
			pa_lines_free(a->frame, a->nframe);
			a->frame = a->build, a->nframe = a->nbuild;
			a->build = NULL, a->nbuild = a->capbuild = a->building = 0;
			int d = json_get(l, t, 0, "depth"), rd = json_get(l, t, 0, "redraw"), sn = json_get(l, t, 0, "screen");
			int ss = json_get(l, t, 0, "seen_screen");
			a->depth = d >= 0 ? (int)json_int(l, t, d) : 1;
			if (sn >= 0 && t[sn].type == J_STR) json_str(l, t, sn, a->screen_name, sizeof(a->screen_name));
			else a->screen_name[0] = 0;
			if (ss >= 0 && t[ss].type == J_STR) {
				json_str(l, t, ss, a->seen_screen, sizeof(a->seen_screen));
				a->screen->name = a->seen_screen[0] ? a->seen_screen : a->id;
			} else {
				a->seen_screen[0] = 0;
				a->screen->name = a->id;
			}
			int vo = json_get(l, t, 0, "voice");
			a->screen_voice = vo >= 0 && json_int(l, t, vo) != 0;
			a->back_at = 0;
			if (!a->frames++) {
				a->first_at = now_ms();
				pa_log(a, "first frame %.0f ms after the start", a->first_at - a->started);
			}
			a->sc_on = 0;
			for (int i = 0; i < a->nframe; i++)
				if (!strncmp(a->frame[i], "[\"scroll\",", 10)) { pa_sc_take(a, a->frame[i]); break; }
			if (!a->sc_on && pa_sc_app == a) pa_sc_app = NULL;
			int mv = json_get(l, t, 0, "moves"), sy = json_get(l, t, 0, "sync"), fg = json_get(l, t, 0, "fingers");
			int st = json_get(l, t, 0, "stylus"), su = json_get(l, t, 0, "stylus_ui");
			a->moves = mv >= 0 && json_int(l, t, mv);
			a->fingers = a->screen->fingers = fg >= 0 && json_int(l, t, fg);
			a->stylus = a->screen->stylus = st >= 0 && json_int(l, t, st);
			a->stylus_ui = a->screen->stylus_ui = su >= 0 && json_int(l, t, su);
			if (!a->stylus) a->paper_on = 0, pa_pen_reset(a);
			a->sync_slot = sy >= 0 && json_int(l, t, sy);
			if (a->visible && top_base() == a->screen) pa_frame_editor(a);
			a->screen->moves = a->moves || a->ed_on;
			if (a->visible && top() == a->screen) set_moves(a->screen->moves);
			int how = rd >= 0 ? (int)json_int(l, t, rd) : RD_FAST;
			if (a->visible && top_base() == a->screen) {
				if (how < 0) ui_draw_now();   /* (quiet: into the framebuffer only; the app's update refreshes it) */
				else redraw(how == RD_FULL || how == RD_FLASH ? how : RD_FAST);
			}
		}
		return;
	}
	int ly = json_get(l, t, 0, "l");
	if (ly >= 0) {   /* the frame's layer anew ({"l":"begin"}, its ops, {"l":"end","cs":…}): drawn over the saved scene */
		if (json_eq(l, t, ly, "begin")) {
			pa_lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0;
			a->building = 2;
		} else if (json_eq(l, t, ly, "end") && a->building == 2) {
			int cs = json_get(l, t, 0, "cs"), nw = json_get(l, t, 0, "nowait");
			pa_layer_update(a, cs >= 0 ? (long)json_int(l, t, cs) : 0, nw >= 0 && json_int(l, t, nw));
		}
		return;
	}
	int sf = json_get(l, t, 0, "sf");
	if (sf >= 0) {   /* standby face ({"sf":"begin"}, ops, {"sf":"end","look":…,"back":…,"fwd":…} | {"sf":"clear"}) */
		if (json_eq(l, t, sf, "begin")) {
			pa_lines_free(a->build, a->nbuild), a->build = NULL, a->nbuild = a->capbuild = 0;
			a->building = 3;
		} else if (json_eq(l, t, sf, "end") && a->building == 3) {
			pa_lines_free(a->sb_frame, a->nsb_frame);
			a->sb_frame = a->build, a->nsb_frame = a->nbuild;
			a->build = NULL, a->nbuild = a->capbuild = a->building = 0;
			int lk = json_get(l, t, 0, "look"), bk = json_get(l, t, 0, "back"), fw = json_get(l, t, 0, "fwd");
			a->sb_on = a->nsb_frame > 0;
			a->sb_look = lk >= 0 ? (long)json_int(l, t, lk) : a->sb_look + 1;
			a->sb_back_s = bk >= 0 ? (int)json_int(l, t, bk) : 0;
			a->sb_fwd_s = fw >= 0 ? (int)json_int(l, t, fw) : 0;
			standby_face_dirty();
		} else if (json_eq(l, t, sf, "clear")) {
			pa_lines_free(a->sb_frame, a->nsb_frame);
			a->sb_frame = NULL, a->nsb_frame = 0, a->sb_on = 0, a->sb_back_s = a->sb_fwd_s = 0;
			standby_face_dirty();
		}
		return;
	}
	if (c < 0) return;
	if (pa_checking && json_eq(l, t, c, "close")) { pa_check_closed = 1; return; }   /* (a check's tap closed it: said, not done) */
	if (pa_checking && !json_eq(l, t, c, "exit") && !json_eq(l, t, c, "caps") && !json_eq(l, t, c, "settings") && !json_eq(l, t, c, "log") &&
	    !json_eq(l, t, c, "crash") && !json_eq(l, t, c, "localsend"))   /* (localsend: its stock answer, pa_localsend) */
		return;   /* (a check: it draws and says what it offers; nothing else of it is done) */
	if (json_eq(l, t, c, "close")) {
		if (a->visible && a->over && top() == a->screen) a->over = 0, pop();   /* (a quick note: back to what was there) */
		else if (a->visible && stack_has(a->screen)) cyberslate_close_app();
	} else if (json_eq(l, t, c, "exit")) {
		int ok = json_get(l, t, 0, "ok");
		a->exiting = 1, a->sync_ok = ok < 0 || json_int(l, t, ok);
	} else if (json_eq(l, t, c, "caps")) {   /* {"c":"caps","sleep":0|1,"sync":0|1,"bg":0|1}: what it offers (a sleep face
						      * and its sync, for Screensaver; a background sync of its own) */
		int f = json_get(l, t, 0, "sleep"), y = json_get(l, t, 0, "sync"), g = json_get(l, t, 0, "bg");
		pa_caps_save(a, f >= 0 && json_int(l, t, f), y >= 0 && json_int(l, t, y), g >= 0 && json_int(l, t, g));
	}
	else if (json_eq(l, t, c, "app_check")) pa_start_check(a, l, t);
	else if (json_eq(l, t, c, "open_providers")) {   /* core apps: open Settings > Providers to enter/LocalSend API keys */
		if (!a->vibe && a->visible && top_base() == a->screen) push(&providers_screen);
	} else if (json_eq(l, t, c, "open_app")) {   /* {"c":"open_app","app":ID[,"at":SCREEN]}: core app opens another app */
		int ap = json_get(l, t, 0, "app"), at = json_get(l, t, 0, "at");
		char id[40] = "", dst[96] = "";
		if (ap >= 0) json_str(l, t, ap, id, sizeof(id));
		if (at >= 0) json_str(l, t, at, dst, sizeof(dst));
		if (a->vibe || !pa_id_ok(id) || !a->visible || top_base() != a->screen) return;
		if (dst[0]) {
			if (!os_app_open(id, dst)) toast("That app isn't installed yet");
		} else if (pa_builder(a->id)) {
			pyapp_rescan();
			if (pa_by_id(id)) cyberslate_open(id);
		} else {
			if (!os_app_open(id, "")) toast("That app isn't installed yet");
		}
	} else if (json_eq(l, t, c, "chat_open")) {   /* {"c":"chat_open"[,"id":SID]}: core app opens Blank Slate fresh or at SID */
		if (a->vibe || !a->visible || top_base() != a->screen) return;
		int sk = json_get(l, t, 0, "id");
		char sid[48] = "";
		if (sk >= 0 && t[sk].type == J_STR) json_str(l, t, sk, sid, sizeof(sid));
		if (!(sid[0] ? chat_take(sid) : chat_new())) toast("Blank Slate isn't installed yet");
	} else if (json_eq(l, t, c, "open_model_default")) {   /* core app opens the Default model picker */
		if (!a->vibe && a->visible && top_base() == a->screen) os_model_default_open();
	}
	else if (json_eq(l, t, c, "settings")) pa_settings_keep(a, l, t);
	else if (json_eq(l, t, c, "llm_turn")) pa_turn_start(a, l, t);
	else if (json_eq(l, t, c, "llm_turn_stop")) {
		int id = json_get(l, t, 0, "id");
		if (id >= 0) pa_turn_stop(a, (long)json_int(l, t, id));
	} else if (json_eq(l, t, c, "models")) pa_models_say(a, l, t);
	else if (json_eq(l, t, c, "https")) pa_start_https(a, l, t);
	else if (json_eq(l, t, c, "image_shrink")) pa_start_shrink(a, l, t);
	else if (json_eq(l, t, c, "cancel")) {
		int id = json_get(l, t, 0, "id");
		if (id >= 0) pa_cancel_llm(a, (long)json_int(l, t, id));
	} else if (json_eq(l, t, c, "update")) {   /* {"c":"update","rect":[x,y,w,h],"wf":"GC16","flash":0}: refresh that */
		int r = json_get(l, t, 0, "rect"), w = json_get(l, t, 0, "wf"), fl = json_get(l, t, 0, "flash");
		char wf[8] = "GL16";
		if (w >= 0) json_str(l, t, w, wf, sizeof(wf));
		if (r < 0 || t[r].type != J_ARR || t[r].size != 4 || !a->visible || top() != a->screen || a->pen_active) return;
		double v[4] = {0};
		for (int i = 0; i < 4; i++) {
			int e = json_at(t, r, i);
			if (e >= 0) v[i] = strtod(l + t[e].start, NULL);
		}
		int mode = !strcmp(wf, "A2") ? WF_A2 : !strcmp(wf, "DU") ? WF_DU : !strcmp(wf, "REAGL") ? WF_REAGL
			 : !strcmp(wf, "GC16") ? WF_GC16 : WF_GL16;
		update(rect_clamp(drect(v[0], v[1], v[2], v[3])), mode, fl >= 0 && json_int(l, t, fl));
	} else if (json_eq(l, t, c, "ink")) {   /* {"c":"ink","pts":[x0,y0,…],"t":5,"g":0,"clip":[x,y,w,h]}: fast A2 live ink */
		int pk = json_get(l, t, 0, "pts"), tk = json_get(l, t, 0, "t"), gk = json_get(l, t, 0, "g"), ck = json_get(l, t, 0, "clip");
		if (pk < 0 || t[pk].type != J_ARR || t[pk].size < 2 || !a->visible || top() != a->screen) return;
		double th = tk >= 0 ? strtod(l + t[tk].start, NULL) : 5.0;
		if (th < 1.0) th = 1.0;
		if (th > 64.0) th = 64.0;
		int col = gk >= 0 ? (int)json_int(l, t, gk) : BLACK;
		if (col < 0) col = 0;
		if (col > 255) col = 255;
		Rect cl = {0, 0, W, H};
		int has_clip = ck >= 0 && t[ck].type == J_ARR && t[ck].size == 4;
		if (has_clip) {
			double cv[4] = {0};
			for (int i = 0; i < 4; i++) {
				int e = json_at(t, ck, i);
				if (e >= 0) cv[i] = strtod(l + t[e].start, NULL);
			}
			cl = rect_clamp(drect(cv[0], cv[1], cv[2], cv[3]));
			set_clip(cl);
		}
		int np = t[pk].size / 2;
		double x0 = 0, y0 = 0, xmin = 1e9, ymin = 1e9, xmax = -1e9, ymax = -1e9;
		for (int i = 0; i < np; i++) {
			int ex = json_at(t, pk, 2 * i), ey = json_at(t, pk, 2 * i + 1);
			if (ex < 0 || ey < 0) break;
			double x = strtod(l + t[ex].start, NULL);
			double y = strtod(l + t[ey].start, NULL);
			if (x < xmin) xmin = x;
			if (x > xmax) xmax = x;
			if (y < ymin) ymin = y;
			if (y > ymax) ymax = y;
			if (i == 0 && np == 1) disc(x, y, th / 2.0, col);
			else if (i > 0) line(x0, y0, x, y, th, col);
			x0 = x, y0 = y;
		}
		if (has_clip) clear_clip();
		ui_track_ink();
		Rect r = drect(xmin, ymin, xmax - xmin, ymax - ymin);
		int p = px(th / 2.0) + 3;
		r.x -= p, r.y -= p, r.w += 2 * p + 1, r.h += 2 * p + 1;
		int rx0 = r.x > cl.x ? r.x : cl.x, ry0 = r.y > cl.y ? r.y : cl.y;
		int rx1 = (r.x + r.w) < (cl.x + cl.w) ? (r.x + r.w) : (cl.x + cl.w);
		int ry1 = (r.y + r.h) < (cl.y + cl.h) ? (r.y + r.h) : (cl.y + cl.h);
		if (rx1 > rx0 && ry1 > ry0) update_free((Rect){rx0, ry0, rx1 - rx0, ry1 - ry0}, WF_A2);
	} else if (json_eq(l, t, c, "paper")) {
		pa_paper_cmd(a, l, t);
	} else if (json_eq(l, t, c, "save_png")) {
		int nk = json_get(l, t, 0, "name");
		if (!a->vibe && !pa_sandboxed() && a->visible && top() == a->screen && nk >= 0 && t[nk].type == J_STR) {
			char nm[96] = "", dd[700], dir[760], fp[880];
			json_str(l, t, nk, nm, sizeof(nm));
			int bad = !nm[0] || nm[0] == '.' || strchr(nm, '/') != NULL || strstr(nm, "..") != NULL;
			if (!bad) {
				pa_data(a->id, dd, sizeof(dd));
				snprintf(dir, sizeof(dir), "%s/exports", dd), mkdir(dir, 0755);
				snprintf(fp, sizeof(fp), "%s/%s", dir, nm);
				draw_write_png(fp);
			}
		}
	} else if (json_eq(l, t, c, "kb")) {
		int on = json_get(l, t, 0, "on");
		if (a->ed_on && on >= 0) pa_kb_quiet = 1, ed_set_kb((int)json_int(l, t, on)), pa_kb_quiet = 0;
	}
	else if (json_eq(l, t, c, "status_open")) status_open();
	else if (json_eq(l, t, c, "record")) pa_snd_record(a, l, t);
	else if (json_eq(l, t, c, "record_stop")) {
		int ds = json_get(l, t, 0, "discard"), sn = json_get(l, t, 0, "sent");
		if (ds >= 0 && json_int(l, t, ds)) pa_snd_record_abort(a);
		else pa_snd_record_stop(a, sn >= 0 && json_int(l, t, sn));
	}
	else if (json_eq(l, t, c, "record_pause")) pa_snd_record_pause(a);
	else if (json_eq(l, t, c, "record_resume")) pa_snd_record_resume(a);
	else if (json_eq(l, t, c, "record_onrecord")) pa_snd_record_onrecord(a);
	else if (json_eq(l, t, c, "record_play")) pa_snd_record_play(a, l, t);
	else if (json_eq(l, t, c, "record_play_stop")) pa_snd_record_play_stop(a);
	else if (json_eq(l, t, c, "capturing")) { int k = json_get(l, t, 0, "on"); a->capturing = k >= 0 && json_int(l, t, k) != 0; os_mic_sync(); }
	else if (json_eq(l, t, c, "play")) pa_snd_play(a, l, t);
	else if (json_eq(l, t, c, "play_stop")) pa_snd_play_stop(a);
	else if (json_eq(l, t, c, "play_ctl")) pa_snd_play_ctl(a, l, t);
	else if (json_eq(l, t, c, "tone")) pa_snd_tone_cmd(a, l, t);
	else if (json_eq(l, t, c, "noise")) pa_snd_noise_cmd(a, l, t);
	else if (json_eq(l, t, c, "helper")) pa_helper_cmd(a, l, t);
	else if (json_eq(l, t, c, "wnkit")) pa_wnkit_cmd(a, l, t);
	else if (json_eq(l, t, c, "messages_conf_set")) {
		if (!a->vibe && !pa_sandboxed()) {
			char cp[600], v[32] = "";
			cfg_path(cp, sizeof(cp), "messages.conf");
			int pk = json_get(l, t, 0, "proto"), bk = json_get(l, t, 0, "bitchat");
			if (pk >= 0 && t[pk].type == J_STR) json_str(l, t, pk, v, sizeof(v)), cfg_set(cp, "proto", v);
			if (bk >= 0) cfg_set(cp, "bitchat", json_int(l, t, bk) ? "1" : "0");
		}
	}
	else if (json_eq(l, t, c, "speak")) pa_snd_speak(a, l, t);
	else if (json_eq(l, t, c, "speak_stop")) pa_snd_speak_stop(a);
	else if (json_eq(l, t, c, "speak_buttons")) { int k = json_get(l, t, 0, "on"); if (pa_spk_owner == a) pa_spk_btn = k >= 0 && json_int(l, t, k); }
	else if (json_eq(l, t, c, "backdrop")) { free(a->backdrop), a->backdrop = blur_take(); }   /* (the screen as it shows now) */
	else if (json_eq(l, t, c, "hand")) pa_hand(a, l, t);
	else if (json_eq(l, t, c, "chat_about")) pa_chat_about(a, l, t);
	else if (json_eq(l, t, c, "about_tool")) pa_about_tool(a, l, t);
	else if (json_eq(l, t, c, "about_open")) pa_about_open(a, l, t);
	else if (json_eq(l, t, c, "about_choose")) pa_about_choose(a, l, t);
	else if (json_eq(l, t, c, "open_book")) pa_open_book(a, l, t);
	else if (json_eq(l, t, c, "book_prepare")) pa_start_book_prepare(a, l, t);
	else if (json_eq(l, t, c, "book_ingest")) pa_start_book_ingest(a, l, t);
	else if (json_eq(l, t, c, "book_delete")) pa_book_delete(a, l, t);
	else if (json_eq(l, t, c, "book_chat")) pa_book_chat(a, l, t);
	else if (json_eq(l, t, c, "book_store_set")) pa_book_store_set(a, l, t);
	else if (json_eq(l, t, c, "light_card")) {
		int yk = json_get(l, t, 0, "y");
		pa_open_light_card(a, yk >= 0 ? strtod(l + t[yk].start, NULL) : HEADER_H + 16);
	} else if (json_eq(l, t, c, "voice_pick_ex")) pa_voice_pick_ex(a, l, t);
	else if (json_eq(l, t, c, "player_mark")) pa_open_player_mark(a, l, t);
	else if (json_eq(l, t, c, "out_card")) pa_open_out_card(a, l, t);
	else if (json_eq(l, t, c, "out_card_close")) pa_close_out_card();
	else if (json_eq(l, t, c, "receive_books")) { if (!a->vibe && !pa_sandboxed() && a->visible) os_receive_books(); }
	else if (json_eq(l, t, c, "receive_audio")) { if (!a->vibe && !pa_sandboxed() && a->visible) os_receive_audiobooks(); }
	else if (json_eq(l, t, c, "vol_step")) {
		int dk = json_get(l, t, 0, "d"), vk = json_get(l, t, 0, "v");
		int v = vk >= 0 ? (int)json_int(l, t, vk) : 100;
		if (dk >= 0) os_vol_step(&v, (int)json_int(l, t, dk));
	} else if (json_eq(l, t, c, "now_playing")) {
		if (!a->vibe && !pa_sandboxed()) {
			int ak = json_get(l, t, 0, "app"), ik = json_get(l, t, 0, "id"), tk = json_get(l, t, 0, "title");
			int sk = json_get(l, t, 0, "sub"), ck = json_get(l, t, 0, "cover"), stk = json_get(l, t, 0, "state"), clk = json_get(l, t, 0, "clear");
			char ap[32] = "", id[80] = "", ti[300] = "", su[300] = "", cv[600] = "";
			if (ak >= 0) json_str(l, t, ak, ap, sizeof(ap));
			if (ik >= 0) json_str(l, t, ik, id, sizeof(id));
			if (tk >= 0) json_str(l, t, tk, ti, sizeof(ti));
			if (sk >= 0) json_str(l, t, sk, su, sizeof(su));
			if (ck >= 0) json_str(l, t, ck, cv, sizeof(cv));
			if (clk >= 0 && json_int(l, t, clk)) player_last_clear(ap, id);
			else if (ap[0] && id[0]) player_now_playing(ap, id, ti, su, cv), pa_ab_set_cur(ap, id);
			if (stk >= 0 && !pa_ab_play_active_for(a)) pa_ext_play_set(a, (int)json_int(l, t, stk));
		}
	} else if (json_eq(l, t, c, "tts_start")) pa_tts_start(a, l, t);
	else if (json_eq(l, t, c, "tts_send")) pa_tts_send(a, l, t);
	else if (json_eq(l, t, c, "tts_stop")) { if (pa_tts_active_for(a)) pa_tts_stop_any(); }
	else if (json_eq(l, t, c, "ab_play_start")) pa_ab_play_start(a, l, t);
	else if (json_eq(l, t, c, "ab_play_send")) pa_ab_play_send(a, l, t);
	else if (json_eq(l, t, c, "ab_play_stop")) { pa_ab_play_leave(a); }
	else if (json_eq(l, t, c, "ab_play_clip")) pa_ab_play_clip(a, l, t);
	else if (json_eq(l, t, c, "abook_save_place")) pa_abook_save_place_cmd(a, l, t);
	else if (json_eq(l, t, c, "abook_index")) pa_abook_index_cmd(a, l, t);
	else if (json_eq(l, t, c, "pod_mutate")) pa_pod_mutate(a, l, t);
	else if (json_eq(l, t, c, "pod_sub")) pa_pod_sub_cmd(a, l, t);
	else if (json_eq(l, t, c, "audio_store_set")) pa_audio_store_set(a, l, t);
	else if (json_eq(l, t, c, "audio_clip_drop")) pa_audio_clip_drop(a, l, t);
	else if (json_eq(l, t, c, "ownnet")) pa_ownnet_cmd(a, l, t);
	else if (json_eq(l, t, c, "ab_serve")) pa_ab_serve_cmd(a, l, t);
	else if (json_eq(l, t, c, "transcript")) pa_transcript_cmd(a, l, t);
	else if (json_eq(l, t, c, "paper_ingest")) pa_start_paper_ingest(a, l, t);
	else if (json_eq(l, t, c, "paper_open")) pa_paper_open(a, l, t);
	else if (json_eq(l, t, c, "chat_seed")) pa_chat_seed(a, l, t);
	else if (json_eq(l, t, c, "chat_resume")) pa_chat_resume(a, l, t);
	else if (json_eq(l, t, c, "voice_rate")) {   /* {"i": STEP}: the read-aloud speed (the Agent's: readaloud_rate_set) */
		int k = json_get(l, t, 0, "i");
		if (k >= 0) readaloud_rate_set((int)json_int(l, t, k)), pa_log(a, "voice: speed %g×", readaloud_rate_x(readaloud_rate()));
	} else if (json_eq(l, t, c, "voice_pick")) {   /* Books' voice picker over the app; {"ev":"sound","kind":"voice"} once chosen */
		if (a->visible && !pa_sandboxed()) pa_voice_pick(a);
	}
	else if (json_eq(l, t, c, "call")) pa_py_call(a, l, t);
	else if (json_eq(l, t, c, "call_say")) pa_py_call_ctl(a, l, t, "call_say");
	else if (json_eq(l, t, c, "call_speed")) pa_py_call_ctl(a, l, t, "call_speed");
	else if (json_eq(l, t, c, "call_voice")) pa_py_call_ctl(a, l, t, "call_voice");
	else if (json_eq(l, t, c, "call_result")) pa_py_call_ctl(a, l, t, "call_result");
	else if (json_eq(l, t, c, "call_end")) pa_py_call_ctl(a, l, t, "call_end");
	else if (json_eq(l, t, c, "call_mute")) pa_py_call_ctl(a, l, t, "call_mute");
	else if (json_eq(l, t, c, "call_talk")) pa_py_call_ctl(a, l, t, "call_talk");
	else if (json_eq(l, t, c, "call_cut")) pa_py_call_ctl(a, l, t, "call_cut");
	else if (json_eq(l, t, c, "call_pause")) pa_py_call_ctl(a, l, t, "call_pause");
	else if (json_eq(l, t, c, "call_send")) pa_py_call_ctl(a, l, t, "call_send");
	else if (json_eq(l, t, c, "call_retry")) pa_py_call_ctl(a, l, t, "call_retry");
	else if (json_eq(l, t, c, "call_play_wav")) pa_py_call_ctl(a, l, t, "call_play_wav");
	else if (json_eq(l, t, c, "call_play_wav_stop")) pa_py_call_ctl(a, l, t, "call_play_wav_stop");
	else if (json_eq(l, t, c, "call_context")) pa_py_call_ctl(a, l, t, "call_context");
	else if (json_eq(l, t, c, "call_reset")) pa_py_call_ctl(a, l, t, "call_reset");
	else if (json_eq(l, t, c, "call_continuous")) pa_py_call_ctl(a, l, t, "call_continuous");
	else if (json_eq(l, t, c, "call_ptt")) pa_py_call_ctl(a, l, t, "call_ptt");
	else if (json_eq(l, t, c, "transcribe")) pa_snd_transcribe(a, l, t);
	else if (json_eq(l, t, c, "secret_set")) pa_secret_set(a, l, t);
	else if (json_eq(l, t, c, "ws_open")) pa_ws_open(a, l, t);
	else if (json_eq(l, t, c, "ws_send") || json_eq(l, t, c, "ws_close")) pa_ws_cmd(a, l, t, json_eq(l, t, c, "ws_close"));
	else if (json_eq(l, t, c, "vault")) pa_vault_cmd(a, l, t);
	else if (json_eq(l, t, c, "secure")) pa_secure_cmd(a, l, t);
	else if (json_eq(l, t, c, "cashu_rx_start")) pa_cashu_rx_start(a, l, t);
	else if (json_eq(l, t, c, "cashu_rx_stop")) pa_cashu_rx_stop(a);
	else if (json_eq(l, t, c, "seeds_watch_start")) pa_seeds_watch_start(a, l, t);
	else if (json_eq(l, t, c, "seeds_watch_stop")) pa_seeds_watch_stop(a);
	else if (json_eq(l, t, c, "sync_state")) {   /* {"c":"sync_state","busy":0|1,"result":1|0|-1|2}: its own sync, as it goes */
		int b = json_get(l, t, 0, "busy"), r = json_get(l, t, 0, "result");
		if (b >= 0) a->sync_busy = (int)json_int(l, t, b);
		if (r >= 0) a->sync_res = (int)json_int(l, t, r) + 2;
	}
	else if (json_eq(l, t, c, "toast")) {
		int m = json_get(l, t, 0, "m"), su = json_get(l, t, 0, "s");
		char s[200] = "", sub[200] = "";
		if (m >= 0) json_str(l, t, m, s, sizeof(s));
		if (su >= 0) json_str(l, t, su, sub, sizeof(sub));
		if (s[0] && (a->visible || now_ms() - a->hidden_at < 2000)) toast_note(s, sub);   /* (said as it closes, too) */
	}
	else if (json_eq(l, t, c, "datepick")) {   /* {"c":"datepick","ymd":"…","none":0|1}: the month over the screen (none: with
						   * No date); the date at the resume ("": none) */
		int y = json_get(l, t, 0, "ymd"), no = json_get(l, t, 0, "none"), yr = json_get(l, t, 0, "years");
		a->pick[0] = 0;
		if (y >= 0) json_str(l, t, y, a->pick, sizeof(a->pick));
		if (a->visible && top() == a->screen) {
			a->picking = 1;
			if (yr >= 0 && json_int(l, t, yr)) date_pick_years(a->pick, no >= 0 && json_int(l, t, no));   /* ("years": 1: « » too) */
			else date_pick(a->pick, no >= 0 && json_int(l, t, no));
		}
	} else if (json_eq(l, t, c, "timepick")) {   /* {"c":"timepick","min":N,"title":"Starts","id":"start"}: a time over the
						   * screen; {"ev":"time","id","min"} at the resume if Done was tapped */
		int m = json_get(l, t, 0, "min"), ti = json_get(l, t, 0, "title"), ii = json_get(l, t, 0, "id");
		static char title[32];
		title[0] = a->tpick_id[0] = 0;
		if (ti >= 0) json_str(l, t, ti, title, sizeof(title));
		if (ii >= 0) json_str(l, t, ii, a->tpick_id, sizeof(a->tpick_id));
		if (a->visible && top() == a->screen) a->tpicking = 1, a->tpick = -1, time_pick(&a->tpick, m >= 0 ? (int)json_int(l, t, m) : 0, title);
	} else if (json_eq(l, t, c, "localsend")) pa_localsend(a, l, t);
	else if (json_eq(l, t, c, "secret_url_set")) pa_secret_url_set(a, l, t);
	else if (json_eq(l, t, c, "wifi")) {   /* {"c":"wifi","do":"auto_on"|"note_online"|"check_soon"} */
		int d = json_get(l, t, 0, "do");
		if (d >= 0 && json_eq(l, t, d, "auto_on")) wifi_auto_on();
		else if (d >= 0 && json_eq(l, t, d, "note_online")) wifi_note_online();
		else if (d >= 0 && json_eq(l, t, d, "check_soon")) wifi_check_soon();
	} else if (json_eq(l, t, c, "working")) {   /* {"c":"working","why":...}: core app stays standby while active work runs */
		if (!a->vibe && a->visible && top_base() == a->screen) {
			int wk = json_get(l, t, 0, "why");
			char w[80] = "";
			if (wk >= 0 && t[wk].type == J_STR) json_str(l, t, wk, w, sizeof(w));
			awake_working(w[0] ? w : a->id);
		}
	} else if (json_eq(l, t, c, "screensaver")) {   /* {"c":"screensaver","mode":"photo","picture":PATH}: the sleep screen's
							 * mode; PICTURE (a file in its data folder) copied as the Photo mode's first */
		int m = json_get(l, t, 0, "mode"), pi = json_get(l, t, 0, "picture");
		char md[24] = "", pp[700] = "";
		if (m >= 0) json_str(l, t, m, md, sizeof(md));
		if (pi >= 0) json_str(l, t, pi, pp, sizeof(pp));
		if (pp[0] && !sleep_picture(a, pp)) return;
		if (md[0]) screensaver_set(md), pa_log(a, "the sleep screen: %s", md);
	} else if (json_eq(l, t, c, "preload")) {   /* {"c":"preload","items":[[path,x,y,w,h,mode],…]}: decoded at the next tick */
		int it = json_get(l, t, 0, "items");
		for (int i = 0; it >= 0 && t[it].type == J_ARR && i < t[it].size; i++) {
			int e = json_at(t, it, i);
			if (e < 0 || t[e].type != J_ARR || t[e].size < 5) continue;
			char ip[700];
			json_str(l, t, json_at(t, e, 0), ip, sizeof(ip));
			double v[4] = {0};
			int ok_v = 1;
			for (int k = 0; k < 4; k++) {
				int ek = json_at(t, e, k + 1);
				if (ek < 0) { ok_v = 0; break; }
				v[k] = strtod(l + t[ek].start, NULL);
			}
			if (ok_v) pa_preload_add(a->id, ip, px(v[2]), px(v[3]));
		}
	} else if (json_eq(l, t, c, "log")) {
		int m = json_get(l, t, 0, "m");
		char s[600] = "";
		if (m >= 0) json_str(l, t, m, s, sizeof(s));
		pa_log(a, "%s", s);
	} else if (json_eq(l, t, c, "crash")) {
		int e = json_get(l, t, 0, "error"), w = json_get(l, t, 0, "where"), tb = json_get(l, t, 0, "tb"), ev = json_get(l, t, 0, "ev");
		char err[400] = "", where[400] = "", ctb[3200] = "", cev[320] = "";
		if (e >= 0) json_str(l, t, e, err, sizeof(err));
		if (w >= 0) json_str(l, t, w, where, sizeof(where));
		if (tb >= 0) json_str(l, t, tb, ctb, sizeof(ctb));
		if (ev >= 0) json_str(l, t, ev, cev, sizeof(cev));
		pa_crash_record(a, err, where, ctb, cev);
	}
}

