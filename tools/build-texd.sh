#!/bin/sh
# tools/build-texd.sh BUILD_DIR — cyberslate-texd, TeX → SVG (MathJax 4 in QuickJS-ng; src/sidecars/texd/), for the Math app
# and py/scene.py: BUILD_DIR/cyberslate-texd (this Mac, for the host build, guide shots and tests) and bin/cyberslate-texd
# (the device: static musl, Cortex-A7). Fetches pinned QuickJS-ng (git) and MathJax (npm) into BUILD_DIR only, bundles
# tex.mjs with esbuild, compiles it to bytecode with qjsc. Needs git, npm, cmake, cc, zig. ~3.6 MB of bytecode: the
# font ranges kept (RANGES) cover Latin, Greek, the math alphabets, arrows, symbols and shapes; not other scripts.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC="$ROOT/src/sidecars/texd"
[ -n "$1" ] || { echo "usage: tools/build-texd.sh BUILD_DIR" >&2; exit 2; }
B=$(mkdir -p "$1" && cd "$1" && pwd)/texd
mkdir -p "$B"
QJS_COMMIT=6ec2310   # quickjs-ng 0.18.0+
RANGES="arrows marrows math symbols symbols-b-i shapes mshapes accents accents-b-i double-struck calligraphic fraktur script variants PUA latin"

[ -d "$B/quickjs" ] || git clone -q https://github.com/quickjs-ng/quickjs.git "$B/quickjs"
(cd "$B/quickjs" && git checkout -q "$QJS_COMMIT")
mkdir -p "$B/mac-qjs" && (cd "$B/mac-qjs" && cmake -DCMAKE_BUILD_TYPE=Release ../quickjs >/dev/null && make -j8 qjsc >/dev/null)

mkdir -p "$B/npm"
[ -f "$B/npm/package.json" ] || echo '{"private": true}' > "$B/npm/package.json"
(cd "$B/npm" && npm install --silent --no-audit --no-fund @mathjax/src@4.1.3 @mathjax/mathjax-newcm-font@4.1.3 \
	@mathjax/mathjax-mhchem-font-extension@4.1.3 esbuild@0.28.2)

LIST=$(for r in $RANGES; do printf '"%s",' "$r"; done)
{
	printf 'globalThis.console = globalThis.console || {};\n'
	printf "for (const k of ['log', 'warn', 'error', 'info', 'debug']) if (typeof console[k] !== 'function') console[k] = () => {};\n"
	printf 'globalThis.__RANGES = [%s];\n' "$LIST"
} > "$B/pre.js"
{
	sed '/@RANGES@/,$d' "$SRC/tex.mjs"
	for r in $RANGES; do echo "import '@mathjax/mathjax-newcm-font/mjs/svg/dynamic/$r.js';"; done
	sed '1,/@RANGES@/d' "$SRC/tex.mjs"
} > "$B/tex-ranges.mjs"
NODE_PATH="$B/npm/node_modules" "$B/npm/node_modules/.bin/esbuild" "$B/tex-ranges.mjs" --bundle --format=iife --minify \
	--target=es2020 --log-level=error --outfile="$B/tex.js"
cat "$B/pre.js" "$B/tex.js" > "$B/texd.js"
"$B/mac-qjs/qjsc" -C -s -N mj -o "$B/mj_bc.c" "$B/texd.js"

Q="$B/quickjs"
FILES="$SRC/cyberslate_texd.c $B/mj_bc.c $Q/quickjs.c $Q/libregexp.c $Q/libunicode.c $Q/dtoa.c"
cc -O2 -D_GNU_SOURCE -I"$Q" -o "$1/cyberslate-texd" $FILES -lm
mkdir -p "$ROOT/bin"
zig cc -target arm-linux-musleabihf -mcpu=cortex_a7 -O2 -s -static -D_GNU_SOURCE -I"$Q" -o "$ROOT/bin/cyberslate-texd" $FILES -lm
printf 'D \\frac{a}{b}\n' | "$1/cyberslate-texd" 2>/dev/null | head -1 | grep -q '^OK ' || { echo "build-texd: the Mac build doesn't answer" >&2; exit 1; }
ls -l "$1/cyberslate-texd" "$ROOT/bin/cyberslate-texd"
