/*
 * papers_files.c — Papers › Files tab: LocalSend PDF/photo upload + ABVStudio two-stage GLM-OCR
 * document list, paged Markdown reader (rich.c), original scan page viewer (image.c), safe
 * blurred confirmation delete (ui_confirm), and Blank Slate handoff (chatdoor.c).
 *
 * Preserves the exact `%s/ocr/` data layout (`docs.json`, `places.json`, `md/<id>.md`,
 * `pages/<id>_p%03d.jpg`, `outbox/`) and `article` key (`ocr-<id>`) so existing documents
 * and Blank Slate chats carry forward seamlessly.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "cfg.h"
#include "chatdoor.h"
#include "cyberslate.h"
#include "icons.h"
#include "json.h"
#include "net.h"
#include "os.h"
#include "papers_files.h"
#include "rich.h"

#define DEFAULT_STUDIO   "https://api.abvstudio.net"
#define PF_ROWS_PER_PAGE 5
#define PF_POLL_MS       4000.0
#define PF_READ_TOP      (HEADER_H + 18.0)
#define PF_READ_BOT      (DH - 90.0)
#define PF_READ_PT       10.5
#define PF_PAGER_Y       (DH - 70.0)
#define PF_TRASH_W       56.0
#define PF_DIRECT_MAX    (12L * 1024 * 1024)
#define PF_CHUNK_BYTES   (8L * 1024 * 1024)
#define PF_UPLOAD_MAX    (200L * 1024 * 1024)

typedef struct {
	char id[80];
	char title[240];
	char filename[200];
	char ext[16];
	char mode[24];
	char state[24];
	char source[24];
	char error[160];
	long long size;
	int page_count;
	int pages_done;
	int word_count;
	double created_at;
} OcrDoc;

typedef struct {
	char id[80];
	int page;
} OcrPlace;

static OcrDoc *pf_docs;
static int pf_ndocs, pf_cdocs;
static int pf_page;
static int pf_preview;
static int pf_syncing;
static pid_t pf_list_pid, pf_up_pid, pf_doc_pid, pf_pg_pid, pf_del_pid;
static char pf_status_err[180];
static char pf_uploading[200];
static char pf_up_path[800];
static char **pf_outbox;
static int pf_noutbox, pf_coutbox;
static OcrPlace *pf_places;
static int pf_nplaces, pf_cplaces;
static double pf_last_poll_ms;

/* Active document in DocReader / PageImageScreen */
static OcrDoc pf_cur;
static char *pf_cur_md;
static Rich *pf_cur_rich;
static int pf_cur_page;
static int pf_cur_loading;
static char pf_cur_err[180];
static double pf_cur_poll_ms;

static int pf_img_idx;
static int pf_img_loading;
static char pf_img_path[800];
static char pf_img_err[180];
static Gray pf_img_gray;

static const OcrDoc PREVIEW_DOCS[3] = {
	{"demo-bench-01", "Quarterly Inference & Document Parsing Benchmark", "benchmark_q4.pdf", "pdf",
	 "two_stage", "done", "web", "", 418200, 2, 2, 312, 1766000000.0},
	{"demo-inv-02", "Pacific Components Invoice #0419", "IMG_4821.jpg", "jpg",
	 "two_stage", "done", "kindle", "", 1924000, 1, 1, 94, 1765995000.0},
	{"demo-scan-03", "Field Notes \xe2\x80\x94 Architecture Sketchbook", "sketchbook.pdf", "pdf",
	 "two_stage", "running", "kindle", "", 8420000, 12, 5, 0, 1766001000.0},
};

static const char *PREVIEW_MD =
	"# Quarterly Inference & Document Parsing Benchmark\n\n"
	"ABVStudio Engineering Report \xe2\x80\x94 December 2026\n\n"
	"## 1. Executive Summary\n\n"
	"Modern optical character recognition has shifted from brittle heuristics to compact "
	"vision-language models. At 0.9B parameters, **GLM-OCR** reaches 94.62 on OmniDocBench v1.5 "
	"while consuming ~2.5 GB of unified memory on Apple Silicon.\n\n"
	"- Fast region-level batching across multi-column PDFs\n"
	"- Clean GFM tables converted automatically for e-ink reading\n"
	"- One-tap Chat opens Blank Slate over any extracted document\n\n"
	"## 2. Model Comparison\n\n"
	"| Model | Params | Score | Memory |\n"
	"| --- | --- | --- | --- |\n"
	"| GLM-OCR | 0.9B | 94.62 | 2.5 GB |\n"
	"| PaddleOCR-VL-1.5 | 0.9B | 94.50 | 2.7 GB |\n"
	"| Tesseract 5.4 | N/A | 61.40 | 0.1 GB |\n";

/* ---- Paths & Helpers --------------------------------------------------------------------------------------------- */
static void ocr_root_dir(char *o, size_t n) { snprintf(o, n, "%s/ocr", cs_home); }
static void ocr_sub_dir(const char *sub, char *o, size_t n) { snprintf(o, n, "%s/ocr/%s", cs_home, sub); }
static void ocr_docs_path(char *o, size_t n) { snprintf(o, n, "%s/ocr/docs.json", cs_home); }
static void ocr_places_path(char *o, size_t n) { snprintf(o, n, "%s/ocr/places.json", cs_home); }

static int safe_doc_id(const char *id) {
	if (!id || !*id || strlen(id) >= 78) return 0;
	for (const char *p = id; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!(isalnum(c) || c == '-' || c == '_' || c == '.')) return 0;
	}
	return strcmp(id, ".") != 0 && strcmp(id, "..") != 0;
}

static void ocr_md_path(const char *id, char *o, size_t n) {
	if (!safe_doc_id(id)) { o[0] = 0; return; }
	snprintf(o, n, "%s/ocr/md/%s.md", cs_home, id);
}

static void ocr_page_path(const char *id, int pnum, char *o, size_t n) {
	if (!safe_doc_id(id) || pnum < 1) { o[0] = 0; return; }
	snprintf(o, n, "%s/ocr/pages/%s_p%03d.jpg", cs_home, id, pnum);
}

static void ocr_ensure_dirs(void) {
	char p[800];
	ocr_root_dir(p, sizeof(p)); mkdir(p, 0755);
	ocr_sub_dir("md", p, sizeof(p)); mkdir(p, 0755);
	ocr_sub_dir("pages", p, sizeof(p)); mkdir(p, 0755);
	ocr_sub_dir("outbox", p, sizeof(p)); mkdir(p, 0755);
}

static int is_ocr_file(const char *path) {
	const char *dot = path ? strrchr(path, '.') : NULL;
	if (!dot) return 0;
	static const char *const EXTS[] = {
		".pdf", ".png", ".jpg", ".jpeg", ".webp", ".gif",
		".bmp", ".tif", ".tiff", ".heic", ".heif", ".hif"
	};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++)
		if (!strcasecmp(dot, EXTS[i])) return 1;
	return 0;
}

static void url_encode(const char *s, char *out, size_t n) {
	static const char HEX[] = "0123456789ABCDEF";
	size_t k = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p && k + 4 < n; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			out[k++] = (char)c;
		} else {
			out[k++] = '%';
			out[k++] = HEX[(c >> 4) & 0xF];
			out[k++] = HEX[c & 0xF];
		}
	}
	out[k] = 0;
}

static void fmt_when_short(double ts, char *o, size_t n) {
	if (ts <= 0) { o[0] = 0; return; }
	time_t tt = (time_t)ts, now = time(NULL);
	struct tm a, b;
	localtime_r(&tt, &a);
	localtime_r(&now, &b);
	if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
		strftime(o, n, "%H:%M", &a);
	} else {
		strftime(o, n, "%b %e", &a);
		for (char *s = strstr(o, "  "); s; s = strstr(o, "  ")) memmove(s, s + 1, strlen(s));
	}
}

/* ---- JSON Document & Places Serialization ------------------------------------------------------------------------ */
static double j_num(const char *s, const jtok *t, int obj, const char *key) {
	int k = json_get(s, t, obj, key);
	return k >= 0 ? strtod(s + t[k].start, NULL) : 0.0;
}

