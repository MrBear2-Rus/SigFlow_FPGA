@echo off
setlocal
call "%~dp0..\..\agent\bin\select-python.cmd"
if errorlevel 1 exit /b 2
set "PYTHONPATH=%~dp0.."
set "PYTHONUTF8=1"
"%PY%" -P -m sigflow_teaching_core.model_config %*
exit /b %errorlevel%
