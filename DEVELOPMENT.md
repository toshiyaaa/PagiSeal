# 開発の記録

## ビルドとテスト（Linux）

Flatpak の SDK（`org.kde.Sdk//6.11`）の中で動かす。初回は MuPDF の取得とビルドも行う。

```
flatpak install --user flathub org.kde.Sdk//6.11

./scripts/build.sh                        ビルドしてテスト
./scripts/build.sh address,undefined      メモリー検査つき
./scripts/build.sh run ファイル.pdf         ビルドしたアプリを起動
./scripts/build_flatpak.sh                Flatpak を作る
```

- GitHub に送ると、`.github/workflows/flatpak.yml` が同じ手順でビルドとテストを行い、`PagiSeal.flatpak` を作る
- PC の書体を使えない環境でも選べるように、OFL の日本語の書体を入れる（`scripts/fetch_fonts.sh`。一覧は `THIRD_PARTY.md`）
- ビルド先は `~/.cache/pagiseal-build/`。中核部分だけを試すコマンドは、その中の `kde-6.11/build/pagiseal-cli`
- `PAGISEAL_SHOTS=フォルダ ./scripts/build.sh` で、画面の画像をそのフォルダに保存する。フォルダに `sample.pdf` を置くとライト・ダークの画像を、`big.pdf` を置くと速さの測定結果も出す
- 実際の書類での確認には `samples-local/` を使う（公開するソースに含めない）

## ビルドとテスト（Windows）

### 用意するもの

| もの | 選ぶところ |
|---|---|
| Visual Studio 2022 以降（Community で可） | 「C++ によるデスクトップ開発」。CMake と Ninja も一緒に入る |
| Qt 6.8 以上（オンラインインストーラー） | 「MSVC 2022 64-bit」と、追加ライブラリの「Qt Speech」「Qt Multimedia」。場所は標準の `C:\Qt` のまま |
| OpenSSL 3.2 以上（x64） | 開発用のファイル（`include`・`lib`）が入っているもの。Light 版は不可。標準の `C:\Program Files\OpenSSL-Win64` 以外に入れたら `-OpenSslDir` で指定する。例：`winget install ShiningLight.OpenSSL.Dev` |
| Git for Windows | 標準のまま |
| Python 3.10 以上 | ONNX Runtime（手書きの文字認識）を初めてビルドするときだけ使う |

ソースは、日本語や空白の入らない短い場所（例：`C:\dev\pagiseal`）に置く。

### 手順

```
cd C:\dev\pagiseal
powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1 -CheckOnly
powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1
powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1 -Run
powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1 -Package
```

1 行目から順に、足りないものの確認、ビルドとテスト（初回は MuPDF の取得とビルドも行う）、起動、配布用フォルダの作成。

インストーラーは、PowerShell 7 と Inno Setup 6 で作る（`<WorkDir>\installer\PagiSeal-<版>-Setup.exe`）。`PAGISEAL_SIGN_THUMBPRINT` にコード署名の証明書の拇印を入れておくと、exe・DLL・インストーラー・アンインストーラーに署名する。

```powershell
pwsh .\scripts\windows\package.ps1
```

- ARM64 版は、ARM64 の Windows の上で `build.ps1`・`package.ps1` に `-Arch arm64` を付けて作る。Visual Studio の「MSVC ARM64/ARM64EC ビルド ツール」、Qt の「MSVC 2022 ARM64」、ARM64 版の OpenSSL（`winget install ShiningLight.OpenSSL.Dev --architecture arm64`）が要る。できるのは `PagiSeal-<版>-arm64-Setup.exe`
- ビルド先は、ソースのフォルダのとなりの `pagiseal-build`、ARM64 版は `pagiseal-build-arm64`（`-WorkDir` で変えられる）。Qt の場所は `-QtDir` で指定できる
- MuPDF は Release（/MD）で作るため、アプリも Release か RelWithDebInfo で作る。Debug はリンクできない
- `build.ps1` は BOM 付き UTF-8・CRLF で保存する（Windows PowerShell 5.1 が日本語を読むため）

## Flatpak の公開（Linux で作成）

```
PAGISEAL_URL=https://example.com/pagiseal PAGISEAL_GPG_KEY=鍵のID ./scripts/build_flatpak.sh
```

`~/.cache/pagiseal-build/flatpak/site/` に次のものができる。中身を、指定した URL にそのまま置く。

