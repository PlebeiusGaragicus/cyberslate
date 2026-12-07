/*
 * latexml.c — an arXiv paper as a book for the Reader and BookChat (the Kindle Basic 2024's Papers, 2026-10-31).
 *
 * arxiv.org/html/<id> is LaTeXML's HTML of the paper's LaTeX: <article class="ltx_document"> holding the abstract
 * (div.ltx_abstract), the sections (section.ltx_section / .ltx_appendix / .ltx_bibliography, subsections inside),
 * paragraphs (div.ltx_para > p.ltx_p), display equations (table.ltx_equation / .ltx_equationgroup: a row each, its
 * number in an eqno cell), figures and tables (figure.ltx_figure / .ltx_table: a figcaption, a table.ltx_tabular),
 * lists (li.ltx_item, its span.ltx_tag the bullet or number), footnotes (span.ltx_note.ltx_role_footnote),
 * theorems and proofs (a run-in h6 title), listings (div.ltx_listingline) and the math (<math alttext="LaTeX">).
 *
 * paper_ingest(DIR): DIR/info (key=value lines the Papers app wrote from arXiv's API: id, title, authors,
 * published, primary, cats, comment, abstract) and DIR/source.html when arXiv has one → in DIR the Reader's book
 * (meta with kind=paper, toc, ch/NNNN.blk: chapter 1 the title, authors and abstract, then one per section,
 * appendix and the references) and paper.md: the whole text as the Agent reads it (Markdown, the math as LaTeX
 * in $…$ and $$…$$, figures by their captions; the references left out, bib_left_out), which llm.c sends in full
 * with each question. No HTML (arXiv
 * couldn't convert the paper): the abstract alone (meta html=0).
 *
 * The math for reading (tex_to_text): the LaTeX as text: Greek letters and symbols (those IBM Plex lacks come
 * from text.c's fallback font), x^{2} and x_{i} as superscript and subscript runs, \frac{a}{b} → a/b, \sqrt → √,
 * \mathbb{R} → ℝ, letters italic; an unknown command keeps its name. tex_to_plain and tex_inline(…, 0): the
 * same without style marks, superscripts as ² or ^(…) (titles and abstracts outside the Reader).
 */
#include "reader.h"
#include "xml.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- strings ------------------------------------------------------------------------------------------------- */
typedef struct { char *s; size_t n, c; } S;
static void sput(S *b, const char *s, size_t n) {
	if (b->n + n + 1 > b->c) {
		b->c = (b->n + n + 1) * 2 + 64;
		b->s = realloc(b->s, b->c);
	}
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}
static void sputs(S *b, const char *s) { sput(b, s, strlen(s)); }
static void sputc(S *b, char c) { sput(b, &c, 1); }
static char *sdone(S *b) { return b->s ? b->s : strdup(""); }   /* (takes it) */

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

/* ---- LaTeX math → text ----------------------------------------------------------------------------------------- */
typedef struct { const char *name, *out; } Sym;
static const Sym GREEK[] = {
	{"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"}, {"epsilon", "ε"}, {"varepsilon", "ε"},
	{"zeta", "ζ"}, {"eta", "η"}, {"theta", "θ"}, {"vartheta", "ϑ"}, {"iota", "ι"}, {"kappa", "κ"},
	{"lambda", "λ"}, {"mu", "μ"}, {"nu", "ν"}, {"xi", "ξ"}, {"omicron", "ο"}, {"pi", "π"}, {"varpi", "ϖ"},
	{"rho", "ρ"}, {"varrho", "ϱ"}, {"sigma", "σ"}, {"varsigma", "ς"}, {"tau", "τ"}, {"upsilon", "υ"},
	{"phi", "φ"}, {"varphi", "φ"}, {"chi", "χ"}, {"psi", "ψ"}, {"omega", "ω"}, {"Gamma", "Γ"}, {"Delta", "Δ"},
	{"Theta", "Θ"}, {"Lambda", "Λ"}, {"Xi", "Ξ"}, {"Pi", "Π"}, {"Sigma", "Σ"}, {"Upsilon", "Υ"}, {"Phi", "Φ"},
	{"Psi", "Ψ"}, {"Omega", "Ω"}, {"varGamma", "Γ"}, {"varDelta", "Δ"}, {"varTheta", "Θ"}, {"varLambda", "Λ"},
	{"varPi", "Π"}, {"varSigma", "Σ"}, {"varPhi", "Φ"}, {"varPsi", "Ψ"}, {"varOmega", "Ω"}, {"eps", "ε"},
	{"veps", "ε"}, {NULL, NULL},
};
static const Sym RELS[] = {   /* spaced on both sides */
	{"leq", "≤"}, {"le", "≤"}, {"leqslant", "≤"}, {"geq", "≥"}, {"ge", "≥"}, {"geqslant", "≥"}, {"neq", "≠"},
	{"ne", "≠"}, {"approx", "≈"}, {"equiv", "≡"}, {"sim", "∼"}, {"simeq", "≃"}, {"cong", "≅"}, {"propto", "∝"},
	{"in", "∈"}, {"notin", "∉"}, {"ni", "∋"}, {"subset", "⊂"}, {"subseteq", "⊆"}, {"subsetneq", "⊊"},
	{"supset", "⊃"}, {"supseteq", "⊇"}, {"ll", "≪"}, {"gg", "≫"}, {"prec", "≺"}, {"succ", "≻"}, {"preceq", "⪯"},
	{"succeq", "⪰"}, {"to", "→"}, {"rightarrow", "→"}, {"longrightarrow", "⟶"}, {"leftarrow", "←"},
	{"gets", "←"}, {"longleftarrow", "⟵"}, {"leftrightarrow", "↔"}, {"Rightarrow", "⇒"}, {"implies", "⇒"},
	{"Longrightarrow", "⟹"}, {"Leftarrow", "⇐"}, {"impliedby", "⇐"}, {"Leftrightarrow", "⇔"}, {"iff", "⇔"},
	{"mapsto", "↦"}, {"longmapsto", "⟼"}, {"mid", "∣"}, {"nmid", "∤"}, {"parallel", "∥"}, {"perp", "⊥"},
	{"models", "⊨"}, {"vdash", "⊢"}, {"dashv", "⊣"}, {"coloneqq", "≔"}, {"coloneq", "≔"}, {"eqqcolon", "≕"},
	{"triangleq", "≜"}, {"doteq", "≐"}, {"asymp", "≍"}, {"uparrow", "↑"}, {"downarrow", "↓"}, {"Uparrow", "⇑"},
	{"Downarrow", "⇓"}, {"hookrightarrow", "↪"}, {"rightharpoonup", "⇀"}, {"rightleftharpoons", "⇌"},
	{"nearrow", "↗"}, {"searrow", "↘"}, {"lesssim", "≲"}, {"gtrsim", "≳"}, {"approxeq", "≊"}, {"leftrightarrows", "⇆"},
	{"sqsubseteq", "⊑"}, {"sqsupseteq", "⊒"}, {"vDash", "⊨"}, {"Vdash", "⊩"}, {"nsim", "≁"}, {"neg", "¬"},
	{NULL, NULL},
};
static const Sym BINS[] = {   /* spaced when between two operands */
	{"pm", "±"}, {"mp", "∓"}, {"times", "×"}, {"cdot", "·"}, {"div", "÷"}, {"circ", "∘"}, {"oplus", "⊕"},
	{"ominus", "⊖"}, {"otimes", "⊗"}, {"odot", "⊙"}, {"cup", "∪"}, {"cap", "∩"}, {"setminus", "∖"},
	{"wedge", "∧"}, {"land", "∧"}, {"vee", "∨"}, {"lor", "∨"}, {"ast", "∗"}, {"star", "⋆"}, {"bullet", "•"},
	{"uplus", "⊎"}, {"sqcup", "⊔"}, {"sqcap", "⊓"}, {"diamond", "⋄"}, {"triangleleft", "◁"},
	{"triangleright", "▷"}, {"bigtriangleup", "△"}, {"wr", "≀"}, {"amalg", "⨿"}, {"dotplus", "∔"},
	{"boxplus", "⊞"}, {"boxtimes", "⊠"}, {"cdotp", "·"}, {"centerdot", "·"}, {NULL, NULL},
};
static const Sym ORDS[] = {   /* operands and big operators: as they are */
	{"infty", "∞"}, {"partial", "∂"}, {"nabla", "∇"}, {"forall", "∀"}, {"exists", "∃"}, {"nexists", "∄"},
	{"lnot", "¬"}, {"emptyset", "∅"}, {"varnothing", "∅"}, {"ell", "ℓ"}, {"hbar", "ℏ"}, {"Re", "ℜ"},
	{"Im", "ℑ"}, {"aleph", "ℵ"}, {"wp", "℘"}, {"top", "⊤"}, {"bot", "⊥"}, {"angle", "∠"}, {"triangle", "△"},
	{"Box", "□"}, {"square", "□"}, {"blacksquare", "■"}, {"checkmark", "✓"}, {"dagger", "†"}, {"ddagger", "‡"},
	{"prime", "′"}, {"degree", "°"}, {"cdots", "⋯"}, {"ldots", "…"}, {"dots", "…"}, {"dotsc", "…"}, {"dotsb", "⋯"},
	{"vdots", "⋮"}, {"ddots", "⋱"}, {"lbrace", "{"}, {"rbrace", "}"}, {"langle", "⟨"}, {"rangle", "⟩"},
	{"lfloor", "⌊"}, {"rfloor", "⌋"}, {"lceil", "⌈"}, {"rceil", "⌉"}, {"vert", "|"}, {"Vert", "‖"},
	{"lvert", "|"}, {"rvert", "|"}, {"lVert", "‖"}, {"rVert", "‖"}, {"backslash", "\\"}, {"sum", "∑"},
	{"prod", "∏"}, {"coprod", "∐"}, {"int", "∫"}, {"iint", "∬"}, {"iiint", "∭"}, {"oint", "∮"}, {"bigcup", "⋃"},
	{"bigcap", "⋂"}, {"bigoplus", "⨁"}, {"bigotimes", "⨂"}, {"bigodot", "⨀"}, {"bigvee", "⋁"},
	{"bigwedge", "⋀"}, {"bigsqcup", "⨆"}, {"biguplus", "⨄"}, {"S", "§"}, {"P", "¶"}, {"copyright", "©"},
	{"pounds", "£"}, {"euro", "€"}, {"natural", "♮"}, {"sharp", "♯"}, {"flat", "♭"}, {"clubsuit", "♣"},
	{"heartsuit", "♡"}, {"spadesuit", "♠"}, {"diamondsuit", "♢"}, {"surd", "√"}, {"imath", "ı"}, {"jmath", "ȷ"},
	{"circledast", "⊛"}, {"lozenge", "◊"}, {"mho", "℧"}, {"complement", "∁"}, {"beth", "ℶ"}, {"Finv", "Ⅎ"},
	{"R", "ℝ"}, {"N", "ℕ"}, {"Z", "ℤ"}, {"Q", "ℚ"}, {"C", "ℂ"}, {"textdegree", "°"}, {"textbullet", "•"},
	{"textendash", "–"}, {"textemdash", "—"}, {"textasciitilde", "~"}, {"textbar", "|"}, {NULL, NULL},
};
static const char *FUNCS[] = {   /* upright, a space before an operand after them */
	"log", "ln", "lg", "exp", "sin", "cos", "tan", "sec", "csc", "cot", "arcsin", "arccos", "arctan", "sinh",
	"cosh", "tanh", "coth", "max", "min", "sup", "inf", "lim", "liminf", "limsup", "arg", "argmax", "argmin",
	"det", "dim", "ker", "deg", "gcd", "lcm", "hom", "Pr", "tr", "Tr", "rank", "diag", "sgn", "sign", "var",
	"Var", "cov", "Cov", "softmax", "erf", "poly", "polylog", "KL", NULL,
};
static const char *find(const Sym *t, const char *n) {
	for (int i = 0; t[i].name; i++)
		if (!strcmp(t[i].name, n)) return t[i].out;
	return NULL;
}
static int is_func(const char *n) {
	for (int i = 0; FUNCS[i]; i++)
		if (!strcmp(FUNCS[i], n)) return 1;
	return 0;
}

