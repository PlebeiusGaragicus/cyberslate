#!/bin/sh
# build-tailscale.sh — cross-compile a slim static ARMv7 combined tailscaled+tailscale binary for Kobo Libra Colour.
#
#   tools/build-tailscale.sh [OUT_DIR]     (default: ../.build/tailscale-kobo)
#
# Pure Go (CGO_ENABLED=0, linux/arm GOARM=7) with Tailscale's ts_include_cli + embedded ts_omit_* tags so one
# static binary runs natively on Kobo's Linux 4.9.77 kernel with zero libc dependency. Never commit the binary.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$ROOT/../.build/tailscale-kobo}
SRC=${TAILSCALE_SRC:-$ROOT/../.build/tailscale-src}
TAG=${TAILSCALE_TAG:-v1.106.7}

command -v go >/dev/null 2>&1 || { echo "build-tailscale: go is required (brew install go)" >&2; exit 1; }
mkdir -p "$OUT" "$(dirname "$SRC")"

if [ ! -d "$SRC/.git" ]; then
	git clone --depth 1 --branch "$TAG" https://github.com/tailscale/tailscale.git "$SRC"
else
	(cd "$SRC" && git fetch --depth 1 origin "refs/tags/$TAG:refs/tags/$TAG" 2>/dev/null || true)
	(cd "$SRC" && git checkout -q "$TAG")
fi

TAGS="ts_include_cli,ts_omit_aws,ts_omit_bird,ts_omit_completion,ts_omit_drive,ts_omit_kube,ts_omit_relayserver,ts_omit_ssh,ts_omit_taildrop,ts_omit_tap,ts_omit_webclient"
(
	cd "$SRC"
	CGO_ENABLED=0 GOOS=linux GOARCH=arm GOARM=7 \
		go build -trimpath -ldflags="-s -w" -tags "$TAGS" -o "$OUT/tailscaled" ./cmd/tailscaled
)
ln -sf tailscaled "$OUT/tailscale"
ls -lh "$OUT/tailscaled"
