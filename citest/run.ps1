$ErrorActionPreference='Continue'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" && set" | % { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }
$env:PATH = "$PWD\external\obs-bin\bin\64bit;$env:PATH"
$src = Get-Content src\obs\UpdateCheck.cpp -Raw -Encoding utf8
($src -replace 'api\.github\.com','10.255.255.1') | Set-Content src\obs\UC_black.cpp -Encoding utf8BOM
($src -replace 'api\.github\.com','no-such-host.invalid') | Set-Content src\obs\UC_nodns.cpp -Encoding utf8BOM
$inc = '/Iexternal\obs-studio\libobs','/Ishim'
function B($n,$f,$ver){ cl /nologo /std:c++17 /EHsc /MD /W3 /LD @inc "/DMADOITOTEMPOLE_VERSION=$ver" citest\dll.cpp $f "/Fe:$n.dll" /link build\obs-lib\obs.lib | Out-Host; if ($LASTEXITCODE) { throw "compile $n" } }
B old src\obs\UpdateCheck.cpp 0.0.9; B same src\obs\UpdateCheck.cpp 0.1.2; B newer src\obs\UpdateCheck.cpp 0.1.10; B black src\obs\UC_black.cpp 0.0.9; B nodns src\obs\UC_nodns.cpp 0.0.9
cl /nologo /EHsc /MD citest\exe.cpp /Fe:t.exe | Out-Host
function R($dll,$mode,$dir,$ms=6000){ "== $dll $mode $dir"; $w=Measure-Command { & .\t.exe "$dll.dll" $mode $dir $ms | Out-Host }; "exit $LASTEXITCODE, total $([int]$w.TotalMilliseconds) ms"; if (Test-Path "$dir\update-check.json") { Get-Content "$dir\update-check.json" -Raw } else { 'no file' } }
R old wait d1; R same wait d2; R newer wait d3
'-- cached, no network needed'; R black wait d1 1
R black quick d4; R black exit d5; R black wait d6 25000; R nodns wait d7
R old off d8; R old wait d8 4000
'{broken' | Set-Content d2\update-check.json; R old wait d2
$b=[Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$PWD\dist\MadoiTotemPole\MadoiTotemPole.dll"))
"product dll has 9.8.7: $($b.Contains("9.8.7"))  has 0.1.2: $($b.Contains("0.1.2`0"))"
Remove-Item build\bin\x64\Release\MadoiTotemPole.dll
msbuild plugin\MadoiTotemPole.vcxproj /m /nologo /v:minimal /p:Configuration=Release /p:Platform=x64 /p:DEPLOY_TO_OBS=false "/p:OBS_DIR=$PWD\external\obs-bin" | Select-Object -Last 5
$b=[Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$PWD\build\bin\x64\Release\MadoiTotemPole.dll"))
"IDE-style build has 0.1.2: $($b.Contains("0.1.2`0"))  has 9.8.7: $($b.Contains("9.8.7"))"
exit 0