typedef struct {
	S *o;
	char style;     /* the style last written ('r' at the start) */
	int sup;        /* 0 the base line, 1 superscript, 2 subscript */
	int font;       /* 0 math (Latin letters italic), 1 upright (\mathrm, \text, functions), 2 bold, 3 double-struck */
	int text;       /* text mode (\text{…}): spaces kept */
	int display;    /* \\ breaks the line */
	int operand;    /* what was written last is an operand (a binary operator after it gets spaces) */
	int space;      /* a space is due before the next thing */
	int fn;         /* a function name was written: a space before an operand that follows */
	int marks;      /* write style marks (else plain) */
	const char *amp, *row;   /* the current environment's & and \\ */
	int depth;
	int outer_space;   /* (a fork's buffer, while empty: whether its parent's text ends in a space) */
} Tx;

static void tx_mark(Tx *t, char st) {
	if (!t->marks || st == t->style) return;
	sputc(t->o, '\x1f');
	sputc(t->o, st);
	t->style = st;
}
static int last_is_space(Tx *t) { return !t->o->n ? t->outer_space : t->o->s[t->o->n - 1] == ' ' || t->o->s[t->o->n - 1] == '\x1e'; }
static void tx_space(Tx *t) {
	if (t->sup) return;   /* (none inside super- and subscripts) */
	t->space = 1;
}
/* write S (UTF-8): LETTER = an operand that takes the math font (a Latin letter) */
static void tx_put(Tx *t, const char *s, int letter, int operand) {
	if (!*s) return;
	if (t->fn && operand && !strchr("([)]},.;:|!'", *s)) t->space = 1;
	t->fn = 0;
	char st = t->sup == 1 ? 's' : t->sup == 2 ? 'u' : t->font == 2 ? 'b' : letter && t->font == 0 && !t->text ? 'i' : 'r';
	int sp = t->space && !last_is_space(t);   /* (an empty buffer: last_is_space says what its parent ends in) */
	if (sp && (st == 's' || st == 'u')) sputc(t->o, ' ');   /* (a space before a script stays outside it) */
	tx_mark(t, st);
	if (sp && st != 's' && st != 'u') sputc(t->o, ' ');   /* (… and after one, too: it goes with what follows) */
	t->space = 0;
	sputs(t->o, s);
	t->operand = operand;
}
static void tx_rel(Tx *t, const char *s) {
	tx_space(t);
	tx_put(t, s, 0, 0);
	tx_space(t);
}
static void tx_bin(Tx *t, const char *s) {
	if (t->operand) {
		tx_space(t);
		tx_put(t, s, 0, 0);
		tx_space(t);
	} else tx_put(t, s, 0, 0);   /* (unary: −x) */
}

/* the next argument: a {group} (its inside), a \command, or one character; 0 = none */
static int tx_arg(const char **p, const char *end, const char **gs, const char **ge) {
	const char *s = *p;
	while (s < end && isspace((unsigned char)*s)) s++;
	if (s >= end || *s == '}') return 0;
	if (*s == '{') {
		int d = 0;
		const char *q = s;
		for (; q < end; q++) {
			if (*q == '\\' && q + 1 < end) { q++; continue; }
			if (*q == '{') d++;
			else if (*q == '}' && --d == 0) break;
		}
		*gs = s + 1, *ge = q < end ? q : end;
		*p = q < end ? q + 1 : end;
		return 1;
	}
	if (*s == '\\' && s + 1 < end) {
		const char *q = s + 1;
		if (isalpha((unsigned char)*q))
			while (q < end && isalpha((unsigned char)*q)) q++;
		else q++;
		*gs = s, *ge = q, *p = q;
		return 1;
	}
	int l = utf8_len((unsigned char)*s);
	*gs = s, *ge = s + l > end ? end : s + l, *p = *ge;
	return 1;
}
/* an optional [argument] */
static int tx_opt(const char **p, const char *end, const char **gs, const char **ge) {
	const char *s = *p;
	while (s < end && isspace((unsigned char)*s)) s++;
	if (s >= end || *s != '[') return 0;
	const char *q = strchr(s, ']');
	if (!q || q >= end) return 0;
	*gs = s + 1, *ge = q, *p = q + 1;
	return 1;
}
static void tx_seq(Tx *t, const char *s, const char *end);
static void tx_group(Tx *t, const char *gs, const char *ge) {   /* a sub-formula, as an operand */
	if (++t->depth > 40) { t->depth--; return; }   /* (pathological nesting) */
	tx_seq(t, gs, ge);
	t->depth--;
}
/* render a group into a string of its own (to look at before writing): same state, its own buffer */
static char *tx_aside(Tx *t, const char *gs, const char *ge, int marks) {
	S b = {0};
	Tx u = *t;
	u.o = &b, u.style = 0, u.space = 0, u.fn = 0, u.operand = 0, u.marks = marks;
	tx_group(&u, gs, ge);
	return sdone(&b);
}
/* render a group once into a buffer of its own, as T would carry on (looked at, then joined: rendering it twice,
 * once to look, made nested \frac exponential: the review, 2026-10-31) */
