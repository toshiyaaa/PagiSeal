#!/usr/bin/env bash
# MuPDF を取得し、SHA-256 を確かめてビルドする（Linux。SDK の中か、gcc と make のある環境で使う）
set -euo pipefail
VERSION=1.28.7
SHA256=4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea
DEST=${1:-$HOME/.cache/pagiseal-build}
mkdir -p "$DEST/dl" "$DEST/src"
TAR="$DEST/dl/mupdf-$VERSION-source.tar.gz"
[ -f "$TAR" ] || curl -fL -o "$TAR" "https://mupdf.com/downloads/archive/mupdf-$VERSION-source.tar.gz"
echo "$SHA256  $TAR" | sha256sum -c -
[ -d "$DEST/src/mupdf-$VERSION-source" ] || tar -xzf "$TAR" -C "$DEST/src"
# 縦書きの文字の枠を直す（Windows では scripts/windows/build.ps1 が同じ直しを入れる）
FILTER="$DEST/src/mupdf-$VERSION-source/source/pdf/pdf-op-filter.c"
if ! grep -q '/\* PagiSeal \*/' "$FILTER"; then
  patch -p1 -d "$DEST/src/mupdf-$VERSION-source" < "$(dirname "$0")/mupdf-vertical.patch"
  touch "$FILTER"
fi
make -C "$DEST/src/mupdf-$VERSION-source" -j"$(nproc)" build=release \
  tesseract=yes HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no USE_SYSTEM_LIBS=no XCFLAGS=-fPIC libs
touch "$DEST/src/mupdf-$VERSION-source/pagiseal-built"
