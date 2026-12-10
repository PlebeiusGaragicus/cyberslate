#!/bin/sh
# build-rossini.sh BUILD_DIR — the Kindle Basic 2024's apps → rossini/bin/rossini
# (`rossini chat|calendar|todo|ssh`)
#
# rossini/src (main, the X window, the FBInk front, stubs, To-do and its CalDAV sync, Journal, New event, Apps and its
# row of switches, Today and the sleep screen's daemon, Screensaver, the Block Clock, the gesture watcher, Messages,
# Papers, and the screens once shared with the older Kindles: Agenda (Calendar), BookChat (the Agent), Reader, Books,
# Eyeball, Wi-Fi, SSH, Audiobooks, Podcasts, Bitchat) + the toolkit (rossini/src/toolkit: ui, drawing, text, keyboard,
# editor, helper processes, JSON, TLS) and the Reader's engine (rossini/src/reader: ingest, layout, arXiv papers).
# Until 2026-11-12 the shared part lived in rossini/src (docs/plan-cleanup.md step 6).
# Also rossini/bin/rossini-tts (rossini/src/rossini_tts.c, the Reader's Listen voice: Amazon's engine and
# libaudioClient are glibc, so it's its own dynamic glibc program; zig's gnueabihf.2.20 as lab/tts/ and lab/audiobook/ found),
# and rossini/bin/rossini-bt (rossini/src/rossini_bt.c, a keyboard's Connect/Disconnect: libace_bt.so, glibc too),
# and rossini/bin/rossini-bitchat (rossini/src/rossini_bitchat.c, Bitchat's Bluetooth LE, protocol and crypto; glibc).
# FBInk: master at FBINK_REV (v1.25.0 doesn't know Rossini; master does — the
# jailbreak's own fbink is built from it), cloned into BUILD_DIR/FBInk-master and built as a
# static library (MINIMAL: framebuffer + refresh). The toolkit's ui.c is compiled with
# -Dfbink_*=rb_fbink_* so its calls go through rossini/src/xfbink.c (draw directly, or via X).
# BearSSL 0.6 (the chat's TLS, net.c) is built once into BUILD_DIR/rossini-arm; its tarball is
# fetched and its SHA-256 checked.
# Static musl hard-float binary via zig cc (the device's userland is armhf; nothing dynamic).
#
# tools/build-rossini.sh --host BUILD_DIR (2026-11-12) → BUILD_DIR/rossini-host: the same program for the Mac, to draw
# its screens there (`rossini-host shot APP OUT.png`; tools/shots-rossini.sh draws them all). The framebuffer is memory
# (rossini/src/toolkit/host_fbink.c in place of xfbink.c); the gesture watcher and the Bluetooth keyboard's reader, which
# need Linux's input devices, are left out (rossini/src/host_stubs.c). The helpers (rossini-tts, -play, -bt, -bitchat)
# are not built for the Mac.
#
# tools/build-rossini.sh --chit BUILD_DIR (2026-11-12, docs/plan-credit-chit.md) → rossini/bin/chit: Bitchit, the credit
# chit: the shared files (shell.c, the toolkit, the screens it uses: the Block Clock, Wi-Fi, SSH, Bluetooth, Battery,
# Unlock) and its own in chit/src/ (bitchit_main.c, bitchit_apps.c, the wallet, Seeds). No stubs: no shared file it
# links reaches into a CyberSlate app (Web Config and the sync left with chit_stubs.c, 2026-11-13). No -DCHIT since 2026-11-13 (docs/plan-bitchit-split.md: what differs
# is in its own files, or a setting its prog_init sets). For every Kindle we have: built for the
# Cortex-A9 (the PW4 and PW2; it runs on the A7s too), its FBInk and BearSSL in BUILD_DIR/chit-arm. No glibc helpers.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=
[ "$1" = --host ] && { HOST=1; shift; }
R=$ROOT/src
T=$R/toolkit
H=$R/helpers
SRC_DIRS="$T $R/system $R/apps $R/apps/audio $R/apps/books $R/apps/agent $R/apps/calendar $R/apps/messages $R/apps/settings $R/apps/example $H"
w() {
	for d in $SRC_DIRS; do [ -f "$d/$1" ] && { echo "$d/$1"; return 0; }; done
	echo "build-rossini.sh: no source named $1" >&2; echo "/nonexistent/$1"
}
sha256_check() {
	if command -v shasum >/dev/null 2>&1; then echo "$1  $2" | shasum -a 256 -c - >/dev/null
	else echo "$1  $2" | sha256sum -c - >/dev/null; fi
}
B=${1:?usage: tools/build-rossini.sh [--host] BUILD_DIR}
mkdir -p "$B"
B=$(cd "$B" && pwd)
CC="zig cc -target arm-linux-musleabihf -mcpu=cortex_a7"
L=$B/rossini-arm
AR="zig ar"
[ -n "$HOST" ] && CC=cc AR=ar L=$B/rossini-hostlib
mkdir -p "$L"

