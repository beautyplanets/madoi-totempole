$ErrorActionPreference='Continue'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" && set" | % { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }
$path0=$env:PATH
& tools\make-obs-lib.ps1 -ObsDll "$PWD\external\obs-bin\bin\64bit\obs.dll" -OutDir "$PWD\build\obs-lib" -ToolDir "$env:VCToolsInstallDir\bin\Hostx64\x64"
$env:PATH = "$PWD\external\obs-bin\bin\64bit;$env:PATH"
@'
#include "../src/obs/UpdateCheck.h"
#include <obs-module.h>
#include <windows.h>
#include <cstdio>
int main(){ long a=bnum_allocs(); updatecheck::start("leakcfg"); Sleep(3000); auto d=updatecheck::startDownload(); while(!d->finished)Sleep(20); printf("ok=%d new=%s\n",(int)d->ok,updatecheck::newerVersion().c_str()); updatecheck::setEnabled(true); updatecheck::stop(); printf("allocs before=%ld after=%ld\n",a,bnum_allocs()); }
'@ | Set-Content citest\leak.cpp
cl /nologo /std:c++17 /EHsc /MD /D_CRT_SECURE_NO_WARNINGS /DMADOI_APP_VERSION=0.0.9 /Iexternal\obs-studio\libobs /Ishim citest\leak.cpp src\obs\UpdateCheck.cpp /Fe:leak.exe /link build\obs-lib\obs.lib | Out-Host
.\leak.exe; $env:PATH=$path0
$cfg="$env:APPDATA\obs-studio"; mkdir $cfg -Force|Out-Null
foreach($f in 'global.ini','user.ini'){ "[General]`nFirstRun=true`nLastVersion=553648129`nLanguage=ja-JP`nInfoIncrement=99`nEnableAutoUpdates=false`n" | Set-Content "$cfg\$f" -Encoding ascii }
$bin="$PWD\external\obs-bin\bin\64bit"; $o=Start-Process "$bin\obs64.exe" -WorkingDirectory $bin -PassThru
Start-Sleep 20; $o.Refresh(); $o.CloseMainWindow(); $o.WaitForExit(20000)
Get-ChildItem "$cfg\logs" | % { Get-Content $_.FullName | Select-String 'leak|Madoi' | % { "no plugin: $_" } }
exit 0
