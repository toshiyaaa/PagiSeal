#!/usr/bin/env bash
# 手書きの文字認識を動かす部品（ONNX Runtime）を取得してビルドする（Linux。SDK の中か、gcc・cmake・Python・git のある環境で使う）
#   scripts/fetch_onnxruntime.sh 置き場所   → 置き場所/src/onnxruntime-1.32.0-x64（include と lib）
# 公式の配布物には、使い方の記録を送る機能が入っている。それを外し、必要な計算だけを入れて、小さく作る（Windows では scripts/windows/build.ps1）
set -euo pipefail
VERSION=1.32.0
COMMIT=fab30a46491a40f5e4c968b80e8a59acbbb91b53
HERE=$(cd "$(dirname "$0")" && pwd)
DEST=${1:-$HOME/.cache/pagiseal-build}
OUT="$DEST/src/onnxruntime-$VERSION-x64"
STAMP="$COMMIT $(sha256sum < "$HERE/onnxruntime-ops.config" | cut -c1-64) 1" # 作り方を変えたら、最後の数字を増やす
[ -f "$OUT/pagiseal-built" ] && [ "$(cat "$OUT/pagiseal-built")" = "$STAMP" ] && exit
SOURCE="$DEST/src/onnxruntime"
mkdir -p "$DEST/src"
[ -f "$SOURCE/cmake/CMakeLists.txt" ] || git -c advice.detachedHead=false clone --quiet --depth 1 --branch "v$VERSION" https://github.com/microsoft/onnxruntime "$SOURCE"
[ "$(git -C "$SOURCE" rev-parse HEAD)" = "$COMMIT" ] || { echo "ONNX Runtime のソースが違います: $SOURCE" >&2; exit 1; }
[ -x "$DEST/onnx-python/bin/python" ] || python3 -m venv "$DEST/onnx-python"
"$DEST/onnx-python/bin/python" -m pip install --quiet --disable-pip-version-check flatbuffers==26.12.11
PYTHONUTF8=1 "$DEST/onnx-python/bin/python" "$SOURCE/tools/ci_build/build.py" --build_dir "$DEST/src/onnxruntime-build" \
  --config MinSizeRel --update --build --parallel "$(nproc)" --build_shared_lib --skip_tests --skip_submodule_sync --skip_pip_install \
  --cmake_generator Ninja --no_telemetry --minimal_build extended --disable_ml_ops --disable_generation_ops \
  --include_ops_by_config "$HERE/onnxruntime-ops.config" --enable_reduced_operator_type_support --compile_no_warning_as_error \
  --cmake_extra_defines onnxruntime_BUILD_UNIT_TESTS=OFF
mkdir -p "$OUT/lib" "$OUT/include"
cp "$(find "$DEST/src/onnxruntime-build" -name 'libonnxruntime.so.*' -type f | head -1)" "$OUT/lib/libonnxruntime.so.1"
cp "$SOURCE"/include/onnxruntime/core/session/onnxruntime_*.h "$OUT/include/"
rm -rf "$DEST/src/onnxruntime-build"
echo "$STAMP" > "$OUT/pagiseal-built"
