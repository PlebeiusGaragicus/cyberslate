/* rossini-texd: TeX in, SVG out, by MathJax 4 in QuickJS-ng (2026-12-07; the Math app, py/scene.py). Built by
 * tools/build-texd.sh: tex.mjs bundled (esbuild), compiled to bytecode (qjsc) and linked in.
 * stdin, one request a line: "D <tex>" (display) or "I <tex>" (inline).
 * stdout: "OK <bytes> <ms>\n<svg>\n" or "ERR <message>\n". -q: no timing line on stderr at start. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "quickjs.h"

extern const uint32_t mj_size;
extern const uint8_t mj[];

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void print_exc(JSContext *ctx) {
	JSValue e = JS_GetException(ctx);
	const char *s = JS_ToCString(ctx, e);
	printf("ERR %s\n", s ? s : "?");
	fflush(stdout);
	if (s) JS_FreeCString(ctx, s);
	JS_FreeValue(ctx, e);
}

int main(int argc, char **argv) {
	(void)argc; (void)argv;
	double t0 = now_ms();
	JSRuntime *rt = JS_NewRuntime();
	JS_SetMemoryLimit(rt, 96 << 20);
	JS_SetMaxStackSize(rt, 1 << 20);
	JSContext *ctx = JS_NewContext(rt);
	JSValue fn = JS_ReadObject(ctx, mj, mj_size, JS_READ_OBJ_BYTECODE);
	if (JS_IsException(fn)) { print_exc(ctx); return 1; }
	JSValue r = JS_EvalFunction(ctx, fn);
	if (JS_IsException(r)) { print_exc(ctx); return 1; }
	JS_FreeValue(ctx, r);
	JSValue g = JS_GetGlobalObject(ctx);
	JSValue f = JS_GetPropertyStr(ctx, g, "tex2svg");
	fprintf(stderr, "texd: loaded in %.0f ms\n", now_ms() - t0);
	char *line = NULL; size_t cap = 0; ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
		if (n < 2) continue;
		double a = now_ms();
		JSValue args[2] = { JS_NewString(ctx, line + 2), JS_NewBool(ctx, line[0] == 'D') };
		JSValue s = JS_Call(ctx, f, g, 2, args);
		JS_FreeValue(ctx, args[0]);
		if (JS_IsException(s)) { print_exc(ctx); continue; }
		size_t len; const char *c = JS_ToCStringLen(ctx, &len, s);
		printf("OK %zu %.1f\n%s\n", len, now_ms() - a, c);
		fflush(stdout);
		JS_FreeCString(ctx, c);
		JS_FreeValue(ctx, s);
	}
	JS_FreeValue(ctx, f); JS_FreeValue(ctx, g);
	JS_FreeContext(ctx); JS_FreeRuntime(rt);
	return 0;
}
