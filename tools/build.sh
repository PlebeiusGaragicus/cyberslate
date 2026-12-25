#!/bin/sh
# build.sh BUILD_DIR — CyberSlate for Kobo Libra Colour (`monza`) → BUILD_DIR/bin/cyberslate + helpers
#
# Compiled from src/toolkit/ (ui, drawing, text, keyboard, editor, helper processes, JSON, TLS), src/boot/ &
# src/shell/ (direct FBInk/32-bpp framebuffer, shell, Apps, sleep screen, lock screen, power/radio/light, Tickets, and
# Settings' pages in src/shell/settings/), src/runtime/ (Python host, voice/LocalSend, vault bridge), src/apps/ (Agent,
# Reader, Books, Audiobooks, Podcasts, Pink Noise, Messages, White Noise, Bitchat, Papers, Storytime, Hotspot Hunt),
# and src/reader/ (ingest, layout, papers).
# Static musl binaries (cyberslate, cyberslate-powerd, cyberslate-netd, cyberslate-btd, kmdns) + dynamic glibc 2.19
# helpers (cyberslate-tts, cyberslate-play, cyberslate-noise, cyberslate-tone, cyberslate-bitchat, cyberslate-mic,
# cyberslate-call, cyberslate-duplex).
#
# tools/build.sh --host BUILD_DIR → BUILD_DIR/cyberslate-host (+ daemon host binaries): Mac build for screenshots
# (`cyberslate-host shot APP OUT.png`) and tap/daemon tests (tools/check.sh).
# tools/build.sh [--kobo] BUILD_DIR → Kobo ARM build (--kobo accepted as a harmless alias).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=
[ "$1" = --host ] && { HOST=1; shift; }
[ "$1" = --kobo ] && shift
R=$ROOT/src
T=$R/toolkit
D=$R/daemons
A=$R/audio
S=$R/sidecars
SRC_DIRS="$T $R/boot $R/shell $R/shell/settings $R/runtime $R/apps $R/apps/audio $R/apps/books $D $A $S"
w() {
	for d in $SRC_DIRS; do [ -f "$d/$1" ] && { echo "$d/$1"; return 0; }; done
	echo "build.sh: no source named $1" >&2; echo "/nonexistent/$1"
}
sha256_check() {
	if command -v shasum >/dev/null 2>&1; then echo "$1  $2" | shasum -a 256 -c - >/dev/null
	else echo "$1  $2" | sha256sum -c - >/dev/null; fi
}
B=${1:?usage: tools/build.sh [--host|--kobo] BUILD_DIR}
mkdir -p "$B"
B=$(cd "$B" && pwd)
CC="zig cc -target arm-linux-musleabihf -mcpu=cortex_a7"
GLIBC_TGT=arm-linux-gnueabihf.2.19
OUT=$B/bin
L=$B/cyberslate-kobo
AR="zig ar"
[ -n "$HOST" ] && CC=cc AR=ar L=$B/cyberslate-hostlib
mkdir -p "$L"

FBINK_REV=886f25f13368859ad8a899b88d04c26e19cda32e
FB=$B/FBInk-kobo
[ -n "$HOST" ] && [ -d "$B/FBInk-master" ] && [ ! -d "$FB" ] && FB=$B/FBInk-master
if [ ! -d "$FB" ]; then
	git clone -q https://github.com/NiLuJe/FBInk.git "$FB"
	git -C "$FB" -c advice.detachedHead=false checkout -q "$FBINK_REV"
	git -C "$FB" submodule -q update --init --depth 1
fi
[ "$(git -C "$FB" rev-parse HEAD)" = "$FBINK_REV" ] || { echo "$(basename "$FB") is not at $FBINK_REV" >&2; exit 1; }
if [ -z "$HOST" ] && [ ! -f "$L/libfbink.a" ]; then
	rm -f "$FB/libi2c.built"
	make -C "$FB" -j8 staticlib KOBO=1 MINIMAL=1 CC="$CC" AR="zig ar" RANLIB="zig ranlib" > "$L/fbink-build.log" 2>&1
	cp "$FB/Release/libfbink.a" "$L/libfbink.a"
