# Copyright (c) 2026 Madoi Mihoshi
# GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
# ----------------------------------------------------------------------
#  Release|x64 をビルドして、インストーラー(build\installer\*.exe)を作る。
#  Visual Studio 2022 と Inno Setup 6.7 以降が必要(winget install JRSoftware.InnoSetup)。
#  OBS の plugins フォルダへのコピー(DEPLOY_TO_OBS)は、ここでは行わない。
#    -Version 0.2.0     バージョン(省略すると installer\MadoiTotemPole.iss に書いてある値)
#    -MSBuildArgs ...   MSBuild に追加で渡す引数
# ----------------------------------------------------------------------
param(
	[string]$Version = '',
	[string[]]$MSBuildArgs = @()
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$iss = Join-Path $root 'installer\MadoiTotemPole.iss'
$outDir = Join-Path $root 'dist\MadoiTotemPole'
$pf86 = ${env:ProgramFiles(x86)}

if ($Version -and $Version -notmatch '^\d+\.\d+\.\d+$') { throw "バージョンは 1.2.3 の形で指定してください: $Version" }

#--- MSBuild
$msbuild = (Get-Command msbuild.exe -ErrorAction SilentlyContinue).Source
if (-not $msbuild) {
	$vswhere = Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (Test-Path -LiteralPath $vswhere) {
		$msbuild = & $vswhere -latest -version '[17.0,18.0)' -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
	}
}
if (-not $msbuild) { throw 'MSBuild が見つかりません。Visual Studio 2022 を入れてください。' }

#--- Inno Setup
$iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
	$iscc = @("$pf86\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6", "$env:LOCALAPPDATA\Programs\Inno Setup 6",
	          "$env:ProgramFiles\Inno Setup 7", "$pf86\Inno Setup 7", "$env:LOCALAPPDATA\Programs\Inno Setup 7") |
		ForEach-Object { Join-Path $_ 'ISCC.exe' } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if (-not $iscc) { throw 'Inno Setup が見つかりません。コマンドプロンプトで winget install JRSoftware.InnoSetup を実行してください。' }

#--- ビルド。前回の出力が混ざらないように、先に確かめる対象を消しておく
$expected = @(@('MadoiTotemPole.dll', 'MadoiTotemPoleScanner.exe') | ForEach-Object { Join-Path $outDir $_ })
# (リンク結果も消す。残っていると再リンクされず、dist へのコピーが行われないことがある)
$linked = 'MadoiTotemPole.dll', 'MadoiTotemPoleScanner.exe' | ForEach-Object { Join-Path $root "build\bin\x64\Release\$_" }
@($expected) + @($linked) | Where-Object { Test-Path -LiteralPath $_ } | Remove-Item -Force

$versionArgs = @()
if ($Version) { $versionArgs += "/p:MadoiAppVersion=$Version" }
& $msbuild (Join-Path $root 'MadoiTotemPole.sln') /m /nologo /v:minimal '/p:Configuration=Release' '/p:Platform=x64' '/p:DEPLOY_TO_OBS=false' @versionArgs @MSBuildArgs
if ($LASTEXITCODE -ne 0) { throw "ビルドに失敗しました ($LASTEXITCODE)" }

$missing = @($expected | Where-Object { -not (Test-Path -LiteralPath $_) })
if ($missing.Count) { throw "ビルドの出力がありません:`n$($missing -join "`n")" }

#--- インストーラー
$isccArgs = @("/DSourceDir=$outDir", '/Qp')
if ($Version) { $isccArgs += "/DAppVersion=$Version" }
& $iscc @isccArgs $iss
if ($LASTEXITCODE -ne 0) { throw "Inno Setup のコンパイルに失敗しました ($LASTEXITCODE)" }
Write-Host "できました: $(Join-Path $root 'build\installer')"
