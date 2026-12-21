#!/bin/sh
# build-wn.sh BUILD_DIR [TAG] — White Noise for the slate from MDK (https://github.com/marmot-protocol/mdk):
# static armv7 musl (hard-float), cross-built on the Mac with cargo-zigbuild (zig as C compiler and linker).
#   BUILD_DIR/out/wnkit   OUR helper (whitenoise/src/wnkit.c) linked with MDK's C interface (crates/marmot-c,
#                         libmarmot_c.a) and Rust's self-contained libunwind: ~41 MB. What the screen uses.
#   BUILD_DIR/out/{wn,wnd} MDK's CLI and daemon, stripped (~51 MB each): NOT deployed (wnd leaks ~3–4 MB per command
#                         it serves: an MDK bug, also on macOS).
# Deploy to /opt/cyberslate/bin/ (device/whitenoise/wnkit.sh looks there, then in its DIR/bin/).
#
# TAG: an MDK release (default v0.14.0, the MarmotKit version White Noise for iOS v2026.10.25 ships). Everything
# lives in BUILD_DIR (no ~/.rustup or ~/.cargo): the toolchain MDK pins (rust-toolchain.toml, 1.97.1) with the
# armv7-unknown-linux-musleabihf target and llvm-tools (llvm-strip; zig can't strip), and cargo-zigbuild.
# Needs rustup (Homebrew's) and zig on PATH. First build ~9 minutes on an M-series Mac.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:?usage: tools/build-wn.sh BUILD_DIR [TAG]}
TAG=${2:-v0.14.0}
mkdir -p "$B"
B=$(cd "$B" && pwd)
export RUSTUP_HOME=$B/rustup CARGO_HOME=$B/cargo RUSTUP_TOOLCHAIN=1.97.1
export PATH=$B/cargo/bin:$B/tools/bin:$PATH
T=armv7-unknown-linux-musleabihf

[ -d "$B/mdk-$TAG" ] || git clone -q --depth 1 --branch "$TAG" https://github.com/marmot-protocol/mdk.git "$B/mdk-$TAG"
grep -q "channel = \"$RUSTUP_TOOLCHAIN\"" "$B/mdk-$TAG/rust-toolchain.toml" ||
	echo "note: $TAG pins another toolchain than $RUSTUP_TOOLCHAIN (see its rust-toolchain.toml)" >&2
rustup toolchain install "$RUSTUP_TOOLCHAIN" --profile minimal --target $T --component llvm-tools > /dev/null
[ -x "$B/tools/bin/cargo-zigbuild" ] || cargo install --locked cargo-zigbuild --root "$B/tools"

cd "$B/mdk-$TAG"
CARGO_TARGET_DIR=$B/target cargo zigbuild --locked --release --target $T -p wn-cli --bins
CARGO_TARGET_DIR=$B/target cargo zigbuild --locked --release --target $T -p marmot-c --lib   # libmarmot_c.a (~590 MB)

STRIP=$(find "$RUSTUP_HOME/toolchains" -name llvm-strip -type f | head -1)
mkdir -p "$B/out"
for b in wn wnd; do "$STRIP" -o "$B/out/$b" "$B/target/$T/release/$b"; done
UNWIND=$(find "$RUSTUP_HOME/toolchains" -path "*$T/lib/self-contained/libunwind.a" | head -1)
zig cc -target arm-linux-musleabihf -mcpu=cortex_a7 -static -O2 -s -Wall -Wextra -I"$B/mdk-$TAG/crates/marmot-c/include" \
	-o "$B/out/wnkit" "$ROOT/whitenoise/src/wnkit.c" "$B/target/$T/release/libmarmot_c.a" "$UNWIND"
ls -l "$B/out"
shasum -a 256 "$B/out/wn" "$B/out/wnd" "$B/out/wnkit"
