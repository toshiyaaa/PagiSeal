# PagiSeal

PDF を見る、書き込む、印鑑を押す、直す、まとめる、守る。PDF の作業を 1 つでできるアプリです。無料・オープンソースで、書類の内容を外に送らず、すべてパソコンの中で処理します。

- ダウンロードと説明：https://apps.fhs.co.jp/pagiseal/
- [使い方ガイド（PDF）](docs/manual/PagiSeal-Guide.pdf)
- 対応：Windows 11（x64・ARM64）、Linux（x86_64、Flatpak）。画面は日本語だけです

![PagiSeal](docs/manual/images/marker.png)

## できること

| 分類 | 内容 |
|---|---|
| 見る | 見開き・右とじ、検索（フォルダの中も）、スライドショー、読み上げ、2 つの PDF の比較、印刷（小冊子・ポスターも） |
| 書き込む | 文字（縦書き・横書き、パソコンに入っている書体）、蛍光ペン、ふせん、線や図形、チェックや ○ ×、画像 |
| 印鑑 | 文字や画像から作る、日時入りの受領印、割印 |
| 直す | 書類そのものの文字・画像・リンク、探して置き換え |
| フォーム | 入力、入力欄の作成と自動検出、CSV からの差し込み |
| ページの整理 | 並べ替え、回転、分割、結合、ページ番号、透かし、余白 |
| 守る | 黒塗りしてデータごと消す、隠れた情報の削除、パスワード、電子署名と検証 |
| 変換 | Word・Excel・PowerPoint・画像・テキスト・CSV への書き出し、画像から PDF、白紙の PDF、Office 文書から PDF（Windows 版だけ。Microsoft Office が必要） |
| そのほか | 紙を読み取った PDF の文字認識（日本語・英語。手書きの文字は、内蔵の AI（ローカル AI）がパソコンの中だけで読み取り、外部への送信なし）、サイズを小さくする、Web 用の最適化、PDF/A |

確かめていないことは [DEVELOPMENT.md](DEVELOPMENT.md) の「確かめていないこと」にあります。

## ビルド

Visual Studio 2022、Qt 6.8 以上、OpenSSL 3.2 以上を使います。用意するものと手順は [DEVELOPMENT.md](DEVELOPMENT.md)、設計は [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) にあります。

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1
```

MuPDF は、ビルドのときに公式サイトから取得し、縦書きの文字の枠の計算を直してから使います。直す内容は `scripts/mupdf-vertical.patch` にあります。手書きの文字認識を動かす ONNX Runtime は、使い方の記録を送る機能を外し、必要な計算だけを入れて、ソースからビルドします。Linux 版（Flatpak）は `scripts/build_flatpak.sh` で作ります。

## ライセンス

PagiSeal © 2026 TOSHIYA INOUE。[GNU Affero General Public License version 3](LICENSE) 以降で公開しています。使っている部品とそのライセンスは [THIRD_PARTY.md](THIRD_PARTY.md) にあります。

質問・不具合の報告は apps@fhs.fukuoka.jp へお願いします。Issue とプルリクエストは受け付けていません（[CONTRIBUTING.md](CONTRIBUTING.md)）。

---

## In English

PagiSeal is a free, open-source PDF application for Windows 11 (x64 and ARM64) and Linux (x86_64, Flatpak). It views, annotates, stamps (Japanese-style seals), edits, organizes, converts, OCRs, redacts, encrypts and signs PDF files, with horizontal and vertical Japanese text input. OCR includes a small built-in AI that reads handwriting and runs entirely on your PC, sending nothing out. Documents are processed on your PC and are never uploaded. The user interface and the guide are in Japanese only.

Download: https://apps.fhs.co.jp/pagiseal/ — License: AGPL-3.0-or-later.