static void tx_fork(Tx *t, Tx *u, S *b) {
	*u = *t;
	u->o = b, u->style = 0, u->outer_space = last_is_space(t);   /* (style 0: the buffer starts with its own mark) */
}
static void tx_join(Tx *t, Tx *u, S *b) {
	if (b->s) sputs(t->o, b->s);
	free(b->s);
	if (u->style) t->style = u->style;
	t->operand = u->operand, t->space = u->space, t->fn = u->fn;
}
static int plain_simple(const char *s) {   /* one "atom": no spaces, no operators (a/b needs no brackets) */
	int n = 0;
	for (const char *p = s; *p; p++) {
		if (*p == '\x1f') { if (p[1]) p++; continue; }
		if (strchr(" +-=<>/,", *p)) return 0;
		if ((unsigned char)*p >= 0xE2 && !strncmp(p, "−", 3)) return 0;
		n++;
	}
	return n > 0;
}
static void tx_wrapped(Tx *t, const char *gs, const char *ge) {   /* (A) if A isn't one atom */
	int sp = t->space || t->fn;   /* (\log \frac{p}{q}: the space goes before, not inside) */
	S b = {0};
	Tx u;
	t->space = 0, t->fn = 0;
	tx_fork(t, &u, &b);
	tx_group(&u, gs, ge);
	int simple = plain_simple(b.s ? b.s : "");
	t->space = sp;
	if (!simple) tx_put(t, "(", 0, 0);
	else if (sp && !t->sup && t->o->n && !last_is_space(t)) {   /* (the space due, outside any script's run) */
		tx_mark(t, 'r');
		sputc(t->o, ' ');
	}
	t->space = 0;
	tx_join(t, &u, &b);
	if (!simple) tx_put(t, ")", 0, 1);
	t->operand = 1;
}
static void tx_script(Tx *t, int which, const char *gs, const char *ge) {   /* ^{…} or _{…} */
	int sup = t->sup, fn = t->fn;
	t->space = 0, t->fn = 0;   /* (\max_{θ}: the limits go right after the name; a space after them) */
	if (sup) tx_put(t, which == 1 ? "^" : "_", 0, 0);   /* (a script in a script: e^{-x^2/2} keeps its ^ in the small run) */
	t->sup = sup ? sup : which;   /* (a script inside a script keeps its style: one level is all we draw) */
	tx_group(t, gs, ge);
	t->sup = sup, t->fn = fn;
	t->operand = 1;
}
static const char *dbl(char c) {   /* \mathbb */
	switch (c) {
	case 'R': return "ℝ";
	case 'N': return "ℕ";
	case 'Z': return "ℤ";
	case 'Q': return "ℚ";
	case 'C': return "ℂ";
	case 'P': return "ℙ";
	case 'H': return "ℍ";
	case '1': return "𝟙";
	default: return NULL;
	}
}
typedef struct { const char *name, *open, *close, *amp, *row; } Env;
static const Env ENVS[] = {
	{"pmatrix", "(", ")", ", ", "; "}, {"bmatrix", "[", "]", ", ", "; "}, {"Bmatrix", "{", "}", ", ", "; "},
	{"vmatrix", "|", "|", ", ", "; "}, {"Vmatrix", "‖", "‖", ", ", "; "}, {"matrix", "", "", ", ", "; "},
	{"smallmatrix", "", "", ", ", "; "}, {"cases", "{ ", "", " ", "; "}, {"dcases", "{ ", "", " ", "; "},
	{NULL, NULL, NULL, NULL, NULL},
};
static void tx_command(Tx *t, const char *name, const char **p, const char *end) {
	const char *gs, *ge, *hs, *he, *o;
	if (!strcmp(name, "\\")) {   /* a new line */
		if (t->row && strcmp(t->row, "BR")) { tx_put(t, t->row, 0, 0); t->space = 0; return; }
		if (t->display && t->marks) { sputc(t->o, '\x1e'); t->space = 0, t->operand = 0; return; }
		tx_put(t, ";", 0, 0);
		tx_space(t);
		return;
	}
	if (strlen(name) == 1 && !isalpha((unsigned char)*name)) {   /* \{ \} \| \, \; \! … */
		char c = *name;
		if (c == ',' || c == ';' || c == ':' || c == '>' || c == ' ') { if (!t->sup) t->space = 1; return; }
		if (c == '!' || c == '/' || c == '-') return;
		if (c == '|') { tx_put(t, "‖", 0, 1); return; }
		char s[2] = {c, 0};
		tx_put(t, s, 0, c != '{');
		return;
	}
	if ((o = find(GREEK, name))) { tx_put(t, o, 0, 1); return; }   /* (upright: Plex's italics are for words) */
	if ((o = find(RELS, name))) { tx_rel(t, o); return; }
	if ((o = find(BINS, name))) { tx_bin(t, o); return; }
	if ((o = find(ORDS, name))) {
		int open = !strcmp(name, "langle") || !strcmp(name, "lfloor") || !strcmp(name, "lceil") || !strcmp(name, "lbrace");
		int big = !strncmp(name, "sum", 3) || !strcmp(name, "prod") || !strncmp(name, "big", 3) || strstr(name, "int");
		if (big && t->operand && !t->sup) t->space = 1;   /* (1/n ∑…, a ∑…) */
		tx_put(t, o, 0, !open && !big);
		return;
	}
	if (is_func(name)) { tx_space(t); tx_put(t, name, 0, 0); t->fn = 1; return; }
	if (!strcmp(name, "mod") || !strcmp(name, "bmod")) { tx_rel(t, "mod"); return; }
	if (!strcmp(name, "pmod") && tx_arg(p, end, &gs, &ge)) {
		tx_space(t);
		tx_put(t, "(mod ", 0, 0);
		tx_group(t, gs, ge);
		tx_put(t, ")", 0, 1);
		return;
	}
	if (!strcmp(name, "quad") || !strcmp(name, "qquad") || !strcmp(name, "enspace") || !strcmp(name, "thinspace") ||
	    !strcmp(name, "medspace") || !strcmp(name, "thickspace") || !strcmp(name, "enskip") || !strcmp(name, "space")) {
		if (!t->sup) t->space = 1;
		return;
	}
	static const char *NOTHING[] = {"left", "right", "middle", "big", "Big", "bigg", "Bigg", "bigl", "bigr", "Bigl",
					"Bigr", "biggl", "biggr", "Biggl", "Biggr", "bigm", "Bigm", "biggm", "Biggm",
					"displaystyle", "textstyle", "scriptstyle", "scriptscriptstyle", "limits", "nolimits",
					"nonumber", "notag", "negthinspace", "negmedspace", "negthickspace", "allowbreak",
					"nobreak", "relax", "strut", "mathstrut", "hfill", "centering", "noindent", "par",
					"normalsize", "small", "footnotesize", "scriptsize", "tiny", "large", "Large", "LARGE",
					"huge", "Huge", "rm", "it", "bf", "sf", "tt", "cal", "nonscript", "displaylimits", NULL};
	for (int i = 0; NOTHING[i]; i++)
		if (!strcmp(NOTHING[i], name)) {
			if (!strncmp(name, "left", 4) || !strncmp(name, "right", 5) || !strncmp(name, "middle", 6) || !strncmp(name, "big", 3) ||
			    !strncmp(name, "Big", 3)) {   /* a "." delimiter is nothing */
				const char *s = *p;
				while (s < end && isspace((unsigned char)*s)) s++;
				if (s < end && *s == '.') *p = s + 1;
			}
			return;
		}
	static const char *SKIP1[] = {"label", "hspace", "vspace", "phantom", "hphantom", "vphantom", "color", "kern",
				       "mkern", "mskip", "hskip", "vskip", "ref", "eqref", "cite", "pagecolor", "setlength", NULL};
	for (int i = 0; SKIP1[i]; i++)
		if (!strcmp(SKIP1[i], name)) {
			if (!strcmp(name, "ref") || !strcmp(name, "eqref")) {   /* (a reference: its label, at least) */
				if (tx_arg(p, end, &gs, &ge)) { tx_put(t, "(", 0, 0); tx_put(t, "…", 0, 0); tx_put(t, ")", 0, 1); }
				return;
			}
			if (*p < end && **p == '*') (*p)++;
			tx_arg(p, end, &gs, &ge);
			return;
		}
	if (!strcmp(name, "tag") && tx_arg(p, end, &gs, &ge)) {
		t->space = 1;
		tx_put(t, "(", 0, 0);
		Tx u = *t;
		u.text = 1, u.font = 1;
		tx_group(&u, gs, ge);
		t->style = u.style;
		tx_put(t, ")", 0, 1);
		return;
	}
	if (!strcmp(name, "not")) {   /* \not= ≠, \not\in ∉ … */
		const char *s = *p;
		while (s < end && isspace((unsigned char)*s)) s++;
		if (s < end && *s == '=') { *p = s + 1; tx_rel(t, "≠"); return; }
		if (!strncmp(s, "\\in", 3) && (s + 3 >= end || !isalpha((unsigned char)s[3]))) { *p = s + 3; tx_rel(t, "∉"); return; }
		if (!strncmp(s, "\\equiv", 6)) { *p = s + 6; tx_rel(t, "≢"); return; }
		if (!strncmp(s, "\\subset", 7) && (s + 7 >= end || !isalpha((unsigned char)s[7]))) { *p = s + 7; tx_rel(t, "⊄"); return; }
		return;
	}
	/* one argument, a font */
	struct { const char *n; int font, text; } F[] = {
		{"mathrm", 1, 0}, {"textrm", 1, 1}, {"text", 1, 1}, {"textnormal", 1, 1}, {"mbox", 1, 1}, {"hbox", 1, 1},
		{"mathsf", 1, 0}, {"textsf", 1, 1}, {"mathtt", 1, 0}, {"texttt", 1, 1}, {"mathit", 0, 0}, {"mathnormal", 0, 0},
		{"textit", 0, 1}, {"emph", 0, 1}, {"textsl", 0, 1}, {"textup", 1, 1}, {"textsc", 1, 1}, {"mathbf", 2, 0},
		{"textbf", 2, 1}, {"boldsymbol", 2, 0}, {"bm", 2, 0}, {"mathbfit", 2, 0}, {"pmb", 2, 0}, {"mathcal", 1, 0},
		{"mathscr", 1, 0}, {"mathfrak", 1, 0}, {"mathbb", 3, 0}, {"mathds", 3, 0}, {"mathbbm", 3, 0}, {"bbold", 3, 0},
		{"operatorname", 1, 0}, {"mathop", -1, 0}, {"mathrel", -2, 0}, {"mathbin", -3, 0}, {"mathord", -1, 0},
		{"mathpunct", -1, 0}, {"smash", -1, 0}, {"underline", -1, 0}, {"boxed", -1, 0}, {"fbox", -1, 1},
		{"ensuremath", -1, 0}, {"textup", 1, 1}, {NULL, 0, 0},
	};
	for (int i = 0; F[i].n; i++) {
		if (strcmp(F[i].n, name)) continue;
		int op = !strcmp(name, "operatorname");
		if (op && *p < end && **p == '*') (*p)++;
		if (!tx_arg(p, end, &gs, &ge)) return;
		if (F[i].font == 3) {   /* \mathbb{R} → ℝ; letters it has no sign for stay letters */
			for (const char *c = gs; c < ge; c++) {
				const char *d = isspace((unsigned char)*c) ? NULL : dbl(*c);
				char s[2] = {*c, 0};
				if (!isspace((unsigned char)*c)) tx_put(t, d ? d : s, 0, 1);
			}
			return;
		}
		if (F[i].font == -2) { char *a = tx_aside(t, gs, ge, 0); tx_rel(t, a); free(a); return; }
		if (F[i].font == -3) { char *a = tx_aside(t, gs, ge, 0); tx_bin(t, a); free(a); return; }
		int font = t->font, text = t->text;
		if (F[i].font >= 0) t->font = F[i].font;
		if (F[i].text) {
			t->text = 1;
			if (!t->sup && t->operand) t->space = t->space || (gs < ge && *gs == ' ');
		}
		if (op) tx_space(t);
		tx_group(t, gs, ge);
		t->font = font, t->text = text;
		t->operand = 1;
		if (op) t->fn = 1;
		return;
	}
	/* accents: the letter, then a combining mark */
	struct { const char *n, *mark; } A[] = {
		{"hat", "\xcc\x82"}, {"widehat", "\xcc\x82"}, {"tilde", "\xcc\x83"}, {"widetilde", "\xcc\x83"},
		{"bar", "\xcc\x84"}, {"overline", "\xcc\x85"}, {"vec", "\xe2\x83\x97"}, {"overrightarrow", "\xe2\x83\x97"},
		{"dot", "\xcc\x87"}, {"ddot", "\xcc\x88"}, {"check", "\xcc\x8c"}, {"breve", "\xcc\x86"}, {"acute", "\xcc\x81"},
		{"grave", "\xcc\x80"}, {"mathring", "\xcc\x8a"}, {NULL, NULL},
	};
	for (int i = 0; A[i].n; i++) {
		if (strcmp(A[i].n, name)) continue;
		if (!tx_arg(p, end, &gs, &ge)) return;
		S b = {0};
		Tx u;
		tx_fork(t, &u, &b);
		tx_group(&u, gs, ge);
		int chars = 0;   /* (the characters in it, style marks aside) */
		for (const char *c = b.s ? b.s : ""; *c; c++) {
			if (*c == '\x1f') { if (c[1]) c++; continue; }
			if ((*c & 0xC0) != 0x80) chars++;
		}
		tx_join(t, &u, &b);
		if (chars == 1) sputs(t->o, A[i].mark);   /* (over a longer formula: nothing, rather than a stray mark) */
		return;
	}
	if (!strcmp(name, "frac") || !strcmp(name, "dfrac") || !strcmp(name, "tfrac") || !strcmp(name, "cfrac") ||
	    !strcmp(name, "nicefrac") || !strcmp(name, "sfrac") || !strcmp(name, "flatfrac")) {
		if (!tx_arg(p, end, &gs, &ge) || !tx_arg(p, end, &hs, &he)) return;
		if (t->operand && !t->sup) t->space = 1;   /* (a ½ b: "a 1/2 b", not "a1/2b") */
		tx_wrapped(t, gs, ge);
		tx_put(t, "/", 0, 0);
		tx_wrapped(t, hs, he);
		if (!t->sup) t->fn = 1;   /* (… and a space before an operand after it) */
		return;
	}
	if (!strcmp(name, "binom") || !strcmp(name, "dbinom") || !strcmp(name, "tbinom")) {
		if (!tx_arg(p, end, &gs, &ge) || !tx_arg(p, end, &hs, &he)) return;
		tx_put(t, "C(", 0, 0);
		tx_group(t, gs, ge);
		tx_put(t, ", ", 0, 0);
		tx_group(t, hs, he);
		tx_put(t, ")", 0, 1);
		return;
	}
	if (!strcmp(name, "sqrt")) {
		int has_n = tx_opt(p, end, &hs, &he);
		if (!tx_arg(p, end, &gs, &ge)) return;
		if (has_n) tx_script(t, 1, hs, he);
		tx_put(t, "√", 0, 0);
		tx_wrapped(t, gs, ge);
		return;
	}
	if (!strcmp(name, "overset") || !strcmp(name, "stackrel") || !strcmp(name, "underset")) {
		if (!tx_arg(p, end, &gs, &ge) || !tx_arg(p, end, &hs, &he)) return;
		tx_group(t, hs, he);
		tx_script(t, name[0] == 'u' ? 2 : 1, gs, ge);
		return;
	}
	if (!strcmp(name, "overbrace") || !strcmp(name, "underbrace") || !strcmp(name, "overleftarrow") ||
	    !strcmp(name, "underleftarrow") || !strcmp(name, "underrightarrow")) {
		if (tx_arg(p, end, &gs, &ge)) tx_group(t, gs, ge);
		return;
	}
	if (!strcmp(name, "textcolor") || !strcmp(name, "colorbox") || !strcmp(name, "raisebox") ||
	    !strcmp(name, "scalebox") || !strcmp(name, "href")) {   /* the first argument goes, the second shows */
		if (tx_arg(p, end, &gs, &ge) && tx_arg(p, end, &hs, &he)) tx_group(t, hs, he);
		return;
	}
	if (!strcmp(name, "mathchoice")) {
		if (!tx_arg(p, end, &gs, &ge)) return;
		tx_group(t, gs, ge);
		for (int i = 0; i < 3; i++) tx_arg(p, end, &hs, &he);
		return;
	}
	if (!strcmp(name, "begin") || !strcmp(name, "end")) {
		if (!tx_arg(p, end, &gs, &ge)) return;
		char env[32];
		snprintf(env, sizeof(env), "%.*s", (int)(ge - gs), gs);
		char *star = strchr(env, '*');
		if (star) *star = 0;
		const Env *e = NULL;
		for (int i = 0; ENVS[i].name; i++)
			if (!strcmp(ENVS[i].name, env)) e = &ENVS[i];
		if (name[0] == 'b') {
			if (!strcmp(env, "array") || !strcmp(env, "tabular") || !strcmp(env, "alignedat") || !strcmp(env, "alignat"))
				tx_arg(p, end, &hs, &he);   /* (its columns) */
			if (e) {
				tx_put(t, e->open, 0, 0);
				t->amp = e->amp, t->row = e->row;
			} else t->amp = " ", t->row = t->display && t->marks ? "BR" : "; ";
		} else {
			if (e) tx_put(t, e->close, 0, 1);
			t->amp = t->row = NULL;
		}
		return;
	}
	/* an unknown command (often the author's own macro): its name, upright; its argument follows as written */
	if (!strcmp(name, "eps") || !strcmp(name, "veps")) { tx_put(t, "ε", 0, 1); return; }
	tx_put(t, name, 0, 1);
}
static void tx_seq(Tx *t, const char *s, const char *end) {
	const char *p = s;
	while (p < end) {
		unsigned char c = (unsigned char)*p;
		if (isspace(c)) {
			if (t->text && !t->sup) t->space = 1;
			p++;
			continue;
		}
		if (c == '{') {
			const char *gs, *ge;
			if (tx_arg(&p, end, &gs, &ge)) tx_group(t, gs, ge);
			else p++;
			continue;
		}
		if (c == '}') { p++; continue; }
		if (c == '^' || c == '_') {
			p++;
			const char *gs, *ge;
			if (tx_arg(&p, end, &gs, &ge)) tx_script(t, c == '^' ? 1 : 2, gs, ge);
			continue;
		}
		if (c == '\\') {
			char name[48];
			const char *q = p + 1;
			int k = 0;
			if (q < end && isalpha((unsigned char)*q))
				while (q < end && isalpha((unsigned char)*q) && k < 47) name[k++] = *q++;
			else if (q < end) name[k++] = *q++;
			name[k] = 0;
			p = q;
			if (k) tx_command(t, name, &p, end);
			continue;
		}
		if (c == '&') { if (t->amp) tx_put(t, t->amp, 0, 0), t->space = 0; else tx_space(t); p++; continue; }
		if (c == '~') { if (!t->sup) t->space = 1; p++; continue; }
		if (c == '\'' && !t->text) {   /* f' → f′ */
			int n = 0;
			while (p < end && *p == '\'') n++, p++;
			tx_put(t, n >= 3 ? "‴" : n == 2 ? "″" : "′", 0, 1);
			continue;
		}
		if (t->text) {   /* text mode: as written */
			int l = utf8_len(c);
			char s[8];
			snprintf(s, sizeof(s), "%.*s", l, p);
			tx_put(t, s, 0, 1);
			p += l;
			continue;
		}
		if (c == '-') { tx_bin(t, "−"); p++; continue; }
		if (c == '+' || c == '*') { char s[2] = {(char)c, 0}; if (c == '*' && t->sup) tx_put(t, "*", 0, 1); else tx_bin(t, s); p++; continue; }
		if (c == ':' && p + 1 < end && p[1] == '=') { tx_rel(t, "≔"); p += 2; continue; }
		if (c == '=' || c == '<' || c == '>') { char s[2] = {(char)c, 0}; tx_rel(t, s); p++; continue; }
		if (c == ',' || c == ';') {
			char s[2] = {(char)c, 0};
			tx_put(t, s, 0, 0);
			if (!(c == ',' && p + 1 < end && isdigit((unsigned char)p[1]) && t->o->n >= 2 && isdigit((unsigned char)t->o->s[t->o->n - 2])))
				tx_space(t);
			p++;
			continue;
		}
		if (c == ':' ) { tx_rel(t, ":"); p++; continue; }
		if (c == '(' || c == '[') { char s[2] = {(char)c, 0}; tx_put(t, s, 0, 0); p++; continue; }
		if (isalpha(c)) { char s[2] = {(char)c, 0}; tx_put(t, s, 1, 1); p++; continue; }
		int l = utf8_len(c);
		char s[8];
		snprintf(s, sizeof(s), "%.*s", l, p);
		tx_put(t, s, 0, !(l == 1 && strchr("(|/", c)));
		p += l;
	}
}
static char *tex_run(const char *tex, int display, int marks) {
	S o = {0};
	Tx t = {.o = &o, .style = 'r', .marks = marks, .display = display, .outer_space = 1};
	if (!tex) return strdup("");
	tx_seq(&t, tex, tex + strlen(tex));
	while (o.n && (o.s[o.n - 1] == ' ' || o.s[o.n - 1] == '\x1e')) o.s[--o.n] = 0;
	if (marks && t.style != 'r' && o.n) sputs(&o, "\x1fr");
	return sdone(&o);
}
char *tex_to_text(const char *tex, int display) { return tex_run(tex, display, 1); }

