/*
 * papers_topics.c — the arXiv topics Papers follows (vibe code ticket #12, 2026-11-14, the user: "favorite paper topics
 * in Papers (expand the list to show **all** that arxiv has)"). Until then app_papers.c followed eight cs.* topics,
 * fixed; they're the default still.
 *
 *   ARXIV: every category on arxiv.org/category_taxonomy (fetched 2026-11-14: 155, of which 6 are another's alias,
 *   left out here: cs.NA = math.NA, cs.SY = eess.SY, math.IT = cs.IT, math.MP = math-ph, q-fin.EC = econ.GN,
 *   stat.TH = math.ST), in arXiv's 8 groups, names as arXiv has them in sentence case.
 *   Followed: config/papers-topics.txt, one id a line, in the order chosen; FOLLOW_MAX at most (Papers' topic bar and
 *   its "All my topics" query hold that many), at least one. No file: DEFAULT.
 *   papers_choose_screen (Papers' topic bar › Choose topics, or Apps › hold Papers › Topics): the 8 groups, each with
 *   how many of its topics are followed; a group: its topics, a switch each (9 a page). A change empties the "All my
 *   topics" cache (its query changed).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cfg.h"
#include "rossini.h"

typedef struct { const char *id, *name; int grp; } Cat;
static const char *const GROUPS[] = {"Computer science", "Economics", "Electrical engineering and systems science",
				     "Mathematics", "Physics", "Quantitative biology", "Quantitative finance", "Statistics"};
#define NGRP ((int)(sizeof(GROUPS) / sizeof(GROUPS[0])))
static const Cat ARXIV[] = {
	{"cs.AI", "Artificial intelligence", 0}, {"cs.AR", "Hardware architecture", 0}, {"cs.CC", "Computational complexity", 0},
	{"cs.CE", "Computational engineering, finance, and science", 0}, {"cs.CG", "Computational geometry", 0},
	{"cs.CL", "Computation and language", 0}, {"cs.CR", "Cryptography and security", 0},
	{"cs.CV", "Computer vision and pattern recognition", 0}, {"cs.CY", "Computers and society", 0}, {"cs.DB", "Databases", 0},
	{"cs.DC", "Distributed, parallel, and cluster computing", 0}, {"cs.DL", "Digital libraries", 0},
	{"cs.DM", "Discrete mathematics", 0}, {"cs.DS", "Data structures and algorithms", 0}, {"cs.ET", "Emerging technologies", 0},
	{"cs.FL", "Formal languages and automata theory", 0}, {"cs.GL", "General literature", 0}, {"cs.GR", "Graphics", 0},
	{"cs.GT", "Computer science and game theory", 0}, {"cs.HC", "Human\xe2\x80\x93" "computer interaction", 0},
	{"cs.IR", "Information retrieval", 0}, {"cs.IT", "Information theory", 0}, {"cs.LG", "Machine learning", 0},
	{"cs.LO", "Logic in computer science", 0}, {"cs.MA", "Multiagent systems", 0}, {"cs.MM", "Multimedia", 0},
	{"cs.MS", "Mathematical software", 0}, {"cs.NE", "Neural and evolutionary computing", 0},
	{"cs.NI", "Networking and internet architecture", 0}, {"cs.OH", "Other computer science", 0},
	{"cs.OS", "Operating systems", 0}, {"cs.PF", "Performance", 0}, {"cs.PL", "Programming languages", 0},
	{"cs.RO", "Robotics", 0}, {"cs.SC", "Symbolic computation", 0}, {"cs.SD", "Sound", 0}, {"cs.SE", "Software engineering", 0},
	{"cs.SI", "Social and information networks", 0},
	{"econ.EM", "Econometrics", 1}, {"econ.GN", "General economics", 1}, {"econ.TH", "Theoretical economics", 1},
	{"eess.AS", "Audio and speech processing", 2}, {"eess.IV", "Image and video processing", 2},
	{"eess.SP", "Signal processing", 2}, {"eess.SY", "Systems and control", 2},
	{"math.AC", "Commutative algebra", 3}, {"math.AG", "Algebraic geometry", 3}, {"math.AP", "Analysis of PDEs", 3},
	{"math.AT", "Algebraic topology", 3}, {"math.CA", "Classical analysis and ODEs", 3}, {"math.CO", "Combinatorics", 3},
	{"math.CT", "Category theory", 3}, {"math.CV", "Complex variables", 3}, {"math.DG", "Differential geometry", 3},
	{"math.DS", "Dynamical systems", 3}, {"math.FA", "Functional analysis", 3}, {"math.GM", "General mathematics", 3},
	{"math.GN", "General topology", 3}, {"math.GR", "Group theory", 3}, {"math.GT", "Geometric topology", 3},
	{"math.HO", "History and overview", 3}, {"math.KT", "K-theory and homology", 3}, {"math.LO", "Logic", 3},
	{"math.MG", "Metric geometry", 3}, {"math.NA", "Numerical analysis", 3}, {"math.NT", "Number theory", 3},
	{"math.OA", "Operator algebras", 3}, {"math.OC", "Optimization and control", 3}, {"math.PR", "Probability", 3},
	{"math.QA", "Quantum algebra", 3}, {"math.RA", "Rings and algebras", 3}, {"math.RT", "Representation theory", 3},
	{"math.SG", "Symplectic geometry", 3}, {"math.SP", "Spectral theory", 3}, {"math.ST", "Statistics theory", 3},
	{"astro-ph.CO", "Cosmology and nongalactic astrophysics", 4}, {"astro-ph.EP", "Earth and planetary astrophysics", 4},
	{"astro-ph.GA", "Astrophysics of galaxies", 4}, {"astro-ph.HE", "High energy astrophysical phenomena", 4},
	{"astro-ph.IM", "Instrumentation and methods for astrophysics", 4}, {"astro-ph.SR", "Solar and stellar astrophysics", 4},
	{"cond-mat.dis-nn", "Disordered systems and neural networks", 4}, {"cond-mat.mes-hall", "Mesoscale and nanoscale physics", 4},
	{"cond-mat.mtrl-sci", "Materials science", 4}, {"cond-mat.other", "Other condensed matter", 4},
	{"cond-mat.quant-gas", "Quantum gases", 4}, {"cond-mat.soft", "Soft condensed matter", 4},
	{"cond-mat.stat-mech", "Statistical mechanics", 4}, {"cond-mat.str-el", "Strongly correlated electrons", 4},
	{"cond-mat.supr-con", "Superconductivity", 4}, {"gr-qc", "General relativity and quantum cosmology", 4},
	{"hep-ex", "High energy physics: experiment", 4}, {"hep-lat", "High energy physics: lattice", 4},
	{"hep-ph", "High energy physics: phenomenology", 4}, {"hep-th", "High energy physics: theory", 4},
	{"math-ph", "Mathematical physics", 4}, {"nlin.AO", "Adaptation and self-organizing systems", 4},
	{"nlin.CD", "Chaotic dynamics", 4}, {"nlin.CG", "Cellular automata and lattice gases", 4},
	{"nlin.PS", "Pattern formation and solitons", 4}, {"nlin.SI", "Exactly solvable and integrable systems", 4},
	{"nucl-ex", "Nuclear experiment", 4}, {"nucl-th", "Nuclear theory", 4}, {"physics.acc-ph", "Accelerator physics", 4},
	{"physics.ao-ph", "Atmospheric and oceanic physics", 4}, {"physics.app-ph", "Applied physics", 4},
	{"physics.atm-clus", "Atomic and molecular clusters", 4}, {"physics.atom-ph", "Atomic physics", 4},
	{"physics.bio-ph", "Biological physics", 4}, {"physics.chem-ph", "Chemical physics", 4},
	{"physics.class-ph", "Classical physics", 4}, {"physics.comp-ph", "Computational physics", 4},
	{"physics.data-an", "Data analysis, statistics and probability", 4}, {"physics.ed-ph", "Physics education", 4},
	{"physics.flu-dyn", "Fluid dynamics", 4}, {"physics.gen-ph", "General physics", 4}, {"physics.geo-ph", "Geophysics", 4},
	{"physics.hist-ph", "History and philosophy of physics", 4}, {"physics.ins-det", "Instrumentation and detectors", 4},
	{"physics.med-ph", "Medical physics", 4}, {"physics.optics", "Optics", 4}, {"physics.plasm-ph", "Plasma physics", 4},
	{"physics.pop-ph", "Popular physics", 4}, {"physics.soc-ph", "Physics and society", 4},
	{"physics.space-ph", "Space physics", 4}, {"quant-ph", "Quantum physics", 4},
	{"q-bio.BM", "Biomolecules", 5}, {"q-bio.CB", "Cell behavior", 5}, {"q-bio.GN", "Genomics", 5},
	{"q-bio.MN", "Molecular networks", 5}, {"q-bio.NC", "Neurons and cognition", 5}, {"q-bio.OT", "Other quantitative biology", 5},
	{"q-bio.PE", "Populations and evolution", 5}, {"q-bio.QM", "Quantitative methods", 5}, {"q-bio.SC", "Subcellular processes", 5},
	{"q-bio.TO", "Tissues and organs", 5},
	{"q-fin.CP", "Computational finance", 6}, {"q-fin.GN", "General finance", 6}, {"q-fin.MF", "Mathematical finance", 6},
	{"q-fin.PM", "Portfolio management", 6}, {"q-fin.PR", "Pricing of securities", 6}, {"q-fin.RM", "Risk management", 6},
	{"q-fin.ST", "Statistical finance", 6}, {"q-fin.TR", "Trading and market microstructure", 6},
	{"stat.AP", "Applications", 7}, {"stat.CO", "Computation", 7}, {"stat.ME", "Methodology", 7}, {"stat.ML", "Machine learning", 7},
	{"stat.OT", "Other statistics", 7},
};
#define NCAT ((int)(sizeof(ARXIV) / sizeof(ARXIV[0])))
static const char *const DEFAULT[] = {"cs.AI", "cs.LG", "cs.IR", "cs.RO", "cs.MA", "cs.CR", "cs.HC", "cs.SI"};

const char *papers_cat_name(const char *id) {
	for (int i = 0; i < NCAT; i++)
		if (!strcmp(ARXIV[i].id, id)) return ARXIV[i].name;
	return NULL;
}
static int cat_at(const char *id) {
	for (int i = 0; i < NCAT; i++)
		if (!strcmp(ARXIV[i].id, id)) return i;
	return -1;
}

/* ---- followed (config/papers-topics.txt) ------------------------------------------------------------------------- */
static char fol[FOLLOW_MAX][24];
static int nfol = -1;
int papers_topics_rev;   /* +1 at each change: Papers builds its topics again */
static void fpath(char *p, size_t n) { cfg_path(p, n, "papers-topics.txt"); }
static void load(void) {
	char p[700], b[2048];
	if (nfol >= 0) return;
	nfol = 0;
	fpath(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) > 0)
		for (char *l = strtok(b, "\n"); l && nfol < FOLLOW_MAX; l = strtok(NULL, "\n")) {
			l[strcspn(l, "\r \t")] = 0;
			if (cat_at(l) >= 0) snprintf(fol[nfol++], sizeof(fol[0]), "%s", l);
		}
	if (!nfol)
		for (size_t k = 0; k < sizeof(DEFAULT) / sizeof(DEFAULT[0]); k++) snprintf(fol[nfol++], sizeof(fol[0]), "%s", DEFAULT[k]);
}
int papers_followed(char out[][24], int max) {
	load();
	int n = nfol < max ? nfol : max;
	for (int i = 0; i < n; i++) memcpy(out[i], fol[i], sizeof(fol[0]));
	return n;
}
static int following(const char *id) {
	load();
	for (int i = 0; i < nfol; i++)
		if (!strcmp(fol[i], id)) return 1;
	return 0;
}
static void save(void) {
	char p[700], b[FOLLOW_MAX * 26 + 4] = "", c[700];
	for (int i = 0; i < nfol; i++) snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s\n", fol[i]);
	snprintf(c, sizeof(c), "%s/config", kapps_home);
	mkdir(c, 0755);
	fpath(p, sizeof(p));
	write_file(p, b);
	for (int k = 0; k < 100; k++) {   /* ("All my topics": another query now) */
		snprintf(c, sizeof(c), "%s/cache/papers/all.%d.xml", kapps_home, k);
		if (unlink(c) != 0) break;
	}
	papers_topics_rev++;
}
/* turn ID on or off; 0 done, else why not (FOLLOW_MAX at most, at least one) */
static const char *toggle(const char *id) {
	load();
	for (int i = 0; i < nfol; i++)
		if (!strcmp(fol[i], id)) {
			if (nfol == 1) return "Papers needs at least one topic: follow another first.";
			memmove(fol[i], fol[i + 1], sizeof(fol[0]) * (size_t)(nfol - i - 1));
			nfol--;
			save();
			logm("papers: no longer following %s", id);
			return NULL;
		}
	if (nfol >= FOLLOW_MAX) return "24 topics at most: turn one off first.";
	snprintf(fol[nfol++], sizeof(fol[0]), "%s", id);
	save();
	logm("papers: following %s", id);
	return NULL;
}

