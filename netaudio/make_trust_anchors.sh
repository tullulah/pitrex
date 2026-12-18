#!/bin/sh
# make_trust_anchors.sh [bundle.pem] — src/trust_anchors.c: the certificate authorities TLS
# trusts (conn.c), from a bundle of root certificates in PEM. By default the Mac's own
# (/etc/ssl/cert.pem: Mozilla's list, as Apple ships it). BearSSL's own tool (brssl, built here
# from bearssl/) writes them as C; the file is kept in the repository and made again only when
# the roots should change (a new authority, one withdrawn).
set -e
here=$(cd "$(dirname "$0")" && pwd)
bundle=${1:-/etc/ssl/cert.pem}
build=$here/test/build
mkdir -p "$build"
cc -O1 -w -I"$here/bearssl/inc" -I"$here/bearssl/src" -o "$build/brssl" \
   "$here"/bearssl/tools/*.c "$here"/bearssl/src/*.c "$here"/bearssl/src/*/*.c
{
  echo "/* trust_anchors.c — WRITTEN BY make_trust_anchors.sh from $(basename "$bundle") on $(date +%Y-%m-%d)."
  echo " * The certificate authorities conn.c's TLS trusts. Do not edit: make it again. */"
  echo "#include \"bearssl.h\""
  "$build/brssl" ta -q "$bundle" | sed 's/^static const br_x509_trust_anchor TAs\[/const br_x509_trust_anchor netaudio_tas[/'
  echo "const size_t netaudio_tas_num = TAs_NUM;"
} > "$here/src/trust_anchors.c.new"
mv "$here/src/trust_anchors.c.new" "$here/src/trust_anchors.c"
echo "src/trust_anchors.c: $(grep -c 'BR_X509_TA_CA' "$here/src/trust_anchors.c") authorities from $bundle"