FBINK_REV=886f25f13368859ad8a899b88d04c26e19cda32e
FB=$B/FBInk-master
if [ ! -d "$FB" ]; then
	git clone -q https://github.com/NiLuJe/FBInk.git "$FB"
	git -C "$FB" -c advice.detachedHead=false checkout -q "$FBINK_REV"
	git -C "$FB" submodule -q update --init --depth 1
fi
[ "$(git -C "$FB" rev-parse HEAD)" = "$FBINK_REV" ] || { echo "FBInk-master is not at $FBINK_REV" >&2; exit 1; }
if [ -z "$HOST" ] && [ ! -f "$L/libfbink.a" ]; then
	touch "$FB/libi2c.built"   # Kobo-only dependency; the Makefile wants it for every target
	make -C "$FB" -j8 staticlib KINDLE=1 MINIMAL=1 CC="$CC" AR="zig ar" RANLIB="zig ranlib" > "$L/fbink-build.log" 2>&1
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
HINC="-I$R -I$H"   # (the glibc helpers: their own folder, and third_party/ by its path)

# Per-file objects with compiler-generated header dependency files (-MMD -MF):
# only sources whose .c, included .h, flags, or this script changed are recompiled, in parallel.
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
	printf '%s\n' $todo | OD=$od CCF=$ccf UID_=$UI_DEFS xargs -P "$NCPU" -n 1 sh -c '
		base=$(basename "${1%.c}")
		case $1 in */ui.c) x=$UID_ ;; *) x= ;; esac
		$CCF $x -MMD -MF "$OD/$base.d" -c "$1" -o "$OD/$base.o"' _
}
# fresh OUT FILE…: OUT is newer than every FILE, our headers and this script (a helper needn't be built again)
fresh() {
	out=$1; shift
	[ -f "$out" ] || return 1
	[ "$NEWEST_H" -nt "$out" ] && return 1
	for f in "$@"; do [ "$f" -nt "$out" ] && return 1; done
	return 0
}
RB="-Dfbink_open=rb_fbink_open -Dfbink_close=rb_fbink_close -Dfbink_init=rb_fbink_init
	-Dfbink_reinit=rb_fbink_reinit -Dfbink_get_state=rb_fbink_get_state
	-Dfbink_get_fb_pointer=rb_fbink_get_fb_pointer -Dfbink_refresh=rb_fbink_refresh
	-Dfbink_wait_for_complete=rb_fbink_wait_for_complete -Dfbink_get_last_marker=rb_fbink_get_last_marker"
