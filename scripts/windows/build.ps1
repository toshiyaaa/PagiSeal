<#
  Windows で PagiSeal をビルドしてテストする。
    .\scripts\windows\build.ps1             ビルドしてテスト（初回は MuPDF の取得とビルドも行う）
    .\scripts\windows\build.ps1 -Run        ビルドしてから起動
    .\scripts\windows\build.ps1 -Package    配布用のフォルダを作る（<WorkDir>\dist\PagiSeal）
    .\scripts\windows\build.ps1 -CheckOnly  必要なものがそろっているかだけを調べる
  「このシステムではスクリプトの実行が無効」と出るときは、次のように動かす：
    powershell -ExecutionPolicy Bypass -File .\scripts\windows\build.ps1
#>
param(
    # arm64 は、ARM64 の Windows の上でだけ作れる（テストも動かすため）
    [ValidateSet('x64', 'arm64')][string]$Arch = 'x64',
    # 省略すると、ソースのフォルダのとなり。日本語や空白が入らない、短い場所にする（MuPDF のビルドが長いパスで失敗しないように）
    [string]$WorkDir = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\..\..\pagiseal-build$(if ($Arch -eq 'arm64') { '-arm64' })")),
    # 例：C:\Qt\6.8.3\msvc2022_64 （省略すると C:\Qt から新しいものを探す）
    [string]$QtDir = $env:QT_DIR,
    # OpenSSL 3.2 以上の開発用一式（include と lib があるフォルダ。省略すると標準の場所から探す）
    [string]$OpenSslDir = $env:OPENSSL_ROOT_DIR,
    [switch]$Run,
    [switch]$Package,
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
# 文字コードが違うと、Ninja がヘッダーの変更に気付かず、古い部品が混ざる
& chcp.com 65001 | Out-Null

# scripts/fetch_mupdf.sh と同じ版にそろえる
$MuPdfVersion = '1.28.7'
$MuPdfSha256 = '4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

function Invoke-Tool([string]$Name, [string[]]$Arguments) {
    Write-Host "> $Name $($Arguments -join ' ')" -ForegroundColor DarkGray
    & $Name @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Name が失敗しました（終了コード $LASTEXITCODE）" }
}

# ---- 必要なものを探す

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'Visual Studio 2022 以降が必要です（「C++ によるデスクトップ開発」を選んで入れてください）' }
$Arm = $Arch -eq 'arm64'
if ($Arm -and $env:PROCESSOR_ARCHITECTURE -ne 'ARM64') { throw 'ARM64 版は、ARM64 の Windows の上で作ってください' }
$component = if ($Arm) { 'Microsoft.VisualStudio.Component.VC.Tools.ARM64' } else { 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' }
$VsDir = & $vswhere -latest -products * -requires $component -property installationPath
if (-not $VsDir) { throw "Visual Studio に「C++ によるデスクトップ開発」を追加してください（$component）" }

if (-not $QtDir) {
    $QtDir = Get-ChildItem 'C:\Qt\6.*\msvc*64' -Directory -ErrorAction SilentlyContinue |
        Where-Object { ($_.Name -match 'arm64') -eq $Arm } |
        Sort-Object { [version]$_.Parent.Name } | Select-Object -Last 1 -ExpandProperty FullName
}
if (-not $QtDir -or -not (Test-Path (Join-Path $QtDir 'lib\cmake\Qt6\Qt6Config.cmake'))) {
    throw 'Qt 6.8 以上（MSVC 2022 64-bit）が見つかりません。-QtDir C:\Qt\6.x.x\msvc2022_64 のように指定してください'
}

# Qt の追加部品（標準では入らない）
foreach ($part in 'TextToSpeech', 'Multimedia') {
    if (-not (Test-Path (Join-Path $QtDir "lib\cmake\Qt6$part"))) {
        throw "Qt の追加部品が足りません（Qt6$part）。Qt の Maintenance Tool で「Qt Speech」と「Qt Multimedia」を追加してください"
    }
}

# 電子署名に使う。証明書ストアを読むため 3.2 以上が要る
if (-not $OpenSslDir) {
    $candidates = if ($Arm) { @("$env:ProgramFiles\OpenSSL-Win64-ARM", "$env:ProgramFiles\OpenSSL-WinARM64", 'C:\OpenSSL-Win64-ARM') }
        else { @("$env:ProgramFiles\OpenSSL-Win64", "$env:ProgramFiles\OpenSSL", 'C:\OpenSSL-Win64') }
    $OpenSslDir = $candidates |
        Where-Object { Test-Path (Join-Path $_ 'include\openssl\opensslv.h') } | Select-Object -First 1
}
if (-not $OpenSslDir -or -not (Test-Path (Join-Path $OpenSslDir 'include\openssl\opensslv.h'))) {
    throw 'OpenSSL 3.2 以上の開発用一式が見つかりません（Light 版には入っていません）。-OpenSslDir で場所を指定してください'
}
$header = Get-Content (Join-Path $OpenSslDir 'include\openssl\opensslv.h') -Raw
$OpenSslVersion = [version](('MAJOR', 'MINOR', 'PATCH' | ForEach-Object {
    if ($header -match "OPENSSL_VERSION_$_\s+(\d+)") { $Matches[1] } else { '0' } }) -join '.')
if ($OpenSslVersion -lt [version]'3.2.0') { throw "OpenSSL が古すぎます（$OpenSslVersion、$OpenSslDir）。3.2 以上が必要です" }

# Visual Studio のコンパイラを使えるようにする
$vcvars = Join-Path $VsDir "VC\Auxiliary\Build\$(if ($Arm) { 'vcvarsarm64.bat' } else { 'vcvars64.bat' })"
& cmd.exe /d /s /c "`"$vcvars`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
}
# Visual Studio に付いている CMake と Ninja も使えるようにする
$bundled = Join-Path $VsDir 'Common7\IDE\CommonExtensions\Microsoft\CMake'
$env:PATH = "$env:PATH;$bundled\CMake\bin;$bundled\Ninja"
foreach ($tool in 'cl', 'msbuild', 'cmake', 'ninja', 'ctest') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool が見つかりません" }
}
# MuPDF のプロジェクトは古いツールセットを指定しているため、入っている一番新しいものに置き換える
$Platform = if ($Arm) { 'ARM64' } else { 'x64' }
$Toolset = Get-ChildItem (Join-Path $VsDir "MSBuild\Microsoft\VC\v*\Platforms\$Platform\PlatformToolsets\v14*") -Directory |
    Where-Object { $_.Name -match '^v\d+$' } | Sort-Object { [int]$_.Name.Substring(1) } |
    Select-Object -Last 1 -ExpandProperty Name
if (-not $Toolset) { throw 'Visual Studio のツールセットが見つかりません' }

Write-Host "種類          : $Arch"
Write-Host "Visual Studio : $VsDir（$Toolset）"
Write-Host "Qt            : $QtDir"
Write-Host "OpenSSL       : $OpenSslDir（$OpenSslVersion）"
Write-Host "CMake         : $((Get-Command cmake).Source)"
Write-Host "作業フォルダ  : $WorkDir"
if ($CheckOnly) { return }

# エラーの場所として埋め込まれるソースのパスから、この PC のフォルダ名を除く
$env:CL = "/d1trimfile:$WorkDir\ /d1trimfile:$Root\"

# ---- MuPDF

$MuPdf = Join-Path $WorkDir "src\mupdf-$MuPdfVersion-source"
$MuPdfLib = Join-Path $MuPdf "platform\win32\$Platform\Release\libmupdf.lib"
$Done = Join-Path $MuPdf "pagiseal-built$(if ($Arm) { '-arm64' }).txt"
$Stamp = "$MuPdfVersion $Toolset 1" # MuPDF への修正を変えたら、最後の数字を増やす
if (-not (Test-Path $Done) -or (Get-Content $Done -Raw).Trim() -ne $Stamp) {
    New-Item -ItemType Directory -Force (Join-Path $WorkDir 'dl'), (Join-Path $WorkDir 'src') | Out-Null
    $tar = Join-Path $WorkDir "dl\mupdf-$MuPdfVersion-source.tar.gz"
    if (-not (Test-Path $tar)) {
        Write-Host 'MuPDF を取得しています…'
        Invoke-WebRequest "https://mupdf.com/downloads/archive/mupdf-$MuPdfVersion-source.tar.gz" -OutFile $tar -UseBasicParsing
    }
    $hash = (Get-FileHash $tar -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -ne $MuPdfSha256) { throw "MuPDF の SHA-256 が違います。$tar を消して、やり直してください（$hash）" }
    if (-not (Test-Path (Join-Path $MuPdf 'include\mupdf\fitz.h'))) {
        # Git の tar ではなく、Windows に付いている tar を使う
        # シンボリックリンクは、Windows では管理者でないと作れない。ビルドに使わないものなので除く
        Invoke-Tool (Join-Path $env:SystemRoot 'System32\tar.exe') @('-xzf', $tar, '-C', (Join-Path $WorkDir 'src'),
            '--exclude', '*/freeglut/progs/*', '--exclude', '*/zxing-cpp/wrappers/*')
    }
    # 縦書きの文字の枠を直す。元のままだと、塗りつぶしで消す範囲が、となりの文字や列にずれる
    $filter = Join-Path $MuPdf 'source\pdf\pdf-op-filter.c'
    $code = [IO.File]::ReadAllText($filter) -replace "`r`n", "`n"
    if (-not $code.Contains('/* PagiSeal */')) {
        $before = @'
			fz_rect font_bbox = fz_font_bbox(ctx, fontdesc->font);
			bbox.x0 = font_bbox.x0;
			bbox.x1 = font_bbox.x1;
			bbox.y0 = 0;
			bbox.y1 = fz_advance_glyph(ctx, fontdesc->font, p->tos.gid, 1);
'@ -replace "`r`n", "`n"
        $after = @'
			/* PagiSeal */
			pdf_vmtx v = pdf_lookup_vmtx(ctx, fontdesc, cid);
			bbox.x0 = (v.x - 500) * 0.001f;
			bbox.x1 = (v.x + 500) * 0.001f;
			bbox.y0 = fz_min(v.y + v.w, v.y) * 0.001f;
			bbox.y1 = fz_max(v.y + v.w, v.y) * 0.001f;
'@ -replace "`r`n", "`n"
        if (-not $code.Contains($before)) { throw "MuPDF の直す場所が見つかりません: $filter" }
        [IO.File]::WriteAllText($filter, $code.Replace($before, $after))
    }
    Write-Host 'MuPDF をビルドしています（数分かかります）…'
    # mutool までリンクできれば、必要なライブラリがすべてそろっている
    Invoke-Tool 'msbuild' @((Join-Path $MuPdf 'platform\win32\mupdf.sln'), '/t:mutool', '/m', '/v:minimal', '/nologo',
        '/p:Configuration=Release', "/p:Platform=$Platform", "/p:PlatformToolset=$Toolset")
    if (-not (Test-Path $MuPdfLib)) { throw "MuPDF のライブラリができていません: $MuPdfLib" }
    Set-Content $Done $Stamp -Encoding ASCII
}