static int parse_doc_tok(const char *s, const jtok *t, int obj, OcrDoc *d) {
	if (obj < 0 || t[obj].type != J_OBJ) return 0;
	memset(d, 0, sizeof(*d));
	int k;
	if ((k = json_get(s, t, obj, "id")) >= 0) json_str(s, t, k, d->id, sizeof(d->id));
	if (!safe_doc_id(d->id)) return 0;
	if ((k = json_get(s, t, obj, "title")) >= 0) json_str(s, t, k, d->title, sizeof(d->title));
	if ((k = json_get(s, t, obj, "filename")) >= 0) json_str(s, t, k, d->filename, sizeof(d->filename));
	if ((k = json_get(s, t, obj, "ext")) >= 0) json_str(s, t, k, d->ext, sizeof(d->ext));
	if ((k = json_get(s, t, obj, "mode")) >= 0) json_str(s, t, k, d->mode, sizeof(d->mode));
	if ((k = json_get(s, t, obj, "state")) >= 0) json_str(s, t, k, d->state, sizeof(d->state));
	if ((k = json_get(s, t, obj, "source")) >= 0) json_str(s, t, k, d->source, sizeof(d->source));
	if ((k = json_get(s, t, obj, "error")) >= 0 && t[k].type == J_STR) json_str(s, t, k, d->error, sizeof(d->error));
	if (!d->state[0]) snprintf(d->state, sizeof(d->state), "done");
	if (!d->mode[0]) snprintf(d->mode, sizeof(d->mode), "two_stage");
	d->size = (k = json_get(s, t, obj, "size")) >= 0 ? json_int(s, t, k) : 0;
	d->page_count = (k = json_get(s, t, obj, "page_count")) >= 0 ? (int)json_int(s, t, k) : 0;
	d->pages_done = (k = json_get(s, t, obj, "pages_done")) >= 0 ? (int)json_int(s, t, k) : 0;
	d->word_count = (k = json_get(s, t, obj, "word_count")) >= 0 ? (int)json_int(s, t, k) : 0;
	d->created_at = j_num(s, t, obj, "created_at");
	return 1;
}

static int parse_docs_json(const char *raw, size_t len, OcrDoc **out_docs, int *out_n) {
	int max_tok = 4096;
	jtok *t = malloc((size_t)max_tok * sizeof(jtok));
	if (!t) return -1;
	int nt;
	while ((nt = json_parse(raw, len, t, max_tok)) == -2 && max_tok < 65536) {
		max_tok *= 2;
		jtok *ntok = realloc(t, (size_t)max_tok * sizeof(jtok));
		if (!ntok) { free(t); return -1; }
		t = ntok;
	}
	if (nt < 1) { free(t); return -1; }
	int arr = -1;
	if (t[0].type == J_ARR) arr = 0;
	else if (t[0].type == J_OBJ) arr = json_get(raw, t, 0, "docs");
	if (arr < 0 || t[arr].type != J_ARR) { free(t); return -1; }

	int cnt = t[arr].size;
	OcrDoc *list = cnt > 0 ? calloc((size_t)cnt, sizeof(OcrDoc)) : NULL;
	int n = 0;
	int idx = arr + 1;
	for (int i = 0; i < cnt && idx < nt; i++) {
		OcrDoc d;
		if (list && parse_doc_tok(raw, t, idx, &d)) list[n++] = d;
		idx = json_skip(t, idx);
	}
	free(t);
	*out_docs = list;
	*out_n = n;
	return 0;
}

static int parse_single_doc_json(const char *raw, size_t len, OcrDoc *out) {
	jtok t[512];
	int nt = json_parse(raw, len, t, 512);
	if (nt < 1 || t[0].type != J_OBJ) return 0;
	int obj = json_get(raw, t, 0, "doc");
	if (obj < 0 || t[obj].type != J_OBJ) obj = 0;
	return parse_doc_tok(raw, t, obj, out);
}

static void save_cached_docs(void) {
	if (pf_preview) return;
	ocr_ensure_dirs();
	char *buf = NULL, num[128], p[800], tmp[820];
	size_t bl = 0, bc = 0;
	json_put(&buf, &bl, &bc, "[", 1);
	for (int i = 0; i < pf_ndocs; i++) {
		const OcrDoc *d = &pf_docs[i];
		if (i) json_put(&buf, &bl, &bc, ",", 1);
		json_put(&buf, &bl, &bc, "{\"id\":", 6); json_quote(&buf, &bl, &bc, d->id, strlen(d->id));
		json_put(&buf, &bl, &bc, ",\"title\":", 9); json_quote(&buf, &bl, &bc, d->title, strlen(d->title));
		json_put(&buf, &bl, &bc, ",\"filename\":", 12); json_quote(&buf, &bl, &bc, d->filename, strlen(d->filename));
		json_put(&buf, &bl, &bc, ",\"ext\":", 7); json_quote(&buf, &bl, &bc, d->ext, strlen(d->ext));
		json_put(&buf, &bl, &bc, ",\"mode\":", 8); json_quote(&buf, &bl, &bc, d->mode, strlen(d->mode));
		json_put(&buf, &bl, &bc, ",\"state\":", 9); json_quote(&buf, &bl, &bc, d->state, strlen(d->state));
		json_put(&buf, &bl, &bc, ",\"source\":", 10); json_quote(&buf, &bl, &bc, d->source, strlen(d->source));
		if (d->error[0]) {
			json_put(&buf, &bl, &bc, ",\"error\":", 9);
			json_quote(&buf, &bl, &bc, d->error, strlen(d->error));
		}
		int nl = snprintf(num, sizeof(num),
				  ",\"size\":%lld,\"page_count\":%d,\"pages_done\":%d,\"word_count\":%d,\"created_at\":%.0f}",
				  d->size, d->page_count, d->pages_done, d->word_count, d->created_at);
		json_put(&buf, &bl, &bc, num, (size_t)nl);
	}
	json_put(&buf, &bl, &bc, "]", 1);
	if (!buf) return;
	ocr_docs_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	if (write_file(tmp, buf) == 0) rename(tmp, p);
	else unlink(tmp);
	free(buf);
}

static void load_cached_docs(void) {
	free(pf_docs);
	pf_docs = NULL, pf_ndocs = pf_cdocs = 0;
	char p[800];
	ocr_docs_path(p, sizeof(p));
	size_t len = 0;
	char *raw = slurp_file(p, 4 << 20, &len);
	if (!raw) return;
	OcrDoc *list = NULL;
	int n = 0;
	if (parse_docs_json(raw, len, &list, &n) == 0) {
		pf_docs = list;
		pf_ndocs = pf_cdocs = n;
	}
	free(raw);
}

static void load_places(void) {
	free(pf_places);
	pf_places = NULL, pf_nplaces = pf_cplaces = 0;
	char p[800];
	ocr_places_path(p, sizeof(p));
	size_t len = 0;
	char *raw = slurp_file(p, 256 << 10, &len);
	if (!raw) return;
	jtok t[1024];
	int nt = json_parse(raw, len, t, 1024);
	if (nt >= 1 && t[0].type == J_OBJ) {
		int idx = 1;
		for (int i = 0; i < t[0].size && idx + 1 < nt; i++) {
			char k[80] = "";
			json_str(raw, t, idx, k, sizeof(k));
			int v = (int)json_int(raw, t, idx + 1);
			if (safe_doc_id(k)) {
				if (pf_nplaces == pf_cplaces) {
					pf_cplaces = pf_cplaces ? pf_cplaces * 2 : 16;
					pf_places = realloc(pf_places, (size_t)pf_cplaces * sizeof(OcrPlace));
				}
				snprintf(pf_places[pf_nplaces].id, sizeof(pf_places[0].id), "%s", k);
				pf_places[pf_nplaces].page = v > 0 ? v : 0;
				pf_nplaces++;
			}
			idx = json_skip(t, idx + 1);
		}
	}
	free(raw);
}

static int get_place(const char *id) {
	for (int i = 0; i < pf_nplaces; i++)
		if (!strcmp(pf_places[i].id, id)) return pf_places[i].page;
	return 0;
}

static void set_place(const char *id, int pg) {
	if (pf_preview || !safe_doc_id(id)) return;
	int found = 0;
	for (int i = 0; i < pf_nplaces; i++) {
		if (!strcmp(pf_places[i].id, id)) {
			pf_places[i].page = pg;
			found = 1;
			break;
		}
	}
	if (!found) {
		if (pf_nplaces == pf_cplaces) {
			pf_cplaces = pf_cplaces ? pf_cplaces * 2 : 16;
			pf_places = realloc(pf_places, (size_t)pf_cplaces * sizeof(OcrPlace));
		}
		snprintf(pf_places[pf_nplaces].id, sizeof(pf_places[0].id), "%s", id);
		pf_places[pf_nplaces].page = pg;
		pf_nplaces++;
	}
	ocr_ensure_dirs();
	char *buf = NULL, num[32], p[800], tmp[820];
	size_t bl = 0, bc = 0;
	json_put(&buf, &bl, &bc, "{", 1);
	for (int i = 0; i < pf_nplaces; i++) {
		if (i) json_put(&buf, &bl, &bc, ",", 1);
		json_quote(&buf, &bl, &bc, pf_places[i].id, strlen(pf_places[i].id));
		int nl = snprintf(num, sizeof(num), ":%d", pf_places[i].page);
		json_put(&buf, &bl, &bc, num, (size_t)nl);
	}
	json_put(&buf, &bl, &bc, "}", 1);
	if (!buf) return;
	ocr_places_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	if (write_file(tmp, buf) == 0) rename(tmp, p);
	else unlink(tmp);
	free(buf);
}

