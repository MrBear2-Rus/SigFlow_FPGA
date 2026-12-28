@echo off
setlocal
call "%~dp0..\..\agent\bin\sigflow-edu-agent.cmd" --u2-teaching %*
exit /b %errorlevel%