fi

BEARSSL_SHA256=6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14
BR=$B/bearssl-0.6
if [ ! -d "$BR" ]; then
	curl -sSfL -o "$B/bearssl-0.6.tar.gz" https://bearssl.org/bearssl-0.6.tar.gz
	sha256_check "$BEARSSL_SHA256" "$B/bearssl-0.6.tar.gz" ||
		{ echo "bearssl-0.6.tar.gz: SHA-256 mismatch" >&2; exit 1; }
	tar -xzf "$B/bearssl-0.6.tar.gz" -C "$B"
fi
if [ ! -f "$L/libbearssl.a" ]; then
	rm -rf "$L/br"; mkdir -p "$L/br"
	for f in $(cd "$BR/src" && ls */*.c settings.c); do
		o=$(echo "$f" | tr / _); o=${o%.c}.o
		$CC -O2 -I"$BR/inc" -I"$BR/src" -c "$BR/src/$f" -o "$L/br/$o"
	done
	$AR rcs "$L/libbearssl.a" "$L"/br/*.o
fi

INC="-I$R"; for d in $SRC_DIRS; do INC="$INC -I$d"; done
INC="$INC -I$FB -I$FB/stb -I$BR/inc"
TK_INC="-I$R -I$T -I$FB -I$FB/stb -I$BR/inc"
APPS_INC="-I$R -I$T -I$R/shell -I$R/apps -I$R/apps/audio -I$R/apps/books -I$FB -I$FB/stb"
HINC="-I$R -I$T -I$D -I$A -I$S"

NCPU=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
NEWEST_H=$(ls -t $(for d in $SRC_DIRS "$R/reader" "$R/third_party" "$R"/third_party/*; do for f in "$d"/*.h; do [ -f "$f" ] && echo "$f"; done; done) "$0" | head -n 1)
UI_DEFS=
dep_stale() {
	o=$1 d=$2
	[ -f "$d" ] || return 0
	for dep in $(tr '\\\n' '  ' < "$d" | sed 's/^[^:]*://'); do
		[ -e "$dep" ] || return 0
		[ "$dep" -nt "$o" ] && return 0
	done
	return 1
}
objs() {
	od=$1 ccf=$2; shift 2
	mkdir -p "$od"
	printf '%s|%s\n' "$ccf" "$UI_DEFS" | cmp -s - "$od/.flags" || { rm -f "$od"/*.o "$od"/*.d; printf '%s|%s\n' "$ccf" "$UI_DEFS" > "$od/.flags"; }
	OBJS= todo=
	for f in "$@"; do
		base=$(basename "${f%.c}")
		o=$od/$base.o d=$od/$base.d
		OBJS="$OBJS $o"
		if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$0" -nt "$o" ] || dep_stale "$o" "$d"; then todo="$todo $f"; fi
	done
	[ -z "$todo" ] && return 0
	# shellcheck disable=SC2086
	printf '%s\n' $todo | OD=$od CCF=$ccf UID_=$UI_DEFS SYS_I=$INC TK_I=$TK_INC APP_I=$APPS_INC xargs -P "$NCPU" -n 1 sh -c '
		base=$(basename "${1%.c}")
		case $1 in */ui_fb.c) x=$UID_ ;; *) x= ;; esac
		case $1 in */src/toolkit/*) inc=$TK_I ;; */src/apps/*) inc=$APP_I ;; *) inc=$SYS_I ;; esac
		$CCF $inc $x -MMD -MF "$OD/$base.d" -c "$1" -o "$OD/$base.o"' _
}
fresh() {
	out=$1; shift
	[ -f "$out" ] || return 1
	[ "$NEWEST_H" -nt "$out" ] && return 1
	for f in "$@"; do [ "$f" -nt "$out" ] && return 1; done
	return 0
}
RB="-Dfbink_open=cs_fbink_open -Dfbink_close=cs_fbink_close -Dfbink_init=cs_fbink_init
	-Dfbink_reinit=cs_fbink_reinit -Dfbink_get_state=cs_fbink_get_state
	-Dfbink_get_fb_pointer=cs_fbink_get_fb_pointer -Dfbink_refresh=cs_fbink_refresh
	-Dfbink_wait_for_complete=cs_fbink_wait_for_complete -Dfbink_get_last_marker=cs_fbink_get_last_marker"
RB=$(echo $RB)
CYBERSLATE_FILES="
	ui_fb.c ui_widgets.c draw.c text.c sys.c cfg.c httpd.c helper.c keyboard.c editor.c dict.c json.c net.c pixcache.c rich.c icons.c image.c stb_impl.c qrcodegen.c settings.c jail.c svg.c blur.c
	shell.c power_state.c watchers.c media_session.c os.c cyberslate.c stubs.c evdev_input.c daemon_cli.c app_apps.c app_icons.c app_wordmark.c app_info.c tiles.c status.c statusrow.c btstate.c nightshift.c ssh.c light.c wifi.c wifi_need.c radio.c awake.c battlog.c
	startup.c cover.c voicepick.c lockscreen.c screensaver.c sleepscreen.c powermenu.c standby.c buttons.c screenshot.c markup.c datepick.c field.c app_tickets.c
	app_wifinets.c app_ssh.c sshshare.c app_bluetooth.c app_display.c app_screensaver.c app_sync.c app_button.c
	app_battery.c app_keyboard.c app_webconfig.c webconfig.c app_providers.c app_nightshift.c app_hidden.c app_about.c
	pyapp.c pyapp_catalog.c pyapp_render.c pyapp_rpc.c pyapp_zygote.c pyapp_vault_bridge.c pyapp_books.c pyapp_media.c pyapp_net.c pyapp_check.c headset.c dictate.c vglyph.c call.c llm_core.c llm_stream.c voice.c piggyback.c piggyback_serve.c cab_web.c localsend_serve.c localsend.c ownnet.c transcript.c voices.c bookdirs.c tickets.c
	vault.c vault_ui.c cashu_serve.c seeds_serve.c
	agentopts.c chatdoor.c models.c readaloud.c
	app_reader.c reader_store.c reader_tts.c reader_player.c app_books.c booktools.c bookctx.c speak.c
	app_audio.c app_audiobooks.c ab_engine.c ab_ai.c ab_cards.c player_ui.c abook.c abook_serve.c mp4.c app_podcasts.c pod.c
	calsync.c ical.c"
LINUX_ONLY="xfbink.c hwkbd.c"
SRCS=
for f in $CYBERSLATE_FILES; do SRCS="$SRCS $(w "$f")"; done
for f in "$R"/reader/*.c; do SRCS="$SRCS $f"; done
if [ -n "$HOST" ]; then
	mkdir -p "$B/hostinc/linux"
	printf 'struct fb_var_screeninfo;\nstruct fb_fix_screeninfo;\n' > "$B/hostinc/linux/fb.h"
	# shellcheck disable=SC2086
	objs "$B/obj-host" "cc -O1 -g -Wall -Wextra -Wno-unused-function -I$B/hostinc" "$T/ui.c" "$T/host_fbink.c" "$R/boot/host_stubs.c" $SRCS
	# shellcheck disable=SC2086
	cc -g -o "$B/cyberslate-host" $OBJS "$L/libbearssl.a" -lm
	ls -l "$B/cyberslate-host"
	fresh "$B/cyberslate-powerd-host" "$D/cyberslate_powerd.c" ||
		cc -O1 -g -Wall -Wextra -o "$B/cyberslate-powerd-host" "$D/cyberslate_powerd.c"
	ls -l "$B/cyberslate-powerd-host"
	fresh "$B/cyberslate-netd-host" "$D/cyberslate_netd.c" "$D/power_hear.h" ||
		cc -O1 -g -Wall -Wextra -o "$B/cyberslate-netd-host" "$D/cyberslate_netd.c"
	ls -l "$B/cyberslate-netd-host"
	"$ROOT/tools/build-btstack.sh" --host "$B"
	BT_SRC="$B/btstack-1.8.3"
	BT_INC="-I$D -I$BT_SRC/src -I$BT_SRC/platform/posix -I$BT_SRC/3rd-party/bluedroid/encoder/include -I$BT_SRC/3rd-party/bluedroid/decoder/include"
	fresh "$B/cyberslate-btd-host" "$D/cyberslate_btd.c" "$D/btd_audio.c" "$D/btd_profiles.c" "$D/btd_int.h" "$D/power_hear.h" "$D/btd_stpbt.c" "$D/btd_stpbt.h" "$D/btstack_config.h" "$B/lib-host/libbtstack.a" ||
		cc -O1 -g -Wall -Wextra -Wl,-dead_strip $BT_INC -o "$B/cyberslate-btd-host" "$D/cyberslate_btd.c" "$D/btd_audio.c" "$D/btd_profiles.c" "$D/btd_stpbt.c" "$B/lib-host/libbtstack.a" -lm
	ls -l "$B/cyberslate-btd-host"
	fresh "$L/sonic.o" "$R/third_party/sonic.c" ||
		cc -O2 -c -o "$L/sonic.o" "$R/third_party/sonic.c"
	CALLSRC="$A/cyberslate_call.c $A/call_mic.c $A/call_tts.c $A/call_llm.c $A/call_stt.c"
	fresh "$B/cyberslate-call-host" $CALLSRC "$A/call_int.h" "$A/mic_wave.c" "$A/mic_wave.h" "$A/sco_dict.c" "$A/sco_dict.h" "$A/sco_cue.c" "$A/sco_cue.h" "$A/host_audio_stubs.c" "$R/toolkit/json.c" "$R/toolkit/json.h" "$L/sonic.o" ||
		cc -O1 -g -Wall -Wextra -I"$A" -I"$D" -I"$S" -I"$R" -I"$R/toolkit" -o "$B/cyberslate-call-host" \
			$CALLSRC "$A/mic_wave.c" "$A/sco_dict.c" "$A/sco_cue.c" "$A/host_audio_stubs.c" "$R/toolkit/json.c" "$L/sonic.o" -lpthread -lm
	ls -l "$B/cyberslate-call-host"
	exit 0
fi
for f in $LINUX_ONLY; do SRCS="$SRCS $(w "$f")"; done
mkdir -p "$OUT"
UI_DEFS=$RB
# shellcheck disable=SC2086
objs "$L/obj" "$CC -O2 -Wall -Wextra" "$T/ui.c" $SRCS
# shellcheck disable=SC2086
$CC -static -s -o "$OUT/cyberslate" $OBJS "$L/libfbink.a" "$L/libbearssl.a" -lm
ls -l "$OUT/cyberslate"
GCC="zig cc -target $GLIBC_TGT -mcpu=cortex_a7"
# Glibc <=2.21 ELF_DYNAMIC_DO_REL assumes .rel.plt immediately follows .rel.dyn when BIND_NOW/RTLD_NOW.
printf 'SECTIONS { .rel.plt : { *(.rel.plt) } } INSERT AFTER .rel.dyn;\n' >"$L/rel-contig.lds"
GCC="$GCC -Qunused-arguments -Wl,-T,$L/rel-contig.lds"

fresh "$L/sonic.o" "$R/third_party/sonic.c" ||
	$GCC -O2 -c -o "$L/sonic.o" "$R/third_party/sonic.c"
fresh "$OUT/cyberslate-tts" "$A/cyberslate_tts.c" "$A/audio_shared.h" "$D/btd_pcm.h" "$L/sonic.o" ||
$GCC -O2 -s -Wall -Wextra $HINC \
	-o "$OUT/cyberslate-tts" "$A/cyberslate_tts.c" "$L/sonic.o" -ldl -lpthread -lm
if strings "$OUT/cyberslate-tts" | grep -qxE 'stdout|stderr|stdin'; then
	echo "cyberslate-tts imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
fi
ls -l "$OUT/cyberslate-tts"

# Bitchat BLE helper over cyberslate-btd + dlopen'ed zlib + Monocypher
fresh "$OUT/cyberslate-bitchat" "$S/cyberslate_bitchat.c" "$R/third_party/monocypher/monocypher.c" "$R/third_party/monocypher/monocypher-ed25519.c" ||
$GCC -O2 -s -Wall -Wextra $HINC -o "$OUT/cyberslate-bitchat" \
	"$S/cyberslate_bitchat.c" "$R/third_party/monocypher/monocypher.c" "$R/third_party/monocypher/monocypher-ed25519.c" -ldl -lpthread
if strings "$OUT/cyberslate-bitchat" | grep -qxE 'stdout|stderr|stdin'; then
	echo "cyberslate-bitchat imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
fi
ls -l "$OUT/cyberslate-bitchat"

FAAD2_SHA256=ee479ccbae4a8387ab696e6f21a481bd83fe3881471cafa81b4ae59d7d3aed43
FD=$B/faad2-2.11.4
if [ ! -d "$FD" ]; then
	curl -sSfL -o "$B/faad2-2.11.4.tar.gz" https://github.com/knik0/faad2/archive/refs/tags/2.11.4.tar.gz
	sha256_check "$FAAD2_SHA256" "$B/faad2-2.11.4.tar.gz" ||
		{ echo "faad2-2.11.4.tar.gz: SHA-256 mismatch" >&2; exit 1; }
	tar -xzf "$B/faad2-2.11.4.tar.gz" -C "$B"
fi
if [ ! -f "$L/faad/libfaad.a" ]; then
	rm -rf "$L/faad"; mkdir -p "$L/faad"
	for f in "$FD"/libfaad/*.c; do
		$GCC -O2 -DAPPLY_DRC -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DHAVE_STRINGS_H=1 -DHAVE_SYS_STAT_H=1 \
			-DHAVE_SYS_TYPES_H=1 -DHAVE_LRINTF=1 -DPACKAGE_VERSION='"2.11.4"' -I"$FD/include" -I"$FD/libfaad" \
			-include "$A/faad_quiet.h" \
			-c "$f" -o "$L/faad/$(basename "${f%.c}").o"
	done
	zig ar rcs "$L/faad/libfaad.a" "$L"/faad/*.o
fi

RNNOISE_SHA256=488f6d6eb5f021f18e14fd194150b264bd1798b24f3ac8d54a778ab95aebff61
RD=$B/rnnoise-0.1
if [ ! -d "$RD" ]; then
	curl -sSfL -o "$B/rnnoise-0.1.tar.gz" https://github.com/xiph/rnnoise/archive/refs/tags/v0.1.tar.gz
	sha256_check "$RNNOISE_SHA256" "$B/rnnoise-0.1.tar.gz" ||
		{ echo "rnnoise-0.1.tar.gz: SHA-256 mismatch" >&2; exit 1; }
	tar -xzf "$B/rnnoise-0.1.tar.gz" -C "$B"
fi
if [ ! -f "$L/rnnoise/librnnoise.a" ]; then
	rm -rf "$L/rnnoise"; mkdir -p "$L/rnnoise"
	for f in denoise rnn rnn_data pitch kiss_fft celt_lpc; do
		$GCC -O2 -w -I"$RD/include" -c "$RD/src/$f.c" -o "$L/rnnoise/$f.o"
	done
	zig ar rcs "$L/rnnoise/librnnoise.a" "$L"/rnnoise/*.o
fi

SBC_SHA256=8f12368e1dbbf55e14536520473cfb338c84b392939cc9b64298360fd4a07992
SD=$B/sbc-2.0
if [ ! -d "$SD" ]; then
	curl -sSfL -o "$B/sbc-2.0.tar.xz" https://www.kernel.org/pub/linux/bluetooth/sbc-2.0.tar.xz
	sha256_check "$SBC_SHA256" "$B/sbc-2.0.tar.xz" ||
		{ echo "sbc-2.0.tar.xz: SHA-256 mismatch" >&2; exit 1; }
	tar -xJf "$B/sbc-2.0.tar.xz" -C "$B"
fi
if [ ! -f "$L/sbc/libsbc.a" ]; then
	rm -rf "$L/sbc"; mkdir -p "$L/sbc"
	for f in sbc sbc_primitives; do
		$GCC -O2 -w -DSBC_HIGH_PRECISION -I"$SD" -c "$SD/sbc/$f.c" -o "$L/sbc/$f.o"
	done
	zig ar rcs "$L/sbc/libsbc.a" "$L"/sbc/*.o
fi

MICSRC="$A/sco_session.c $A/sco_cue.c $A/cvsd.c $A/msbc.c $A/memo_clean.c"
MICLIB="$L/rnnoise/librnnoise.a $L/sbc/libsbc.a"
fresh "$OUT/cyberslate-mic" "$A/cyberslate_mic.c" "$A/mic_wave.c" "$A/mic_wave.h" "$A/record_words.c" "$A/record_words.h" "$A/stt_ws.c" "$A/stt_ws.h" "$R/toolkit/json.c" "$R/toolkit/json.h" $MICSRC $MICLIB ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$RD/include" -I"$SD" -I"$R" -I"$R/toolkit" -o "$OUT/cyberslate-mic" "$A/cyberslate_mic.c" "$A/mic_wave.c" "$A/record_words.c" "$A/stt_ws.c" "$R/toolkit/json.c" $MICSRC \
	$MICLIB -lpthread -lm -ldl
CALLSRC="$A/cyberslate_call.c $A/call_mic.c $A/call_tts.c $A/call_llm.c $A/call_stt.c"
fresh "$OUT/cyberslate-call" $CALLSRC "$A/call_int.h" "$A/mic_wave.c" "$A/mic_wave.h" "$A/sco_dict.c" "$A/sco_dict.h" "$A/stt_ws.c" "$A/stt_ws.h" "$R/toolkit/json.c" "$R/toolkit/json.h" $MICSRC $MICLIB "$L/sonic.o" ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$RD/include" -I"$SD" -I"$R" -I"$R/toolkit" -o "$OUT/cyberslate-call" $CALLSRC "$A/mic_wave.c" "$A/sco_dict.c" "$A/stt_ws.c" "$R/toolkit/json.c" $MICSRC \
	$MICLIB "$L/sonic.o" -lpthread -lm -ldl
fresh "$OUT/cyberslate-duplex" "$A/cyberslate_duplex.c" "$A/playout.c" "$A/playout.h" "$A/mic_wave.c" "$A/mic_wave.h" "$A/sco_dict.c" "$A/sco_dict.h" "$A/sco_session.c" "$A/sco_cue.c" "$A/sco_cue.h" "$A/cvsd.c" "$A/msbc.c" "$L/sbc/libsbc.a" ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$SD" -o "$OUT/cyberslate-duplex" "$A/cyberslate_duplex.c" "$A/playout.c" "$A/mic_wave.c" "$A/sco_dict.c" "$A/sco_session.c" "$A/sco_cue.c" "$A/cvsd.c" "$A/msbc.c" \
	"$L/sbc/libsbc.a" -lpthread -lm -ldl

# Standalone pure-Linux OS daemons (static musl)
fresh "$OUT/cyberslate-powerd" "$D/cyberslate_powerd.c" ||
$CC -static -O2 -s -Wall -Wextra -o "$OUT/cyberslate-powerd" "$D/cyberslate_powerd.c"
ls -l "$OUT/cyberslate-powerd"
fresh "$OUT/cyberslate-netd" "$D/cyberslate_netd.c" "$D/power_hear.h" ||
$CC -static -O2 -s -Wall -Wextra -o "$OUT/cyberslate-netd" "$D/cyberslate_netd.c"
ls -l "$OUT/cyberslate-netd"
"$ROOT/tools/build-btstack.sh" "$B"
BT_SRC="$B/btstack-1.8.3"
BT_INC="-I$D -I$BT_SRC/src -I$BT_SRC/platform/posix -I$BT_SRC/3rd-party/bluedroid/encoder/include -I$BT_SRC/3rd-party/bluedroid/decoder/include"
fresh "$OUT/cyberslate-btd" "$D/cyberslate_btd.c" "$D/btd_audio.c" "$D/btd_profiles.c" "$D/btd_int.h" "$D/power_hear.h" "$D/btd_stpbt.c" "$D/btd_stpbt.h" "$D/btstack_config.h" "$B/lib-arm/libbtstack.a" ||
$CC -static -Os -s -Wall -Wextra -ffunction-sections -fdata-sections -Wl,--gc-sections $BT_INC -o "$OUT/cyberslate-btd" "$D/cyberslate_btd.c" "$D/btd_audio.c" "$D/btd_profiles.c" "$D/btd_stpbt.c" "$B/lib-arm/libbtstack.a" -lm
ls -l "$OUT/cyberslate-btd"

# mDNS responder for SSH (NAME.local): static musl
mkdir -p "$OUT/sshd"
fresh "$OUT/sshd/kmdns" "$ROOT/device/sshd/kmdns.c" ||
$CC -static -Os -s -Wall -Wextra -o "$OUT/sshd/kmdns" "$ROOT/device/sshd/kmdns.c"
ls -l "$OUT/sshd/kmdns"

for f in cyberslate-mic cyberslate-call cyberslate-duplex; do
	if strings "$OUT/$f" | grep -qxE 'stdout|stderr|stdin'; then
		echo "$f imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
	fi
	ls -l "$OUT/$f"
done

fresh "$OUT/cyberslate-play" "$A/cyberslate_play.c" "$A/audio_shared.h" "$A/audio_fx.c" "$T/mp4.c" "$L/sonic.o" "$L/faad/libfaad.a" ||
$GCC -O2 -s -Wall -Wextra -D_FILE_OFFSET_BITS=64 $HINC -I"$FD/include" \
	-o "$OUT/cyberslate-play" "$A/cyberslate_play.c" "$A/audio_fx.c" "$T/mp4.c" "$L/sonic.o" "$L/faad/libfaad.a" \
	-ldl -lpthread -lm
if strings "$OUT/cyberslate-play" | grep -qxE 'stdout|stderr|stdin'; then
	echo "cyberslate-play imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
fi
ls -l "$OUT/cyberslate-play"

fresh "$OUT/cyberslate-noise" "$A/cyberslate_noise.c" "$A/audio_shared.h" "$D/btd_pcm.h" "$A/noise_synth.c" ||
$GCC -O2 -s -Wall -Wextra $HINC \
	-o "$OUT/cyberslate-noise" "$A/cyberslate_noise.c" "$A/noise_synth.c" -ldl -lpthread -lm
if strings "$OUT/cyberslate-noise" | grep -qxE 'stdout|stderr|stdin'; then
	echo "cyberslate-noise imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
fi
ls -l "$OUT/cyberslate-noise"

fresh "$OUT/cyberslate-tone" "$A/cyberslate_tone.c" "$A/audio_shared.h" "$D/btd_pcm.h" "$A/tone_synth.c" "$A/tone_synth.h" ||
$GCC -O2 -s -Wall -Wextra $HINC \
	-o "$OUT/cyberslate-tone" "$A/cyberslate_tone.c" "$A/tone_synth.c" -ldl -lpthread -lm
if strings "$OUT/cyberslate-tone" | grep -qxE 'stdout|stderr|stdin'; then
	echo "cyberslate-tone imports a stdio data symbol: it would crash before main on the device" >&2; exit 1
fi
ls -l "$OUT/cyberslate-tone"