static void drop_local_cache(const char *id) {
	if (!safe_doc_id(id)) return;
	char p[800], pdir[800], pre[96];
	ocr_md_path(id, p, sizeof(p));
	if (p[0]) unlink(p);
	ocr_sub_dir("pages", pdir, sizeof(pdir));
	snprintf(pre, sizeof(pre), "%s_p", id);
	DIR *d = opendir(pdir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (!strncmp(de->d_name, pre, strlen(pre))) {
			snprintf(p, sizeof(p), "%s/%s", pdir, de->d_name);
			unlink(p);
		}
	}
	closedir(d);
}

/* ---- Background `cyberslate ocr-req` Spawning -------------------------------------------------------------------- */
static void outbox_free(void) {
	for (int i = 0; i < pf_noutbox; i++) free(pf_outbox[i]);
	free(pf_outbox);
	pf_outbox = NULL, pf_noutbox = pf_coutbox = 0;
}

static int outbox_has(const char *path) {
	for (int i = 0; i < pf_noutbox; i++)
		if (!strcmp(pf_outbox[i], path)) return 1;
	return 0;
}

static void outbox_push(const char *path) {
	if (outbox_has(path)) return;
	if (pf_noutbox == pf_coutbox) {
		pf_coutbox = pf_coutbox ? pf_coutbox * 2 : 16;
		pf_outbox = realloc(pf_outbox, (size_t)pf_coutbox * sizeof(char *));
	}
	pf_outbox[pf_noutbox++] = strdup(path);
}

static void outbox_pop_front(void) {
	if (pf_noutbox <= 0) return;
	free(pf_outbox[0]);
	for (int i = 1; i < pf_noutbox; i++) pf_outbox[i - 1] = pf_outbox[i];
	pf_noutbox--;
}

static void scan_outbox(void) {
	char odir[800];
	ocr_sub_dir("outbox", odir, sizeof(odir));
	DIR *d = opendir(odir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char full[900];
		snprintf(full, sizeof(full), "%s/%s", odir, de->d_name);
		struct stat st;
		if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && is_ocr_file(full))
			outbox_push(full);
	}
	closedir(d);
}

static int pf_has_active_jobs(void) {
	for (int i = 0; i < pf_ndocs; i++)
		if (!strcmp(pf_docs[i].state, "queued") || !strcmp(pf_docs[i].state, "running"))
			return 1;
	return 0;
}

static void trim_line(const char *in, char *out, size_t n) {
	if (!in) { out[0] = 0; return; }
	while (*in == ' ' || *in == '\n' || *in == '\r' || *in == '\t') in++;
	snprintf(out, n, "%s", in);
	out[strcspn(out, "\r\n")] = 0;
}

static void pf_pump_outbox(void);

static void pf_list_done(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_list_pid = 0;
	pf_syncing = 0;
	char resp_path[800];
	snprintf(resp_path, sizeof(resp_path), "%s/ocr/.list.tmp", cs_home);
	if (st == 0) {
		size_t len = 0;
		char *raw = slurp_file(resp_path, 4 << 20, &len);
		unlink(resp_path);
		OcrDoc *list = NULL;
		int n = 0;
		if (raw && parse_docs_json(raw, len, &list, &n) == 0) {
			free(pf_docs);
			pf_docs = list;
			pf_ndocs = pf_cdocs = n;
			pf_status_err[0] = 0;
			save_cached_docs();
		} else {
			snprintf(pf_status_err, sizeof(pf_status_err), "Could not parse OCR list");
		}
		free(raw);
	} else {
		unlink(resp_path);
		trim_line(out, pf_status_err, sizeof(pf_status_err));
		if (!pf_status_err[0]) snprintf(pf_status_err, sizeof(pf_status_err), "Can't reach ABVStudio");
	}
	if (top() == &papers_screen) redraw(RD_FAST);
}

static void pf_refresh_docs(void) {
	if (pf_preview || pf_syncing || pf_list_pid > 0) return;
	ocr_ensure_dirs();
	pf_syncing = 1;
	pf_last_poll_ms = now_ms();
	char qe[800], qo[900], outp[800], cmd[2200];
	snprintf(outp, sizeof(outp), "%s/ocr/.list.tmp", cs_home);
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qo, sizeof(qo), outp);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req GET /docs %s", qe, qo);
	pf_list_pid = spawn(cmd, pf_list_done, NULL);
}

static void pf_upload_done(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_up_pid = 0;
	pf_uploading[0] = 0;
	char resp_path[800];
	snprintf(resp_path, sizeof(resp_path), "%s/ocr/.upload.tmp", cs_home);
	if (st == 0) {
		size_t len = 0;
		char *raw = slurp_file(resp_path, 512 << 10, &len);
		unlink(resp_path);
		OcrDoc doc;
		if (raw && parse_single_doc_json(raw, len, &doc)) {
			if (pf_noutbox > 0 && !strcmp(pf_outbox[0], pf_up_path)) outbox_pop_front();
			unlink(pf_up_path);
			/* Prepend new doc */
			OcrDoc *nl = calloc((size_t)(pf_ndocs + 1), sizeof(OcrDoc));
			if (nl) {
				int k = 0;
				nl[k++] = doc;
				for (int i = 0; i < pf_ndocs; i++)
					if (strcmp(pf_docs[i].id, doc.id) != 0) nl[k++] = pf_docs[i];
				free(pf_docs);
				pf_docs = nl;
				pf_ndocs = pf_cdocs = k;
				save_cached_docs();
			}
			char msg[120];
			snprintf(msg, sizeof(msg), "Queued %s for OCR", doc.title[0] ? doc.title : "document");
			toast(msg);
			pf_status_err[0] = 0;
			free(raw);
			if (top() == &papers_screen) redraw(RD_FAST);
			pf_pump_outbox();
			return;
		}
		free(raw);
		snprintf(pf_status_err, sizeof(pf_status_err), "Upload response invalid");
	} else {
		unlink(resp_path);
		trim_line(out, pf_status_err, sizeof(pf_status_err));
		if (!pf_status_err[0]) snprintf(pf_status_err, sizeof(pf_status_err), "Upload failed");
	}
	if (top() == &papers_screen) redraw(RD_FAST);
}

static void pf_pump_outbox(void) {
	if (pf_preview || pf_up_pid > 0 || pf_noutbox <= 0) return;
	while (pf_noutbox > 0 && !exists(pf_outbox[0])) outbox_pop_front();
	if (pf_noutbox <= 0) return;
	snprintf(pf_up_path, sizeof(pf_up_path), "%s", pf_outbox[0]);
	const char *base = strrchr(pf_up_path, '/');
	snprintf(pf_uploading, sizeof(pf_uploading), "%s", base ? base + 1 : pf_up_path);
	pf_status_err[0] = 0;
	ocr_ensure_dirs();
	os_net_need("Papers", 120000, 1);

	char qe[800], qf[1000], qo[900], outp[800], cmd[3000];
	snprintf(outp, sizeof(outp), "%s/ocr/.upload.tmp", cs_home);
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qf, sizeof(qf), pf_up_path);
	sh_quote(qo, sizeof(qo), outp);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req UPLOAD %s %s", qe, qf, qo);
	pf_up_pid = spawn(cmd, pf_upload_done, NULL);
	if (top() == &papers_screen) redraw(RD_FAST);
}

static void pf_ls_done(const LsItem *it, int n, const char *why, void *ctx) {
	(void)why;
	(void)ctx;
	char odir[800], dst[1000];
	ocr_ensure_dirs();
	ocr_sub_dir("outbox", odir, sizeof(odir));
	int added = 0, skipped = 0;
	for (int i = 0; i < n; i++) {
		if (it[i].kind == LS_TEXT || !is_ocr_file(it[i].path)) {
			skipped++;
			continue;
		}
		if (!localsend_move(it[i].path, odir, dst, sizeof(dst))) {
			outbox_push(dst);
			added++;
		}
	}
	if (added > 0) {
		char msg[80];
		snprintf(msg, sizeof(msg), "Uploading %d %s for OCR\xe2\x80\xa6", added, added == 1 ? "file" : "files");
		toast(msg);
		pf_pump_outbox();
	} else if (skipped > 0) {
		toast("Only PDFs and images can be OCR'd");
	}
	if (top() == &papers_screen) redraw(RD_FAST);
}

