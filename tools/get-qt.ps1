# Copyright (c) 2026 Madoi Mihoshi
# GNU Affero General Public License v3.0 (AGPL-3.0). See LICENSE for details.
# get-qt.ps1
# Prepares the Qt 6 headers and import libraries (QtCore / QtGui / QtWidgets) that
# PropertiesLayout.cpp needs. The Qt DLLs themselves come with OBS Studio.
# Called from the pre-build event of MadoiTotemPole.vcxproj. Does nothing if they already exist.
# Uses <QtDir>.zip if present; otherwise downloads the package OBS Studio 33.0.1 is built with (about 250 MB).

param([Parameter(Mandatory = $true)][string]$QtDir)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

$done = Join-Path $QtDir "ready.txt"
if (Test-Path -LiteralPath $done) { exit 0 }

$url = "https://github.com/obsproject/obs-deps/releases/download/2026-10-23/windows-deps-qt6-2026-10-23-x64.zip"
$sha = "78cd7a138464bb6edcdd3b85fcd63a5a7c69e369629963f3bc395bab74fb3f47"

$zip = "$QtDir.zip"
$downloaded = $false
if (-not (Test-Path -LiteralPath $zip)) {
    $zip = "$QtDir-download.zip"
    $downloaded = $true
    New-Item -ItemType Directory -Force (Split-Path $zip) | Out-Null
    Write-Host "get-qt: downloading $url (about 250 MB, first build only)"
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest $url -OutFile $zip -UseBasicParsing
    # Get-FileHash is not available when this runs under PowerShell 7 -> MSBuild -> Windows PowerShell
    $stream = [IO.File]::OpenRead($zip)
    try { $hash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($stream)).Replace("-", "") }
    finally { $stream.Dispose() }
    if ($hash -ne $sha) {
        Remove-Item -LiteralPath $zip
        Write-Host "get-qt: error: checksum mismatch: $url"
        exit 1
    }
}

Write-Host "get-qt: extracting headers and libraries"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    foreach ($e in $archive.Entries) {
        $n = $e.FullName.Replace('\', '/')
        if ($n -notmatch '^(include/(QtCore|QtGui|QtWidgets)/[^/]+|lib/Qt6(Core|Gui|Widgets)\.lib)$') { continue }
        $to = Join-Path $QtDir $n
        New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $to, $true)
    }
} finally { $archive.Dispose() }

foreach ($f in "include\QtWidgets\QPushButton", "lib\Qt6Core.lib", "lib\Qt6Gui.lib", "lib\Qt6Widgets.lib") {
    if (-not (Test-Path -LiteralPath (Join-Path $QtDir $f))) { Write-Host "get-qt: error: $f is missing in $zip"; exit 1 }
}
if ($downloaded) { Remove-Item -LiteralPath $zip }
"ok" | Set-Content -LiteralPath $done
exit 0