/* ---- the screen ----------------------------------------------------------------------------------------------------- */
#define ROW 78.0
#define PER 9
#define TOP_Y (HEADER_H + 4)
enum { HOT_ROW0 = 100 };
static int grp = -1, pg, ingrp[NCAT], ning;
static char note[120];
static double note_until;
static int group_count(int g) {
	int n = 0;
	for (int i = 0; i < NCAT; i++) n += ARXIV[i].grp == g && following(ARXIV[i].id);
	return n;
}
static void group_list(void) {
	ning = 0;
	for (int i = 0; i < NCAT; i++)
		if (ARXIV[i].grp == grp) ingrp[ning++] = i;
}
static int pages(void) { return grp < 0 ? 1 : (ning + PER - 1) / PER; }
static void choose_draw(void) {
	clear_screen(WHITE);
	load();
	header(grp < 0 ? "Topics" : GROUPS[grp], NULL, 0);
	double y = TOP_Y, w = DW - 2 * MARGIN;
	if (grp < 0) {
		char s[160];
		snprintf(s, sizeof(s), "Following %d of %d at most. Every arXiv category, by group:", nfol, FOLLOW_MAX);
		text_box(SANS, 9, MARGIN, y + 6, w, 50, LEFT, DARK, s);
		y += 60;
		for (int g = 0; g < NGRP; g++, y += ROW) {
			int n = group_count(g);
			char c[32] = "";
			if (n) snprintf(c, sizeof(c), "%d followed", n);
			text_box(n ? SEMI : SANS, 10.5, MARGIN, y, w - (n ? 200 : 40), ROW, LEFT, BLACK, GROUPS[g]);
			text_box(SANS, 9, DW - MARGIN - 210, y, 180, ROW, RIGHT, DARK, c);
			text_box(SEMI, 12, DW - MARGIN - 26, y, 26, ROW, RIGHT, BLACK, "\xe2\x80\xba");
			hot(HOT_ROW0 + g, MARGIN - 12, y + 3, w + 24, ROW - 6, 14);
			hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
		}
		char f[FOLLOW_MAX * 26 + 40] = "Now: ";
		for (int i = 0; i < nfol; i++) snprintf(f + strlen(f), sizeof(f) - strlen(f), "%s%s", i ? ", " : "", fol[i]);
		text_wrap(SANS, 8.5, MARGIN, y + 14, w, 7, 0, LEFT, GRAY, f);
	} else {
		if (pg >= pages()) pg = pages() - 1;
		for (int k = pg * PER; k < ning && k < (pg + 1) * PER; k++, y += ROW) {
			const Cat *c = &ARXIV[ingrp[k]];
			int on = following(c->id);
			double tw = w - SWITCH_W - 20;
			char nm[120];
			snprintf(nm, sizeof(nm), "%s", c->name);
			fit_text(nm, sizeof(nm), SEMI, 10.5, tw);
			text_box(on ? SEMI : SANS, 10.5, MARGIN, y + 4, tw, 40, LEFT, BLACK, nm);
			text_box(SANS, 8.5, MARGIN, y + 40, tw, 32, LEFT, GRAY, c->id);
			switch_pill(DW - MARGIN - SWITCH_W, y + (ROW - SWITCH_H) / 2, on, BLACK);
			hot(HOT_ROW0 + k, MARGIN - 12, y + 3, w + 24, ROW - 6, 14);
			hline(MARGIN, DW - MARGIN, y + ROW, 1.5, LIGHT);
		}
		if (pages() > 1) pager(DH - 76, pg, pages());
	}
	if (note[0] && now_ms() < note_until) {
		double ny = DH - 76 - 90;
		round_rect(MARGIN, ny, w, 76, 16, BLACK);
		text_box(SEMI, 9.5, MARGIN + 16, ny, w - 32, 76, CENTRE, WHITE, note);
	}
}
static void back(void) {
	if (grp >= 0) grp = -1, pg = 0, redraw(RD_FAST);
	else pop();
}
static void choose_event(const Ev *e) {
	if (grp >= 0 && pager_event(e, &pg, pages(), 0)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { back(); return; }
	int k = e->hot - HOT_ROW0;
	if (grp < 0 && k >= 0 && k < NGRP) {
		grp = k, pg = 0, note[0] = 0;
		group_list();
		redraw(RD_FAST);
	} else if (grp >= 0 && k >= 0 && k < ning) {
		const char *why = toggle(ARXIV[ingrp[k]].id);
		if (why) snprintf(note, sizeof(note), "%s", why), note_until = now_ms() + 4000;
		else note[0] = 0;
		redraw(RD_FAST);
	}
}
static void choose_tick(void) {
	if (note[0] && now_ms() >= note_until) note[0] = 0, redraw(RD_FAST);
}
static void choose_enter(void) { grp = -1, pg = 0, note[0] = 0, nfol = -1; }
Screen papers_choose_screen = {.name = "papers_choose", .enter = choose_enter, .draw = choose_draw, .event = choose_event,
			       .tick = choose_tick};
