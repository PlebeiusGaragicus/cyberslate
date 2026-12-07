#!/bin/sh
# reader-fixtures.sh — build the deliberately broken EPUBs that the ingest
# tests use, from one clean EPUB (a Standard Ebooks title is ideal).
#
#   tools/reader-fixtures.sh CLEAN.epub OUTDIR
#
# Produces: drm.epub (non-font encryption → must be refused), fontobf.epub
# (IDPF font obfuscation only → accepted, fonts ignored), noopf.epub (no OPF),
# truncated.epub (half a ZIP), cp1252.epub (a windows-1252 content file).
# Fixtures are throwaway; keep them out of git (use the scratchpad).
set -e
CLEAN=${1:?usage: reader-fixtures.sh CLEAN.epub OUTDIR}
OUT=${2:?usage: reader-fixtures.sh CLEAN.epub OUTDIR}
mkdir -p "$OUT/stage/META-INF" "$OUT/stage2"

cp "$CLEAN" "$OUT/fontobf.epub"
cat > "$OUT/stage/META-INF/encryption.xml" <<'EOF'
<?xml version="1.0"?>
<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
 <EncryptedData xmlns="http://www.w3.org/2001/04/xmlenc#">
  <EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
 </EncryptedData>
</encryption>
EOF
(cd "$OUT/stage" && zip -q -X "$OUT/fontobf.epub" META-INF/encryption.xml)

cp "$CLEAN" "$OUT/drm.epub"
cat > "$OUT/stage/META-INF/encryption.xml" <<'EOF'
<?xml version="1.0"?>
<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
 <EncryptedData xmlns="http://www.w3.org/2001/04/xmlenc#">
  <EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/>
 </EncryptedData>
</encryption>
EOF
(cd "$OUT/stage" && zip -q -X "$OUT/drm.epub" META-INF/encryption.xml)

# no OPF: a ZIP with only the mimetype
: > "$OUT/stage2/mimetype"
printf 'application/epub+zip' > "$OUT/stage2/mimetype"
(cd "$OUT/stage2" && zip -q -X "$OUT/noopf.epub" mimetype)

# truncated: keep the front half, so the end-of-central-directory is gone
size=$(wc -c < "$CLEAN")
head -c $((size / 2)) "$CLEAN" > "$OUT/truncated.epub"

# a windows-1252 content file (0x93/0x94 curly quotes, 0x85 ellipsis)
printf 'application/epub+zip' > "$OUT/stage2/mimetype"
cat > "$OUT/stage2/container.xml" <<'EOF'
<?xml version="1.0"?><container xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>
EOF
cat > "$OUT/stage2/content.opf" <<'EOF'
<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Bad Encoding</dc:title><dc:language>en</dc:language></metadata>
<manifest><item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="c1"/></spine></package>
EOF
printf '<?xml version="1.0" encoding="windows-1252"?><html><body><p>He said \223hello\224 \205 done.</p></body></html>' \
	> "$OUT/stage2/c1.xhtml"
rm -f "$OUT/cp1252.epub"
(cd "$OUT/stage2" && zip -q -X "$OUT/cp1252.epub" mimetype container.xml content.opf c1.xhtml)

rm -rf "$OUT/stage" "$OUT/stage2"
echo "fixtures in $OUT:"
ls -1 "$OUT"/*.epub