/* marked text → plain: superscript and subscript digits as Unicode (the only ones IBM Plex has; Noto Sans Math
 * lacks the letters too), anything else ^(…) / _(…) */
static const char *SUP_TO[] = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹"};
static const char *SUB_TO[] = {"₀", "₁", "₂", "₃", "₄", "₅", "₆", "₇", "₈", "₉"};
static int flush_script(S *o, const char *run, size_t n, int sup) {   /* 1 = written as ^…/_… */
	if (!n) return 0;
	int ok = 1;
	for (size_t i = 0; i < n && ok; i++) ok = isdigit((unsigned char)run[i]);
	if (ok) {
		for (size_t i = 0; i < n; i++) sputs(o, (sup ? SUP_TO : SUB_TO)[run[i] - '0']);
		return 0;
	}
	if (sup && n == 3 && !strncmp(run, "′", 3)) { sputs(o, "′"); return 0; }
	int one = (int)n == utf8_len((unsigned char)run[0]);
	sputs(o, sup ? "^" : "_");
	if (!one) sputc(o, '(');
	sput(o, run, n);
	if (!one) sputc(o, ')');
	return one;   /* (x^n y: a space keeps n from running into y) */
}
static char *flatten(const char *m) {
	S o = {0}, run = {0};
	int script = 0, bare = 0;   /* script: 0, 1 sup, 2 sub; bare: a ^x / _x just written */
	for (const char *p = m; *p; p++) {
		if (*p == '\x1f' && p[1]) {
			int s = p[1] == 's' ? 1 : p[1] == 'u' ? 2 : 0;
			if (s != script) {
				if (script) bare = flush_script(&o, run.s, run.n, script == 1);
				run.n = 0;
			}
			script = s;
			p++;
			continue;
		}
		char c = *p == '\x1e' ? ' ' : *p;
		if (script) sputc(&run, c);
		else {
			if (bare && (isalnum((unsigned char)c) || (unsigned char)c >= 0xC0)) sputc(&o, ' ');
			bare = 0;
			sputc(&o, c);
		}
	}
	if (script) flush_script(&o, run.s, run.n, script == 1);
	free(run.s);
	return sdone(&o);
}
char *tex_to_plain(const char *tex) {
	char *m = tex_run(tex, 0, 1), *p = flatten(m);
	free(m);
	return p;
}
/* text with $…$, $$…$$, \(…\) or \[…\] math in it (arXiv's titles and abstracts): the math converted, whitespace
 * made single spaces; MARKS: the Reader's style marks (else plain) */
char *tex_inline(const char *s, int marks) {
	S o = {0};
	int sp = 0;
	for (const char *p = s ? s : ""; *p;) {
		const char *close = NULL;
		int ol = 0, cl = 0;
		if (p[0] == '$' && (p == s || p[-1] != '\\')) {
			ol = p[1] == '$' ? 2 : 1;
			close = strstr(p + ol, ol == 2 ? "$$" : "$");
			cl = ol;
		} else if (p[0] == '\\' && (p[1] == '(' || p[1] == '[')) {
			ol = 2;
			close = strstr(p + 2, p[1] == '(' ? "\\)" : "\\]");
			cl = 2;
		}
		if (close) {
			char *tex = strndup(p + ol, close - p - ol);
			char *m = marks ? tex_to_text(tex, 0) : tex_to_plain(tex);
			if (sp && o.n) sputc(&o, ' ');
			sp = 0;
			sputs(&o, m);
			free(m), free(tex);
			p = close + cl;
			continue;
		}
		if (isspace((unsigned char)*p)) { sp = 1, p++; continue; }
		if (sp && o.n) sputc(&o, ' ');
		sp = 0;
		if (*p == '\\' && isalpha((unsigned char)p[1])) {   /* text-mode LaTeX (abstracts have \emph{…}, \textbf{…}, \url{…}) */
			const char *q = p + 1;
			char name[24];
			int k = 0;
			while (isalpha((unsigned char)*q) && k < 23) name[k++] = *q++;
			name[k] = 0;
			const char *gs, *ge, *hs, *he;
			int skip = !strcmp(name, "cite") || !strcmp(name, "citep") || !strcmp(name, "citet") || !strcmp(name, "ref") ||
				   !strcmp(name, "label") || !strcmp(name, "footnote") || !strcmp(name, "thanks");
			if (!strcmp(name, "href") && tx_arg(&q, q + strlen(q), &gs, &ge) && tx_arg(&q, q + strlen(q), &hs, &he)) gs = hs, ge = he;
			else if (*q == '{' && tx_arg(&q, q + strlen(q), &gs, &ge)) {
				if (skip) { p = q; continue; }
			} else if (!strcmp(name, "sc") || !strcmp(name, "bf") || !strcmp(name, "it") || !strcmp(name, "em") ||
				   !strcmp(name, "rm") || !strcmp(name, "tt") || !strcmp(name, "sf") || !strcmp(name, "small")) {
				p = q;   /* (a font switch: {\sc Strata}) */
				while (*p == ' ') p++;
				continue;
			} else {   /* (a command alone: \LaTeX, \ldots) */
				sputs(&o, !strcmp(name, "ldots") || !strcmp(name, "dots") ? "…" : !strcmp(name, "LaTeX") ? "LaTeX" : !strcmp(name, "TeX") ? "TeX" : name);
				p = q;
				continue;
			}
			char *inner = strndup(gs, ge - gs), *t = tex_inline(inner, marks);
			sputs(&o, t);
			free(t), free(inner);
			p = q;
			continue;
		}
		if (*p == '\\' && p[1] && strchr("$%&_#{}", p[1])) { sputc(&o, p[1]); p += 2; continue; }   /* (escaped characters) */
		if (*p == '\\' && p[1] == '\\') { sp = 1, p += 2; continue; }
		if (!strncmp(p, "---", 3)) { sputs(&o, "—"); p += 3; continue; }
		if (!strncmp(p, "--", 2)) { sputs(&o, "–"); p += 2; continue; }
		if (!strncmp(p, "``", 2)) { sputs(&o, "“"); p += 2; continue; }
		if (!strncmp(p, "''", 2)) { sputs(&o, "”"); p += 2; continue; }
		if (*p == '~') { sputc(&o, ' '); p++; continue; }
		if (*p == '{' || *p == '}') { p++; continue; }   /* (bare grouping braces) */
		if (marks && (*p == '\x1f' || *p == '\x1e')) { p++; continue; }
		sputc(&o, *p++);
	}
	return sdone(&o);
}

/* Markdown with LaTeX math in it (a model's answer): the math as plain text, the rest as it was. Math is $$…$$,
 * \[…\], \(…\) or $…$ (no space just inside the dollars, no digit right after the closing one: "$5 and $10"
 * stays money); `code` and ``` blocks are left alone. NULL if there's no math (nothing to change). */
static char *tex_md(const char *s, int marks);
char *tex_md_plain(const char *s) { return tex_md(s, 0); }
/* … the same for the screen (rich.c): superscripts and subscripts as the Reader's style marks (\x1f s, \x1f u, back
 * with \x1f r), which rich.c draws smaller, raised and lowered; an equation set apart ($$…$$, \[…\]) a paragraph of
 * its own */
