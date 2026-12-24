# Copyright (c) 2026 Madoi Mihoshi
# GNU Affero General Public License v3.0 (AGPL-3.0). See LICENSE for details.
# make-obs-lib.ps1
# Generates an import library (obs.lib) from the installed obs.dll, so that
# libobs does not have to be built from source.
# Called from the pre-build event of MadoiTotemPole.vcxproj.
# Does nothing if obs.lib is newer than obs.dll.

param(
    [Parameter(Mandatory = $true)][string]$ObsDll,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$ToolDir = ""
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $ObsDll)) {
    Write-Host "make-obs-lib: error: obs.dll not found: $ObsDll (check OBS_DIR in Paths.props)"
    exit 1
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$libPath = Join-Path $OutDir "obs.lib"
$defPath = Join-Path $OutDir "obs.def"

if ((Test-Path -LiteralPath $libPath) -and
    ((Get-Item -LiteralPath $libPath).LastWriteTime -ge (Get-Item -LiteralPath $ObsDll).LastWriteTime)) {
    Write-Host "make-obs-lib: obs.lib is up to date"
    exit 0
}

function Find-Tool([string]$name) {
    if ($ToolDir -ne "") {
        $p = Join-Path $ToolDir $name
        if (Test-Path -LiteralPath $p) { return $p }
    }
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) {
            $found = Get-ChildItem -Path (Join-Path $vs "VC\Tools\MSVC") -Recurse -Filter $name -ErrorAction SilentlyContinue |
                     Where-Object { $_.FullName -match "Hostx64\\x64" } | Select-Object -First 1
            if ($found) { return $found.FullName }
        }
    }
    throw "make-obs-lib: $name not found"
}

$dumpbin = Find-Tool "dumpbin.exe"
$libexe  = Find-Tool "lib.exe"

Write-Host "make-obs-lib: reading exports from $ObsDll"
$lines = & $dumpbin /NOLOGO /EXPORTS $ObsDll
if ($LASTEXITCODE -ne 0) { throw "make-obs-lib: dumpbin failed ($LASTEXITCODE)" }

$names = New-Object System.Collections.Generic.List[string]
foreach ($line in $lines) {
    # "  ordinal hint RVA      name"  or  "  ordinal hint          name (forwarded to ...)"
    if ($line -match '^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)') {
        $n = $Matches[1]
    } elseif ($line -match '^\s+\d+\s+[0-9A-Fa-f]+\s+(\S+)\s+\(forwarded') {
        $n = $Matches[1]
    } else {
        continue
    }
    if ($n.StartsWith("[")) { continue }
    $names.Add($n)
}

if ($names.Count -eq 0) { throw "make-obs-lib: no exports found in $ObsDll" }
Write-Host ("make-obs-lib: {0} exports" -f $names.Count)

$def = New-Object System.Text.StringBuilder
[void]$def.AppendLine("LIBRARY obs")
[void]$def.AppendLine("EXPORTS")
foreach ($n in $names) { [void]$def.AppendLine("    $n") }
[System.IO.File]::WriteAllText($defPath, $def.ToString(), (New-Object System.Text.ASCIIEncoding))

& $libexe /NOLOGO /MACHINE:X64 /DEF:$defPath /OUT:$libPath
if ($LASTEXITCODE -ne 0) { throw "make-obs-lib: lib.exe failed ($LASTEXITCODE)" }

Write-Host "make-obs-lib: generated $libPath"
exit 0
