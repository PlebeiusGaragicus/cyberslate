/*
 * pyapp_books.c — device book scanning/import, audiobook export, and Books opening for Python apps.
 */
#include "pyapp_internal.h"
#include "reader/bookcache.h"

/* app.add_audiobook: move an audio file created by an app into Audiobooks (which sits outside every app's mount
 * namespace). FILE must be a plain filename at the top of the app's data folder with a supported audio extension;
 * NAME is sanitized into the book folder name. Renamed when on the same filesystem, otherwise copied via open_beneath
 * without following symlinks, then triggers a library rescan. */
static void book_name(const char *in, char *o, size_t n) {
	size_t k = 0;
	for (const unsigned char *c = (const unsigned char *)in; *c && k + 1 < n; c++) {
		char ch = (*c < 32 || strchr("/\\:*?\"<>|", *c)) ? ' ' : (char)*c;
		if (ch != ' ' || (k && o[k - 1] != ' ')) o[k++] = ch;   /* ("Watts: On" → "Watts On", not two spaces) */
	}
	o[k] = 0;
	while (k && o[k - 1] == ' ') o[--k] = 0;
	char *s = o;
	while (*s == ' ' || *s == '.') s++;
	memmove(o, s, strlen(s) + 1);
	if (!o[0]) snprintf(o, n, "Audio");
}
int pa_add_audiobook(PyApp *a, const char *file, const char *name, char *dst, size_t dn) {
	char dd[700], src[1000], folder[120], dir[1200], bn[120];
	const char *ext = strrchr(file, '.');
	dst[0] = 0;
	if (!file[0] || file[0] == '.' || strchr(file, '/') || !ext || !audiobook_ext_ok(file)) {
		pa_log(a, "add_audiobook: %s isn't an audio file at the top of its folder", file);
		return 0;
	}
	pa_data(a->id, dd, sizeof(dd));
	snprintf(src, sizeof(src), "%s/%s", dd, file);
	struct stat st;
	if (lstat(src, &st) || !S_ISREG(st.st_mode)) { pa_log(a, "add_audiobook: %s isn't a file", file); return 0; }
	book_name(a->name[0] ? a->name : a->id, folder, sizeof(folder));
	book_name(name, bn, sizeof(bn));
	snprintf(dir, sizeof(dir), "%s/%s", audiobooks_dir(), folder);
	mkdir(audiobooks_dir(), 0755), mkdir(dir, 0755);
	for (int k = 1; k < 100; k++) {   /* (the same name again: "Name (2)") */
		if (k == 1) snprintf(dir, sizeof(dir), "%s/%s/%s", audiobooks_dir(), folder, bn);
		else snprintf(dir, sizeof(dir), "%s/%s/%s (%d)", audiobooks_dir(), folder, bn, k);
		if (!mkdir(dir, 0755)) break;
		if (k == 99) { pa_log(a, "add_audiobook: no folder for %s", bn); return 0; }
	}
	snprintf(dst, dn, "%s/%s%s", dir, bn, ext);
	int ok = !rename(src, dst);
	if (!ok && errno == EXDEV) {   /* (another filesystem: the Mac's tests) */
		int in = open_beneath(dd, file, O_RDONLY | O_NONBLOCK, 0), out = in >= 0 ? open(dst, O_WRONLY | O_CREAT | O_EXCL, 0644) : -1;
		char buf[1 << 16];
		ssize_t r = 0;
		ok = out >= 0;
		while (ok && (r = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, (size_t)r) == r;
		if (r < 0) ok = 0;
		if (out >= 0 && close(out)) ok = 0;
		if (in >= 0) close(in);
		if (ok) unlink(src);
		else unlink(dst);
	}
	if (ok && (lstat(dst, &st) || !S_ISREG(st.st_mode))) unlink(dst), ok = 0;   /* (a link swapped in: not kept) */
	if (!ok) {
		pa_log(a, "add_audiobook: %s not moved: %s", file, strerror(errno));
		rmdir(dir), dst[0] = 0;
		return 0;
	}
	pa_log(a, "add_audiobook: %s → %s (%.1f MB)", file, dst, st.st_size / 1e6);
	logm("pyapp: %s added an audiobook: %s", a->id, dst);
	bookdirs_audiobook_added();
	return 1;
}
/* ---- device_books / import_book: core apps (e.g. the Academy) can list DRM-free books (.epub/.txt/.md) in
 * CyberSlate's books folder and Amazon's documents folder (/mnt/us/books, /mnt/us/documents; or CYBERSLATE_BOOKS /
 * CYBERSLATE_HOME/{books,documents} on Mac) and copy a user-chosen book into app.data/imports/ without exposing those
 * folders to the mount jail. New books saved via LocalSend go into our own books folder, never Amazon's documents/.
 * Sandboxed checks and vibe apps get nothing. */
static const char *book_ext_ok(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) return NULL;
	return (!strcasecmp(dot, ".epub") || !strcasecmp(dot, ".txt") || !strcasecmp(dot, ".md")) ? dot : NULL;
}
int pa_book_scan_roots(char roots[][700], int max) {
	int nr = 0;
	const char *env = getenv("CYBERSLATE_BOOKS");
	struct stat st;
	if ((env && env[0]) || (!stat(CS_DEFAULT_STORAGE "/books", &st) && S_ISDIR(st.st_mode))) {
		char buf[1024];
		snprintf(buf, sizeof(buf), "%s", books_dirs());
		for (char *sv, *d = strtok_r(buf, " \t", &sv); d && nr < max; d = strtok_r(NULL, " \t", &sv))
			snprintf(roots[nr++], 700, "%s", d);
	} else {
		if (nr < max) snprintf(roots[nr++], 700, "%s/books", cs_home);
		if (nr < max) snprintf(roots[nr++], 700, "%s/documents", cs_home);
	}
	return nr;
}
void pa_book_write_dir(char *out, size_t n) {
	const char *env = getenv("CYBERSLATE_BOOKS");
	struct stat st;
	if ((env && env[0]) || (!stat(CS_DEFAULT_STORAGE "/books", &st) && S_ISDIR(st.st_mode))) books_write_dir(out, n);
	else snprintf(out, n, "%s/books", cs_home);
}
int pa_dev_book_cmp(const void *a, const void *b) {
	return strcasecmp(((const DevBook *)a)->rel, ((const DevBook *)b)->rel);
}
void pa_scan_books_dir(const char *root, int root_i, const char *sub, DevBook *out, int *n, int cap, int depth) {
	char dir[700];
	if (sub[0]) snprintf(dir, sizeof(dir), "%s/%s", root, sub);
	else snprintf(dir, sizeof(dir), "%s", root);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while (*n < cap && (de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char rel[360], full[1080];
		if (sub[0]) snprintf(rel, sizeof(rel), "%s/%s", sub, de->d_name);
		else snprintf(rel, sizeof(rel), "%s", de->d_name);
		snprintf(full, sizeof(full), "%s/%s", root, rel);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode) && depth < 1) pa_scan_books_dir(root, root_i, rel, out, n, cap, depth + 1);
		else if (S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (50LL << 20) && book_ext_ok(de->d_name)) {
			int dup = 0;
			for (int j = 0; j < *n; j++)
				if (!strcasecmp(out[j].rel, rel)) { dup = 1; break; }
			if (dup) continue;
			snprintf(out[*n].rel, sizeof(out[*n].rel), "%s", rel);
			out[*n].size = (long long)st.st_size;
			out[*n].root_i = root_i;
			(*n)++;
		}
	}
	closedir(d);
}
int pa_import_device_book(PyApp *a, const char *rel, char *out_rel, size_t on) {
	out_rel[0] = 0;
	if (a->vibe || pa_sandboxed() || !rel[0] || rel[0] == '/' || strstr(rel, "..") || !book_ext_ok(rel)) return 0;
	char roots[4][700], src[1100] = "", dd[700], idir[760], base[220], tmp[1024], dst[1024];
	int nr = pa_book_scan_roots(roots, 4);
	struct stat st;
	for (int r = 0; r < nr; r++) {
		char cand[1100];
		snprintf(cand, sizeof(cand), "%s/%s", roots[r], rel);
		if (!lstat(cand, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (50LL << 20)) {
			snprintf(src, sizeof(src), "%s", cand);
			break;
		}
	}
	if (!src[0]) return 0;
	const char *bn = strrchr(rel, '/');
	bn = bn ? bn + 1 : rel;
	size_t bl = 0;
	for (const char *p = bn; *p && bl + 1 < sizeof(base); p++)
		base[bl++] = (*p == '/' || *p == '\\' || (unsigned char)*p < 0x20) ? '_' : *p;
	base[bl] = 0;
	if (!base[0] || base[0] == '.') return 0;
	pa_data(a->id, dd, sizeof(dd));
	snprintf(idir, sizeof(idir), "%s/imports", dd);
	mkdir(idir, 0755);
	pa_own(a->id, idir);
	snprintf(dst, sizeof(dst), "%s/%s", idir, base);
	snprintf(tmp, sizeof(tmp), "%s/.%s.tmp", idir, base);
	int in = open(src, O_RDONLY | O_NOFOLLOW);
	int out = in >= 0 ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
	int ok = out >= 0;
	char buf[1 << 16];
	ssize_t r = 0;
	while (ok && (r = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, (size_t)r) == r;
	if (r < 0) ok = 0;
	if (out >= 0 && close(out)) ok = 0;
	if (in >= 0) close(in);
	if (ok && rename(tmp, dst)) ok = 0;
	if (!ok) { unlink(tmp); pa_log(a, "import_book: %s failed", rel); return 0; }
	pa_own(a->id, dst);
	snprintf(out_rel, on, "imports/%s", base);
	pa_log(a, "import_book: %s -> %s (%.1f MB)", rel, out_rel, st.st_size / 1e6);
	return 1;
}
static const char *reader_ext_ok(const char *name) { return book_ingest_ext_ok(name); }
static void book_norm_key(const char *s, char *out, size_t n) {
	size_t k = 0;
	for (; s && *s && k + 1 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = (char)c;
		else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c + 32);
	}
	out[k] = 0;
}
static char ob_app_id[40];
static void pa_book_failed(const char *why) {
	PyApp *a = pa_by_id(ob_app_id);
	if (!a || a->state != PA_RUNNING || !pa_alive(a)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"book_err\",\"msg\":", 23);
	json_quote(&o, &ol, &oc, why ? why : "Couldn't open book", strlen(why ? why : "Couldn't open book"));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}
void pa_open_book(PyApp *a, const char *l, const jtok *t) {
	char file[600] = "", title[240] = "", quote[200] = "", ch[200] = "", author[256] = "", cover[600] = "", cover_abs[760] = "";
	int k, listen = 0;
	if ((k = json_get(l, t, 0, "file")) >= 0) json_str(l, t, k, file, sizeof(file));
	if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
	if ((k = json_get(l, t, 0, "quote")) >= 0) json_str(l, t, k, quote, sizeof(quote));
	if ((k = json_get(l, t, 0, "chapter")) >= 0) json_str(l, t, k, ch, sizeof(ch));
	if ((k = json_get(l, t, 0, "author")) >= 0) json_str(l, t, k, author, sizeof(author));
	if ((k = json_get(l, t, 0, "cover")) >= 0) json_str(l, t, k, cover, sizeof(cover));
	if ((k = json_get(l, t, 0, "listen")) >= 0) listen = (int)json_int(l, t, k);
	if (a->vibe || pa_sandboxed() || !a->visible || top_base() != a->screen) return;
	char dd[700], found[1200] = "";
	pa_data(a->id, dd, sizeof(dd));
	size_t ddl = strlen(dd);
	/* First allow a file inside the app's own data folder (e.g. Storytime's books/ID.epub), validated via open_beneath */
	if (file[0] && reader_ext_ok(file) && !strstr(file, "..")) {
		const char *rel = !strncmp(file, dd, ddl) && file[ddl] == '/' ? file + ddl + 1 : file[0] != '/' ? file : NULL;
		if (rel && rel[0]) {
			char cand[1200];
			snprintf(cand, sizeof(cand), "%s/%s", dd, rel);
			int fd = open_beneath(dd, cand, O_RDONLY | O_NONBLOCK, 0);
			struct stat st;
			if (fd >= 0) {
				if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) snprintf(found, sizeof(found), "%s", cand);
				close(fd);
			}
		}
	}
	if (cover[0] && !strstr(cover, "..")) {
		const char *rel = !strncmp(cover, dd, ddl) && cover[ddl] == '/' ? cover + ddl + 1 : cover[0] != '/' ? cover : NULL;
		if (rel && rel[0]) {
			char cand[1200];
			snprintf(cand, sizeof(cand), "%s/%s", dd, rel);
			int fd = open_beneath(dd, cand, O_RDONLY | O_NONBLOCK, 0);
			struct stat st;
			if (fd >= 0) {
				if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) snprintf(cover_abs, sizeof(cover_abs), "%s", cand);
				close(fd);
			}
		}
	}
	const char *bn = strrchr(file, '/');
	bn = bn ? bn + 1 : file;
	if (!found[0]) {
		char roots[4][700];
		int nr = pa_book_scan_roots(roots, 4);
		DevBook *bs = malloc(sizeof(DevBook) * 200);
		int nb = 0;
		if (bs) {
			for (int r = 0; r < nr; r++) pa_scan_books_dir(roots[r], r, "", bs, &nb, 200, 0);
			char want_fn[220], want_ti[220], cand_k[220];
			book_norm_key(bn, want_fn, sizeof(want_fn));
			book_norm_key(title, want_ti, sizeof(want_ti));
			for (int i = 0; i < nb && !found[0]; i++) {
				if (!reader_ext_ok(bs[i].rel)) continue;
				const char *cb = strrchr(bs[i].rel, '/');
				cb = cb ? cb + 1 : bs[i].rel;
				if (bn[0] && !strcasecmp(cb, bn)) snprintf(found, sizeof(found), "%s/%s", roots[bs[i].root_i], bs[i].rel);
			}
			for (int i = 0; i < nb && !found[0]; i++) {
				if (!reader_ext_ok(bs[i].rel)) continue;
				book_norm_key(bs[i].rel, cand_k, sizeof(cand_k));
				if ((strlen(want_ti) >= 6 && strstr(cand_k, want_ti)) || (strlen(want_fn) >= 8 && strstr(cand_k, want_fn)))
					snprintf(found, sizeof(found), "%s/%s", roots[bs[i].root_i], bs[i].rel);
			}
			free(bs);
		}
	}
	if (!found[0] && bn[0] && reader_ext_ok(bn) && !strstr(bn, "..")) {
		char imp[1200];
		snprintf(imp, sizeof(imp), "%s/imports/%s", dd, bn);
		struct stat st;
		if (!lstat(imp, &st) && S_ISREG(st.st_mode)) snprintf(found, sizeof(found), "%s", imp);
	}
	snprintf(ob_app_id, sizeof(ob_app_id), "%s", a->id);
	if (!found[0]) {
		pa_log(a, "open_book: not found (%s / %s)", file, title);
		pa_book_failed("Copy the EPUB to your library to open it in Books");
		return;
	}
	if ((author[0] || cover_abs[0] || listen) && !quote[0] && !ch[0]) {
		pa_log(a, "open_book: %s (listen=%d)", found, listen);
		bookdirs_open_file(found, title[0] ? title : bn, author, cover_abs, listen, pa_book_failed);
		return;
	}
	pa_log(a, "open_book: %s (q=%.40s ch=%.40s)", found, quote, ch);
	bookdirs_open_find(found, title[0] ? title : bn, quote, ch, pa_book_failed);
}