/* ---- Papers › Files List Tab ------------------------------------------------------------------------------------- */
static int pf_npages(void) {
	return pf_ndocs > 0 ? (pf_ndocs + PF_ROWS_PER_PAGE - 1) / PF_ROWS_PER_PAGE : 1;
}

int papers_files_syncing(void) { return pf_syncing || pf_up_pid > 0; }

void papers_files_refresh_tap(void) {
	if (!os_net_online()) os_net_auto_on();
	os_net_need("Papers", 60000, 1);
	pf_refresh_docs();
	pf_pump_outbox();
}

void papers_files_draw_bar_right(double x0, double y, double h) {
	double btn_w = 164.0, btn_h = 42.0, bx = DW - MARGIN - btn_w, by = y + (h - btn_h) / 2.0;
	small_button(HOT_PF_RECEIVE, bx, by, btn_w, btn_h, "+ Receive", 0);

	double tw = bx - 16.0 - x0;
	if (tw <= 40.0) return;
	char sum[160];
	if (pf_uploading[0]) {
		snprintf(sum, sizeof(sum), "Uploading %s\xe2\x80\xa6", pf_uploading);
	} else {
		int active = 0;
		for (int i = 0; i < pf_ndocs; i++)
			active += (!strcmp(pf_docs[i].state, "queued") || !strcmp(pf_docs[i].state, "running"));
		if (active > 0)
			snprintf(sum, sizeof(sum), "%d %s \xc2\xb7 %d processing",
				 pf_ndocs, pf_ndocs == 1 ? "document" : "documents", active);
		else
			snprintf(sum, sizeof(sum), "%d %s \xc2\xb7 PDFs & scans",
				 pf_ndocs, pf_ndocs == 1 ? "document" : "documents");
	}
	fit_text(sum, sizeof(sum), SANS, 9.2, tw);
	text_box(SANS, 9.2, x0, y, tw, h, LEFT, DARK, sum);
}

void papers_files_draw_status(double y, double h) {
	fill_rect(0, y, DW, h, WHITE);
	char s[200];
	if (pf_uploading[0]) {
		snprintf(s, sizeof(s), "Sending %s to ABVStudio for two-stage GLM-OCR\xe2\x80\xa6", pf_uploading);
	} else if (pf_status_err[0]) {
		if (pf_ndocs > 0) snprintf(s, sizeof(s), "%s \xc2\xb7 %d cached offline", pf_status_err, pf_ndocs);
		else snprintf(s, sizeof(s), "%s", pf_status_err);
	} else if (pf_syncing) {
		snprintf(s, sizeof(s), "Syncing OCR documents with ABVStudio\xe2\x80\xa6");
	} else {
		snprintf(s, sizeof(s), "LocalSend PDFs or photos via + Receive, or drop scans in ABVStudio");
	}
	text_box(SANS, 8.5, MARGIN, y, DW - 2 * MARGIN, h, LEFT, pf_status_err[0] ? DARK : GRAY, s);
}

void papers_files_draw_body(double list_y, double pager_y) {
	if (pf_ndocs == 0) {
		double mid = (list_y + pager_y) / 2.0 - 70.0;
		if (pf_status_err[0] && (strstr(pf_status_err, "key") || strstr(pf_status_err, "Key"))) {
			text_box(SEMI, 13.0, MARGIN + 20, mid, DW - 2 * MARGIN - 40, 38, CENTRE, BLACK,
				 "ABVStudio API key needed");
			text_wrap(SANS, 10.0, MARGIN + 80, mid + 46, DW - 2 * MARGIN - 160, 3, 0, CENTRE, DARK,
				  "Open Providers to LocalSend your ABVStudio API key from your phone or computer.");
			button(HOT_PF_PROVIDERS, DW / 2.0 - 170.0, mid + 132.0, 340.0, 66.0, "Set up in Providers", 1);
			return;
		}
		text_box(SEMI, 13.0, MARGIN + 20, mid + 20, DW - 2 * MARGIN - 40, 40, CENTRE, BLACK,
			 pf_syncing ? "Checking ABVStudio\xe2\x80\xa6" : "No OCR files yet");
		text_wrap(SANS, 10.0, MARGIN + 90, mid + 68, DW - 2 * MARGIN - 180, 3, 0, CENTRE, DARK,
			  "Tap + Receive above to send a PDF or photo from your phone with LocalSend, or drop files in ABVStudio's OCR tab.");
		return;
	}

	int np = pf_npages();
	if (pf_page >= np) pf_page = np - 1;
	if (pf_page < 0) pf_page = 0;
	int i0 = pf_page * PF_ROWS_PER_PAGE;
	double row_h = (pager_y - list_y) / PF_ROWS_PER_PAGE;
	double row_w = DW - 2 * MARGIN;

	for (int k = 0; k < PF_ROWS_PER_PAGE && i0 + k < pf_ndocs; k++) {
		const OcrDoc *doc = &pf_docs[i0 + k];
		double ry = list_y + k * row_h;
		const char *ttl = doc->title[0] ? doc->title : (doc->filename[0] ? doc->filename : "Untitled");
		char mdp[800];
		ocr_md_path(doc->id, mdp, sizeof(mdp));
		int cached = pf_preview || (mdp[0] && exists(mdp));
		const char *src_tag = !strcmp(doc->source, "kindle") ? "Slate" : "Web";
		char when[32];
		fmt_when_short(doc->created_at, when, sizeof(when));

		char tfit[240];
		snprintf(tfit, sizeof(tfit), "%s", ttl);
		fit_text(tfit, sizeof(tfit), SEMI, 11.0, row_w - 44.0);
		text_box(SEMI, 11.0, MARGIN, ry + 10.0, row_w - 44.0, 34.0, LEFT, BLACK, tfit);
		text_box(SANS, 12.5, DW - MARGIN - 28.0, ry + 14.0, 24.0, 34.0, RIGHT, GRAY, "\xe2\x80\xba");

		if (!strcmp(doc->state, "running")) {
			char sub[120];
			if (doc->page_count > 0)
				snprintf(sub, sizeof(sub), "OCR'ing page %d of %d\xe2\x80\xa6", doc->pages_done, doc->page_count);
			else
				snprintf(sub, sizeof(sub), "Detecting layout\xe2\x80\xa6");
			text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 280.0, 24.0, LEFT, DARK, sub);
			double frac = doc->page_count > 0 ? (double)doc->pages_done / (double)doc->page_count : 0.12;
			if (frac < 0.06) frac = 0.06;
			progress_bar(DW - MARGIN - 250.0, ry + 48.0, 210.0, 14.0, frac);
		} else if (!strcmp(doc->state, "queued")) {
			char sub[120];
			snprintf(sub, sizeof(sub), "Queued on ABVStudio \xc2\xb7 %s", src_tag);
			text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, GRAY, sub);
		} else if (!strcmp(doc->state, "failed")) {
			char sub[200];
			snprintf(sub, sizeof(sub), "Failed: %s", doc->error[0] ? doc->error : "OCR failed");
			fit_text(sub, sizeof(sub), SANS, 9.0, row_w - 48.0);
			text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, DARK, sub);
		} else {
			int pc = doc->page_count > 0 ? doc->page_count : 1;
			char sub[200];
			snprintf(sub, sizeof(sub), "%d %s \xc2\xb7 %d words \xc2\xb7 %s%s%s",
				 pc, pc == 1 ? "page" : "pages", doc->word_count,
				 cached ? "Cached" : src_tag,
				 when[0] ? " \xc2\xb7 " : "", when);
			text_box(SANS, 9.0, MARGIN, ry + 44.0, row_w - 48.0, 26.0, LEFT, GRAY, sub);
		}

		if (k + 1 < PF_ROWS_PER_PAGE && i0 + k + 1 < pf_ndocs)
			hline(MARGIN, DW - MARGIN, ry + row_h - 2.0, 1.0, LIGHT);
		hot(HOT_PF_ROW0 + k, MARGIN - 8.0, ry + 2.0, row_w + 16.0, row_h - 6.0, 10.0);
	}
	pager(pager_y, pf_page, np);
}

static void pf_open_doc(const OcrDoc *doc) {
	pf_cur = *doc;
	push(&papers_file_screen);
}

