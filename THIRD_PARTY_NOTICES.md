# Third-Party Notices

CyberSlate's original source code is licensed under the MIT License (`LICENSE`).
Because this repository ships **source code only**, upstream libraries are fetched and checksum-verified at build time or included in `src/third_party/`, `src/kmod/`, `device/fonts/`, and `device/dict/`:

## Included in Source Tree
- **Monocypher 4.0.2 + Ed25519** (`src/third_party/monocypher/`): Dual-licensed BSD-2-Clause / CC0 1.0.
- **minimp3** (`src/third_party/minimp3*.h`): CC0 1.0 Public Domain.
- **Sonic** (`src/third_party/sonic.{c,h}`): Apache-2.0 (`src/third_party/LICENSE-sonic.txt`).
- **nanosvg** (`src/toolkit/nanosvg*.h`): zlib License.
- **QR Code Generator** (`src/toolkit/qrcodegen.{c,h}`): MIT License (Project Nayuki).
- **stb_truetype / stb_image** (`src/toolkit/stb_impl.c`, headers from FBInk): MIT / Public Domain.
- **Kernel module `rossini_sco.c`** (`src/kmod/rossini_sco.c`): GPL-2.0 (Linux kernel module interfacing with Amazon's GPL kernel tree).
- **Fonts** (`device/fonts/` & `device/fonts/books/`): IBM Plex (SIL OFL 1.1), Vollkorn (SIL OFL 1.1), Bitter (SIL OFL 1.1), Atkinson Hyperlegible (SIL OFL 1.1), OpenDyslexic (SIL OFL / CC0), Noto Sans Math / Symbols 2 (SIL OFL 1.1), Audiowide (SIL OFL 1.1), Allura (SIL OFL 1.1), Permanent Marker (Apache-2.0). License texts live alongside the fonts. The showcase site (`site/assets/fonts/`) serves IBM Plex Sans, IBM Plex Mono and Audiowide as WOFF2 (the Fontsource builds, Latin subset), each with its OFL text beside it.
- **Dictionaries** (`device/dict/`): Keyboard dictionary `en.txt` derived from SCOWL + wordfreq (`device/dict/LICENSE.txt`); English hyphenation patterns `hyph_en_US.dic` derived from TeX/Liang `ushyphmax` (TeX / MIT-compatible free redistribution).

## Fetched & Built from Source at Build Time (Not Shipped)
- **FBInk** (`tools/build.sh`, pinned commit): GPL-3.0.
- **BearSSL 0.6** (`tools/build.sh`): MIT License.
- **FAAD2 2.11.4** (`tools/build.sh`): GPL-2.0+.
- **BlueZ libsbc** (`tools/build.sh`): LGPL-2.1+ / GPL-2.0+.
- **RNNoise 0.1** (`tools/build.sh`): BSD-3-Clause.
- **Dropbear** (`tools/kindle/build-sshd.sh`): MIT-style Dropbear License.
- **hostapd 2.11 + libnl 3.11** (`tools/build-hostapd.sh`): BSD-3-Clause / LGPL-2.1.
- **CPython 3.14.7** (`tools/build-python.sh`): PSF License 2.0.