RB=$(echo $RB)   # (one line)
CYBERSLATE_FILES="
	draw.c text.c sys.c cfg.c httpd.c helper.c keyboard.c editor.c dict.c json.c net.c pixcache.c rich.c icons.c image.c stb_impl.c qrcodegen.c settings.c jail.c svg.c
	shell.c cyberslate.c x11.c stubs.c app_apps.c tiles.c status.c statusrow.c light.c wifi.c wifi_need.c radio.c awake.c battlog.c
	ourside.c cover.c lockscreen.c sleepscreen.c powermenu.c screenshot.c markup.c datepick.c field.c
	pyapp.c pyapp_media.c pyapp_net.c pyapp_check.c headset.c dictate.c vglyph.c call.c llm_core.c llm_stream.c voice.c piggyback.c piggyback_serve.c localsend_serve.c localsend.c ownnet.c transcript.c
	vault.c vault_ui.c cashu_serve.c
	agent_chat.c agent_picker.c agent_home.c agent_call.c llm.c agenttools.c agentopts.c
	app_reader.c app_books.c booktools.c speak.c
	app_audiobooks.c player_ui.c abook.c abook_serve.c mp4.c app_podcasts.c pod.c app_pinknoise.c noise_synth.c
	calsync.c ical.c
	app_messages.c app_whitenoise.c app_bitchat.c
	app_papers.c papers_topics.c app_storytime.c app_tickets.c app_example.c
	app_wifi.c app_wifinets.c app_ssh.c sshshare.c app_bluetooth.c app_screensaver.c app_sync.c app_button.c app_power.c
	app_battery.c app_keyboard.c app_hotspot.c app_webconfig.c webconfig.c app_providers.c app_nightshift.c app_hidden.c app_about.c"