int papers_files_event(const Ev *e) {
	int np = pf_npages();
	if (pager_event(e, &pf_page, np, PG_POP)) return 1;
	if (e->type != EV_TAP) return 0;
	if (e->hot == HOT_PF_RECEIVE) {
		localsend_receive(&(LsAsk){.who = "Papers", .kinds = "any"}, pf_ls_done, NULL);
		return 1;
	}
	if (e->hot == HOT_PF_PROVIDERS) {
		os_open("providers");
		return 1;
	}
	if (e->hot >= HOT_PF_ROW0 && e->hot < HOT_PF_ROW0 + PF_ROWS_PER_PAGE) {
		int idx = pf_page * PF_ROWS_PER_PAGE + (e->hot - HOT_PF_ROW0);
		if (idx >= 0 && idx < pf_ndocs) pf_open_doc(&pf_docs[idx]);
		return 1;
	}
	return 0;
}

void papers_files_tick(void) {
	if (pf_preview || pf_syncing || pf_up_pid > 0) return;
	if (pf_has_active_jobs() && now_ms() - pf_last_poll_ms >= PF_POLL_MS)
		pf_refresh_docs();
}

void papers_files_enter(void) {
	pf_page = 0;
	pf_status_err[0] = 0;
	ocr_ensure_dirs();
	load_cached_docs();
	load_places();
	scan_outbox();
	pf_preview = getenv("CYBERSLATE_PREVIEW") != NULL && pf_ndocs == 0;
	if (pf_preview) {
		pf_docs = calloc(3, sizeof(OcrDoc));
		if (pf_docs) {
			memcpy(pf_docs, PREVIEW_DOCS, sizeof(PREVIEW_DOCS));
			pf_ndocs = pf_cdocs = 3;
		}
		return;
	}
	pf_refresh_docs();
	pf_pump_outbox();
}

void papers_files_resume(void) {
	if (!pf_preview && (pf_has_active_jobs() || pf_noutbox > 0)) {
		pf_refresh_docs();
		pf_pump_outbox();
	}
}

void papers_files_leave(void) {
	if (pf_list_pid > 0) { stop_child(pf_list_pid, 150); pf_list_pid = 0; }
	pf_syncing = 0;
	free(pf_docs);
	pf_docs = NULL, pf_ndocs = pf_cdocs = 0;
	free(pf_places);
	pf_places = NULL, pf_nplaces = pf_cplaces = 0;
	outbox_free();
}

/* ---- Screen 2: Paged Markdown Document Reader (`papers_file_screen`) --------------------------------------------- */
static void pf_doc_layout(void) {
	rich_free(pf_cur_rich);
	pf_cur_rich = NULL;
	if (!pf_cur_md || !pf_cur_md[0]) return;
	RichOpts o = {
		.markdown = 1,
		.pt = PF_READ_PT,
		.x = MARGIN,
		.w = DW - 2 * MARGIN,
		.first_top = PF_READ_TOP,
		.top = PF_READ_TOP,
		.bottom = PF_READ_BOT,
	};
	pf_cur_rich = rich_layout(pf_cur_md, &o);
	int pages = pf_cur_rich ? rich_pages(pf_cur_rich) : 1;
	if (pf_cur_page >= pages) pf_cur_page = pages > 0 ? pages - 1 : 0;
}

static void pf_fetch_md(void);

static void pf_md_fetched(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_doc_pid = 0;
	pf_cur_loading = 0;
	char mdp[800];
	ocr_md_path(pf_cur.id, mdp, sizeof(mdp));
	if (st == 0 && mdp[0] && exists(mdp)) {
		free(pf_cur_md);
		pf_cur_md = slurp_file(mdp, 8 << 20, NULL);
		pf_cur_err[0] = 0;
		pf_doc_layout();
	} else {
		trim_line(out, pf_cur_err, sizeof(pf_cur_err));
		if (!pf_cur_err[0]) snprintf(pf_cur_err, sizeof(pf_cur_err), "Could not fetch Markdown");
	}
	if (top() == &papers_file_screen) redraw(RD_FAST);
}

static void pf_fetch_md(void) {
	if (pf_preview || pf_doc_pid > 0 || !safe_doc_id(pf_cur.id)) return;
	ocr_ensure_dirs();
	pf_cur_loading = 1;
	pf_cur_err[0] = 0;
	char mdp[800], qid[240], path[320], qe[800], qo[900], cmd[2200];
	ocr_md_path(pf_cur.id, mdp, sizeof(mdp));
	url_encode(pf_cur.id, qid, sizeof(qid));
	snprintf(path, sizeof(path), "/docs/%s/markdown", qid);
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qo, sizeof(qo), mdp);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req GET %s %s", qe, path, qo);
	pf_doc_pid = spawn(cmd, pf_md_fetched, NULL);
}

static void pf_doc_polled(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_doc_pid = 0;
	char tmp[800];
	snprintf(tmp, sizeof(tmp), "%s/ocr/.doc.tmp", cs_home);
	if (st == 0) {
		size_t len = 0;
		char *raw = slurp_file(tmp, 256 << 10, &len);
		unlink(tmp);
		OcrDoc upd;
		if (raw && parse_single_doc_json(raw, len, &upd)) {
			pf_cur = upd;
			for (int i = 0; i < pf_ndocs; i++)
				if (!strcmp(pf_docs[i].id, upd.id)) pf_docs[i] = upd;
			save_cached_docs();
			free(raw);
			if (!strcmp(pf_cur.state, "done")) {
				pf_fetch_md();
				if (top() == &papers_file_screen) redraw(RD_FAST);
				return;
			}
		} else {
			free(raw);
		}
	} else {
		unlink(tmp);
		trim_line(out, pf_cur_err, sizeof(pf_cur_err));
	}
	if (top() == &papers_file_screen) redraw(RD_FAST);
}

static void pf_poll_cur_doc(void) {
	if (pf_preview || pf_doc_pid > 0 || !safe_doc_id(pf_cur.id)) return;
	pf_cur_poll_ms = now_ms();
	char tmp[800], qid[240], path[320], qe[800], qo[900], cmd[2200];
	snprintf(tmp, sizeof(tmp), "%s/ocr/.doc.tmp", cs_home);
	url_encode(pf_cur.id, qid, sizeof(qid));
	snprintf(path, sizeof(path), "/docs/%s", qid);
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qo, sizeof(qo), tmp);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req GET %s %s", qe, path, qo);
	pf_doc_pid = spawn(cmd, pf_doc_polled, NULL);
}

static void pf_retry_done(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_doc_pid = 0;
	char tmp[800];
	snprintf(tmp, sizeof(tmp), "%s/ocr/.retry.tmp", cs_home);
	if (st == 0) {
		size_t len = 0;
		char *raw = slurp_file(tmp, 256 << 10, &len);
		unlink(tmp);
		OcrDoc upd;
		if (raw && parse_single_doc_json(raw, len, &upd)) {
			pf_cur = upd;
			pf_cur_err[0] = 0;
			free(pf_cur_md), pf_cur_md = NULL;
			rich_free(pf_cur_rich), pf_cur_rich = NULL;
			for (int i = 0; i < pf_ndocs; i++)
				if (!strcmp(pf_docs[i].id, upd.id)) pf_docs[i] = upd;
			save_cached_docs();
		}
		free(raw);
	} else {
		unlink(tmp);
		char msg[120];
		trim_line(out, msg, sizeof(msg));
		toast(msg[0] ? msg : "Retry failed");
	}
	if (top() == &papers_file_screen) redraw(RD_FAST);
}

static void pf_delete_done(int st, const char *out, void *ctx) {
	(void)ctx;
	pf_del_pid = 0;
	char tmp[800];
	snprintf(tmp, sizeof(tmp), "%s/ocr/.del.tmp", cs_home);
	unlink(tmp);
	if (st == 0) {
		drop_local_cache(pf_cur.id);
		int w = 0;
		for (int i = 0; i < pf_ndocs; i++)
			if (strcmp(pf_docs[i].id, pf_cur.id) != 0) pf_docs[w++] = pf_docs[i];
		pf_ndocs = w;
		save_cached_docs();
		if (top() == &papers_file_screen) pop();
		toast("Deleted");
	} else {
		char msg[120];
		trim_line(out, msg, sizeof(msg));
		toast(msg[0] ? msg : "Could not delete");
		if (top() == &papers_file_screen) redraw(RD_FAST);
	}
}

static void pf_confirm_delete(void *ctx) {
	(void)ctx;
	if (pf_preview) {
		int w = 0;
		for (int i = 0; i < pf_ndocs; i++)
			if (strcmp(pf_docs[i].id, pf_cur.id) != 0) pf_docs[w++] = pf_docs[i];
		pf_ndocs = w;
		if (top() == &papers_file_screen) pop();
		return;
	}
	if (pf_del_pid > 0 || !safe_doc_id(pf_cur.id)) return;
	char tmp[800], qid[240], path[320], qe[800], qo[900], cmd[2200];
	snprintf(tmp, sizeof(tmp), "%s/ocr/.del.tmp", cs_home);
	url_encode(pf_cur.id, qid, sizeof(qid));
	snprintf(path, sizeof(path), "/docs/%s", qid);
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qo, sizeof(qo), tmp);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req DELETE %s %s", qe, path, qo);
	pf_del_pid = spawn(cmd, pf_delete_done, NULL);
}

