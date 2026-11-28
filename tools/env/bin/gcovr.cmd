@echo off
rem Run gcovr from the project-local Python install (user site is blocked by the
rem DSH sandbox, so packages live in tools/env/pylibs instead).
setlocal
set "PYTHONPATH=%~dp0..\pylibs;%PYTHONPATH%"
python -m gcovr %*
exit /b %ERRORLEVEL%
