# 使っている部品

PagiSeal は AGPL-3.0-or-later（`LICENSE`）で公開する。

| 部品 | 版 | ライセンス | 入手先 |
|---|---|---|---|
| MuPDF | 1.28.7 | AGPL-3.0-or-later | https://mupdf.com/ |
| Tesseract（MuPDF に同梱のもの） | 5.5.2 | Apache-2.0 | https://github.com/tesseract-ocr/tesseract |
| HarfBuzz（MuPDF に同梱のもの。`pagiseal_fontkit` にも使う） | 13.0.1 | MIT | https://harfbuzz.github.io/ |
| Leptonica（MuPDF に同梱のもの） | 1.87.0 | BSD-2-Clause | http://www.leptonica.org/ |
| 文字認識のデータ（日本語・日本語の縦書き・英語） | tessdata_fast | Apache-2.0（`resources/tessdata/LICENSE`） | https://github.com/tesseract-ocr/tessdata_fast |
| 手書きの文字認識：文字の場所を見つけるモデル | PP-OCRv6_tiny_det | Apache-2.0（`resources/handwriting`） | https://huggingface.co/PaddlePaddle/PP-OCRv6_tiny_det_onnx |
| 手書きの文字認識：文字を読み取るモデル（国立国会図書館 NDLOCR-Lite。8 ビットに変換） | parseq-ndl-24x384-50-tiny | CC BY 4.0（`resources/handwriting/SOURCES.txt`） | https://github.com/ndl-lab/ndlocr-lite |
| ONNX Runtime（使い方の記録を送る機能を外してビルド） | 1.32.0 | MIT（`resources/licenses/onnxruntime`） | https://github.com/microsoft/onnxruntime |
| OpenSSL（libcrypto） | 3.2 以上 | Apache-2.0 | https://www.openssl.org/ |
| Qt（Widgets・Svg・PrintSupport・Network・TextToSpeech） | 6.8 以上 | LGPL-3.0（動的リンク） | https://www.qt.io/ |
| BIZ UDゴシック（Regular・Bold） | Google Fonts 版 | OFL-1.1（`resources/fonts/BIZUDGothic-OFL.txt`） | https://github.com/googlefonts/morisawa-biz-ud-gothic |
| BIZ UD明朝（Regular・Bold） | Google Fonts 版 | OFL-1.1（`resources/fonts/BIZUDMincho-OFL.txt`） | https://github.com/googlefonts/morisawa-biz-ud-mincho |

次の書体は、Linux 版（Flatpak）だけに入れる。ビルドのときに `scripts/fetch_fonts.sh` が取得する。ライセンス文は、アプリの中の `share/pagiseal/fonts` に書体と一緒に入れている。

| 書体 | ライセンス | 入手先 |
|---|---|---|
| BIZ UDPゴシック・BIZ UDP明朝（Regular・Bold） | OFL-1.1 | https://github.com/googlefonts/morisawa-biz-ud-gothic 、https://github.com/googlefonts/morisawa-biz-ud-mincho |
| Noto Sans JP・Noto Serif JP | OFL-1.1 | https://github.com/notofonts/noto-cjk |
| Zen Maru Gothic（Regular・Bold） | OFL-1.1 | https://github.com/googlefonts/zen-marugothic |
| Klee One（Regular・SemiBold） | OFL-1.1 | https://github.com/fontworks-fonts/Klee |
| Yuji Syuku | OFL-1.1 | https://github.com/Kinutafontfactory/Yuji |

MuPDF には FreeType、HarfBuzz、libjpeg、OpenJPEG、jbig2dec、Little CMS、zlib なども含まれる。それぞれのライセンス文は `resources/licenses/mupdf-third-party.txt` にまとめ、アプリに入れている。MuPDF を更新したら作り直す。縦書きの文字の枠の計算を直している（変更の内容は `scripts/mupdf-vertical.patch`）。

Qt と、Qt に含まれる部品のライセンス文は `resources/licenses/qt`、OpenSSL のライセンス文は `resources/licenses/openssl.txt` にあり、Windows 版のフォルダの `licenses` に入れている。

Office の文書から PDF への変換では、PC に入っている Microsoft Office を呼び出す。アプリには含めていない。