| もの | 役割 |
|---|---|
| `PagiSeal.flatpak` | 1 つのファイルで入れる人向け |
| `PagiSeal.flatpakref` | `flatpak install --from URL` で入れる人向け |
| `repo/` | 更新用。**前の版の `repo/` を消さずに続けて使う** |
| `SHA256SUMS` | 確認用 |

- `repo/` は、ほかのファイルより先に全部置く。名前の変わらない `summary` と `summary.sig` は最後に置き、サーバーやブラウザーに長く保管させない設定にする
- GPG の秘密鍵をなくすと、利用者は更新を受け取れなくなる。控えを安全な場所に置く（ソース・同期フォルダ・Web サーバーには置かない）

## 機能の状態

Windows ではすべて実装済みで、自動テスト（`core_test`・`app_test`・`app_test_150`）を通している。Linux では、Windows 版を分けたあとの変更を確かめていない。

| 分類 | できること |
|---|---|
| 閲覧 | タブ、連続・見開き・右とじ、拡大・回転・全画面、サムネイル、しおり、リンク、検索（フォルダ内も）、範囲を画像でコピー、読み上げ、比較、最近使ったファイルの一覧、前の見え方で開く、閉じたタブをもう一度開く、外で変わったファイルの読み直し、スライドショー（レーザーポインター） |
| 印刷 | 範囲、大きさ、1 枚に複数ページ、小冊子、ポスター、書き込みの有無、見本の表示 |
| ページ整理 | 並べ替え、回転、削除、抽出、挿入、複製、差し替え、結合、分割、余白の切り取り、用紙の大きさ、ヘッダー・フッター、番号、透かし、背景、圧縮、添付、一括処理 |
| 書き込み | 文字、ハイライト・下線・取り消し線、付箋、吹き出し、手書き、線・矢印・四角・だ円・多角形、距離と面積、返信、絞り込み、書き出しと読み込み、焼き付け、チェック・バツ・丸などの印、画像の貼り付け、縦書き・横書きの切り替えと書式の道具 |
| 印鑑 | 画像から、文字から自動生成、よく使う印鑑、日時・氏名・連番、複数ページ、割印、書き出しと読み込み |
| 編集 | 行・段落の書き換え、書体・大きさ・色・字間・行間・そろえ、文字の追加（縦書きも）、検索と置換、画像、リンク |
| フォーム | 入力、欄の作成、自動検出、計算と書式、CSV・XFDF、差し込み、入力欄の縦書き |
| 保護 | 電子署名（印影つき）、検証、時刻認証局、失効情報、証明書の作成、パスワード、墨消し、隠れた情報の削除 |
| 文字認識 | 日本語（横・縦）・英語、印刷と手書き、傾き・向き・汚れの補正、結果の確認と修正 |
| 保存 | サイズを小さくする（ふつう・きれい・高圧縮・画像は変えない）、Web 用の最適化（リニアライズ） |
| 変換 | 画像・テキスト・CSV・Word・Excel・PowerPoint・PDF/A への書き出し、画像・Office 文書からの作成、白紙の PDF |

### 確かめていないこと

| 内容 | 理由 |
|---|---|
| Windows：開発した PC 以外での起動 | 配布用のフォルダは作った PC でだけ確認 |
| 実際のプリンターでの印刷 | PDF への出力だけで確認 |
| 読み上げの音声 | 開発環境に音声がない。進み方だけをテストしている |
| 実際の時刻認証局と認証局 | テストの中で作った認証局で確認 |
| ほかの PDF ソフトでの見え方 | 書き込み・印鑑・入力欄・署名 |

### まだないもの

- Windows の証明書ストア・IC カードの鍵での署名、スキャナー（WIA）からの取り込み（どちらも Windows 専用）
- 部品（フォーム XObject）・Type 3 フォントの文字の直接の書き換え
- PDF/A は簡易検査だけで、規格のすべては調べない

測定（1,008 ページ、22 MB の PDF）：最初のページが出るまで 0.16 秒、スクロールで画面が止まる時間は最大 4 ミリ秒、全ページの検索 1.0 秒。

### 使い方ガイド

