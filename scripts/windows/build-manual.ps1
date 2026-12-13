<#
  使い方ガイド（docs\manual\manual.html）を PDF にする。Microsoft Edge を使う。
    pwsh scripts\windows\build-manual.ps1            PagiSeal-Guide.pdf を作る
    pwsh scripts\windows\build-manual.ps1 -Sample    画像に使う見本の書類（sample.pdf）を作る
    pwsh scripts\windows\build-manual.ps1 -Images    画像を撮り直してから作る（先に build.ps1 でビルドしておく）
  ガイドか画面を変えたら動かして、PDF もコミットする。
#>
param([switch]$Sample, [switch]$Images, [string]$WorkDir = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..\pagiseal-build')), [string]$QtDir = 'C:\Qt-oss\6.8.3\msvc2022_64', [string]$OpenSslDir = 'C:\Program Files\OpenSSL-Win64')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path (Join-Path $PSScriptRoot '..\..\docs\manual')).Path
$edge = "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"

function Out-Pdf([string]$Html, [string]$Pdf) {
    $profileDir = Join-Path ([IO.Path]::GetTempPath()) ('pagiseal-manual-' + [Guid]::NewGuid().ToString('N'))
    try {
        if (Test-Path $Pdf) { Remove-Item $Pdf }
        & $edge --headless=new --disable-gpu --no-first-run --no-pdf-header-footer --generate-pdf-document-outline "--user-data-dir=$profileDir" "--print-to-pdf=$Pdf" ([Uri]$Html).AbsoluteUri | Out-Null
        for ($i = 0; $i -lt 60 -and -not (Test-Path $Pdf); $i++) { Start-Sleep -Milliseconds 500 }
        if (-not (Test-Path $Pdf)) { throw "PDF を作れませんでした: $Pdf" }
        Write-Host "$Pdf（$((Get-Item $Pdf).Length) バイト）"
    } finally {
        Remove-Item $profileDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if ($Sample) {
    Out-Pdf (Join-Path $dir 'sample.html') (Join-Path $dir 'sample.pdf')
    return
}
if ($Images) {
    $env:PATH = "$QtDir\bin;$OpenSslDir\bin;$env:PATH"
    $env:PAGISEAL_GUIDE = $dir
    $env:QT_SCALE_FACTOR = '1.5'
    $log = Join-Path $WorkDir 'guide-images.txt'
    $test = Start-Process (Join-Path $WorkDir 'build\app_test.exe') -ArgumentList 'guideImages', '-o', "$log,txt" -Wait -PassThru
    if ($test.ExitCode) { throw "画像を作れませんでした。$log を見てください" }
}
Out-Pdf (Join-Path $dir 'manual.html') (Join-Path $dir 'PagiSeal-Guide.pdf')
