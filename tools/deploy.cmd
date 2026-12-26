@echo off
rem Copyright (c) 2026 Madoi Mihoshi
rem GNU Affero General Public License v3.0 (AGPL-3.0). See LICENSE for details.
rem deploy.cmd  <TargetPath> <RepoRoot> <DeployToObs:true/false> <DeployDir>
rem Called from the post-build event of MadoiTotemPole.vcxproj.
rem If the copy to DeployDir fails, the build fails too, so that old files are not left there unnoticed.
rem Layout (OBS 32+ plugin layout; used for both ProgramData and portable mode):
rem   <dir>\MadoiTotemPole.dll
rem   <dir>\MadoiTotemPoleScanner.exe   (plug-in scanning runs in this child process)
rem   <dir>\data\locale\*.ini
setlocal
set "TARGET=%~1"
set "ROOT=%~2"
set "DEPLOY=%~3"
set "DEPLOYDIR=%~4"
set "DIST=%ROOT%dist\MadoiTotemPole"

if not exist "%DIST%" mkdir "%DIST%"
if not exist "%DIST%\data" mkdir "%DIST%\data"

copy /Y "%TARGET%" "%DIST%\" >nul
if exist "%~dpn1.pdb" copy /Y "%~dpn1.pdb" "%DIST%\" >nul
if exist "%~dp1MadoiTotemPoleScanner.exe" (
  copy /Y "%~dp1MadoiTotemPoleScanner.exe" "%DIST%\" >nul
  if exist "%~dp1MadoiTotemPoleScanner.pdb" copy /Y "%~dp1MadoiTotemPoleScanner.pdb" "%DIST%\" >nul
) else (
  echo deploy: warning: MadoiTotemPoleScanner.exe not found. Plug-in scanning will run inside OBS.
)
xcopy /Y /E /I /Q "%ROOT%data" "%DIST%\data" >nul
echo deploy: copied to %DIST%

if /I not "%DEPLOY%"=="true" goto :done

xcopy /Y /E /I /Q "%DIST%" "%DEPLOYDIR%" >nul
if not errorlevel 1 goto :copied

rem A running OBS locks the DLL. Administrator permission does not help in that case.
tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if not errorlevel 1 (
  echo deploy : error : OBS is running, so "%DEPLOYDIR%" was not updated. Close OBS and build again.
  goto :failed
)

rem Files put there by the installer need administrator permission. Ask for it (UAC) and copy everything again.
echo deploy: asking for administrator permission to update %DEPLOYDIR%
powershell -NoProfile -ExecutionPolicy Bypass -Command "try { $p = Start-Process xcopy.exe -ArgumentList '/Y /E /I /Q', ([char]34 + $env:DIST + [char]34), ([char]34 + $env:DEPLOYDIR + [char]34) -Verb RunAs -WindowStyle Hidden -Wait -PassThru; exit $p.ExitCode } catch { exit 1 }"
if not errorlevel 1 goto :copied
echo deploy : error : could not copy to "%DEPLOYDIR%". OBS still loads the old files there. Build again and answer Yes to the administrator prompt.
goto :failed

:copied
echo deploy: copied to %DEPLOYDIR%

:done
endlocal
exit /b 0

:failed
endlocal
exit /b 1
