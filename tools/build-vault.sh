#!/bin/sh
# build-vault.sh [--host] [--test] [BUILD_DIR] — build/test the isolated Cashu & Seeds Rust vault (src/vault/).
#
#   tools/build-vault.sh [BUILD_DIR]                 static ARMv7 musl → bin/cyberslate-vault
#   tools/build-vault.sh --host [BUILD_DIR]          native Mac/Linux binary → BUILD_DIR/cyberslate-vault-host
#   tools/build-vault.sh --test [BUILD_DIR]          run all unit, K1/F4/F5 refusal, and fuzzer tests natively
#   tools/build-vault.sh --test --host [BUILD_DIR]   run tests, then build native cyberslate-vault-host
#
# Everything stays inside BUILD_DIR (default .build/cashu): no writes to ~/.rustup or ~/.cargo.
# Requires rustup and (for ARMv7 cross-compile) zig on PATH.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DO_TEST=0
DO_HOST=0
B=
for a in "$@"; do
	case "$a" in
	--host) DO_HOST=1 ;;
	--test) DO_TEST=1 ;;
	-h|--help)
		echo "usage: tools/build-vault.sh [--host] [--test] [BUILD_DIR]" >&2
		exit 0 ;;
	-*)
		echo "usage: tools/build-vault.sh [--host] [--test] [BUILD_DIR]" >&2
		exit 2 ;;
	*) B=$a ;;
	esac
done
B=${B:-$ROOT/.build/cashu}
mkdir -p "$B"
B=$(cd "$B" && pwd)

export RUSTUP_HOME=$B/rustup
export CARGO_HOME=$B/cargo
export CARGO_TARGET_DIR=$B/target
export RUSTUP_TOOLCHAIN=${RUSTUP_TOOLCHAIN:-1.97.1}

# Put rustup's proxies ahead of Homebrew's standalone rustc (which lacks ARM targets)
RUP=$(dirname "$(command -v rustup)")
[ -x /opt/homebrew/opt/rustup/bin/cargo ] && RUP=/opt/homebrew/opt/rustup/bin
export PATH="$B/cargo/bin:$B/tools/bin:$RUP:/opt/homebrew/bin:$PATH"

T=armv7-unknown-linux-musleabihf
if ! rustup toolchain list 2>/dev/null | grep -q "^$RUSTUP_TOOLCHAIN"; then
	rustup toolchain install "$RUSTUP_TOOLCHAIN" --profile minimal --target "$T" --component llvm-tools
fi

cd "$ROOT/src/vault"
LOCK_FLAG=
[ -f Cargo.lock ] && LOCK_FLAG=--locked

if [ "$DO_TEST" = 1 ]; then
	cargo test $LOCK_FLAG -- --nocapture
fi
if [ "$DO_HOST" = 1 ]; then
	cargo build $LOCK_FLAG --release
	cp "$CARGO_TARGET_DIR/release/cyberslate-vault" "$B/cyberslate-vault-host"
	ls -lh "$B/cyberslate-vault-host"
fi
if [ "$DO_TEST" = 0 ] && [ "$DO_HOST" = 0 ]; then
	rustup target add "$T" --toolchain "$RUSTUP_TOOLCHAIN" >/dev/null 2>&1 || true
	[ -x "$B/tools/bin/cargo-zigbuild" ] || cargo install --locked cargo-zigbuild --root "$B/tools"
	cargo zigbuild $LOCK_FLAG --release --target "$T"
	STRIP=$(find "$RUSTUP_HOME/toolchains" -name llvm-strip -type f | head -1)
	mkdir -p "$ROOT/bin"
	if [ -n "$STRIP" ]; then
		"$STRIP" -o "$ROOT/bin/cyberslate-vault" "$CARGO_TARGET_DIR/$T/release/cyberslate-vault"
	else
		cp "$CARGO_TARGET_DIR/$T/release/cyberslate-vault" "$ROOT/bin/cyberslate-vault"
	fi
	ls -lh "$ROOT/bin/cyberslate-vault"
	if command -v sha256sum >/dev/null 2>&1; then
		sha256sum "$ROOT/bin/cyberslate-vault"
	else
		shasum -a 256 "$ROOT/bin/cyberslate-vault"
	fi
fi
