<#
  配布用のフォルダを作り、署名して、インストーラーにする。
    pwsh scripts\windows\package.ps1
    $env:PAGISEAL_SIGN_THUMBPRINT = '<拇印>'; pwsh scripts\windows\package.ps1    署名する
  PowerShell 7 と Inno Setup 6 が要る。署名には、利用者の証明書ストアにあるコード署名の証明書を使う。
#>
param(
    [ValidateSet('x64', 'arm64')][string]$Arch = 'x64',
    [string]$WorkDir = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\..\..\pagiseal-build$(if ($Arch -eq 'arm64') { '-arm64' })")),
    [string]$QtDir = $env:QT_DIR
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$version = (Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern '^project\(PagiSeal VERSION ([0-9.]+)').Matches[0].Groups[1].Value
Write-Host "PagiSeal $version"

# build.ps1 は Windows PowerShell で動かす。PowerShell 7 の部品の場所を引き継がせない
$modules = $env:PSModulePath
$env:PSModulePath = $null
$arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'build.ps1'), '-Arch', $Arch, '-WorkDir', $WorkDir, '-Package')
if ($QtDir) { $arguments += @('-QtDir', $QtDir) }
& powershell.exe @arguments
$code = $LASTEXITCODE
$env:PSModulePath = $modules
if ($code) { throw 'ビルドかテストが失敗しました' }
$stage = Join-Path $WorkDir 'dist\PagiSeal'

# ---- 署名
$thumb = $env:PAGISEAL_SIGN_THUMBPRINT
$output = Join-Path $WorkDir 'installer'
$isccArgs = @("/DAppVersion=$version", "/DStageDir=$stage", "/DOutputDir=$output")
$suffix = ''
if ($Arch -eq 'arm64') { $isccArgs += '/DArm64'; $suffix = '-arm64' }
if ($thumb) {
    $signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin\10.*\x64\signtool.exe' | Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $signtool) { throw 'signtool.exe が見つかりません' }
    $sign = @('sign', '/sha1', $thumb, '/fd', 'sha256', '/tr', 'http://time.certum.pl', '/td', 'sha256', '/d', 'PagiSeal')
    # 署名のない exe と DLL は、Windows に止められることがあるので、すべてに付ける
    $unsigned = @(Get-ChildItem $stage -Recurse -Include *.exe, *.dll | Where-Object { (Get-AuthenticodeSignature $_.FullName).Status -ne 'Valid' })
    foreach ($file in $unsigned) {
        & $signtool.FullName @sign $file.FullName | Out-Null
        if ($LASTEXITCODE) { throw "署名できませんでした: $($file.FullName)" }
    }
    Write-Host "署名したファイル: $($unsigned.Count)"
    $isccArgs += '/DSign'
    $isccArgs += "/Spagisealsign=`$q$($signtool.FullName)`$q $($sign -join ' ') `$f"
} else {
    Write-Warning 'PAGISEAL_SIGN_THUMBPRINT がないので、署名なしで作ります'
}

# ---- インストーラー
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6（ISCC.exe）が見つかりません' }
& $iscc /Q @isccArgs (Join-Path $root 'installer\PagiSeal.iss')
if ($LASTEXITCODE) { throw 'インストーラーを作れませんでした' }
$setup = Join-Path $output "PagiSeal-$version$suffix-Setup.exe"
if ($thumb) {
    & $signtool.FullName verify /pa $setup | Out-Null
    if ($LASTEXITCODE) { throw 'インストーラーの署名を確かめられません' }
}
Write-Host ("できました: $setup（{0:N0} バイト）" -f (Get-Item $setup).Length)
Write-Host "SHA-256: $((Get-FileHash $setup -Algorithm SHA256).Hash)"