# ---- ONNX Runtime（手書きの文字認識を動かす部品）
# 公式の配布物には、使い方の記録を送る機能が入っている。それを外し、必要な計算だけを入れて、小さく作る

$OnnxVersion = '1.32.0'
$OnnxCommit = 'fab30a46491a40f5e4c968b80e8a59acbbb91b53'
$Onnx = Join-Path $WorkDir "src\onnxruntime-$OnnxVersion-$Arch" # できたもの（include と lib）
$OnnxOps = Join-Path $Root 'scripts\onnxruntime-ops.config'
$OnnxStamp = "$OnnxCommit $((Get-FileHash $OnnxOps -Algorithm SHA256).Hash) 1" # 作り方を変えたら、最後の数字を増やす
$OnnxDone = Join-Path $Onnx 'pagiseal-built.txt'
if (-not (Test-Path $OnnxDone) -or (Get-Content $OnnxDone -Raw).Trim() -ne $OnnxStamp) {
    foreach ($tool in 'git', 'python') {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool が見つかりません（ONNX Runtime のビルドに使います。Python は 3.10 以上）" }
    }
    New-Item -ItemType Directory -Force (Join-Path $WorkDir 'src') | Out-Null
    $source = Join-Path $WorkDir 'src\onnxruntime'
    if (-not (Test-Path (Join-Path $source 'cmake\CMakeLists.txt'))) {
        Write-Host 'ONNX Runtime を取得しています…'
        Invoke-Tool 'git' @('-c', 'advice.detachedHead=false', 'clone', '--quiet', '--depth', '1', '--branch', "v$OnnxVersion", 'https://github.com/microsoft/onnxruntime', $source)
    }
    $commit = (& git -C $source rev-parse HEAD).Trim()
    if ($commit -ne $OnnxCommit) { throw "ONNX Runtime のソースが違います。$source を消して、やり直してください（$commit）" }
    $venv = Join-Path $WorkDir 'onnx-python'
    if (-not (Test-Path (Join-Path $venv 'Scripts\python.exe'))) { Invoke-Tool 'python' @('-m', 'venv', $venv) }
    $python = Join-Path $venv 'Scripts\python.exe'
    Invoke-Tool $python @('-m', 'pip', 'install', '--quiet', '--disable-pip-version-check', 'flatbuffers==26.12.11')
    # ARM64 は Visual Studio の形式でないと、CPU の種類を正しく判定しない。x64 は、ARM64 の PC の上でも x64 用になるように Ninja を使う
    $generator = if (-not $Arm) { 'Ninja' }
        elseif ([version](& $vswhere -latest -products * -requires $component -property installationVersion) -ge [version]'18.0') { 'Visual Studio 18 2026' }
        else { 'Visual Studio 17 2022' }
    $made = Join-Path $WorkDir "src\onnxruntime-build-$Arch"
    Write-Host 'ONNX Runtime をビルドしています（数分〜数十分かかります）…'
    $options = @((Join-Path $source 'tools\ci_build\build.py'), '--build_dir', $made, '--config', 'MinSizeRel', '--update', '--build', '--parallel', "$env:NUMBER_OF_PROCESSORS",
        '--build_shared_lib', '--skip_tests', '--skip_submodule_sync', '--skip_pip_install', '--cmake_generator', $generator,
        '--no_telemetry', '--minimal_build', 'extended', '--disable_ml_ops', '--disable_generation_ops',
        '--include_ops_by_config', $OnnxOps, '--enable_reduced_operator_type_support', '--compile_no_warning_as_error',
        '--cmake_extra_defines', 'onnxruntime_BUILD_UNIT_TESTS=OFF')
    if ($Arm) { $options = @($options[0], '--arm64') + $options[1..($options.Count - 1)] }
    $before = $env:PYTHONUTF8, $env:PROCESSOR_ARCHITECTURE
    $env:PYTHONUTF8 = '1'
    if (-not $Arm) { $env:PROCESSOR_ARCHITECTURE = 'AMD64' }
    Invoke-Tool $python $options
    $env:PYTHONUTF8, $env:PROCESSOR_ARCHITECTURE = $before
    $dll = Get-ChildItem $made -Recurse -Filter onnxruntime.dll | Select-Object -First 1
    if (-not $dll) { throw 'onnxruntime.dll ができていません' }
    $bytes = [IO.File]::ReadAllBytes($dll.FullName)
    $machine = [BitConverter]::ToUInt16($bytes, [BitConverter]::ToInt32($bytes, 60) + 4)
    if ($machine -ne $(if ($Arm) { 0xAA64 } else { 0x8664 })) { throw "onnxruntime.dll が $Arch 用になっていません: $($dll.FullName)" }
    New-Item -ItemType Directory -Force (Join-Path $Onnx 'lib'), (Join-Path $Onnx 'include') | Out-Null
    Copy-Item $dll.FullName (Join-Path $Onnx 'lib')
    Copy-Item (Join-Path $source 'include\onnxruntime\core\session\onnxruntime_*.h') (Join-Path $Onnx 'include')
    Set-Content $OnnxDone $OnnxStamp -Encoding ASCII
}