static int pf_md_has_text(const char *s) {
	if (!s) return 0;
	for (const char *p = s; *p; p++)
		if (!isspace((unsigned char)*p)) return 1;
	return 0;
}

static void pf_file_enter(void) {
	pf_cur_page = get_place(pf_cur.id);
	pf_cur_loading = 0;
	pf_cur_err[0] = 0;
	pf_cur_poll_ms = now_ms();
	free(pf_cur_md), pf_cur_md = NULL;
	rich_free(pf_cur_rich), pf_cur_rich = NULL;

	if (pf_preview) {
		if (!pf_cur.id[0]) pf_cur = PREVIEW_DOCS[0];
		pf_cur_md = strdup(PREVIEW_MD);
		pf_doc_layout();
		return;
	}
	if (!strcmp(pf_cur.state, "done")) {
		char mdp[800];
		ocr_md_path(pf_cur.id, mdp, sizeof(mdp));
		if (mdp[0] && exists(mdp)) {
			pf_cur_md = slurp_file(mdp, 8 << 20, NULL);
			pf_doc_layout();
		} else {
			pf_fetch_md();
		}
	} else {
		pf_poll_cur_doc();
	}
}

static void pf_file_leave(void) {
	if (pf_doc_pid > 0) { stop_child(pf_doc_pid, 150); pf_doc_pid = 0; }
	pf_cur_loading = 0;
	free(pf_cur_md), pf_cur_md = NULL;
	rich_free(pf_cur_rich), pf_cur_rich = NULL;
}

static void pf_file_tick(void) {
	if (pf_preview || pf_cur_loading || pf_doc_pid > 0) return;
	if ((!strcmp(pf_cur.state, "queued") || !strcmp(pf_cur.state, "running")) &&
	    now_ms() - pf_cur_poll_ms >= PF_POLL_MS) {
		pf_poll_cur_doc();
	}
}

static void pf_file_draw(void) {
	clear_screen(WHITE);
	const char *ttl = pf_cur.title[0] ? pf_cur.title : (pf_cur.filename[0] ? pf_cur.filename : "Document");
	int can_ask = !strcmp(pf_cur.state, "done") && pf_md_has_text(pf_cur_md);
	header(ttl, can_ask ? "Chat" : NULL, can_ask ? HOT_PF_ASK : 0);

	double body_w = DW - 2 * MARGIN;
	double mid = (PF_READ_TOP + PF_READ_BOT) / 2.0;

	if (!strcmp(pf_cur.state, "queued") || !strcmp(pf_cur.state, "running")) {
		char msg[120];
		if (!strcmp(pf_cur.state, "queued")) snprintf(msg, sizeof(msg), "Waiting in OCR queue\xe2\x80\xa6");
		else if (pf_cur.page_count > 0) snprintf(msg, sizeof(msg), "OCR'ing page %d of %d\xe2\x80\xa6", pf_cur.pages_done, pf_cur.page_count);
		else snprintf(msg, sizeof(msg), "Detecting layout\xe2\x80\xa6");
		text_box(SEMI, 13.0, MARGIN, mid - 54.0, body_w, 36.0, CENTRE, BLACK, msg);
		double frac = pf_cur.page_count > 0 ? (double)pf_cur.pages_done / (double)pf_cur.page_count : 0.10;
		if (frac < 0.06) frac = 0.06;
		progress_bar(MARGIN + 120.0, mid, body_w - 240.0, 18.0, frac);
		text_box(SANS, 9.8, MARGIN, mid + 30.0, body_w, 28.0, CENTRE, GRAY, "Two-stage GLM-OCR on ABVStudio");
	} else if (!strcmp(pf_cur.state, "failed")) {
		text_box(SEMI, 13.0, MARGIN, mid - 70.0, body_w, 34.0, CENTRE, BLACK, "OCR failed");
		text_wrap(SANS, 10.2, MARGIN + 60.0, mid - 24.0, body_w - 120.0, 3, 0, CENTRE, DARK,
			  pf_cur.error[0] ? pf_cur.error : "Unknown error");
		button(HOT_PF_RETRY, DW / 2.0 - 120.0, mid + 64.0, 240.0, 66.0, "Retry OCR", 1);
	} else if (pf_cur_loading) {
		text_box(SANS, 11.5, MARGIN, mid - 20.0, body_w, 36.0, CENTRE, GRAY, "Loading Markdown\xe2\x80\xa6");
	} else if (pf_cur_err[0]) {
		text_box(SEMI, 11.5, MARGIN, mid - 44.0, body_w, 34.0, CENTRE, DARK, pf_cur_err);
		button(HOT_PF_RETRY, DW / 2.0 - 120.0, mid + 8.0, 240.0, 66.0, "Retry", 1);
	} else if (pf_cur_md) {
		if (!pf_md_has_text(pf_cur_md)) {
			text_box(SANS, 11.5, MARGIN, mid - 20.0, body_w, 36.0, CENTRE, GRAY, "No text detected.");
		} else if (pf_cur_rich) {
			rich_draw(pf_cur_rich, pf_cur_page);
		}
	}

	hline(MARGIN, DW - MARGIN, PF_READ_BOT + 8.0, 1.0, LIGHT);
	double foot_y = DH - 70.0;
	if (!strcmp(pf_cur.state, "done") && pf_cur.page_count > 0) {
		char plab[40];
		snprintf(plab, sizeof(plab), "Pages (%d)", pf_cur.page_count);
		small_button(HOT_PF_PAGES, MARGIN, foot_y, 154.0, 54.0, plab, 0);
	}
	int pages = pf_cur_rich ? rich_pages(pf_cur_rich) : 1;
	if (pages > 1 && !strcmp(pf_cur.state, "done")) {
		double cx = DW / 2.0;
		if (pf_cur_page > 0) small_button(HOT_PREV, cx - 134.0, foot_y, 68.0, 54.0, "\xe2\x80\xb9", 0);
		char pg[32];
		snprintf(pg, sizeof(pg), "%d / %d", pf_cur_page + 1, pages);
		text_box(SEMI, 10.0, cx - 60.0, foot_y, 120.0, 54.0, CENTRE, DARK, pg);
		if (pf_cur_page + 1 < pages) small_button(HOT_NEXT, cx + 66.0, foot_y, 68.0, 54.0, "\xe2\x80\xba", 0);
	}
	/* Trash button off to the right side: always opens blurred confirmation card */
	double tx = DW - MARGIN - PF_TRASH_W;
	round_frame(tx, foot_y, PF_TRASH_W, 54.0, 14.0, 2.2, DARK);
	icon_trash(tx + PF_TRASH_W / 2.0, foot_y + 28.0, 26.0, DARK);
	hot_shape(HOT_PF_DEL, tx - 6.0, foot_y - 6.0, PF_TRASH_W + 12.0, 66.0, tx, foot_y, PF_TRASH_W, 54.0, 14.0);
}

