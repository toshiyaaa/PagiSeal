# 使っている部品

PagiSeal は AGPL-3.0-or-later（`LICENSE`）で公開する。

| 部品 | 版 | ライセンス | 入手先 |
|---|---|---|---|
| MuPDF | 1.28.7 | AGPL-3.0-or-later | https://mupdf.com/ |
| Tesseract（MuPDF に同梱のもの） | 5.5.2 | Apache-2.0 | https://github.com/tesseract-ocr/tesseract |
| HarfBuzz（MuPDF に同梱のもの。`pagiseal_fontkit` にも使う） | 13.0.1 | MIT | https://harfbuzz.github.io/ |
| Leptonica（MuPDF に同梱のもの） | 1.87.0 | BSD-2-Clause | http://www.leptonica.org/ |
| 文字認識のデータ（日本語・日本語の縦書き・英語） | tessdata_fast | Apache-2.0（`resources/tessdata/LICENSE`） | https://github.com/tesseract-ocr/tessdata_fast |
| OpenSSL（libcrypto） | 3.2 以上 | Apache-2.0 | https://www.openssl.org/ |
| Qt（Widgets・Svg・PrintSupport・Network・TextToSpeech） | 6.8 以上 | LGPL-3.0（動的リンク） | https://www.qt.io/ |
| BIZ UDゴシック（Regular・Bold） | Google Fonts 版 | OFL-1.1（`resources/fonts/BIZUDGothic-OFL.txt`） | https://github.com/googlefonts/morisawa-biz-ud-gothic |
| BIZ UD明朝（Regular・Bold） | Google Fonts 版 | OFL-1.1（`resources/fonts/BIZUDMincho-OFL.txt`） | https://github.com/googlefonts/morisawa-biz-ud-mincho |

MuPDF には FreeType、HarfBuzz、libjpeg、OpenJPEG、jbig2dec、Little CMS、zlib なども含まれる。それぞれのライセンス文は `resources/licenses/mupdf-third-party.txt` にまとめ、アプリに入れている。MuPDF を更新したら作り直す。Windows 版では、縦書きの文字の枠の計算を直している（変更の内容は `scripts/windows/build.ps1`）。

Qt と、Qt に含まれる部品のライセンス文は `resources/licenses/qt`、OpenSSL のライセンス文は `resources/licenses/openssl.txt` にあり、Windows 版のフォルダの `licenses` に入れている。

Office の文書から PDF への変換では、PC に入っている Microsoft Office を呼び出す。アプリには含めていない。
