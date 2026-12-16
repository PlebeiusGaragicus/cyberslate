#!/bin/sh
# build-btstack.sh [--host] [BUILD_DIR] — fetch BlueKitchen BTstack v1.8.3 (pinned SHA-256) and compile libbtstack.a
# for cyberslate-btd (ARMv7 static musl by default, or native host with --host).
set -e
HOST=0
if [ "$1" = "--host" ]; then HOST=1; shift; fi
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/.build/cyberslate}
mkdir -p "$B"
B=$(cd "$B" && pwd)

VER=1.8.3
SHA=aa164c64ce3bacc73e214562beb6b2b1e675ccb8f5d6d6764983aa58ddff311a
URL="https://github.com/bluekitchen/btstack/archive/refs/tags/v$VER.tar.gz"
TAR="$B/btstack-$VER.tar.gz"
SRC="$B/btstack-$VER"

if [ ! -f "$TAR" ]; then
	# Reuse workspace-level cache if already downloaded
	for alt in "$ROOT/../.build/btstack/btstack-$VER.tar.gz" "$ROOT/.build/btstack/btstack-$VER.tar.gz"; do
		if [ -f "$alt" ]; then cp "$alt" "$TAR"; break; fi
	done
fi
if [ ! -f "$TAR" ]; then
	echo "build-btstack: fetching btstack v$VER..."
	curl -sSfL -o "$TAR.part" "$URL" || { rm -f "$TAR.part"; exit 1; }
	mv "$TAR.part" "$TAR"
fi

sha256_of() {
	if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | cut -d' ' -f1
	else sha256sum "$1" | cut -d' ' -f1; fi
}
GOT=$(sha256_of "$TAR")
[ "$GOT" = "$SHA" ] || { echo "build-btstack: SHA-256 mismatch ($GOT)" >&2; rm -f "$TAR"; exit 1; }
[ -d "$SRC/src" ] || tar -xzf "$TAR" -C "$B"

if [ "$HOST" = 1 ]; then
	L="$B/lib-host"
	CC="${CC:-cc}"
	AR="${AR:-ar}"
	CFLAGS="-O2 -ffunction-sections -fdata-sections"
else
	L="$B/lib-arm"
	CC="zig cc -target arm-linux-musleabihf -mcpu=cortex_a7"
	AR="zig ar"
	CFLAGS="-O2 -ffunction-sections -fdata-sections"
fi

CFG="$ROOT/src/daemons/btstack_config.h"
OUT="$L/libbtstack.a"
OD="$L/btstack-obj"
mkdir -p "$L" "$OD"

INC="-I$ROOT/src/daemons \
	-I$SRC/src \
	-I$SRC/platform/posix \
	-I$SRC/3rd-party/bluedroid/encoder/include \
	-I$SRC/3rd-party/bluedroid/decoder/include \
	-I$SRC/3rd-party/rijndael \
	-I$SRC/3rd-party/micro-ecc"

# Rebuild if config or script changed or archive missing
SIG="$CC|$CFLAGS|$(sha256_of "$CFG")|$(sha256_of "$0")"
if [ -f "$OUT" ] && [ -f "$OD/.sig" ] && [ "$(cat "$OD/.sig")" = "$SIG" ]; then
	exit 0
fi

rm -rf "$OD"/*.o
SRCS="
src/ad_parser.c
src/btstack_crypto.c
src/btstack_hid.c
src/btstack_hid_parser.c
src/btstack_linked_list.c
src/btstack_memory.c
src/btstack_memory_pool.c
src/btstack_ring_buffer.c
src/btstack_run_loop.c
src/btstack_tlv.c
src/btstack_util.c
src/hci.c
src/hci_cmd.c
src/hci_dump.c
src/hci_event.c
src/hci_event_builder.c
src/l2cap.c
src/l2cap_signaling.c
src/classic/a2dp.c
src/classic/a2dp_source.c
src/classic/avdtp.c
src/classic/avdtp_acceptor.c
src/classic/avdtp_initiator.c
src/classic/avdtp_source.c
src/classic/avdtp_util.c
src/classic/avrcp.c
src/classic/avrcp_controller.c
src/classic/avrcp_target.c
src/classic/btstack_link_key_db_tlv.c
src/classic/btstack_sbc_bluedroid.c
src/classic/btstack_sbc_plc.c
src/classic/hfp.c
src/classic/hfp_ag.c
src/classic/hfp_gsm_model.c
src/classic/hid_host.c
src/classic/rfcomm.c
src/classic/sdp_client.c
src/classic/sdp_client_rfcomm.c
src/classic/sdp_server.c
src/classic/sdp_util.c
src/ble/att_db.c
src/ble/att_dispatch.c
src/ble/att_server.c
src/ble/gatt_client.c
src/ble/le_device_db_tlv.c
src/ble/sm.c
platform/posix/btstack_run_loop_posix.c
platform/posix/btstack_tlv_posix.c
3rd-party/rijndael/rijndael.c
3rd-party/micro-ecc/uECC.c
3rd-party/bluedroid/encoder/srce/sbc_analysis.c
3rd-party/bluedroid/encoder/srce/sbc_dct.c
3rd-party/bluedroid/encoder/srce/sbc_dct_coeffs.c
3rd-party/bluedroid/encoder/srce/sbc_enc_bit_alloc_mono.c
3rd-party/bluedroid/encoder/srce/sbc_enc_bit_alloc_ste.c
3rd-party/bluedroid/encoder/srce/sbc_enc_coeffs.c
3rd-party/bluedroid/encoder/srce/sbc_encoder.c
3rd-party/bluedroid/encoder/srce/sbc_packing.c
3rd-party/bluedroid/decoder/srce/alloc.c
3rd-party/bluedroid/decoder/srce/bitalloc.c
3rd-party/bluedroid/decoder/srce/bitalloc-sbc.c
3rd-party/bluedroid/decoder/srce/bitstream-decode.c
3rd-party/bluedroid/decoder/srce/decoder-oina.c
3rd-party/bluedroid/decoder/srce/decoder-private.c
3rd-party/bluedroid/decoder/srce/decoder-sbc.c
3rd-party/bluedroid/decoder/srce/dequant.c
3rd-party/bluedroid/decoder/srce/framing.c
3rd-party/bluedroid/decoder/srce/framing-sbc.c
3rd-party/bluedroid/decoder/srce/oi_codec_version.c
3rd-party/bluedroid/decoder/srce/synthesis-8-generated.c
3rd-party/bluedroid/decoder/srce/synthesis-dct8.c
3rd-party/bluedroid/decoder/srce/synthesis-sbc.c
"

NCPU=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
printf '%s\n' $SRCS | grep -v '^$' | xargs -P "$NCPU" -n 1 sh -c '
	src="$1"
	out="'"$OD"'/$(echo "$src" | tr / _).o"
	'"$CC"' '"$CFLAGS"' -w '"$INC"' -c "'"$SRC"'/$src" -o "$out"
' _

rm -f "$OUT"
$AR rcs "$OUT" "$OD"/*.o
printf '%s' "$SIG" > "$OD/.sig"
ls -lh "$OUT"
