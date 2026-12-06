@echo off
REM ---------------------------------------------------------------------------
REM Package_Release.bat - build PCMan (Release|Win32) and pack the release zip
REM
REM Usage:  Package_Release.bat            build, then package
REM         Package_Release.bat nobuild    package the existing PCMan.exe
REM
REM Zip contents = files under Lite\Release\PCMan as committed in git (HEAD)
REM                + the built Lite\Release\PCMan\PCMan.exe
REM Local settings in that folder (site .ini, History, edited Config.ini)
REM are never packed, because the files are taken from git, not from disk.
REM
REM Output: dist\PCMan.<yyyymmdd>.zip, named from the exe file version
REM         (2026.12.6.0 -> PCMan.20261206.zip)
REM
REM Keep this file ASCII only: the build calls chcp, which breaks cmd's
REM reading of non-ASCII batch files.
REM ---------------------------------------------------------------------------
setlocal EnableExtensions
cd /d "%~dp0"

set "PKG_SRC=Lite/Release/PCMan"
set "EXE=Lite\Release\PCMan\PCMan.exe"
set "DIST=dist"
set "STAGE=%DIST%\stage"

where git >nul 2>&1 || (echo [ERROR] git not found in PATH. & goto :fail)

for /f "delims=" %%b in ('git rev-parse --abbrev-ref HEAD') do set "BRANCH=%%b"
for /f "delims=" %%c in ('git rev-parse --short HEAD') do set "COMMIT=%%c"
echo Branch: %BRANCH%   Commit: %COMMIT%

REM Warn about uncommitted changes to tracked files (untracked files ignored)
set "DIRTY="
for /f "delims=" %%s in ('git status --porcelain --untracked-files^=no') do set "DIRTY=1"
if defined DIRTY (
    echo [WARN] Tracked files have uncommitted changes. PCMan.exe is built from
    echo        the working tree, but the other files come from commit %COMMIT%.
)

REM ---- 1. Build -------------------------------------------------------------
if /i "%~1"=="nobuild" goto :package

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo [ERROR] vswhere.exe not found. Is Visual Studio installed? & goto :fail)
set "MSBUILD="
for /f "delims=" %%m in ('"%VSWHERE%" -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe') do set "MSBUILD=%%m"
if not defined MSBUILD (echo [ERROR] MSBuild not found. & goto :fail)

echo.
echo Building Release^|Win32 ...
"%MSBUILD%" Lite\Lite.vcxproj /p:Configuration=Release /p:Platform=Win32 /m /v:minimal /nologo
if errorlevel 1 (echo [ERROR] Build failed. & goto :fail)

REM ---- 2. Package -----------------------------------------------------------
:package
if not exist "%EXE%" (echo [ERROR] %EXE% not found. Build first. & goto :fail)

set "VER="
for /f "delims=" %%v in ('powershell -NoProfile -Command "$v=(Get-Item '%EXE%').VersionInfo; '{0}{1:D2}{2:D2}' -f $v.FileMajorPart,$v.FileMinorPart,$v.FileBuildPart"') do set "VER=%%v"
if not defined VER (echo [ERROR] Cannot read the version of %EXE%. & goto :fail)
set "ZIP=%DIST%\PCMan.%VER%.zip"

if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%" || goto :fail

REM Committed files only, so local settings never leak into the package
git archive --format=zip -o "%DIST%\committed.zip" HEAD "%PKG_SRC%" || (echo [ERROR] git archive failed. & goto :fail)
powershell -NoProfile -Command "Add-Type -AssemblyName System.IO.Compression.FileSystem; [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path '%DIST%\committed.zip').Path, (Resolve-Path '%STAGE%').Path)" || (echo [ERROR] Extracting committed files failed. & goto :fail)
del /q "%DIST%\committed.zip"

copy /y "%EXE%" "%STAGE%\Lite\Release\PCMan\" >nul || goto :fail

if exist "%ZIP%" del /q "%ZIP%"
REM Add entries one by one so paths use '/' (CreateFromDirectory writes '\' on Windows PowerShell)
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem; $src=(Resolve-Path '%STAGE%\Lite\Release\PCMan').Path; $zip=[IO.Compression.ZipFile]::Open((Join-Path (Resolve-Path '%DIST%').Path 'PCMan.%VER%.zip'), 'Create'); try { Get-ChildItem -LiteralPath $src -Recurse -File | ForEach-Object { $rel=$_.FullName.Substring($src.Length+1).Replace('\','/'); [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $_.FullName, $rel, 'Optimal') } } finally { $zip.Dispose() }" || (echo [ERROR] Creating zip failed. & goto :fail)

rmdir /s /q "%STAGE%"

echo.
echo Done: %ZIP%
powershell -NoProfile -Command "Add-Type -AssemblyName System.IO.Compression.FileSystem; $z=[IO.Compression.ZipFile]::OpenRead((Resolve-Path '%ZIP%').Path); $f=@($z.Entries | Where-Object { $_.Name }); '{0} files, {1:N0} bytes' -f $f.Count, (Get-Item '%ZIP%').Length; $z.Dispose()"
endlocal
exit /b 0

:fail
echo.
echo Packaging failed.
endlocal
exit /b 1
