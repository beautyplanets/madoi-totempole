# Copyright (c) 2026 Madoi Mihoshi
# GNU Affero General Public License v3.0 (AGPL-3.0). See LICENSE for details.
# find-vst3-locations.ps1
# Looks for places where VST3 (64-bit) plug-ins live, to compare with the scan folders
# configured in MadoiTotemPole.
#
#   1. Registry: values under HKLM\SOFTWARE and HKCU\SOFTWARE whose name or data mentions "vst3"
#      (WOW6432Node = 32-bit side is skipped)
#   2. Drives: every *.vst3 (bundle folder or file) on the given drives
#      ("Program Files (x86)" and other "(x86)" folders = 32-bit are skipped)
#   3. Compares the folders found with the scan folders saved by MadoiTotemPole
#
# Read-only: nothing is changed. Takes a few minutes; dots show progress.
#
#   powershell -ExecutionPolicy Bypass -File tools\find-vst3-locations.ps1
#   powershell -ExecutionPolicy Bypass -File tools\find-vst3-locations.ps1 -Drives C:,D:

param(
    [string[]]$Drives = @(),
    [string]$OutFile = (Join-Path $PSScriptRoot "..\build\vst3-locations.txt")
)

$ErrorActionPreference = "Continue"

function Write-Dot([int]$count, [int]$every) {
    if (($count % $every) -eq 0) { Write-Host -NoNewline "." }
}

