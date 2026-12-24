# Copyright (c) 2026 Madoi Mihoshi
# GNU Affero General Public License v3.0 (AGPL-3.0). See LICENSE for details.
# update-juce-sources.ps1
# Regenerates the list of JUCE module source files in juce_static\juce_static.vcxproj
# (ItemGroup Label="JuceSources"). Run this after updating JUCE, with Visual Studio closed.
#
#   powershell -ExecutionPolicy Bypass -File tools\update-juce-sources.ps1 [-JuceDir <path>]

param(
    [string]$JuceDir = (Join-Path $PSScriptRoot "..\external\JUCE")
)

$ErrorActionPreference = "Stop"

$modules = @(
    "juce_core", "juce_events", "juce_data_structures", "juce_graphics",
    "juce_gui_basics", "juce_gui_extra", "juce_audio_basics",
    "juce_audio_processors_headless", "juce_audio_processors"
)

$modulesDir = Join-Path $JuceDir "modules"
if (-not (Test-Path -LiteralPath (Join-Path $modulesDir "juce_core\juce_core.h"))) {
    Write-Host "error: JUCE not found: $JuceDir"
    exit 1
}

$projPath = (Resolve-Path (Join-Path $PSScriptRoot "..\juce_static\juce_static.vcxproj")).Path
$xml = New-Object System.Xml.XmlDocument
$xml.PreserveWhitespace = $false
$xml.Load($projPath)

$ns = "http://schemas.microsoft.com/developer/msbuild/2003"
$nsm = New-Object System.Xml.XmlNamespaceManager($xml.NameTable)
$nsm.AddNamespace("m", $ns)

$group = $xml.SelectSingleNode("//m:ItemGroup[@Label='JuceSources']", $nsm)
if ($group -eq $null) {
    Write-Host "error: ItemGroup Label='JuceSources' not found in $projPath"
    exit 1
}
$group.RemoveAll()
$group.SetAttribute("Label", "JuceSources")

$count = 0
foreach ($m in $modules) {
    $dir = Join-Path $modulesDir $m
    if (-not (Test-Path -LiteralPath $dir)) {
        Write-Host "warning: module not found: $m"
        continue
    }
    # Same rule as JUCE's CMake: source files directly in the module folder, named after the module.
    # .mm (Apple only) is excluded.
    $files = Get-ChildItem -LiteralPath $dir -File |
             Where-Object { $_.Name.StartsWith($m) -and ($_.Extension -eq ".cpp" -or $_.Extension -eq ".c") } |
             Sort-Object Name
    foreach ($f in $files) {
        $e = $xml.CreateElement("ClCompile", $ns)
        $e.SetAttribute("Include", "`$(JUCE_DIR)\modules\$m\$($f.Name)")
        [void]$group.AppendChild($e)
        $count++
        Write-Host -NoNewline "."
    }
}
Write-Host ""

$settings = New-Object System.Xml.XmlWriterSettings
$settings.Indent = $true
$settings.IndentChars = "  "
$settings.Encoding = New-Object System.Text.UTF8Encoding($false)
$writer = [System.Xml.XmlWriter]::Create($projPath, $settings)
$xml.Save($writer)
$writer.Close()

Write-Host "updated: $projPath ($count files)"
exit 0