# ---- アプリ

$Build = Join-Path $WorkDir 'build'
$Places = @("-DCMAKE_PREFIX_PATH=$($QtDir -replace '\\', '/')", "-DMUPDF_ROOT=$($MuPdf -replace '\\', '/')", "-DONNXRUNTIME_ROOT=$($Onnx -replace '\\', '/')",
    "-DMUPDF_LIBDIR=$((Split-Path $MuPdfLib) -replace '\\', '/')", "-DOPENSSL_ROOT_DIR=$($OpenSslDir -replace '\\', '/')")
if ($Arm) {
    # CMake が x64 版だと、OpenSSL のライブラリも x64 のフォルダから探してしまうので、場所を渡す
    $OpenSslLib = "$($OpenSslDir -replace '\\', '/')/lib/VC/arm64"
    $Places += @("-DLIB_EAY_RELEASE=$OpenSslLib/MD/libcrypto.lib", "-DLIB_EAY_DEBUG=$OpenSslLib/MDd/libcrypto.lib",
        "-DSSL_EAY_RELEASE=$OpenSslLib/MD/libssl.lib", "-DSSL_EAY_DEBUG=$OpenSslLib/MDd/libssl.lib")
}
Invoke-Tool 'cmake' (@('-S', $Root, '-B', $Build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=RelWithDebInfo',
    '-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl') + $Places)
Invoke-Tool 'cmake' @('--build', $Build)
Invoke-Tool 'ctest' @('--test-dir', $Build, '--output-on-failure')

if ($Package) {
    $Release = Join-Path $WorkDir 'release'
    $Dist = Join-Path $WorkDir 'dist\PagiSeal'
    if (Test-Path $Dist) { Remove-Item $Dist -Recurse -Force }
    Invoke-Tool 'cmake' (@('-S', $Root, '-B', $Release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DPAGISEAL_BUILD_TESTS=OFF',
        '-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl') + $Places)
    Invoke-Tool 'cmake' @('--build', $Release)
    Invoke-Tool 'cmake' @('--install', $Release, '--prefix', $Dist)
    Write-Host "配布用のフォルダ: $Dist"
}
if ($Run) {
    $env:PATH = "$QtDir\bin;$OpenSslDir\bin;$env:PATH"
    & (Join-Path $Build 'pagiseal.exe')
}
