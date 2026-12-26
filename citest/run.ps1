$ErrorActionPreference='Continue'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" && set" | % { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }
$env:PATH = "$PWD\external\obs-bin\bin\64bit;$env:PATH"
$src = Get-Content src\obs\UpdateCheck.cpp -Raw -Encoding utf8
($src -replace 'api\.github\.com','10.255.255.1') | Set-Content src\obs\UC_black.cpp -Encoding utf8BOM
($src -replace 'api\.github\.com','no-such-host.invalid') | Set-Content src\obs\UC_nodns.cpp -Encoding utf8BOM
$inc = '/Iexternal\obs-studio\libobs','/Ishim'
& tools\make-obs-lib.ps1 -ObsDll "$PWD\external\obs-bin\bin\64bit\obs.dll" -OutDir "$PWD\build\obs-lib" -ToolDir "$env:VCToolsInstallDir\bin\Hostx64\x64"
function B($n,$f,$ver){ cl /nologo /std:c++17 /EHsc /MD /W3 /LD @inc "/DMADOITOTEMPOLE_VERSION=$ver" citest\dll.cpp $f "/Fe:$n.dll" /link build\obs-lib\obs.lib | Out-Host; if ($LASTEXITCODE) { throw "compile $n" } }
B old src\obs\UpdateCheck.cpp 0.0.9; B same src\obs\UpdateCheck.cpp 0.1.2; B newer src\obs\UpdateCheck.cpp 0.1.10; B black src\obs\UC_black.cpp 0.0.9; B nodns src\obs\UC_nodns.cpp 0.0.9
cl /nologo /EHsc /MD citest\exe.cpp /Fe:t.exe | Out-Host
function RunT($dll,$mode,$dir,$ms=6000){ "== $dll $mode $dir"; $w=Measure-Command { & .\t.exe "$dll.dll" $mode $dir $ms | Out-Host }; "exit $LASTEXITCODE, total $([int]$w.TotalMilliseconds) ms"; if (Test-Path "$dir\update-check.json") { Get-Content "$dir\update-check.json" -Raw } else { 'no file' } }
RunT old wait d1; RunT same wait d2; RunT newer wait d3
'-- cached, no network needed'; RunT black wait d1 1
RunT black quick d4; RunT black exit d5; RunT black wait d6 25000; RunT nodns wait d7
RunT old off d8; RunT old wait d8 4000
'{broken' | Set-Content d2\update-check.json; RunT old wait d2
exit 0