/* {"c":"book_prepare","id":N,"rel":REL}: (core apps only) ingest device book REL via reader-ingest and pack its
 * meta/toc/ch into app.data/prepared/<sha>.tgz so a sandboxed app can upload it via app.https without leaving its jail. */
void pa_start_book_prepare(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), rk = json_get(l, t, 0, "rel");
	if (id < 0 || rk < 0) return;
	char rel[360] = "";
	json_str(l, t, rk, rel, sizeof(rel));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (a->vibe || pa_sandboxed() || !rel[0] || rel[0] == '/' || strstr(rel, "..") || !reader_ext_ok(rel)) {
		pa_llm_done(1, "err invalid book", j);
		return;
	}
	char roots[4][700], src[1100] = "";
	int nr = pa_book_scan_roots(roots, 4);
	struct stat st;
	for (int r = 0; r < nr && !src[0]; r++) {
		char cand[1100];
		snprintf(cand, sizeof(cand), "%s/%s", roots[r], rel);
		if (!lstat(cand, &st) && S_ISREG(st.st_mode)) snprintf(src, sizeof(src), "%s", cand);
	}
	if (!src[0]) {
		pa_llm_done(1, "err book not found", j);
		return;
	}
	char dd[700], pdir[760], cache[760];
	pa_data(a->id, dd, sizeof(dd));
	mkdir(dd, 0755), pa_own(a->id, dd);
	snprintf(pdir, sizeof(pdir), "%s/prepared", dd);
	mkdir(pdir, 0755), pa_own(a->id, pdir);
	snprintf(cache, sizeof(cache), "%s/cache/books", cs_home);
	char qexe[1100], qsrc[2300], qca[1600], qpd[1600], cmd[8192];
	sh_quote(qexe, sizeof(qexe), self_exe);
	sh_quote(qsrc, sizeof(qsrc), src);
	sh_quote(qca, sizeof(qca), cache);
	sh_quote(qpd, sizeof(qpd), pdir);
	uid_t u = geteuid() == 0 ? jail_uid(a->id) : 0;
	snprintf(cmd, sizeof(cmd),
		 "mkdir -p %s %s && out=$(%s reader-ingest %s %s 2>&1) || { printf '%%s\\n' \"$out\"; exit 1; }; "
		 "sha=$(printf '%%s\\n' \"$out\" | sed -n 's/^book_id=//p' | head -1); "
		 "[ -n \"$sha\" ] && [ -d %s/\"$sha\"/ch ] || { printf '%%s\\n' \"$out\"; exit 1; }; "
		 "tmp=%s/\"$sha\".tgz.$$; dst=%s/\"$sha\".tgz; "
		 "(cd %s/\"$sha\" && tar cf - meta toc ch) | gzip > \"$tmp\" && mv \"$tmp\" \"$dst\" || { rm -f \"$tmp\"; exit 1; }; "
		 "%s"
		 "printf 'sha=%%s\\ntgz=prepared/%%s.tgz\\n' \"$sha\" \"$sha\"; cat %s/\"$sha\"/meta 2>/dev/null",
		 qca, qpd, qexe, qsrc, qca, qca, qpd, qpd, qca,
		 u ? "chown " : "", qca);
	if (u) {
		char ch[80];
		snprintf(ch, sizeof(ch), "chown %u:%u \"$dst\" 2>/dev/null; ", (unsigned)u, (unsigned)u);
		snprintf(cmd, sizeof(cmd),
			 "mkdir -p %s %s && out=$(%s reader-ingest %s %s 2>&1) || { printf '%%s\\n' \"$out\"; exit 1; }; "
			 "sha=$(printf '%%s\\n' \"$out\" | sed -n 's/^book_id=//p' | head -1); "
			 "[ -n \"$sha\" ] && [ -d %s/\"$sha\"/ch ] || { printf '%%s\\n' \"$out\"; exit 1; }; "
			 "tmp=%s/\"$sha\".tgz.$$; dst=%s/\"$sha\".tgz; "
			 "(cd %s/\"$sha\" && tar cf - meta toc ch) | gzip > \"$tmp\" && mv \"$tmp\" \"$dst\" || { rm -f \"$tmp\"; exit 1; }; "
			 "%s"
			 "printf 'sha=%%s\\ntgz=prepared/%%s.tgz\\n' \"$sha\" \"$sha\"; cat %s/\"$sha\"/meta 2>/dev/null",
			 qca, qpd, qexe, qsrc, qca, qca, qpd, qpd, qca, ch, qca);
	}
	pa_log(a, "book_prepare: %s", rel);
	j->pid = spawn(cmd, pa_llm_done, j);
	if (j->pid <= 0) return;
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}

