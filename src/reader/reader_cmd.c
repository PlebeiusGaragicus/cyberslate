/*
 * reader_cmd.c — the host harness (also usable on the device):
 *
 *   cyberslate reader-ingest BOOK [CACHE_DIR] ingest one book (EPUB, AZW3, MOBI) into CACHE_DIR/<sha256>/
 *                                          (nothing to do if it is there); the last lines say
 *                                          "sha256: …" and "cache: …"
 *   cyberslate reader-info CACHE_DIR          print meta, toc and the ingest log
 *   cyberslate paper-ingest DIR               an arXiv paper (DIR/info + DIR/source.html) → its book in DIR (latexml.c)
 *   cyberslate reader-page CACHE_DIR CH PAGE OUT.png
 *                                          lay out a chapter and draw one page
 *
 * CACHE_DIR defaults to $CYBERSLATE_HOME/cache/books (or /mnt/us/cyberslate/cache/books).
 * reader-page needs ui_init (it draws into the framebuffer); the others do not.
 */
#include "reader.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bearssl_hash.h"
#include "stb_image_write.h"

void reader_sha256_file(const char *path, char out[65]) {
	FILE *f = fopen(path, "rb");
	br_sha256_context ctx;
	br_sha256_init(&ctx);
	if (f) {
		unsigned char buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0) br_sha256_update(&ctx, buf, n);
		fclose(f);
	}
	unsigned char h[32];
	br_sha256_out(&ctx, h);
	for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]);
	out[64] = 0;
}

static const char *default_cache(void) {
	const char *h = getenv("CYBERSLATE_HOME");
	static char p[600];
	snprintf(p, sizeof(p), "%s/cache/books", h ? h : CS_DEFAULT_HOME);
	return p;
}

int reader_cmd_main(int argc, char **argv) {
	const char *cmd = argv[1];
	if (!strcmp(cmd, "reader-ingest")) {
		if (argc < 3) { fprintf(stderr, "usage: cyberslate reader-ingest EPUB [CACHE_DIR]\n"); return 2; }
		const char *cache = argc > 3 ? argv[3] : default_cache();
		char sha[65];
		reader_sha256_file(argv[2], sha);
		char out[1200];
		snprintf(out, sizeof(out), "%s/%s", cache, sha);
		char log[16384] = "", meta[1300];
		snprintf(meta, sizeof(meta), "%s/meta", out);
		FILE *m = fopen(meta, "r");
		int r = 0;
		if (m) fclose(m), printf("already ingested\n");   /* (the same file under another name) */
		else r = reader_ingest(argv[2], out, log, sizeof(log)), fputs(log, stdout);
		printf("sha256: %s\ncache: %s\n", sha, out);
		return r ? 1 : 0;
	}
	if (!strcmp(cmd, "paper-ingest")) {
		if (argc < 3) { fprintf(stderr, "usage: cyberslate paper-ingest DIR\n"); return 2; }
		static char log[32768];
		alarm(120);   /* (a pathological paper can't hang Papers: it gives up after 2 minutes) */
		int r = paper_ingest(argv[2], log, sizeof(log));
		fputs(log, stdout);
		return r ? 1 : 0;
	}
	if (!strcmp(cmd, "reader-info")) {
		if (argc < 3) { fprintf(stderr, "usage: cyberslate reader-info CACHE_DIR\n"); return 2; }
		char p[1400], buf[4096];
		snprintf(p, sizeof(p), "%s/meta", argv[2]);
		if (read_file(p, buf, sizeof(buf)) > 0) fputs(buf, stdout);
		snprintf(p, sizeof(p), "%s/toc", argv[2]);
		FILE *f = fopen(p, "r");
		if (f) {
			puts("--- toc (level chapter offset title) ---");
			while (fgets(buf, sizeof(buf), f)) {
				char *nl = strchr(buf, '\n');
				if (nl) *nl = 0;
				puts(buf);
			}
			fclose(f);
		}
		snprintf(p, sizeof(p), "%s/ingest.log", argv[2]);
		if (read_file(p, buf, sizeof(buf)) > 0) { puts("--- ingest.log ---"); fputs(buf, stdout); }
		return 0;
	}
	fprintf(stderr, "cyberslate: unknown reader command '%s'\n", cmd);
	return 2;
}

int reader_render_main(int argc, char **argv) {
	if (argc < 6) { fprintf(stderr, "usage: cyberslate reader-page CACHE_DIR CHAPTER PAGE OUT.png\n"); return 2; }
	char p[1400];
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", argv[2], atoi(argv[3]));
	Chapter *c = chapter_load(p);
	if (!c) { fprintf(stderr, "cyberslate: cannot load %s\n", p); return 1; }
	LayoutOpts o = {.pt = 10.5, .x = MARGIN, .w = DW - 2 * MARGIN, .top = MARGIN, .bottom = DH - MARGIN,
			.justify = 1, .serif = 1, .spacing = 1.24, .dir = argv[2], .hyphen = 1, .cols = 1};
	Layout *l = layout_chapter(c, &o);
	int page = atoi(argv[4]);
	layout_draw(l, page);
	int ok = stbi_write_png(argv[5], W, H, 1, fb, stride);
	printf("chapter %s: %d pages, %d words; drew page %d → %s (%s)\n", argv[3], layout_pages(l),
	       layout_words(l), page, argv[5], ok ? "ok" : "FAILED");
	layout_free(l);
	chapter_free(c);
	return ok ? 0 : 1;
}
