#!/usr/bin/env bash
# Flatpak を作り、1 つのファイル（PagiSeal.flatpak）にまとめる。flatpak 本体だけで動く
#   scripts/build_flatpak.sh            → ~/.cache/pagiseal-build/flatpak/PagiSeal.flatpak
# 公開用：Web に置くフォルダの URL を渡すと、~/.cache/pagiseal-build/flatpak/site/ に公開する一式を作る
#   PAGISEAL_URL=https://example.com/pagiseal PAGISEAL_GPG_KEY=鍵のID scripts/build_flatpak.sh
#   アップロードは、site/ の中身をその URL にそのまま置く（repo/ の中の隠しファイルも含める）
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CACHE=$HOME/.cache/pagiseal-build/kde-6.11
OUT=$HOME/.cache/pagiseal-build/flatpak
ID=io.github.toshiyaaa.PagiSeal
VERSION=6.11
FLATHUB=https://flathub.org/repo/flathub.flatpakrepo
mkdir -p "$OUT" "$CACHE/dl"
rm -rf "$OUT/app"
flatpak build-init "$OUT/app" "$ID" org.kde.Sdk org.kde.Platform "$VERSION"
flatpak build --share=network --filesystem="$ROOT" --filesystem="$CACHE" --env=LC_ALL=C.UTF-8 "$OUT/app" bash -c '
set -e
[ -f "$2/src/mupdf-1.28.7-source/pagiseal-built" ] || "$1/scripts/fetch_mupdf.sh" "$2"
"$1/scripts/fetch_onnxruntime.sh" "$2"
"$1/scripts/fetch_fonts.sh" "$2/fonts"
cmake -S "$1" -B "$2/flatpak" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/app \
  -DPAGISEAL_APP_ID="$3" -DPAGISEAL_BUILD_TESTS=OFF -DMUPDF_ROOT="$2/src/mupdf-1.28.7-source" -DONNXRUNTIME_ROOT="$2/src/onnxruntime-1.32.0-x64" \
  -DPAGISEAL_EXTRA_FONTS="$2/fonts"
cmake --build "$2/flatpak" --target pagiseal
cmake --install "$2/flatpak" --strip' _ "$ROOT" "$CACHE" "$ID"
# ファイルは、開く画面（ポータル）で選んだものだけを読める。通信は、署名のときの時刻認証局と失効情報だけに使う
flatpak build-finish "$OUT/app" --command=pagiseal \
  --share=ipc --share=network --socket=wayland --socket=fallback-x11 --device=dri --socket=cups
if [ -z "${PAGISEAL_URL:-}" ]; then
  flatpak build-export "$OUT/repo" "$OUT/app"
  flatpak build-bundle --runtime-repo="$FLATHUB" "$OUT/repo" "$OUT/PagiSeal.flatpak" "$ID"
  ls -lh "$OUT/PagiSeal.flatpak"
  exit
fi

# ---- 公開用。repo/ は前の版の続きに足していく（利用者の flatpak update が差分で済む）
: "${PAGISEAL_GPG_KEY:?署名に使う GPG 鍵の ID を PAGISEAL_GPG_KEY に指定してください}"
URL=${PAGISEAL_URL%/}
SITE=$OUT/site
mkdir -p "$SITE"
flatpak build-export --gpg-sign="$PAGISEAL_GPG_KEY" "$SITE/repo" "$OUT/app" stable
flatpak build-update-repo --gpg-sign="$PAGISEAL_GPG_KEY" --title=PagiSeal --default-branch=stable \
  --generate-static-deltas --prune "$SITE/repo"
gpg --export "$PAGISEAL_GPG_KEY" > "$OUT/public.gpg"
flatpak build-bundle --runtime-repo="$FLATHUB" --repo-url="$URL/repo/" --gpg-keys="$OUT/public.gpg" \
  "$SITE/repo" "$SITE/PagiSeal.flatpak" "$ID" stable
cat > "$SITE/PagiSeal.flatpakref" <<REF
[Flatpak Ref]
Name=$ID
Branch=stable
Title=PagiSeal
Url=$URL/repo/
RuntimeRepo=$FLATHUB
IsRuntime=false
GPGKey=$(base64 -w0 "$OUT/public.gpg")
REF
(cd "$SITE" && sha256sum PagiSeal.flatpak PagiSeal.flatpakref > SHA256SUMS)
echo "公開する一式: $SITE"
ls -lh "$SITE"