static int arxiv_id_ok(const char *s) {
	if (!s || !*s || strlen(s) > 40 || s[0] == '.') return 0;
	for (; *s; s++)
		if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '.' || *s == '-' || *s == '_'))
			return 0;
	return 1;
}
static int copy_from_data(const char *dd, const char *rel, const char *dst, long max_bytes) {
	char full[1024];
	snprintf(full, sizeof(full), "%s/%s", dd, rel);
	int in = open_beneath(dd, full, O_RDONLY | O_NONBLOCK, 0);
	struct stat st;
	if (in < 0 || fstat(in, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > max_bytes) {
		if (in >= 0) close(in);
		return 0;
	}
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	char buf[32768];
	ssize_t r = 0;
	int ok = out >= 0;
	while (ok && (r = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, (size_t)r) == r;
	if (r < 0) ok = 0;
	if (out >= 0 && close(out) != 0) ok = 0;
	close(in);
	if (!ok) unlink(dst);
	return ok;
}

/* {"c":"paper_ingest","id":N,"arxiv":ID,"info":REL_INFO[,"html":REL_HTML]}: (core apps only) copy metadata/HTML from
 * app.data into cache/books/arxiv-<ID>/ and run `cyberslate paper-ingest` in a child job. */
void pa_start_paper_ingest(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), ak = json_get(l, t, 0, "arxiv"), ik = json_get(l, t, 0, "info"), hk = json_get(l, t, 0, "html");
	if (id < 0 || ak < 0 || ik < 0) return;
	char aid[48] = "", irel[256] = "", hrel[256] = "";
	json_str(l, t, ak, aid, sizeof(aid));
	json_str(l, t, ik, irel, sizeof(irel));
	if (hk >= 0 && t[hk].type == J_STR) json_str(l, t, hk, hrel, sizeof(hrel));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (a->vibe || pa_sandboxed() || !arxiv_id_ok(aid) || !irel[0] || strstr(irel, "..") || (hrel[0] && strstr(hrel, ".."))) {
		pa_llm_done(1, "err invalid paper_ingest", j);
		return;
	}
	char dd[700], cdir[800], p[900];
	pa_data(a->id, dd, sizeof(dd));
	snprintf(cdir, sizeof(cdir), "%s/cache", cs_home), mkdir(cdir, 0755);
	snprintf(cdir, sizeof(cdir), "%s/cache/books", cs_home), mkdir(cdir, 0755);
	snprintf(cdir, sizeof(cdir), "%s/cache/books/arxiv-%s", cs_home, aid), mkdir(cdir, 0755);
	snprintf(p, sizeof(p), "%s/info", cdir);
	if (!copy_from_data(dd, irel, p, 2 << 20)) {
		pa_llm_done(1, "err info file missing", j);
		return;
	}
	snprintf(p, sizeof(p), "%s/source.html", cdir);
	if (hrel[0]) {
		if (!copy_from_data(dd, hrel, p, 32 << 20)) {
			pa_llm_done(1, "err html file missing", j);
			return;
		}
	} else {
		unlink(p);
	}
	char qexe[1100], qdir[1700], cmd[3200];
	sh_quote(qexe, sizeof(qexe), self_exe);
	sh_quote(qdir, sizeof(qdir), cdir);
	snprintf(cmd, sizeof(cmd), "exec %s paper-ingest %s 2>&1", qexe, qdir);
	pa_log(a, "paper_ingest: %s", aid);
	j->pid = spawn(cmd, pa_llm_done, j);
	if (j->pid <= 0) return;
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}

/* {"c":"paper_open","arxiv":ID,"title":T,"mode":"read"|"chat"|"take","sid":SID}: (core apps only) */
void pa_paper_open(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed() || !a->visible || top_base() != a->screen) return;
	char aid[48] = "", title[300] = "", mode[16] = "read", sid[48] = "";
	int k;
	if ((k = json_get(l, t, 0, "arxiv")) >= 0) json_str(l, t, k, aid, sizeof(aid));
	if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
	if ((k = json_get(l, t, 0, "mode")) >= 0) json_str(l, t, k, mode, sizeof(mode));
	if ((k = json_get(l, t, 0, "sid")) >= 0) json_str(l, t, k, sid, sizeof(sid));
	if (!strcmp(mode, "take") && sid[0]) {
		chat_take(sid);
		return;
	}
	if (!arxiv_id_ok(aid)) return;
	char d[800];
	snprintf(d, sizeof(d), "%s/cache/books/arxiv-%s", cs_home, aid);
	if (!strcmp(mode, "chat")) chat_about(d, title[0] ? title : aid, 1);
	else bookdirs_open_dir(d, 0);
}
/* root grant SECRETS/grants/ID "tickets=1": read all tickets and create new ones (never edit or delete) */