char *tex_md_rich(const char *s) { return tex_md(s, 1); }
static char *tex_md(const char *s, int marks) {
	if (!s || (!strchr(s, '$') && !strstr(s, "\\(") && !strstr(s, "\\["))) return NULL;
	S o = {0};
	int changed = 0;
	for (const char *p = s; *p;) {
		if (!strncmp(p, "```", 3)) {   /* a code block: to its end */
			const char *e = strstr(p + 3, "```");
			e = e ? e + 3 : p + strlen(p);
			sput(&o, p, e - p);
			p = e;
			continue;
		}
		if (*p == '`') {
			const char *e = strchr(p + 1, '`');
			if (e && !memchr(p + 1, '\n', e - p - 1)) { sput(&o, p, e + 1 - p); p = e + 1; continue; }
		}
		const char *close = NULL;
		int ol = 0, cl = 0;
		if (p[0] == '$' && p[1] == '$') ol = 2, close = strstr(p + 2, "$$"), cl = 2;
		else if (p[0] == '\\' && (p[1] == '[' || p[1] == '(')) ol = 2, close = strstr(p + 2, p[1] == '[' ? "\\]" : "\\)"), cl = 2;
		else if (p[0] == '$' && (p == s || p[-1] != '\\') && p[1] && !isspace((unsigned char)p[1])) {
			const char *q = p + 1;
			while (*q && *q != '$' && *q != '\n') q++;
			if (*q == '$' && !isspace((unsigned char)q[-1]) && !isdigit((unsigned char)q[1])) ol = 1, close = q, cl = 1;
		}
		if (close) {
			char *tex = strndup(p + ol, close - p - ol);
			int display = marks && ol == 2 && p[1] != '(';
			char *m = marks ? tex_to_text(tex, display) : tex_to_plain(tex);
			if (display) sputs(&o, "\n\n");
			for (const char *c = m; *c; c++) {   /* (Markdown: x_i's underscore isn't emphasis) */
				if (*c == '\x1f' && c[1]) { sputc(&o, *c++), sputc(&o, *c); continue; }   /* (a style mark, whole) */
				if (*c == '_' || *c == '*' || *c == '`' || *c == '\\') sputc(&o, '\\');
				sputc(&o, *c);
			}
			if (marks) sputs(&o, "\x1fr");
			if (display) sputs(&o, "\n\n");
			free(m), free(tex);
			p = close + cl;
			changed = 1;
			continue;
		}
		sputc(&o, *p++);
	}
	if (!changed) { free(o.s); return NULL; }
	return sdone(&o);
}

/* ---- the paper: blocks and Markdown -------------------------------------------------------------------------------- */
typedef struct { int level, chapter, off; char title[220]; } PToc;
typedef struct {
	char id[64], title[600], authors[2000], published[40], primary[24], cats[200], comment[600], journal[400];
	char *abstract;
} Info;
typedef struct {
	const char *dir;
	Chapter *c;        /* the chapter being made */
	Block *cur;        /* the block being filled, in c */
	int curi;          /* (its index: c->b moves when it grows) */
	S t;               /* the block's text (style marks) */
	char style;        /* the style of the run in t */
	int pending;       /* whitespace seen since the last character */
	S md;              /* the paper as Markdown */
	int mpending;
	int written, words, cwords;   /* chapters written, words in all, in this chapter */
	PToc *toc;
	int ntoc, ctoc;
	int sect;          /* inside a sectioning element that made a chapter */
	int list, quote, raw;
	int li_pending;    /* the next paragraph is a list item's first */
	char li_tag[32];   /* its tag ("1.", "(a)"), "" = a bullet */
	int runin;         /* the current block began with a run-in title: the next <p> carries on in it */
	int cont;          /* the paragraph carries on after an equation or a figure: no indent */
	int in_note, in_table;
	XNode *notes[48];
	int nnotes;
	int dropped_img, equations, figures, tables, notes_n;
	char *log;
	size_t logn;
} P;

static void plog(P *g, const char *fmt, ...) {
	if (!g->log || !g->logn) return;
	size_t have = strlen(g->log);
	if (have + 1 >= g->logn) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(g->log + have, g->logn - have, fmt, ap);
	va_end(ap);
}
static int has_class(const XNode *n, const char *c) {
	const char *v = xml_attr(n, "class");
	size_t l = strlen(c);
	for (const char *p = v; p && (p = strstr(p, c)); p += l)
		if ((p == v || p[-1] == ' ') && (p[l] == 0 || p[l] == ' ')) return 1;
	return 0;
}
static int class_has(const XNode *n, const char *part) {   /* any class containing PART */
	const char *v = xml_attr(n, "class");
	return v && strstr(v, part);
}
static int count_words(const char *s) {
	int n = 0, in = 0;
	for (; *s; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		if (*s == '\x1e' || isspace((unsigned char)*s)) in = 0;
		else if (!in) in = 1, n++;
	}
	return n;
}

/* text into the block (whitespace collapsed unless raw) and into the Markdown */
static void tput(P *g, const char *s, size_t n) {
	for (size_t i = 0; i < n;) {
		unsigned char c = (unsigned char)s[i];
		int l = utf8_len(c);
		if (i + l > n) l = (int)(n - i);
		int ws = c == ' ' || c == '\t' || c == '\n' || c == '\r' || (l == 2 && c == 0xC2 && (unsigned char)s[i + 1] == 0xA0) ||
			 (l == 3 && c == 0xE2 && (unsigned char)s[i + 1] == 0x80 && ((unsigned char)s[i + 2] == 0x89 ||
			  (unsigned char)s[i + 2] == 0x8B || (unsigned char)s[i + 2] == 0xAF || (unsigned char)s[i + 2] == 0x82 ||
			  (unsigned char)s[i + 2] == 0x83));
		if (ws && !g->raw) { g->pending = 1; i += l; continue; }
		if (c < 0x20 && c != '\x1e' && c != '\x1f') { i += l; continue; }
		if (g->pending && g->t.n && g->t.s[g->t.n - 1] != '\x1e') sputc(&g->t, ' ');
		g->pending = 0;
		if (ws) sputc(&g->t, ' ');
		else sput(&g->t, s + i, l);
		i += l;
	}
}
static void mput(P *g, const char *s, size_t n) {
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			if (g->raw && c == '\n') { sputc(&g->md, '\n'); g->mpending = 0; continue; }
			if (g->raw && c == ' ') { sputc(&g->md, ' '); continue; }
			g->mpending = 1;
			continue;
		}
		if (c == 0xC2 && i + 1 < n && (unsigned char)s[i + 1] == 0xA0) { g->mpending = 1, i++; continue; }
		if (c < 0x20) continue;
		if (g->mpending && g->md.n && g->md.s[g->md.n - 1] != '\n' && g->md.s[g->md.n - 1] != ' ') sputc(&g->md, ' ');
		g->mpending = 0;
		sputc(&g->md, (char)c);
	}
}
static void both(P *g, const char *s) {
	tput(g, s, strlen(s));
	mput(g, s, strlen(s));
}
static void mark(P *g, char f) {
	if (!f || f == g->style) return;
	if (g->pending && g->t.n) sputc(&g->t, ' ');
	g->pending = 0;
	sputc(&g->t, '\x1f');
	sputc(&g->t, f);
	g->style = f;
}

static void block_defaults(Block *b) {
	switch (b->kind) {
	case BK_H1: b->align = AL_CENTER; b->space_before = 600; b->space_after = 700; b->flags |= BF_KEEP; break;
	case BK_H2: b->space_before = 1200; b->space_after = 600; b->flags |= BF_KEEP; break;
	case BK_H3: b->space_before = 1100; b->space_after = 450; b->flags |= BF_KEEP; break;
	case BK_H4: case BK_H5: case BK_H6: b->space_before = 900; b->space_after = 350; b->flags |= BF_KEEP; break;
	case BK_QUOTE: b->indent = 1600; b->space_before = 400; b->space_after = 400; break;
	case BK_LI: b->indent = 1400; b->space_after = 250; break;
	case BK_PRE: b->space_before = 500; b->space_after = 500; break;
	case BK_NOTE: b->indent = 600; b->space_before = 250; b->space_after = 350; b->flags |= BF_NOINDENT; break;
	default: break;
	}
}
static void bend(P *g);
static Block *bstart(P *g, int kind) {
	bend(g);
	Block *b = chapter_add(g->c, kind);
	block_defaults(b);
	g->cur = b, g->curi = g->c->n - 1;
	g->t.n = 0;
	if (g->t.s) g->t.s[0] = 0;
	g->style = 'r', g->pending = 0;
	return b;
}
static void mend(P *g) {   /* the Markdown paragraph ends */
	while (g->md.n && (g->md.s[g->md.n - 1] == ' ')) g->md.s[--g->md.n] = 0;
	if (g->md.n && g->md.s[g->md.n - 1] != '\n') sputc(&g->md, '\n');
	if (g->md.n >= 2 && g->md.s[g->md.n - 2] != '\n') sputc(&g->md, '\n');
	g->mpending = 0;
}
static void flush_notes(P *g);
static void bend(P *g) {
	if (!g->cur) return;
	Block *b = &g->c->b[g->curi];
	while (g->t.n && g->t.s[g->t.n - 1] == ' ') g->t.s[--g->t.n] = 0;
	if (g->style != 'r' && g->t.n) sputs(&g->t, "\x1fr");
	int w = g->t.s ? count_words(g->t.s) : 0;
	if (!w) {   /* (nothing in it: no block) */
		free(b->text);
		g->c->n--;
	} else {
		free(b->text);
		b->text = strdup(g->t.s);
		g->cwords += w;
	}
	g->cur = NULL;
	g->runin = 0;
	mend(g);
	flush_notes(g);
}
static void md_prefix(P *g, const char *s) {
	mend(g);
	sputs(&g->md, s);
}
static int para_kind(P *g) { return g->quote ? BK_QUOTE : BK_P; }
static void ensure_para(P *g) {
	if (g->cur) return;
	Block *b;
	if (g->li_pending) {
		b = bstart(g, BK_LI);
		b->indent = 1400 * (g->list > 0 ? g->list : 1);
		if (!g->li_tag[0]) b->flags |= BF_BULLET;
		md_prefix(g, g->li_tag[0] ? "" : "- ");
		if (g->li_tag[0]) both(g, g->li_tag), tput(g, " ", 1), mput(g, " ", 1);
		g->li_pending = 0;
	} else {
		b = bstart(g, para_kind(g));
		md_prefix(g, g->quote ? "> " : "");
		if (g->list) b->indent = 1400 * g->list, b->flags |= BF_NOINDENT;
	}
	if (g->cont) b->flags |= BF_NOINDENT, g->cont = 0;
}

/* ---- chapters and the TOC ---- */
static void toc_add(P *g, int level, const char *title) {
	if (g->ntoc == g->ctoc) g->ctoc = g->ctoc ? g->ctoc * 2 : 32, g->toc = realloc(g->toc, g->ctoc * sizeof(PToc));
	PToc *e = &g->toc[g->ntoc++];
	e->level = level, e->chapter = g->written, e->off = g->cur ? g->curi : g->c->n;
	int k = 0;   /* plain, one line */
	for (const char *p = title; *p && k < (int)sizeof(e->title) - 1; p++) {
		if (*p == '\x1f') { if (p[1]) p++; continue; }
		e->title[k++] = *p == '\x1e' || *p == '\t' || *p == '\n' ? ' ' : *p;
	}
	while (k && e->title[k - 1] == ' ') k--;
	e->title[k] = 0;
	char *s = e->title;
	while (*s == ' ') s++;
	if (s != e->title) memmove(e->title, s, strlen(s) + 1);
}
static void chapter_flush(P *g) {   /* the chapter made so far goes to ch/NNNN.blk (if it has anything) */
	bend(g);
	if (!g->c->n) return;
	char path[1400];
	snprintf(path, sizeof(path), "%s/ch/%04d.blk", g->dir, g->written + 1);
	if (chapter_write(g->c, path) != 0) plog(g, "  cannot write %s\n", path);
	g->written++, g->words += g->cwords, g->cwords = 0;
	chapter_free(g->c);
	g->c = chapter_new();
}

