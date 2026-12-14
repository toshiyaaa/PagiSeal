#!/usr/bin/env bash
# Linux 版に入れる書体（すべて OFL-1.1）を取得し、SHA-256 を確かめる。PC の書体を使えない環境でも、日本語の書体を選べるようにする
#   scripts/fetch_fonts.sh 保存先
set -euo pipefail
DEST=${1:?保存先を指定してください}
COMMIT=97b86ff6f36da243cc5de16185f9e82eebec2970
BASE=https://raw.githubusercontent.com/google/fonts/$COMMIT/ofl
mkdir -p "$DEST"
get() { # SHA-256  保存する名前  取得する場所
  if [ ! -f "$DEST/$2" ] || ! echo "$1  $DEST/$2" | sha256sum -c --status -; then
    curl -fsSL --retry 5 --retry-all-errors -o "$DEST/$2.part" "$BASE/$3"
    echo "$1  $DEST/$2.part" | sha256sum -c --status - || { echo "SHA-256 が違います: $2" >&2; exit 1; }
    mv "$DEST/$2.part" "$DEST/$2"
  fi
}
# 名前には、配布元のファイル名をそのまま使う（[wght] だけ除く）
get 258d7156c165f2ff774b6efee637c22c3b950de0d8a10e501137061bc8085d01 BIZUDPGothic-Regular.ttf bizudpgothic/BIZUDPGothic-Regular.ttf
get 30eba52fc837e8b62c97d4b82e6706583149fb7294e3712dd71a655eaea80a90 BIZUDPGothic-Bold.ttf bizudpgothic/BIZUDPGothic-Bold.ttf
get e753d7155d53c747d037a445e584c8ecfca6dd79846db610417e282a736b28bc BIZUDPGothic-OFL.txt bizudpgothic/OFL.txt
get dbcea04578ac1e9d3484525e870ce491bd04361768f4d2ba4b827d96e20f891d BIZUDPMincho-Regular.ttf bizudpmincho/BIZUDPMincho-Regular.ttf
get 99618e39b881597efc03d58706bd194757c968c1bf7a7017a893efead6b1b260 BIZUDPMincho-Bold.ttf bizudpmincho/BIZUDPMincho-Bold.ttf
get ef0ed524b3bd012f37015e986809eed6f67905456ebfc1ebd7fcc2765282ee01 BIZUDPMincho-OFL.txt bizudpmincho/OFL.txt
get c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f NotoSansJP.ttf notosansjp/NotoSansJP%5Bwght%5D.ttf
get 1c05c68c34f9708415aada51f17e1b0092d2cea709bf4a94cd38114f9e73d7d9 NotoSansJP-OFL.txt notosansjp/OFL.txt
get 2fd527ba12b6a44ec30d796d633360da0aeba6c5d4af1304ce12bb4dc15a7dfc NotoSerifJP.ttf notoserifjp/NotoSerifJP%5Bwght%5D.ttf
get 5e0da210fb04058a8c0087985d2d456b931c2579811a49655721d3cf0c36b6d6 NotoSerifJP-OFL.txt notoserifjp/OFL.txt
get a0c0b53543e0993ae2225e629c833f3d51495ad31720694ff112ce4ce11111ef ZenMaruGothic-Regular.ttf zenmarugothic/ZenMaruGothic-Regular.ttf
get fe24426b9c8b5523a0146a8235c8674eccf0493af354a53ec895c3596d9eb745 ZenMaruGothic-Bold.ttf zenmarugothic/ZenMaruGothic-Bold.ttf
get 2a20cf7ce1909d8ee1e949095d340f7d7656705f7c810a2d6faf56800ad0cb3d ZenMaruGothic-OFL.txt zenmarugothic/OFL.txt
get bf4063f030cc2ae6adf0a11424a1888e5c0eb4438f1f6d02f52294af868e9b3a KleeOne-Regular.ttf kleeone/KleeOne-Regular.ttf
get b031ec426c23ca1143ef1f7d58bee7a79efe119ed654152f121c922202b303fd KleeOne-SemiBold.ttf kleeone/KleeOne-SemiBold.ttf
get e376b0df8e8a2345a9533db6f0a5333a1107975569ad9d1973a7ee557161ca38 KleeOne-OFL.txt kleeone/OFL.txt
get 82728ebafc8c97391e2dab633414a806f344b8e4e2227d307179f07b548fca61 YujiSyuku-Regular.ttf yujisyuku/YujiSyuku-Regular.ttf
get ef7c85c72ae94381c8bc4832ae4e6fbabdeafa2bb8a31313cd75dce95a690256 YujiSyuku-OFL.txt yujisyuku/OFL.txt