`docs/manual/manual.html` が元で、`PagiSeal-Guide.pdf` をアプリに同梱する（［ヘルプ］＞［使い方ガイド］、F1）。画面かガイドを変えたら `pwsh scripts\windows\build-manual.ps1`（画像も撮り直すときは `-Images`）を動かし、PDF もコミットする。画像には架空の見本（`sample.html`）だけを使う。

## 分かったこと

- `pdf_save_document` は開いている文書を書き換え、取り消し履歴に「Save document」を足す。保存には `pdf_save_snapshot` を使う
- MuPDF 1.28.7 の `pdf_save_snapshot` は `num_incremental_sections` を 0 に戻し、その後の取り消しが効かなくなる。書き出しの前後で値を戻している。MuPDF を更新したら、テストで確かめる
- PDF は開くときに全部メモリーに読み、ファイルを開いたままにしない。Windows では、開いているファイルを置き換えられないため
- 壊れた PDF はスナップショットを書けないため、開くときにメモリー上で作り直す
- 埋め込まれていない日本語フォントは、MuPDF の標準では見た目が変わる。BIZ UD フォントに置き換えている（`Context::setJapaneseFontFolder`）
- 本文編集で補う BIZ UD明朝は、MS 明朝より少し太く見える
- `setColorScheme` は環境によって効かない。ライト・ダークは、アプリの設定から色を決める
- `flatpak build` は画面の接続先と言語を渡さない。試すときは `--env=WAYLAND_DISPLAY=…` と `--env=LC_ALL=…` を付ける
- 見本の PDF は、`scripts/make_samples.js`（`single-bt`・`not-embedded`）と、LibreOffice での書き出し（`contract*`）で作った。`encrypted.pdf` は `core_test` が作る（パスワード 0000）
- MuPDF の Windows 用プロジェクト（`mupdf.sln` の Release）には、文字認識の部品が最初から入る。Linux では `tesseract=yes` を付けて作る
- 手書きの文字認識（`src/core/pdf/HandReader.cpp`）は、文字の場所を見つけるモデル（PP-OCRv6 tiny、1.8 MB）と、読み取るモデル（国立国会図書館の NDLOCR-Lite の PARSeq を 8 ビットにしたもの、12 MB）を、CPU だけで動かす。NDLOCR-Lite の場所を見つけるモデルは、別のライセンス（DINOv3）も付くので使わない
- 「自動」では、Tesseract で先に読み、自信が低いところだけを手書きとして読む。きれいな印刷は Tesseract のほうが正確で速い。手書き 44 枚（公開データ JaWildText の一部）での文字の誤りは、印刷用だけで 79%、自動で 9%。英語の長い行は、区切って読まないと途中で切れる
- ONNX Runtime の公式の配布物（1.32.0）には、使い方の記録を Microsoft に送る機能が最初から入っている。文書を扱うアプリなので使わず、`--no_telemetry` を付けてソースからビルドする。入れる計算は `scripts/onnxruntime-ops.config` で絞る
- 縦書きの PDF は、MuPDF が 1 文字ずつ別の行として返すことがある。`tidyText` でまとめ直している
- 書式の JavaScript が付いた数値の入力欄は、MuPDF が作り直した外観（Helvetica）で表示される
- MuPDF 1.28.7 は、縦書きの文字の枠を、上へ約 1 割、左右はフォント全体の幅で見ている。そのままだと、塗りつぶしがとなりの文字や列まで消す。`scripts/windows/build.ps1` で直してからビルドする（`pdf-op-filter.c`）。MuPDF を更新したら、`core_test` の「縦書きの文字を、黒く塗りつぶして消す」で確かめる
- Windows では、コピーの直後にほかのアプリがクリップボードを使用中にすることがある。使用中のアプリは、こちらがデータを渡すのを待っていることもあるので、処理を止めずに待ってやり直す（`copyToClipboard`）
- 同梱の BIZ UD を画面に小さく出すと、字間が崩れる。`QFont::PreferNoHinting` を付ける
- `vertical.pdf` は LibreOffice で作った縦書きの見本
- `fz_throw` のある関数には、範囲を抜けたものも含めて、後始末の要る C++ のオブジェクトを置かない。MSVC の longjmp は後始末も行い、ARM64 では解放済みのものをもう一度解放して落ちた（`Signature.cpp` の `createDigest`）。別の関数に分け、取り込まれないようにする
- メモリー検査のビルド中にヘッダーを変えない。古い形と新しい形が混ざり、実際にはない不具合が出る