/* ---- the walk ---- */
static void walk(P *g, XNode *n);
static void walk_inline(P *g, XNode *n);
static int skipped(const XNode *k) {
	static const char *T[] = {"script", "style", "nav", "header", "footer", "button", "form", "dialog", "noscript",
				  "input", "textarea", "select", "iframe", "object", "video", "audio", "canvas", "template", NULL};
	for (int i = 0; T[i]; i++)
		if (xml_is(k, T[i])) return 1;
	return has_class(k, "ltx_page_navbar") || has_class(k, "ltx_authors") || has_class(k, "ltx_dates") ||
	       has_class(k, "ltx_pagination") || has_class(k, "ltx_page_logo") || has_class(k, "ltx_rdf") ||
	       has_class(k, "ltx_ERROR") || has_class(k, "ltx_TOC") || has_class(k, "ltx_toclist") ||
	       has_class(k, "ltx_page_footer") || has_class(k, "ltx_page_header") || has_class(k, "ar5iv-footer") ||
	       has_class(k, "package-alerts") || has_class(k, "ltx_role_thanks") || has_class(k, "ltx_role_institutetext") ||
	       has_class(k, "ltx_role_affiliationtext") || has_class(k, "ltx_role_email") || has_class(k, "ltx_role_address") ||
	       has_class(k, "ltx_pubnotes") || has_class(k, "ltx_classification");   /* (ACM's rights block, CCS concepts) */
}
static void plain_of(const XNode *n, S *o) {   /* the text under N */
	for (int i = 0; i < n->nkids; i++) {
		const XNode *k = n->kids[i];
		if (!k->tag) sputs(o, k->text);
		else if (!skipped(k)) plain_of(k, o);
	}
}
static char *alttext(const XNode *m) {   /* a <math>'s LaTeX (\displaystyle dropped), malloc'd */
	const char *a = xml_attr(m, "alttext");
	S o = {0};
	if (a) sputs(&o, a);
	else {   /* (no alttext: the annotation, else the MathML's text) */
		XNode *an = NULL;
		for (int i = 0; i < m->nkids && !an; i++) an = xml_find(m->kids[i], "annotation");
		if (an) plain_of(an, &o);
		else plain_of(m, &o);
	}
	char *s = sdone(&o);
	for (char *d; (d = strstr(s, "\\displaystyle"));) memmove(d, d + 13, strlen(d + 13) + 1);
	for (char *d; (d = strstr(s, "\\textstyle"));) memmove(d, d + 10, strlen(d + 10) + 1);
	return s;
}
static void math_inline(P *g, XNode *m) {
	char *tex = alttext(m);
	char *txt = tex_to_text(tex, 0);
	ensure_para(g);
	if (g->pending && g->t.n) sputc(&g->t, ' ');
	g->pending = 0;
	char was = g->style;
	sputs(&g->t, txt);
	/* the math leaves its own style in force: put the paragraph's back */
	char last = 'r';
	for (const char *p = txt; *p; p++)
		if (*p == '\x1f' && p[1]) last = p[1], p++;
	g->style = last;
	mark(g, was);
	if (g->mpending && g->md.n && g->md.s[g->md.n - 1] != ' ' && g->md.s[g->md.n - 1] != '\n') sputc(&g->md, ' ');
	g->mpending = 0;
	sputc(&g->md, '$');
	for (char *p = tex; *p; p++) if (*p == '\n') *p = ' ';
	sputs(&g->md, tex);
	sputc(&g->md, '$');
	free(txt), free(tex);
}
/* a display equation: TEX and its number (or "") as a centred paragraph, $$…$$ */
static void equation_out(P *g, const char *tex, const char *tag, const char *extra) {
	int in_para = g->cur != NULL;
	if (in_para) bend(g);
	char *txt = tex_to_text(tex, 1);
	if (count_words(txt) || (extra && *extra)) {
		Block *b = bstart(g, BK_P);
		b->align = AL_CENTER, b->flags |= BF_NOINDENT;
		b->space_before = 300, b->space_after = 300;
		sputs(&g->t, txt);
		for (const char *p = txt; *p; p++)
			if (*p == '\x1f' && p[1]) g->style = p[1], p++;
		if (extra && *extra) { mark(g, 'r'); tput(g, " ", 1); tput(g, extra, strlen(extra)); }
		if (tag && *tag) { mark(g, 'r'); sputs(&g->t, "   "); tput(g, tag, strlen(tag)); }
		md_prefix(g, "$$");
		sputs(&g->md, tex);
		if (tag && *tag) {
			char tg[40];
			snprintf(tg, sizeof(tg), "%s", tag);
			char *a = tg, *e = tg + strlen(tg);
			while (*a == '(' || *a == ' ') a++;
			while (e > a && (e[-1] == ')' || e[-1] == ' ')) *--e = 0;
			sputs(&g->md, " \\tag{"), sputs(&g->md, a), sputs(&g->md, "}");
		}
		sputs(&g->md, "$$");
		if (extra && *extra) sputc(&g->md, ' '), sputs(&g->md, extra);
		bend(g);
		g->equations++;
	}
	free(txt);
	g->cont = 1;   /* (the text after it carries the paragraph on) */
}
static void collect_math(const XNode *n, S *tex, S *extra) {   /* a cell's math (LaTeX, in order) and its other text */
	for (int i = 0; i < n->nkids; i++) {
		const XNode *x = n->kids[i];
		if (!x->tag) { sputs(extra, x->text); continue; }
		if (skipped(x)) continue;
		if (xml_is(x, "math")) {
			char *a = alttext(x);
			if (tex->n) sputc(tex, ' ');
			sputs(tex, a);
			free(a);
		} else collect_math(x, tex, extra);
	}
}
static void equation_rows(P *g, XNode *n) {   /* table.ltx_equation(group): a row each */
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) continue;
		if (!xml_is(k, "tr")) { equation_rows(g, k); continue; }
		S tex = {0}, tag = {0}, extra = {0};
		for (int c = 0; c < k->nkids; c++) {
			XNode *td = k->kids[c];
			if (!td->tag) continue;
			if (has_class(td, "ltx_eqn_eqno")) { plain_of(td, &tag); continue; }
			collect_math(td, &tex, &extra);
		}
		char *tg = sdone(&tag), *ex = sdone(&extra), *tx = sdone(&tex);
		char *a = tg;   /* trim */
		while (*a && isspace((unsigned char)*a)) a++;
		char *e = a + strlen(a);
		while (e > a && isspace((unsigned char)e[-1])) *--e = 0;
		char *xa = ex;
		while (*xa && isspace((unsigned char)*xa)) xa++;
		char *xe = xa + strlen(xa);
		while (xe > xa && isspace((unsigned char)xe[-1])) *--xe = 0;
		if (*tx || *xa) equation_out(g, tx, a, xa);
		free(tg), free(ex), free(tx);
	}
}
static void tabular(P *g, XNode *n);
static void listing_lines(P *g, XNode *x, int *first) {   /* the listing's lines, in order (xml.c caps the depth) */
	for (int i = 0; i < x->nkids; i++) {
		XNode *k = x->kids[i];
		if (!k->tag || skipped(k)) continue;
		if (!has_class(k, "ltx_listingline")) { listing_lines(g, k, first); continue; }
		if (!*first) sputc(&g->t, '\x1e'), sputc(&g->md, '\n');
		*first = 0;
		g->raw = 1;
		walk_inline(g, k);
		g->raw = 0;
	}
}
static void listing(P *g, XNode *n) {   /* div.ltx_listing: its lines, as they are */
	bend(g);
	bstart(g, BK_PRE);
	md_prefix(g, "```\n");
	int first = 1;
	listing_lines(g, n, &first);
	if (first) {   /* (no lines marked: its text) */
		S o = {0};
		plain_of(n, &o);
		g->raw = 1;
		if (o.s) tput(g, o.s, o.n), mput(g, o.s, o.n);
		g->raw = 0;
		free(o.s);
	}
	sputs(&g->md, "\n```");
	bend(g);
}
static void caption(P *g, XNode *n) {
	bend(g);
	Block *b = bstart(g, BK_NOTE);
	b->flags |= BF_NOINDENT;
	md_prefix(g, "> ");
	walk_inline(g, n);
	bend(g);
}
static void figure(P *g, XNode *n) {   /* captions, tables and listings in order; the pictures we can't show */
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag || skipped(k)) continue;
		if (xml_is(k, "figcaption")) caption(g, k);
		else if (xml_is(k, "table") && (class_has(k, "ltx_tabular") || xml_find(k, "tr"))) tabular(g, k);
		else if (has_class(k, "ltx_listing")) listing(g, k);
		else if (xml_is(k, "img") || xml_is(k, "svg") || xml_is(k, "picture")) g->dropped_img++;
		else if (xml_is(k, "math")) {
			char *a = alttext(k);
			equation_out(g, a, "", "");
			free(a);
		} else if (xml_is(k, "p") || has_class(k, "ltx_para")) walk(g, k);
		else figure(g, k);
	}
	g->cont = 1;
}
static void table_row(P *g, XNode *x, int *rows) {   /* one <tr>: "a | b | c" (small); Markdown: | a | b | */
	Block *b = bstart(g, BK_NOTE);
	b->flags |= BF_NOINDENT;
	b->space_before = 0, b->space_after = 120;
	if (*rows) sputs(&g->md, "| ");   /* (a table's rows: one line each, no blank lines between) */
	else md_prefix(g, "| ");
	int cells = 0;
	for (int i = 0; i < x->nkids; i++) {
		XNode *td = x->kids[i];
		if (!td->tag || !(xml_is(td, "td") || xml_is(td, "th"))) continue;
		if (cells++) {
			mark(g, 'r');
			tput(g, " | ", 3);
			g->pending = 0;
			sputs(&g->md, " | ");
		}
		if (xml_is(td, "th")) mark(g, 'b');
		g->in_table = 1;
		walk_inline(g, td);
		g->in_table = 0;
		mark(g, 'r');
	}
	sputs(&g->md, " |");
	if (++*rows == 1) {   /* the Markdown table's header line */
		sputc(&g->md, '\n');
		for (int c = 0; c < cells; c++) sputs(&g->md, c ? "---|" : "|---|");
	}
	sputc(&g->md, '\n');
	g->cur = NULL;   /* (closed here, not by bend: no blank line before the next row) */
	Block *last = &g->c->b[g->curi];
	while (g->t.n && g->t.s[g->t.n - 1] == ' ') g->t.s[--g->t.n] = 0;
	if (count_words(g->t.s ? g->t.s : "")) { free(last->text); last->text = strdup(g->t.s); g->cwords += count_words(g->t.s); }
	else { free(last->text); g->c->n--; }
}
static void table_rows(P *g, XNode *x, int *rows) {   /* every <tr>, in order (xml.c caps the depth) */
	for (int i = 0; i < x->nkids; i++) {
		XNode *k = x->kids[i];
		if (!k->tag || skipped(k)) continue;
		if (xml_is(k, "tr")) table_row(g, k, rows);
		else table_rows(g, k, rows);
	}
}
static void tabular(P *g, XNode *n) {   /* a row each (until 2026-10-31 a 64-deep stack dropped a big table's first rows) */
	bend(g);
	int rows = 0;
	table_rows(g, n, &rows);
	mend(g);
	flush_notes(g);   /* (the cells' footnotes, after the table) */
	g->tables++;
}
static void heading(P *g, XNode *k) {
	int lv = k->tag[1] - '0';
	if (has_class(k, "ltx_title_document")) return;   /* (the title: the front matter has it) */
	if (has_class(k, "ltx_runin") || has_class(k, "ltx_title_paragraph") || has_class(k, "ltx_title_subparagraph") || lv >= 6) {   /* "Lemma 1.", "Proof.", a \paragraph: bold, the paragraph follows in the same block */
		bend(g);
		ensure_para(g);
		g->cur->flags |= BF_NOINDENT;
		mark(g, 'b');
		sputs(&g->md, "**");
		walk_inline(g, k);
		mark(g, 'r');
		while (g->md.n && g->md.s[g->md.n - 1] == ' ') g->md.n--;
		sputs(&g->md, "**");
		g->pending = 1, g->mpending = 1;
		g->runin = 1;
		return;
	}
	bend(g);
	int kind = lv <= 2 ? BK_H2 : lv == 3 ? BK_H3 : lv == 4 ? BK_H4 : BK_H5;
	bstart(g, kind);
	char hashes[8] = "## ";
	if (lv >= 3) snprintf(hashes, sizeof(hashes), "%.*s ", lv > 5 ? 5 : lv, "#####");
	md_prefix(g, hashes);
	walk_inline(g, k);
	if (lv <= 4 && g->t.n) toc_add(g, lv <= 2 ? 0 : lv - 2, g->t.s);
	bend(g);
	g->cont = 1;   /* (the paragraph after a heading isn't indented) */
}
static void list_item(P *g, XNode *li) {
	bend(g);
	char tag[32] = "";
	int bib = has_class(li, "ltx_bibitem");
	for (int i = 0; i < li->nkids; i++) {
		XNode *k = li->kids[i];
		if (k->tag && has_class(k, "ltx_tag")) {
			S o = {0};
			plain_of(k, &o);
			char *s = sdone(&o), *a = s;
			while (*a && isspace((unsigned char)*a)) a++;
			char *e = a + strlen(a);
			while (e > a && isspace((unsigned char)e[-1])) *--e = 0;
			snprintf(tag, sizeof(tag), "%s", a);
			free(s);
			break;
		}
	}
	if (bib) {   /* a reference: "[12] Authors. Title. Venue." in small type */
		Block *b = bstart(g, BK_NOTE);
		b->indent = 0, b->space_before = 0, b->space_after = 250;
		md_prefix(g, "");
		if (tag[0]) both(g, tag), g->pending = 1, g->mpending = 1;
		for (int i = 0; i < li->nkids; i++) {
			XNode *k = li->kids[i];
			if (k->tag && has_class(k, "ltx_tag")) continue;
			if (!k->tag) { both(g, k->text); continue; }
			if (skipped(k)) continue;
			walk_inline(g, k);
			g->pending = 1, g->mpending = 1;
		}
		bend(g);
		return;
	}
	int bullet = !tag[0] || !strcmp(tag, "•") || !strcmp(tag, "∙") || !strcmp(tag, "–") || !strcmp(tag, "-") ||
		     !strcmp(tag, "◦") || !strcmp(tag, "▪") || !strcmp(tag, "∗") || !strcmp(tag, "*") || !strcmp(tag, "·");
	g->li_pending = 1;
	snprintf(g->li_tag, sizeof(g->li_tag), "%s", bullet ? "" : tag);
	for (int i = 0; i < li->nkids; i++) {
		XNode *k = li->kids[i];
		if (k->tag && has_class(k, "ltx_tag")) continue;
		XNode one = {0};
		XNode *kids[1] = {k};
		one.kids = kids, one.nkids = 1;
		walk(g, &one);
	}
	bend(g);
	g->li_pending = 0;
}
/* inline children of a block-level element, or a block inside a paragraph: what the walk does with K */
static int block_level(const XNode *k) {
	static const char *T[] = {"p", "div", "section", "article", "aside", "blockquote", "ul", "ol", "li", "dl", "dt", "dd",
				  "h1", "h2", "h3", "h4", "h5", "h6", "pre", "figure", "figcaption", "hr", "center", "address", NULL};
	if (xml_is(k, "table")) return 1;
	for (int i = 0; T[i]; i++)
		if (xml_is(k, T[i])) return 1;
	return xml_is(k, "math") && xml_attr(k, "display") && !strcmp(xml_attr(k, "display"), "block");
}
static void footnote_mark(P *g, XNode *k) {
	S o = {0};
	for (int i = 0; i < k->nkids && !o.n; i++)
		if (k->kids[i]->tag && has_class(k->kids[i], "ltx_note_mark")) plain_of(k->kids[i], &o);
	char *m = sdone(&o);
	char *a = m;
	while (*a && isspace((unsigned char)*a)) a++;
	if (!*a) { free(m); return; }
	ensure_para(g);
	char was = g->style;
	mark(g, 's');
	tput(g, a, strlen(a));
	mark(g, was);
	sputs(&g->md, "[^");
	sputs(&g->md, a);
	sputs(&g->md, "]");
	free(m);
	if (!g->in_note && g->nnotes < (int)(sizeof(g->notes) / sizeof(g->notes[0]))) g->notes[g->nnotes++] = k;
}
static void note_body(P *g, XNode *n) {   /* a footnote's content, without its own mark */
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) { both(g, k->text); continue; }
		if (has_class(k, "ltx_note_mark") || has_class(k, "ltx_tag_note") || skipped(k)) continue;
		if (has_class(k, "ltx_note_outer") || has_class(k, "ltx_note_content")) { note_body(g, k); continue; }
		walk_inline(g, k);
	}
}
static void flush_notes(P *g) {
	if (g->in_note || !g->nnotes) return;
	int n = g->nnotes;
	XNode *notes[48];
	memcpy(notes, g->notes, n * sizeof(XNode *));
	g->nnotes = 0;
	g->in_note = 1;
	for (int i = 0; i < n; i++) {
		S o = {0};
		for (int k = 0; k < notes[i]->nkids && !o.n; k++)
			if (notes[i]->kids[k]->tag && has_class(notes[i]->kids[k], "ltx_note_mark")) plain_of(notes[i]->kids[k], &o);
		char *m = sdone(&o);
		Block *b = bstart(g, BK_NOTE);
		b->indent = 600;
		md_prefix(g, "[^");
		mput(g, m, strlen(m));
		sputs(&g->md, "]: ");
		mark(g, 's');
		tput(g, m, strlen(m));
		mark(g, 'r');
		g->pending = 1;
		note_body(g, notes[i]);
		bend(g);
		free(m);
		g->notes_n++;
	}
	g->in_note = 0;
}
static void walk_inline(P *g, XNode *n) {
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) {
			const char *s = k->text;
			int has = 0;
			for (const char *p = s; *p && !has; p++) has = !isspace((unsigned char)*p);
			if (!has && !g->cur) { if (*s) g->pending = 1, g->mpending = 1; continue; }
			if (!g->cur) ensure_para(g);
			both(g, s);
			continue;
		}
		if (skipped(k)) continue;
		if (xml_is(k, "math")) {
			const char *d = xml_attr(k, "display");
			if (d && !strcmp(d, "block") && !g->raw && !g->in_table) {
				char *a = alttext(k);
				equation_out(g, a, "", "");
				free(a);
			} else math_inline(g, k);
			continue;
		}
		if (has_class(k, "ltx_note")) {
			if (has_class(k, "ltx_role_footnote") || has_class(k, "ltx_role_endnote")) footnote_mark(g, k);
			continue;
		}
		if (xml_is(k, "br")) { if (g->cur) sputc(&g->t, '\x1e'), g->pending = 0; g->mpending = 1; continue; }
		if (xml_is(k, "img") || xml_is(k, "svg") || xml_is(k, "picture")) { g->dropped_img++; continue; }
		if (g->in_table && (xml_is(k, "figure") || xml_is(k, "table") || has_class(k, "ltx_listing") || block_level(k))) {
			g->pending = 1, g->mpending = 1;   /* (inside a table's row: all of it inline) */
			walk_inline(g, k);
			continue;
		}
		if (xml_is(k, "figure")) { figure(g, k); continue; }
		if (xml_is(k, "table")) {
			if (class_has(k, "ltx_equation") || class_has(k, "ltx_eqn")) equation_rows(g, k);
			else tabular(g, k);
			continue;
		}
		if (has_class(k, "ltx_listing")) { listing(g, k); continue; }
		if (block_level(k) && !g->raw && (xml_is(k, "p") || has_class(k, "ltx_para") || xml_is(k, "ul") || xml_is(k, "ol") ||
						 xml_is(k, "blockquote") || xml_is(k, "pre"))) {
			walk(g, k);
			continue;
		}
		char f = 0;
		if (xml_is(k, "b") || xml_is(k, "strong") || has_class(k, "ltx_font_bold") || has_class(k, "ltx_tag_figure") ||
		    has_class(k, "ltx_tag_table") || has_class(k, "ltx_tag_float")) f = 'b';
		else if (xml_is(k, "i") || xml_is(k, "em") || has_class(k, "ltx_font_italic") || has_class(k, "ltx_emph"))
			f = 'i';
		else if (xml_is(k, "code") || xml_is(k, "tt") || xml_is(k, "kbd") || has_class(k, "ltx_font_typewriter")) f = 'm';
		else if (xml_is(k, "sup")) f = 's';
		else if (xml_is(k, "sub")) f = 'u';
		if (f && !g->cur) ensure_para(g);
		char was = g->style;
		if (f) mark(g, f);
		walk_inline(g, k);
		if (f) mark(g, was);
	}
}
/* the references stay in the Reader's book but not in paper.md (the user, 2026-10-31): 10–20% of a paper's tokens,
 * minutes of the first question's wait, and rarely what's asked about. LaTeXML always gives the bibliography its
 * class (section.ltx_bibliography), so it's found by that, not by its title. Its heading stays, with a note. */
