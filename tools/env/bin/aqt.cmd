@echo off
rem Run aqtinstall from the project-local Python install. APPDATA is redirected
rem into the repo because aqt creates %APPDATA%\aqt\tmp on import and the
rem sandbox denies writes outside the workspace.
setlocal
set "PYTHONPATH=%~dp0..\pylibs;%PYTHONPATH%"
set "APPDATA=%~dp0..\appdata"
python -m aqt %*
exit /b %ERRORLEVEL%
