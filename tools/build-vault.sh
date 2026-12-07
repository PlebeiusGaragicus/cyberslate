#!/bin/sh
# build-vault.sh [--host|--test] [BUILD_DIR] — build the isolated Cashu & Seeds Rust vault (src/vault/).
#
#   tools/build-vault.sh [BUILD_DIR]          static ARMv7 musl → bin/rossini-vault (runs on all CyberSlate Kindles)
#   tools/build-vault.sh --host [BUILD_DIR]   native Mac/Linux binary → BUILD_DIR/rossini-vault-host
#   tools/build-vault.sh --test [BUILD_DIR]   run all unit, K1/F4/F5 refusal, and fuzzer tests natively
#
# Everything stays inside BUILD_DIR (default .build/cashu): no writes to ~/.rustup or ~/.cargo.
# Requires rustup and (for ARMv7 cross-compile) zig on PATH.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MODE=arm
B=
for a in "$@"; do
	case "$a" in
	--host) MODE=host ;;
	--test) MODE=test ;;
	-h|--help)
		echo "usage: tools/build-vault.sh [--host|--test] [BUILD_DIR]" >&2
		exit 0 ;;
	-*)
		echo "usage: tools/build-vault.sh [--host|--test] [BUILD_DIR]" >&2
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

case "$MODE" in
test)
	cargo test $LOCK_FLAG -- --nocapture
	;;
host)
	cargo build $LOCK_FLAG --release
	cp "$CARGO_TARGET_DIR/release/rossini-vault" "$B/rossini-vault-host"
	ls -lh "$B/rossini-vault-host"
	;;
arm)
	rustup target add "$T" --toolchain "$RUSTUP_TOOLCHAIN" >/dev/null 2>&1 || true
	[ -x "$B/tools/bin/cargo-zigbuild" ] || cargo install --locked cargo-zigbuild --root "$B/tools"
	cargo zigbuild $LOCK_FLAG --release --target "$T"
	STRIP=$(find "$RUSTUP_HOME/toolchains" -name llvm-strip -type f | head -1)
	mkdir -p "$ROOT/bin"
	if [ -n "$STRIP" ]; then
		"$STRIP" -o "$ROOT/bin/rossini-vault" "$CARGO_TARGET_DIR/$T/release/rossini-vault"
	else
		cp "$CARGO_TARGET_DIR/$T/release/rossini-vault" "$ROOT/bin/rossini-vault"
	fi
	ls -lh "$ROOT/bin/rossini-vault"
	if command -v sha256sum >/dev/null 2>&1; then
		sha256sum "$ROOT/bin/rossini-vault"
	else
		shasum -a 256 "$ROOT/bin/rossini-vault"
	fi
	;;
esac
