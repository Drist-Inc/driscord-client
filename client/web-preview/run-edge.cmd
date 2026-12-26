@echo off
setlocal
set "edge_python=%~dp0..\..\.builds\local-verification\python-runtime\cpython-3.12.13-windows-x86_64-none\python.exe"
if not exist "%edge_python%" set "edge_python=python"
"%edge_python%" -B "%~dp0serve_edge.py" --start-api %*
set "edge_exit=%ERRORLEVEL%"
if not "%edge_exit%"=="0" pause
exit /b %edge_exit%
