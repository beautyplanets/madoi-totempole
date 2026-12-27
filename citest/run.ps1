$ErrorActionPreference='Continue'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" && set" | % { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }
$path0=$env:PATH; $env:PATH = "$PWD\external\obs-bin\bin\64bit;$env:PATH"
$inst="$env:RUNNER_TEMP\p q\plugins\MadoiTotemPole"; mkdir $inst -Force | Out-Null
$src = Get-Content src\obs\UpdateCheck.cpp -Raw -Encoding utf8
($src -replace 'L"github\.com"','L"10.255.255.1"') | Set-Content src\obs\UC_black.cpp -Encoding utf8BOM
$inc = '/Iexternal\obs-studio\libobs','/Ishim'
function B($n,$f,$ver){ cl /nologo /std:c++17 /EHsc /MD /W3 /D_CRT_SECURE_NO_WARNINGS /LD @inc "/DMADOI_APP_VERSION=$ver" citest\dll.cpp $f "/Fe:$inst\$n.dll" /link build\obs-lib\obs.lib | Out-Host }
B old src\obs\UpdateCheck.cpp 0.0.9; B cur src\obs\UpdateCheck.cpp 0.1.2; B black src\obs\UC_black.cpp 0.0.9
cl /nologo /EHsc /MD citest\exe.cpp /Fe:t.exe | Out-Host; mkdir "$env:RUNNER_TEMP\m k" | Out-Null; cl /nologo /EHsc /MD /D_CRT_SECURE_NO_WARNINGS citest\marker.cpp "/Fe:$env:RUNNER_TEMP\m k\obs64.exe" | Out-Host
function T($dll,$mode){ "== $dll $mode"; & .\t.exe "$inst\$dll.dll" $mode "$env:RUNNER_TEMP\cfg-$dll-$mode" | Out-Host }
T cur nolaunch; T black nolaunch; T old cancel; T old tamper; "installed after tamper: $(Test-Path "$inst\MadoiTotemPole.dll")"
T old launch; for($i=0;$i -lt 40 -and !(Test-Path "$inst\uninstall\unins000.exe");$i++){Start-Sleep 1}; Start-Sleep 3
"installed v0.1.2 in our folder: $(Test-Path "$inst\MadoiTotemPole.dll")"; Get-Process *setup* | Out-Host
"== new installer waits for OBS"
$setup=(Get-Item build\installer\*.exe).FullName; $h0=(Get-FileHash "$inst\MadoiTotemPole.dll").Hash; $new=(Get-FileHash dist\MadoiTotemPole\MadoiTotemPole.dll).Hash
$sl=Start-Process powershell '-Command Start-Sleep 12' -PassThru -WindowStyle Hidden
$p=Start-Process $setup "/SILENT /NORESTART /NOCLOSEAPPLICATIONS /DIR=`"$inst`" /WAITPID=$($sl.Id) /OPENOBS=`"$env:RUNNER_TEMP\m k\obs64.exe`"" -PassThru
Start-Sleep 7; "while running: unchanged=$((Get-FileHash "$inst\MadoiTotemPole.dll").Hash -eq $h0) setup alive=$(!$p.HasExited)"
$p.WaitForExit(40000) | Out-Null; Start-Sleep 2; "after: new=$((Get-FileHash "$inst\MadoiTotemPole.dll").Hash -eq $new) exit=$($p.ExitCode)"; Get-Content "$env:RUNNER_TEMP\m k\obs64.exe.txt"
Start-Process "$inst\uninstall\unins000.exe" '/VERYSILENT /SUPPRESSMSGBOXES' -Wait; Start-Sleep 3; $env:PATH=$path0
"== real OBS"
Add-Type -AssemblyName System.Windows.Forms,System.Drawing
function Shot($n){ $b=[Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; [Drawing.Graphics]::FromImage($i).CopyFromScreen(0,0,0,0,$i.Size); mkdir shots -Force|Out-Null; $i.Save("$PWD\shots\$n.png") }
msbuild plugin\MadoiTotemPole.vcxproj /m /nologo /v:minimal /p:Configuration=Release /p:Platform=x64 /p:DEPLOY_TO_OBS=false /p:MadoiAppVersion=0.0.9 "/p:OBS_DIR=$PWD\external\obs-bin" "/p:SolutionDir=$PWD\" | Select-Object -Last 4
$pd="$env:ProgramData\obs-studio\plugins\MadoiTotemPole"; mkdir $pd -Force|Out-Null; Copy-Item dist\MadoiTotemPole\* $pd -Recurse -Force
$old=(Get-FileHash "$pd\MadoiTotemPole.dll").Hash; "0.0.9 differs from 9.8.7: $($old -ne $new)"
$cfg="$env:APPDATA\obs-studio"; mkdir $cfg -Force|Out-Null
foreach($f in 'global.ini','user.ini'){ "[General]`nFirstRun=true`nLastVersion=553648129`nLanguage=ja-JP`nInfoIncrement=99`nEnableAutoUpdates=false`nMaxLogs=10`n" | Set-Content "$cfg\$f" -Encoding ascii }
$env:MADOI_TEST_INSTALLER=$setup
$bin="$PWD\external\obs-bin\bin\64bit"; $o=Start-Process "$bin\obs64.exe" -WorkingDirectory $bin -PassThru
Start-Sleep 14; Shot 1; for($i=0;$i -lt 45 -and !$o.HasExited;$i++){Start-Sleep 1}; Shot 2; "first OBS exited: $($o.HasExited) code=$($o.ExitCode)"
Start-Sleep 14; Shot 3; "plugin replaced: $((Get-FileHash "$pd\MadoiTotemPole.dll").Hash -eq $new)"
Get-Process obs64,*setup* -ErrorAction SilentlyContinue | % { "$($_.Name) pid=$($_.Id) new=$($_.Id -ne $o.Id) title=$($_.MainWindowTitle)" }
Get-ChildItem "$cfg\logs" | % { "--- $($_.Name)"; Get-Content $_.FullName | Select-String 'Madoi|leak|TEST|rror' | Select-Object -First 30 | % { "$_" } }
Get-ChildItem "$cfg\plugin_config\MadoiTotemPole" -ErrorAction SilentlyContinue | % Name
exit 0