static void pf_file_event(const Ev *e) {
	int pages = pf_cur_rich ? rich_pages(pf_cur_rich) : 1;
	int was_pg = pf_cur_page;
	if (pager_event(e, &pf_cur_page, pages, PG_POP)) {
		if (pf_cur_page != was_pg) set_place(pf_cur.id, pf_cur_page);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_PF_ASK && pf_md_has_text(pf_cur_md)) {
		char key[120], dir[800];
		int words = 0;
		snprintf(key, sizeof(key), "ocr-%s", pf_cur.id);
		const char *ttl = pf_cur.title[0] ? pf_cur.title : "OCR Document";
		if (chat_article_cache("ocr", key, ttl, "", "", pf_cur_md, dir, sizeof(dir), &words) == 0)
			chat_about_pick(dir, ttl);
		else
			toast("Could not prepare document for Blank Slate");
		return;
	}
	if (e->hot == HOT_PF_PAGES && pf_cur.page_count > 0) {
		push(&papers_file_pages_screen);
		return;
	}
	if (e->hot == HOT_PF_RETRY) {
		if (!strcmp(pf_cur.state, "failed")) {
			if (pf_doc_pid > 0 || !safe_doc_id(pf_cur.id)) return;
			drop_local_cache(pf_cur.id);
			char tmp[800], qid[240], path[320], body[80], qe[800], qb[140], qo[900], cmd[2400];
			snprintf(tmp, sizeof(tmp), "%s/ocr/.retry.tmp", cs_home);
			url_encode(pf_cur.id, qid, sizeof(qid));
			snprintf(path, sizeof(path), "/docs/%s/retry", qid);
			snprintf(body, sizeof(body), "{\"mode\":\"%s\"}", pf_cur.mode[0] ? pf_cur.mode : "two_stage");
			sh_quote(qe, sizeof(qe), self_exe);
			sh_quote(qb, sizeof(qb), body);
			sh_quote(qo, sizeof(qo), tmp);
			snprintf(cmd, sizeof(cmd), "exec %s ocr-req POST-JSON %s %s %s", qe, path, qb, qo);
			pf_doc_pid = spawn(cmd, pf_retry_done, NULL);
		} else {
			pf_fetch_md();
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot == HOT_PF_DEL) {
		ui_confirm(e->y, "Delete this OCR document?", "Removes it from ABVStudio and this slate.",
			   "Delete", pf_confirm_delete, NULL);
	}
}

Screen papers_file_screen = {
	.name = "papers_file",
	.enter = pf_file_enter,
	.leave = pf_file_leave,
	.tick = pf_file_tick,
	.draw = pf_file_draw,
	.event = pf_file_event,
};

/* ---- Screen 3: Original Toned Scan Page Viewer (`papers_file_pages_screen`) -------------------------------------- */
static void pf_load_scan_page(void);

static void pf_page_fetched(int st, const char *out, void *ctx) {
	int pnum = (int)(intptr_t)ctx;
	pf_pg_pid = 0;
	if (pf_img_idx + 1 != pnum) return;
	pf_img_loading = 0;
	char dst[800];
	ocr_page_path(pf_cur.id, pnum, dst, sizeof(dst));
	struct stat sb;
	if (st == 0 && dst[0] && stat(dst, &sb) == 0 && sb.st_size > 0) {
		snprintf(pf_img_path, sizeof(pf_img_path), "%s", dst);
		pf_img_err[0] = 0;
		gray_free(&pf_img_gray);
		double box_w = DW - 2 * MARGIN, box_h = PF_PAGER_Y - (HEADER_H + 12.0) - 12.0;
		pf_img_gray = image_load(pf_img_path, px(box_w), px(box_h));
		if (!pf_img_gray.px) snprintf(pf_img_err, sizeof(pf_img_err), "Page image unreadable");
	} else {
		trim_line(out, pf_img_err, sizeof(pf_img_err));
		if (!pf_img_err[0]) snprintf(pf_img_err, sizeof(pf_img_err), "Could not load page");
	}
	if (top() == &papers_file_pages_screen) redraw(RD_FAST);
}

static void pf_load_scan_page(void) {
	gray_free(&pf_img_gray);
	pf_img_path[0] = 0;
	pf_img_err[0] = 0;
	pf_img_loading = 0;
	if (pf_preview || !safe_doc_id(pf_cur.id)) return;
	if (pf_pg_pid > 0) { stop_child(pf_pg_pid, 100); pf_pg_pid = 0; }

	int pnum = pf_img_idx + 1;
	char dst[800];
	ocr_ensure_dirs();
	ocr_page_path(pf_cur.id, pnum, dst, sizeof(dst));
	struct stat sb;
	double box_w = DW - 2 * MARGIN, box_h = PF_PAGER_Y - (HEADER_H + 12.0) - 12.0;
	if (dst[0] && stat(dst, &sb) == 0 && sb.st_size > 0) {
		snprintf(pf_img_path, sizeof(pf_img_path), "%s", dst);
		pf_img_gray = image_load(pf_img_path, px(box_w), px(box_h));
		if (pf_img_gray.px) return;
	}
	pf_img_loading = 1;
	char qid[240], path[360], qe[800], qp[420], qo[900], cmd[2400];
	url_encode(pf_cur.id, qid, sizeof(qid));
	snprintf(path, sizeof(path), "/docs/%s/pages/%d.jpg?w=960&tone=%s&q=86",
		 qid, pnum, fb_color ? "color" : "eink");
	sh_quote(qe, sizeof(qe), self_exe);
	sh_quote(qp, sizeof(qp), path);
	sh_quote(qo, sizeof(qo), dst);
	snprintf(cmd, sizeof(cmd), "exec %s ocr-req GET %s %s", qe, qp, qo);
	pf_pg_pid = spawn(cmd, pf_page_fetched, (void *)(intptr_t)pnum);
}

static void pf_pages_enter(void) {
	pf_img_idx = 0;
	pf_load_scan_page();
}

static void pf_pages_leave(void) {
	if (pf_pg_pid > 0) { stop_child(pf_pg_pid, 150); pf_pg_pid = 0; }
	pf_img_loading = 0;
	gray_free(&pf_img_gray);
}

static void pf_pages_draw(void) {
	clear_screen(WHITE);
	int total = pf_cur.page_count > 0 ? pf_cur.page_count : 1;
	char htitle[64];
	snprintf(htitle, sizeof(htitle), "Page %d of %d", pf_img_idx + 1, total);
	header(htitle, "Text", HOT_BACK);

	double box_y = HEADER_H + 12.0;
	double box_h = PF_PAGER_Y - box_y - 12.0;
	double box_w = DW - 2 * MARGIN;

	if (pf_preview) {
		round_frame(MARGIN + 20.0, box_y + 10.0, box_w - 40.0, box_h - 20.0, 8.0, 2.0, GRAY);
		char demo[64];
		snprintf(demo, sizeof(demo), "Original scan \xc2\xb7 Page %d", pf_img_idx + 1);
		text_box(SEMI, 12.0, MARGIN, box_y + box_h / 2.0 - 20.0, box_w, 36.0, CENTRE, DARK, demo);
	} else if (pf_img_loading) {
		text_box(SANS, 11.5, MARGIN, box_y + box_h / 2.0 - 20.0, box_w, 36.0, CENTRE, GRAY, "Loading page\xe2\x80\xa6");
	} else if (pf_img_err[0]) {
		text_box(SANS, 11.0, MARGIN, box_y + box_h / 2.0 - 20.0, box_w, 36.0, CENTRE, DARK, pf_img_err);
	} else if (pf_img_gray.px) {
		double iw = pf_img_gray.w / U, ih = pf_img_gray.h / U;
		double ix = MARGIN + (box_w - iw) / 2.0, iy = box_y + (box_h - ih) / 2.0;
		image_draw(&pf_img_gray, (int)lround(X(ix)), (int)lround(Y(iy)));
		round_frame(ix - 1.0, iy - 1.0, iw + 2.0, ih + 2.0, 4.0, 1.5, LIGHT);
	}
	if (total > 1) pager(PF_PAGER_Y, pf_img_idx, total);
}

static void pf_pages_event(const Ev *e) {
	int total = pf_cur.page_count > 0 ? pf_cur.page_count : 1;
	int was = pf_img_idx;
	if (pager_event(e, &pf_img_idx, total, PG_POP)) {
		if (pf_img_idx != was && !pf_preview) {
			pf_load_scan_page();
			redraw(RD_FAST);
		}
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}

Screen papers_file_pages_screen = {
	.name = "papers_file_pages",
	.enter = pf_pages_enter,
	.leave = pf_pages_leave,
	.draw = pf_pages_draw,
	.event = pf_pages_event,
};

/* ---- Subcommand: `cyberslate ocr-req <OP> ...` (runs in child process via BearSSL/net.c) ------------------------- */
static void url_origin(const char *url, char *out, size_t n) {
	out[0] = 0;
	if (!url) return;
	while (*url == ' ') url++;
	const char *p = NULL;
	if (!strncmp(url, "https://", 8)) p = url + 8;
	else if (!strncmp(url, "http://", 7)) p = url + 7;
	else return;
	const char *end = p + strcspn(p, "/?# \t\r\n");
	size_t len = (size_t)(end - url);
	if (len == (size_t)(p - url) || len >= n) return;
	memcpy(out, url, len);
	out[len] = 0;
}

static int secret_env_get(const char *file, const char *key, char *out, size_t n) {
	char p[800];
	snprintf(p, sizeof(p), "%s/%s", secrets_dir(), file);
	return cfg_get(p, key, out, n) && out[0] != 0;
}

static int ocr_resolve_auth(char *base, size_t bn, char *key, size_t kn) {
	char u[400] = "", tmp[400] = "";
	if (!secret_env_get("llm.env", "STUDIO_URL", u, sizeof(u))) {
		if (secret_env_get("photos.env", "PHOTOS_URL", tmp, sizeof(tmp))) url_origin(tmp, u, sizeof(u));
		if (!u[0] && secret_env_get("storytime.env", "STORY_URL", tmp, sizeof(tmp))) url_origin(tmp, u, sizeof(u));
	}
	if (!u[0]) snprintf(u, sizeof(u), "%s", DEFAULT_STUDIO);
	size_t ul = strlen(u);
	while (ul > 0 && u[ul - 1] == '/') u[--ul] = 0;
	snprintf(base, bn, "%s/ocr", u);

	static const struct { const char *f, *k; } KEYS[] = {
		{"photos.env", "PHOTOS_KEY"},
		{"storytime.env", "STORY_KEY"},
		{"llm.env", "STUDIO_KEY"},
		{"llm.env", "API_KEY"},
		{"llm.env", "KEY"},
		{"voice.env", "API_KEY"},
	};
	key[0] = 0;
	for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++)
		if (secret_env_get(KEYS[i].f, KEYS[i].k, key, kn)) return 0;
	return -1;
}

static int ocr_http_call(const char *method, const char *base, const char *key, const char *subpath,
			 const char *extra_hdr, const char *body, size_t body_len, int timeout_ms,
			 const char *out_path, char *err_out, size_t err_n) {
	char url[1200], bhost[256], uhost[256];
	snprintf(url, sizeof(url), "%s%s", base, subpath);
	if (net_url_host(base, bhost, sizeof(bhost)) < 0 || net_url_host(url, uhost, sizeof(uhost)) < 0 ||
	    strcasecmp(bhost, uhost) != 0) {
		snprintf(err_out, err_n, "Refused off-origin OCR request");
		return -1;
	}
	char hdrs[1024];
	snprintf(hdrs, sizeof(hdrs), "Authorization: Bearer %s\r\n%s", key, extra_hdr ? extra_hdr : "");
	int status = 0;
	char nerr[160] = "";
	Http *h = http_open(method, url, hdrs, body, body_len, timeout_ms, &status, nerr, sizeof(nerr));
	memset(hdrs, 0, sizeof(hdrs));
	if (!h) {
		snprintf(err_out, err_n, "Can't reach ABVStudio");
		return -1;
	}

	char tmp[900];
	snprintf(tmp, sizeof(tmp), "%s.part", out_path);
	FILE *fp = fopen(tmp, "wb");
	if (!fp) {
		http_close(h);
		snprintf(err_out, err_n, "Cannot write local OCR cache");
		return -1;
	}
	char buf[16384], ebuf[1024] = "";
	size_t elen = 0;
	int r, bad = 0;
	while ((r = http_read(h, buf, sizeof(buf))) > 0) {
		if (fwrite(buf, 1, (size_t)r, fp) != (size_t)r) { bad = 1; break; }
		if (elen + 1 < sizeof(ebuf)) {
			size_t cp = (size_t)r < sizeof(ebuf) - 1 - elen ? (size_t)r : sizeof(ebuf) - 1 - elen;
			memcpy(ebuf + elen, buf, cp);
			elen += cp;
			ebuf[elen] = 0;
		}
	}
	fclose(fp);
	http_close(h);
	if (r < 0 || bad) {
		unlink(tmp);
		snprintf(err_out, err_n, "Connection interrupted");
		return -1;
	}
	if (status >= 200 && status < 300) {
		if (rename(tmp, out_path) != 0) {
			unlink(tmp);
			snprintf(err_out, err_n, "Cannot save OCR file");
			return -1;
		}
		return 0;
	}
	unlink(tmp);
	if (status == 401 || status == 403) {
		snprintf(err_out, err_n, "ABVStudio refused the key");
		return -1;
	}
	jtok t[128];
	int nt = json_parse(ebuf, elen, t, 128);
	if (nt >= 1 && t[0].type == J_OBJ) {
		int d = json_get(ebuf, t, 0, "detail");
		if (d >= 0 && t[d].type == J_STR) {
			json_str(ebuf, t, d, err_out, err_n);
			if (err_out[0]) return -1;
		}
	}
	snprintf(err_out, err_n, "ABVStudio error %d", status);
	return -1;
}

int papers_ocr_req_main(int argc, char **argv) {
	if (argc < 5) { printf("usage: ocr-req OP ...\n"); return 1; }
	const char *op = argv[2];
	char base[512], key[512], err[200] = "";
	if (ocr_resolve_auth(base, sizeof(base), key, sizeof(key)) < 0) {
		printf("No API key \xe2\x80\x94 set up ABVStudio in Providers\n");
		return 2;
	}
	int rc = -1;
	if (!strcmp(op, "GET") || !strcmp(op, "DELETE")) {
		rc = ocr_http_call(op, base, key, argv[3], NULL, NULL, 0, 45000, argv[4], err, sizeof(err));
	} else if (!strcmp(op, "POST-JSON") && argc >= 6) {
		rc = ocr_http_call("POST", base, key, argv[3], NULL, argv[4], strlen(argv[4]), 30000, argv[5], err, sizeof(err));
	} else if (!strcmp(op, "UPLOAD")) {
		const char *fpath = argv[3], *out_path = argv[4];
		struct stat sb;
		if (stat(fpath, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size <= 0) {
			memset(key, 0, sizeof(key));
			printf("File missing or empty\n");
			return 1;
		}
		if (sb.st_size > PF_UPLOAD_MAX) {
			memset(key, 0, sizeof(key));
			printf("File exceeds 200 MB\n");
			return 1;
		}
		const char *base_fn = strrchr(fpath, '/');
		base_fn = base_fn ? base_fn + 1 : fpath;
		if (sb.st_size <= PF_DIRECT_MAX) {
			size_t flen = 0;
			char *data = slurp_file(fpath, (size_t)PF_DIRECT_MAX + 1024, &flen);
			if (!data) { memset(key, 0, sizeof(key)); printf("Cannot read file\n"); return 1; }
			char qname[520], subpath[640];
			url_encode(base_fn, qname, sizeof(qname));
			snprintf(subpath, sizeof(subpath), "/docs?name=%s&mode=two_stage", qname);
			rc = ocr_http_call("POST", base, key, subpath, "Content-Type: application/octet-stream\r\n",
					   data, flen, 120000, out_path, err, sizeof(err));
			free(data);
		} else {
			/* Chunked upload (> 12 MB) */
			char *init_body = NULL, num[64], up_id[120] = "", qid[240], subpath[400];
			size_t bl = 0, bc = 0;
			json_put(&init_body, &bl, &bc, "{\"filename\":", 12);
			json_quote(&init_body, &bl, &bc, base_fn, strlen(base_fn));
			int nl = snprintf(num, sizeof(num), ",\"size\":%lld,\"mode\":\"two_stage\"}", (long long)sb.st_size);
			json_put(&init_body, &bl, &bc, num, (size_t)nl);
			rc = ocr_http_call("POST", base, key, "/uploads", NULL, init_body, bl, 30000, out_path, err, sizeof(err));
			free(init_body);
			if (rc == 0) {
				size_t rl = 0;
				char *raw = slurp_file(out_path, 65536, &rl);
				jtok t[64];
				int nt = raw ? json_parse(raw, rl, t, 64) : -1;
				int idk = (nt >= 1 && t[0].type == J_OBJ) ? json_get(raw, t, 0, "id") : -1;
				if (idk >= 0) json_str(raw, t, idk, up_id, sizeof(up_id));
				free(raw);
				if (!up_id[0]) { rc = -1; snprintf(err, sizeof(err), "Could not start chunked upload"); }
			}
			FILE *fp = rc == 0 ? fopen(fpath, "rb") : NULL;
			char *chunk = fp ? malloc((size_t)PF_CHUNK_BYTES) : NULL;
			if (rc == 0 && (!fp || !chunk)) { rc = -1; snprintf(err, sizeof(err), "Cannot read file"); }
			url_encode(up_id, qid, sizeof(qid));
			for (int part = 0; rc == 0; part++) {
				size_t got = fread(chunk, 1, (size_t)PF_CHUNK_BYTES, fp);
				if (got == 0) break;
				snprintf(subpath, sizeof(subpath), "/uploads/%s/parts/%d", qid, part);
				rc = ocr_http_call("PUT", base, key, subpath, "Content-Type: application/octet-stream\r\n",
						   chunk, got, 120000, out_path, err, sizeof(err));
			}
			free(chunk);
			if (fp) fclose(fp);
			if (rc == 0) {
				snprintf(subpath, sizeof(subpath), "/uploads/%s/commit", qid);
				rc = ocr_http_call("POST", base, key, subpath, NULL, "{}", 2, 60000, out_path, err, sizeof(err));
			}
		}
	} else {
		snprintf(err, sizeof(err), "Unknown ocr-req op");
	}
	memset(key, 0, sizeof(key));
	if (rc == 0) {
		printf("OK\n");
		return 0;
	}
	printf("%s\n", err[0] ? err : "OCR request failed");
	return 1;
}