# ---------------------------------------------------------------------------
# Scan folders currently configured in MadoiTotemPole
# ---------------------------------------------------------------------------
$settingsPath = Join-Path $env:APPDATA "obs-studio\plugin_config\MadoiTotemPole\scanner.settings"
$scanPaths = @()
if (Test-Path -LiteralPath $settingsPath) {
    try {
        [xml]$sx = Get-Content -LiteralPath $settingsPath -Raw -Encoding UTF8
        $node = $sx.PROPERTIES.VALUE | Where-Object { $_.name -eq "lastPluginScanPath_VST3" }
        if ($node) { $scanPaths = $node.val -split ";" | Where-Object { $_.Trim() -ne "" } }
    } catch {
        Write-Host "warning: could not read $settingsPath"
    }
}
if ($scanPaths.Count -eq 0) {
    # Defaults used by JUCE when nothing is saved
    $scanPaths = @(
        (Join-Path $env:CommonProgramFiles "VST3"),
        (Join-Path $env:LOCALAPPDATA "Programs\Common\VST3")
    )
}
$scanPaths = $scanPaths | ForEach-Object { $_.TrimEnd("\") }

function Test-Covered([string]$path) {
    foreach ($p in $scanPaths) {
        if ($path.Equals($p, [StringComparison]::OrdinalIgnoreCase)) { return $true }
        if ($path.StartsWith($p + "\", [StringComparison]::OrdinalIgnoreCase)) { return $true }
    }
    return $false
}

# ---------------------------------------------------------------------------
# 1. Registry
# ---------------------------------------------------------------------------
$regHits = New-Object System.Collections.Generic.List[object]

function Search-Registry([Microsoft.Win32.RegistryKey]$root, [string]$rootName, [string[]]$skipTop) {
    $stack = New-Object System.Collections.Generic.Stack[object]
    $sw = $root.OpenSubKey("SOFTWARE")
    if ($sw -eq $null) { return }
    $stack.Push(@($sw, "$rootName\SOFTWARE", 0))
    $count = 0

    while ($stack.Count -gt 0) {
        $item = $stack.Pop()
        $key = $item[0]; $path = $item[1]; $depth = $item[2]
        $count++
        Write-Dot $count 5000

        try {
            foreach ($vn in $key.GetValueNames()) {
                $data = $null
                try { $data = $key.GetValue($vn, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) } catch { continue }
                $text = $null
                if ($data -is [string]) { $text = $data }
                elseif ($data -is [string[]]) { $text = ($data -join ";") }
                $nameHit = $vn -like "*vst3*"
                $dataHit = ($text -ne $null) -and ($text -like "*vst3*")
                if ($nameHit -or $dataHit) {
                    $regHits.Add([pscustomobject]@{ Key = $path; Name = $vn; Data = $text })
                }
            }

            foreach ($sub in $key.GetSubKeyNames()) {
                if ($depth -eq 0 -and ($skipTop -contains $sub)) { continue }
                $child = $null
                try { $child = $key.OpenSubKey($sub) } catch { $child = $null }
                if ($child -ne $null) { $stack.Push(@($child, "$path\$sub", ($depth + 1))) }
            }
        } catch {
            # access denied etc.: skip this key
        }
        if ($depth -gt 0) { $key.Close() }
    }
    return $count
}

Write-Host "1/3 registry (HKLM\SOFTWARE, HKCU\SOFTWARE) " -NoNewline
$skip = @("Classes", "Microsoft", "WOW6432Node", "Policies")
$hklm = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
$hkcu = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser, [Microsoft.Win32.RegistryView]::Registry64)
$n1 = Search-Registry $hklm "HKLM" $skip
$n2 = Search-Registry $hkcu "HKCU" $skip
Write-Host ""
Write-Host ("   keys checked: {0}, hits: {1}" -f ($n1 + $n2), $regHits.Count)

# ---------------------------------------------------------------------------
# 2. Drives
# ---------------------------------------------------------------------------
if ($Drives.Count -eq 0) {
    $Drives = [System.IO.DriveInfo]::GetDrives() |
              Where-Object { $_.DriveType -eq [System.IO.DriveType]::Fixed -and $_.IsReady } |
              ForEach-Object { $_.Name.TrimEnd("\") }
}

$skipNames = @('$RECYCLE.BIN', 'System Volume Information', 'Windows', 'WinSxS', '$WINDOWS.~BT', '$WinREAgent', 'Recovery', 'Config.Msi')
$plugins = New-Object System.Collections.Generic.List[string]
$dirCount = 0

foreach ($d in $Drives) {
    $rootDir = ($d.TrimEnd("\") + "\")
    Write-Host "2/3 searching *.vst3 on $rootDir " -NoNewline
    $stack = New-Object System.Collections.Generic.Stack[string]
    $stack.Push($rootDir)

    while ($stack.Count -gt 0) {
        $dir = $stack.Pop()
        $dirCount++
        Write-Dot $dirCount 2000

        # single-file VST3 (old style)
        try {
            foreach ($f in [System.IO.Directory]::EnumerateFiles($dir, "*.vst3")) { $plugins.Add($f) }
        } catch { }

        $subs = @()
        try { $subs = [System.IO.Directory]::EnumerateDirectories($dir) } catch { continue }
        try {
            foreach ($sd in $subs) {
                $name = [System.IO.Path]::GetFileName($sd)
                if ($skipNames -contains $name) { continue }
                if ($name -like "*(x86)*") { continue }      # 32-bit
                $attr = $null
                try { $attr = [System.IO.File]::GetAttributes($sd) } catch { continue }
                if (($attr -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) { continue }  # junctions/links
                if ($name -like "*.vst3") { $plugins.Add($sd); continue }  # bundle: do not go inside
                $stack.Push($sd)
            }
        } catch { }
    }
    Write-Host ""
}
Write-Host ("   folders checked: {0}, .vst3 found: {1}" -f $dirCount, $plugins.Count)

# ---------------------------------------------------------------------------
# 3. Report
# ---------------------------------------------------------------------------
Write-Host "3/3 writing report"

$byFolder = $plugins | Group-Object { [System.IO.Path]::GetDirectoryName($_) } | Sort-Object Name
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine("VST3 location report  " + (Get-Date -Format "yyyy-MM-dd HH:mm:ss"))
[void]$sb.AppendLine("")
[void]$sb.AppendLine("== Scan folders configured in MadoiTotemPole ==")
foreach ($p in $scanPaths) {
    $exists = if (Test-Path -LiteralPath $p) { "" } else { "  (not found)" }
    [void]$sb.AppendLine("  $p$exists")
}
[void]$sb.AppendLine("")

[void]$sb.AppendLine("== Folders with .vst3 NOT covered by the scan folders ==")
$uncovered = $byFolder | Where-Object { -not (Test-Covered $_.Name) }
if (-not $uncovered) { [void]$sb.AppendLine("  (none)") }
foreach ($g in $uncovered) {
    [void]$sb.AppendLine(("  [{0}] {1}" -f $g.Count, $g.Name))
    foreach ($f in ($g.Group | Sort-Object)) { [void]$sb.AppendLine("        " + [System.IO.Path]::GetFileName($f)) }
}
[void]$sb.AppendLine("")

[void]$sb.AppendLine("== Folders with .vst3 already covered ==")
foreach ($g in ($byFolder | Where-Object { Test-Covered $_.Name })) {
    [void]$sb.AppendLine(("  [{0}] {1}" -f $g.Count, $g.Name))
}
[void]$sb.AppendLine("")

[void]$sb.AppendLine("== Registry values mentioning VST3 ==")
if ($regHits.Count -eq 0) { [void]$sb.AppendLine("  (none)") }
foreach ($h in ($regHits | Sort-Object Key, Name)) {
    $nm = if ($h.Name -eq "") { "(default)" } else { $h.Name }
    [void]$sb.AppendLine("  " + $h.Key)
    [void]$sb.AppendLine("      " + $nm + " = " + $h.Data)
}

$outDir = Split-Path -Parent $OutFile
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }
[System.IO.File]::WriteAllText($OutFile, $sb.ToString(), (New-Object System.Text.UTF8Encoding($true)))

Write-Host ""
Write-Host ("not covered: {0} folder(s)   covered: {1} folder(s)   registry hits: {2}" -f `
    (@($uncovered).Count), (@($byFolder).Count - @($uncovered).Count), $regHits.Count)
Write-Host "report: $((Resolve-Path -LiteralPath $OutFile).Path)"
exit 0
