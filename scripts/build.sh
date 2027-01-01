#!/usr/bin/env bash
# アプリ全体をビルドしてテストする。Flatpak の SDK（org.kde.Sdk）の中で動かすので、ほかのものは入れなくてよい
#   scripts/build.sh                      通常
#   scripts/build.sh address,undefined    メモリー検査つき
#   scripts/build.sh run [ファイル.pdf]     ビルド済みのアプリを起動
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CACHE=$HOME/.cache/pagiseal-build/kde-6.11
SDK=org.kde.Sdk//6.11
mkdir -p "$CACHE/dl"
SANDBOX=(--filesystem="$ROOT" --filesystem="$CACHE")

if [ "${1:-}" = run ]; then
  shift
  exec flatpak run "${SANDBOX[@]}" --filesystem=host:ro --filesystem="$ROOT" --filesystem="$CACHE" \
    --socket=wayland --socket=fallback-x11 --socket=cups --share=ipc --device=dri \
    --command="$CACHE/build/pagiseal" "$SDK" "$@"
fi

exec flatpak run "${SANDBOX[@]}" --share=network ${PAGISEAL_SHOTS:+--filesystem="$PAGISEAL_SHOTS" --env=PAGISEAL_SHOTS="$PAGISEAL_SHOTS"} \
  --env=LC_ALL=C.UTF-8 --command=bash "$SDK" -c '
set -e
[ -f "$2/src/mupdf-1.28.7-source/pagiseal-built" ] || "$1/scripts/fetch_mupdf.sh" "$2"
"$1/scripts/fetch_onnxruntime.sh" "$2"
NAME=${3//,/-}
BUILD="$2/build${NAME:+-$NAME}"
cmake -S "$1" -B "$BUILD" -G Ninja -DMUPDF_ROOT="$2/src/mupdf-1.28.7-source" -DONNXRUNTIME_ROOT="$2/src/onnxruntime-1.32.0-x64" \
  ${3:+-DCMAKE_CXX_FLAGS=-fsanitize=$3 -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=$3}
cmake --build "$BUILD" -- -k 0
# 配布するものと同じ書体をそろえて試す
"$1/scripts/fetch_fonts.sh" "$2/fonts"
mkdir -p "$BUILD/fonts"
cp -u "$1"/resources/fonts/* "$2"/fonts/*.ttf "$BUILD/fonts/"
# Flatpak の中では漏れの検査（LeakSanitizer）が動かないため、範囲外の読み書きなどだけを調べる
export ASAN_OPTIONS=detect_leaks=0
ctest --test-dir "$BUILD" --output-on-failure' _ "$ROOT" "$CACHE" "${1:-}"