static void bib_left_out(P *g, size_t mark) {
	bend(g);
	if (!g->md.s || g->md.n <= mark) return;
	size_t keep = mark;
	if (g->md.s[mark] == '#') {   /* (its heading: "## References") */
		const char *nl = strchr(g->md.s + mark, '\n');
		keep = nl ? (size_t)(nl - g->md.s) + 1 : g->md.n;
	}
	g->md.n = keep, g->md.s[keep] = 0;
	if (keep > mark) sputs(&g->md, "\n(The list of references is left out of this text.)\n\n");
	g->mpending = 0;
}
static void walk(P *g, XNode *n) {
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) {
			const char *s = k->text;
			int has = 0;
			for (const char *p = s; *p && !has; p++) has = !isspace((unsigned char)*p);
			if (!has) continue;
			ensure_para(g);
			both(g, s);
			continue;
		}
		if (skipped(k)) continue;
		if (xml_is(k, "section") || (xml_is(k, "div") && (has_class(k, "ltx_section") || has_class(k, "ltx_appendix")))) {
			int top = !g->sect && (has_class(k, "ltx_section") || has_class(k, "ltx_appendix") || has_class(k, "ltx_bibliography") ||
					       has_class(k, "ltx_chapter") || has_class(k, "ltx_part") || has_class(k, "ltx_index") ||
					       has_class(k, "ltx_glossary") || has_class(k, "ltx_acknowledgements"));
			int bib = has_class(k, "ltx_bibliography");
			if (top) chapter_flush(g), g->sect++;
			if (bib) bend(g);
			size_t mark = g->md.n;
			walk(g, k);
			if (top) bend(g), g->sect--;
			if (bib) bib_left_out(g, mark);
			continue;
		}
		if (xml_is(k, "h1") || xml_is(k, "h2") || xml_is(k, "h3") || xml_is(k, "h4") || xml_is(k, "h5") || xml_is(k, "h6")) {
			heading(g, k);
			continue;
		}
		if (xml_is(k, "p")) {
			if (g->runin && g->cur) { g->runin = 0; g->pending = 1, g->mpending = 1; walk_inline(g, k); bend(g); continue; }
			bend(g);
			ensure_para(g);
			walk_inline(g, k);
			bend(g);
			continue;
		}
		if (xml_is(k, "table")) {
			if (class_has(k, "ltx_equation") || class_has(k, "ltx_eqn")) equation_rows(g, k);
			else tabular(g, k);
			continue;
		}
		if (xml_is(k, "figure")) { bend(g); figure(g, k); g->cont = 0; g->figures++; continue; }
		if (has_class(k, "ltx_listing")) { listing(g, k); continue; }
		if (xml_is(k, "ul") || xml_is(k, "ol") || xml_is(k, "dl")) { bend(g); g->list++; walk(g, k); g->list--; bend(g); continue; }
		if (xml_is(k, "li")) { list_item(g, k); continue; }
		if (xml_is(k, "dt")) {   /* a description's term: bold, its text follows in the same paragraph */
			bend(g);
			ensure_para(g);
			mark(g, 'b');
			sputs(&g->md, "**");
			walk_inline(g, k);
			mark(g, 'r');
			sputs(&g->md, "**");
			g->pending = 1, g->mpending = 1, g->runin = 1;
			continue;
		}
		if (xml_is(k, "dd")) {
			if (!(g->runin && g->cur)) bend(g);
			g->runin = 0;
			walk(g, k);
			bend(g);
			continue;
		}
		if (xml_is(k, "blockquote")) { bend(g); g->quote++; walk(g, k); g->quote--; bend(g); continue; }
		if (xml_is(k, "pre")) { listing(g, k); continue; }
		if (xml_is(k, "hr") || xml_is(k, "img") || xml_is(k, "svg")) { if (!xml_is(k, "hr")) g->dropped_img++; continue; }
		if (xml_is(k, "math")) {
			const char *d = xml_attr(k, "display");
			if (d && !strcmp(d, "block")) {
				char *a = alttext(k);
				equation_out(g, a, "", "");
				free(a);
			} else math_inline(g, k);
			continue;
		}
		if (has_class(k, "ltx_para") || has_class(k, "ltx_theorem") || has_class(k, "ltx_proof") || xml_is(k, "div") ||
		    xml_is(k, "article") || xml_is(k, "main") || xml_is(k, "aside") || xml_is(k, "center") || xml_is(k, "address") ||
		    xml_is(k, "body") || xml_is(k, "html")) {
			if (!g->runin) bend(g);
			walk(g, k);
			if (has_class(k, "ltx_para") || has_class(k, "ltx_theorem") || has_class(k, "ltx_proof")) bend(g), g->cont = 0;
			continue;
		}
		/* inline at block level (a span, a link, a cite…): into a paragraph */
		XNode one = {0};
		XNode *kids[1] = {k};
		one.kids = kids, one.nkids = 1;
		walk_inline(g, &one);
	}
}