LINUX_ONLY="xfbink.c watch.c hwkbd.c"
SRCS=
for f in $CYBERSLATE_FILES; do SRCS="$SRCS $(w "$f")"; done
for f in "$R"/reader/*.c; do SRCS="$SRCS $f"; done   # (the Reader and its ingest: the Agent's books, Papers' papers)
if [ -n "$HOST" ]; then
	mkdir -p "$B/hostinc/linux"   # (fbink.h includes <linux/fb.h> for two struct names only)
	printf 'struct fb_var_screeninfo;\nstruct fb_fix_screeninfo;\n' > "$B/hostinc/linux/fb.h"
	# shellcheck disable=SC2086
	objs "$B/obj-host" "cc -O1 -g -Wall -Wextra -Wno-unused-function $INC -I$B/hostinc" "$T/ui.c" "$T/host_fbink.c" "$R/system/host_stubs.c" $SRCS
	# shellcheck disable=SC2086
	cc -g -o "$B/rossini-host" $OBJS "$L/libbearssl.a" -lm
	ls -l "$B/rossini-host"
	exit 0
fi
for f in $LINUX_ONLY; do SRCS="$SRCS $(w "$f")"; done
mkdir -p "$ROOT/bin"
UI_DEFS=$RB
# shellcheck disable=SC2086
objs "$L/obj" "$CC -O2 -Wall -Wextra $INC" "$T/ui.c" $SRCS
# shellcheck disable=SC2086
$CC -static -s -o "$ROOT/bin/rossini" $OBJS "$L/libfbink.a" "$L/libbearssl.a" -lm
ls -l "$ROOT/bin/rossini"
# (since 2026-11-09 with minimp3 and Sonic, as rossini-play: the Studio's voices arrive as MP3 and are sped up here)
fresh "$L/sonic.o" "$R/third_party/sonic.c" ||
	zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -c -o "$L/sonic.o" "$R/third_party/sonic.c"
# (each helper below: built again only when one of its sources, a header or this script is newer than it)
fresh "$ROOT/bin/rossini-tts" "$H/rossini_tts.c" "$L/sonic.o" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra $HINC \
	-o "$ROOT/bin/rossini-tts" "$H/rossini_tts.c" "$L/sonic.o" -ldl -lpthread -lm
if strings "$ROOT/bin/rossini-tts" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-tts imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-tts"
fresh "$ROOT/bin/rossini-bt" "$H/rossini_bt.c" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra $HINC -o "$ROOT/bin/rossini-bt" \
	"$H/rossini_bt.c" -ldl
ls -l "$ROOT/bin/rossini-bt"
# Hands-Free inside btmanagerd (2026-11-28, docs/plan-bt-mic.md): a library LD_PRELOADed into our own btmanagerd
# (tools/hfp-lab.sh), not deployed by deploy-rossini.sh yet
fresh "$ROOT/bin/rossini-hfp.so" "$H/rossini_hfp.c" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra -fPIC -shared $HINC \
	-o "$ROOT/bin/rossini-hfp.so" "$H/rossini_hfp.c" -ldl -lpthread
if strings "$ROOT/bin/rossini-hfp.so" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-hfp.so imports a stdio data symbol" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-hfp.so"
# Bitchat's helper (2026-11-08): BLE through libace_bt.so (our own declarations, ace_ble.h; on the Oasis 3, Broadcom's
# libbsa.so: bsa_ble.h) and zlib, dlopen'ed from the
# Kindle; the crypto built in (Monocypher 4.0.2, rossini/src/third_party/monocypher, since 2026-11-14); glibc, write()
# only, as rossini-play
# (-rdynamic: the Oasis's libbsa.so takes g_lab126_log_mask from the program: rossini/src/bsa_ble.h)
fresh "$ROOT/bin/rossini-bitchat" "$H/rossini_bitchat.c" "$R/third_party/monocypher/monocypher.c" "$R/third_party/monocypher/monocypher-ed25519.c" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra $HINC -rdynamic -o "$ROOT/bin/rossini-bitchat" \
	"$H/rossini_bitchat.c" "$R/third_party/monocypher/monocypher.c" "$R/third_party/monocypher/monocypher-ed25519.c" -ldl -lpthread
if strings "$ROOT/bin/rossini-bitchat" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-bitchat imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-bitchat"
# Audiobooks' player (2026-11-08): minimp3 + Sonic (rossini/src/third_party), libaudioClient dlopen'd, as rossini-tts;
# M4B/M4A (phase 3): mp4.c and FAAD2 2.11.4 (GPL-2.0+, as FBInk's GPL-3.0 already is here; the release tarball's
# SHA-256 checked), built once for the glibc target into BUILD_DIR/rossini-arm/faad
FAAD2_SHA256=ee479ccbae4a8387ab696e6f21a481bd83fe3881471cafa81b4ae59d7d3aed43
FD=$B/faad2-2.11.4
GCC="zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7"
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
			-include "$H/faad_quiet.h" \
			-c "$f" -o "$L/faad/$(basename "${f%.c}").o"
	done
	zig ar rcs "$L/faad/libfaad.a" "$L"/faad/*.o
fi
# The headset mic recorded (2026-11-28): /dev/rossini_sco + rossini-hfp's FIFO, CVSD in cvsd.c, the hiss out with
# RNNoise 0.1 (Xiph/Mozilla, BSD-3: the release tarball's SHA-256 checked; built once into BUILD_DIR/rossini-arm/rnnoise)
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
	for f in denoise rnn rnn_data pitch kiss_fft celt_lpc; do   # (theirs: -w, as FAAD2's quieted)
		$GCC -O2 -w -I"$RD/include" -c "$RD/src/$f.c" -o "$L/rnnoise/$f.o"
	done
	zig ar rcs "$L/rnnoise/librnnoise.a" "$L"/rnnoise/*.o
fi
# Wideband calls (2026-11-30): mSBC is BlueZ's libsbc 2.0 (LGPL-2.1; kernel.org's tarball, its SHA-256 checked; built
# once into BUILD_DIR/rossini-arm/sbc). SBC_HIGH_PRECISION: plain C only (its NEON and ARMv6 paths are inline assembly).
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
	for f in sbc sbc_primitives; do   # (theirs: -w)
		$GCC -O2 -w -DSBC_HIGH_PRECISION -I"$SD" -c "$SD/sbc/$f.c" -o "$L/sbc/$f.o"
	done
	zig ar rcs "$L/sbc/libsbc.a" "$L"/sbc/*.o
fi
MICSRC="$H/sco_session.c $H/cvsd.c $H/msbc.c $H/memo_clean.c"   # (the call audio, its coders, the cleaning: both helpers')
MICLIB="$L/rnnoise/librnnoise.a $L/sbc/libsbc.a"
fresh "$ROOT/bin/rossini-mic" "$H/rossini_mic.c" "$H/mic_wave.c" "$H/mic_wave.h" $MICSRC $MICLIB ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$RD/include" -I"$SD" -o "$ROOT/bin/rossini-mic" "$H/rossini_mic.c" "$H/mic_wave.c" $MICSRC \
	$MICLIB -lm
# Turn-based voice call helper (Claude or ABVStudio LLM over headset SCO)
fresh "$ROOT/bin/rossini-call" "$H/rossini_call.c" "$H/mic_wave.c" "$H/mic_wave.h" "$R/toolkit/json.c" "$R/toolkit/json.h" $MICSRC $MICLIB "$L/sonic.o" ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$RD/include" -I"$SD" -I"$R" -I"$R/toolkit" -o "$ROOT/bin/rossini-call" "$H/rossini_call.c" "$H/mic_wave.c" "$R/toolkit/json.c" $MICSRC \
	$MICLIB "$L/sonic.o" -lpthread -lm
# Talk's call (2026-12-01): the headset's audio both ways over a WebSocket to ABVStudio's full-duplex models (the
# Kindle's libcurl, dlopen)
fresh "$ROOT/bin/rossini-duplex" "$H/rossini_duplex.c" "$H/playout.c" "$H/playout.h" "$H/sco_session.c" "$H/cvsd.c" "$H/msbc.c" "$L/sbc/libsbc.a" ||
$GCC -O2 -s -Wall -Wextra $HINC -I"$SD" -o "$ROOT/bin/rossini-duplex" "$H/rossini_duplex.c" "$H/playout.c" "$H/sco_session.c" "$H/cvsd.c" "$H/msbc.c" \
	"$L/sbc/libsbc.a" -lpthread -lm -ldl
# the framework's one answer powerd needs, with Amazon's UI down (2026-11-28, docs/plan-our-side-only.md)
fresh "$ROOT/bin/rossini-kaf" "$H/rossini_kaf.c" ||
$GCC -O2 -s -Wall -Wextra $HINC -o "$ROOT/bin/rossini-kaf" "$H/rossini_kaf.c" -ldl
for f in rossini-mic rossini-call rossini-duplex rossini-kaf; do
	if strings "$ROOT/bin/$f" | grep -qxE 'stdout|stderr|stdin'; then
		echo "$f imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
	fi
	ls -l "$ROOT/bin/$f"
done
fresh "$ROOT/bin/rossini-play" "$H/rossini_play.c" "$H/audio_fx.c" "$H/mp4.c" "$L/sonic.o" "$L/faad/libfaad.a" ||
$GCC -O2 -s -Wall -Wextra -D_FILE_OFFSET_BITS=64 $HINC -I"$FD/include" \
	-o "$ROOT/bin/rossini-play" "$H/rossini_play.c" "$H/audio_fx.c" "$H/mp4.c" "$L/sonic.o" "$L/faad/libfaad.a" \
	-ldl -lpthread -lm
if strings "$ROOT/bin/rossini-play" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-play imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-play"
# Pink Noise's sound (2026-11-14): noise_synth.c's sounds made as they play, libaudioClient dlopen'd; glibc, write() only
fresh "$ROOT/bin/rossini-noise" "$H/rossini_noise.c" "$H/noise_synth.c" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra $HINC \
	-o "$ROOT/bin/rossini-noise" "$H/rossini_noise.c" "$H/noise_synth.c" -ldl -lpthread -lm
if strings "$ROOT/bin/rossini-noise" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-noise imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-noise"
# the apps' instrument (2026-12-03): tone_synth.c's notes made as they play (slate.py's note_on, note, loop), as rossini-noise
fresh "$ROOT/bin/rossini-tone" "$H/rossini_tone.c" "$H/tone_synth.c" "$H/tone_synth.h" ||
zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -Wall -Wextra $HINC \
	-o "$ROOT/bin/rossini-tone" "$H/rossini_tone.c" "$H/tone_synth.c" -ldl -lpthread -lm
if strings "$ROOT/bin/rossini-tone" | grep -qxE 'stdout|stderr|stdin'; then
	echo "rossini-tone imports a stdio data symbol: it would crash before main on the Kindle" >&2; exit 1
fi
ls -l "$ROOT/bin/rossini-tone"
# the Kindle's own Wi-Fi network (rossini/hostnet.sh): hostapd, built once (2026-11-12)
"$ROOT/tools/build-hostapd.sh" "$B"
