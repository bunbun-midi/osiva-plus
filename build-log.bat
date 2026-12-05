@echo off
rem Runs build.bat and saves all output to build.log (double-click friendly)
cd /d "%~dp0"
call build.bat %* > build.log 2>&1
if errorlevel 1 (echo BUILD FAILED - see build.log) else (echo Build succeeded - see build.log)
pause
