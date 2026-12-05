@echo off
rem ==========================================================================
rem  build.bat - builds Release\osiva.exe from the command line
rem
rem  Works with:
rem    - Visual C++ 6.0 (run from a VC6 command prompt, or have VCVARS32.BAT
rem      in its default location)
rem    - Visual Studio 2017 or later / Build Tools (found automatically with
rem      vswhere; the C++ "Desktop development with C++" workload is needed)
rem
rem  Usage:  build.bat          build Release\osiva.exe
rem          build.bat clean    delete the build output
rem ==========================================================================

setlocal EnableDelayedExpansion
cd /d "%~dp0"

set OUT=Release
set EXE=%OUT%\osiva.exe

if /i "%~1"=="clean" (
  if exist "%OUT%" rmdir /s /q "%OUT%"
  echo Cleaned.
  exit /b 0
)

rem --------------------------------------------------------------------------
rem  Find a compiler

where cl >nul 2>nul
if errorlevel 1 call :find_compiler
where cl >nul 2>nul
if errorlevel 1 (
  echo.
  echo ERROR: No Visual C++ compiler found.
  echo Install Visual Studio or the "Build Tools for Visual Studio" with the
  echo "Desktop development with C++" workload, or run this from a VC6
  echo command prompt.
  exit /b 1
)

rem The bundled jpeg6b_r.lib is 32-bit, so the build must be x86
set VCMODERN=0
if defined VSINSTALLDIR set VCMODERN=1
if "%VCMODERN%"=="1" if /i not "%VSCMD_ARG_TGT_ARCH%"=="x86" (
  if defined VSCMD_ARG_TGT_ARCH (
    echo ERROR: The compiler on PATH targets %VSCMD_ARG_TGT_ARCH%; osiva must be
    echo built for x86 because jpeg6b_r.lib is 32-bit. Open an "x86 Native Tools"
    echo prompt, or run build.bat from a plain prompt so it can set this up.
    exit /b 1
  )
)

rem --------------------------------------------------------------------------
rem  Flags

set DEFS=/D WIN32 /D NDEBUG /D _WINDOWS /D _MBCS
set LIBS=jpeg6b_r.lib kernel32.lib user32.lib gdi32.lib comdlg32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib

if "%VCMODERN%"=="1" (
  rem /Zc:forScope- keeps VC6 "for" loop variable scope, which this code uses.
  rem jpeg6b_r.lib was built with VC6's C runtime, so link the old stdio
  rem definitions and skip VC6's libc.lib, which modern MSVC doesn't have.
  set CFLAGS=/nologo /W1 /EHsc /MT /Zc:forScope- /D _CRT_SECURE_NO_WARNINGS /D _CRT_NONSTDC_NO_WARNINGS %DEFS%
  set LIBS=!LIBS! legacy_stdio_definitions.lib
  set LFLAGS=/nologo /subsystem:windows /machine:X86 /NODEFAULTLIB:libc.lib /NODEFAULTLIB:libcd.lib
) else (
  set CFLAGS=/nologo /W3 /GX %DEFS%
  set LFLAGS=/nologo /subsystem:windows /machine:I386
)

rem readgif.cpp must not be optimized (see the note at the top of that file)
set OPT=/O2
set NOOPT=/Od

if not exist "%OUT%" mkdir "%OUT%"

rem Modern SDKs without MFC have no afxres.h; give rc a stand-in
set RCINC=
if not exist "%OUT%\shim" mkdir "%OUT%\shim"
> "%OUT%\shim\afxres.h" (
  echo #include ^<winres.h^>
  echo #ifndef IDC_STATIC
  echo #define IDC_STATIC ^(-1^)
  echo #endif
)
set RCINC=/i "%OUT%\shim"

rem --------------------------------------------------------------------------
rem  Compile

echo Compiling resources...
rc /nologo %RCINC% /d NDEBUG /l 0x409 /fo "%OUT%\snapshot.res" snapshot.rc 2>nul || rc %RCINC% /d NDEBUG /l 0x409 /fo "%OUT%\snapshot.res" snapshot.rc
if errorlevel 1 goto failed

set SRCS=contour.cpp cpscreen.cpp ddproxy.cpp dialogs.cpp dragsrc.cpp gifanim.cpp hotspot.cpp iconbar.cpp ooptions.cpp readjpeg.c readwic.cpp reduce.cpp resizer.cpp rotate.cpp snapshot.cpp tooltip.cpp wndmgr.cpp wregion.cpp

echo Compiling sources...
set OBJS=
for %%f in (%SRCS%) do (
  cl %CFLAGS% %OPT% /c "%%f" /Fo"%OUT%\%%~nf.obj"
  if errorlevel 1 goto failed
  set OBJS=!OBJS! "%OUT%\%%~nf.obj"
)
cl %CFLAGS% %NOOPT% /c readgif.cpp /Fo"%OUT%\readgif.obj"
if errorlevel 1 goto failed
set OBJS=%OBJS% "%OUT%\readgif.obj"

rem --------------------------------------------------------------------------
rem  Link

echo Linking...
link %LFLAGS% /out:"%EXE%" %OBJS% "%OUT%\snapshot.res" %LIBS%
if errorlevel 1 goto failed

echo.
echo Built %EXE%
exit /b 0

:failed
echo.
echo BUILD FAILED
exit /b 1

rem --------------------------------------------------------------------------
:find_compiler
rem Modern Visual Studio via vswhere
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" (
      echo Using Visual Studio at %%i
      call "%%i\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
      exit /b 0
    )
  )
)
rem Visual C++ 6.0
for %%d in ("%ProgramFiles(x86)%\Microsoft Visual Studio\VC98\Bin" "%ProgramFiles%\Microsoft Visual Studio\VC98\Bin") do (
  if exist "%%~d\VCVARS32.BAT" (
    echo Using Visual C++ 6.0 at %%~d
    call "%%~d\VCVARS32.BAT" >nul
    exit /b 0
  )
)
exit /b 0