/* ---- the front matter, from the API's metadata (and the HTML's abstract, which has its math marked up) ---- */
static int info_load(const char *dir, Info *in) {
	memset(in, 0, sizeof(*in));
	char p[1400];
	snprintf(p, sizeof(p), "%s/info", dir);
	FILE *f = fopen(p, "rb");
	if (!f) return -1;
	S line = {0};
	int c;
	for (;;) {
		line.n = 0;
		while ((c = fgetc(f)) != EOF && c != '\n') sputc(&line, (char)c);
		if (!line.n) {
			if (c == EOF) break;
			continue;
		}
		char *eq = strchr(line.s, '=');
		if (eq) {
			*eq = 0;
			const char *k = line.s, *v = eq + 1;
			if (!strcmp(k, "id")) snprintf(in->id, sizeof(in->id), "%s", v);
			else if (!strcmp(k, "title")) snprintf(in->title, sizeof(in->title), "%s", v);
			else if (!strcmp(k, "authors")) snprintf(in->authors, sizeof(in->authors), "%s", v);
			else if (!strcmp(k, "published")) snprintf(in->published, sizeof(in->published), "%s", v);
			else if (!strcmp(k, "primary")) snprintf(in->primary, sizeof(in->primary), "%s", v);
			else if (!strcmp(k, "cats")) snprintf(in->cats, sizeof(in->cats), "%s", v);
			else if (!strcmp(k, "comment")) snprintf(in->comment, sizeof(in->comment), "%s", v);
			else if (!strcmp(k, "journal")) snprintf(in->journal, sizeof(in->journal), "%s", v);
			else if (!strcmp(k, "abstract")) free(in->abstract), in->abstract = strdup(v);
		}
		if (c == EOF) break;
	}
	free(line.s);
	fclose(f);
	return in->id[0] ? 0 : -1;
}
static const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static void front(P *g, const Info *in, int html_abstract) {
	char *t = tex_inline(in->title, 1);
	bstart(g, BK_H1);
	md_prefix(g, "# ");
	tput(g, t, strlen(t));
	mput(g, in->title, strlen(in->title));
	toc_add(g, 0, "Title and abstract");
	bend(g);
	free(t);
	if (in->authors[0]) {
		Block *b = bstart(g, BK_P);
		b->align = AL_CENTER, b->flags |= BF_NOINDENT, b->space_after = 400;
		md_prefix(g, "Authors: ");
		mark(g, 'i');
		both(g, in->authors);
		bend(g);
	}
	char line[1200], date[40] = "";
	int y, m, d;
	if (sscanf(in->published, "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12) snprintf(date, sizeof(date), "%d %s %d", d, MONTHS[m - 1], y);
	char base[64];
	snprintf(base, sizeof(base), "%s", in->id);
	snprintf(line, sizeof(line), "arXiv:%s · %s%s%s", base, in->primary, date[0] ? " · " : "", date);
	Block *b = bstart(g, BK_NOTE);
	b->align = AL_CENTER, b->indent = 0, b->space_after = in->comment[0] ? 100 : 600;
	md_prefix(g, "");
	both(g, line);
	if (in->cats[0] && strcmp(in->cats, in->primary)) {
		mput(g, " · categories: ", strlen(" · categories: "));
		mput(g, in->cats, strlen(in->cats));
	}
	bend(g);
	if (in->comment[0]) {
		b = bstart(g, BK_NOTE);
		b->align = AL_CENTER, b->indent = 0, b->space_after = 600;
		md_prefix(g, "Comment: ");
		both(g, in->comment);
		bend(g);
	}
	if (!html_abstract && in->abstract && *in->abstract) {
		bstart(g, BK_H3);
		md_prefix(g, "## ");
		both(g, "Abstract");
		bend(g);
		char *a = tex_inline(in->abstract, 1);
		b = bstart(g, BK_P);
		b->flags |= BF_NOINDENT;
		md_prefix(g, "");
		tput(g, a, strlen(a));
		mput(g, in->abstract, strlen(in->abstract));
		bend(g);
		free(a);
	}
}
static XNode *find_class(XNode *n, const char *tag, const char *cls) {
	if (!n) return NULL;
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) continue;
		if ((!tag || xml_is(k, tag)) && has_class(k, cls)) return k;
		XNode *r = find_class(k, tag, cls);
		if (r) return r;
	}
	return NULL;
}
static void write_text(const char *path, const char *s) {
	FILE *f = fopen(path, "wb");
	if (f) fputs(s ? s : "", f), fclose(f);
}
static void mkdirs(const char *path) {
	char tmp[1400];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++)
		if (*p == '/') *p = 0, mkdir(tmp, 0755), *p = '/';
	mkdir(tmp, 0755);
}

int paper_ingest(const char *dir, char *log, size_t logn) {
	Info in;
	P g;
	memset(&g, 0, sizeof(g));
	g.dir = dir, g.log = log, g.logn = logn;
	if (log && logn) log[0] = 0;
	if (info_load(dir, &in) != 0) { plog(&g, "REFUSED: no paper info in %s/info\n", dir); return -1; }
	plog(&g, "paper: arXiv:%s\n", in.id);
	char p[1400];
	snprintf(p, sizeof(p), "%s/ch", dir);
	mkdirs(p);
	for (int i = 1; i < 1000; i++) {   /* (an earlier ingest's chapters) */
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", dir, i);
		if (unlink(p) != 0) break;
	}
	snprintf(p, sizeof(p), "%s/source.html", dir);
	char *html = NULL;
	long hn = 0;
	FILE *f = fopen(p, "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		hn = ftell(f);
		fseek(f, 0, SEEK_SET);
		html = malloc(hn + 1);
		if (html && fread(html, 1, hn, f) == (size_t)hn) html[hn] = 0;
		else free(html), html = NULL, hn = 0;
		fclose(f);
	}
	XNode *root = NULL, *article = NULL;
	if (html) {   /* only the article: the page's own chrome and scripts stay out of the parser */
		char *a = strstr(html, "<article"), *e = NULL;
		for (char *q = a; q && (q = strstr(q, "</article>")); q += 10) e = q;
		if (a && e) root = xml_parse(a, (size_t)(e + 10 - a));
		else root = xml_parse(html, (size_t)hn);
		article = root ? find_class(root, NULL, "ltx_document") : NULL;
		if (!article && root) article = xml_find(root, "article");
		plog(&g, "html: %ld bytes%s\n", hn, article ? "" : ", no article in it (the abstract alone)");
	} else plog(&g, "html: none (the abstract alone)\n");
	g.c = chapter_new();
	XNode *abs = article ? find_class(article, NULL, "ltx_abstract") : NULL;
	front(&g, &in, abs != NULL);
	if (article) walk(&g, article);
	chapter_flush(&g);
	/* meta, toc, paper.md, the log */
	snprintf(p, sizeof(p), "%s/meta", dir);
	f = fopen(p, "wb");
	if (f) {
		fprintf(f, "title=%s\nauthor=%s\nlang=en\ningest=1\nchapters=%d\nwords=%d\nsource=arXiv:%s\nkind=paper\nid=%s\nhtml=%d\n",
			in.title, in.authors, g.written, g.words, in.id, in.id, article ? 1 : 0);
		fclose(f);
	}
	snprintf(p, sizeof(p), "%s/toc", dir);
	f = fopen(p, "wb");
	if (f) {
		for (int i = 0; i < g.ntoc; i++) fprintf(f, "%d\t%d\t%d\t%s\n", g.toc[i].level, g.toc[i].chapter, g.toc[i].off, g.toc[i].title);
		fclose(f);
	}
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	write_text(p, g.md.s);
	plog(&g, "wrote %d chapter(s), %d words; %d equations, %d figures, %d tables, %d footnotes; %d pictures left out; "
		 "paper.md %zu bytes\n", g.written, g.words, g.equations, g.figures, g.tables, g.notes_n, g.dropped_img, g.md.n);
	snprintf(p, sizeof(p), "%s/ingest.log", dir);
	write_text(p, log);
	xml_free(root);
	free(html);
	free(g.t.s), free(g.md.s), free(g.toc), free(in.abstract);
	chapter_free(g.c);
	return g.written ? 0 : -1;
}
