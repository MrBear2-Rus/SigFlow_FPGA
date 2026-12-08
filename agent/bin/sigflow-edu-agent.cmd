@echo off
rem SigFlow Edu Agent launcher (Windows).
rem
rem The host sets SIGFLOW_EDU_AGENT_EXECUTABLE to this file and starts it with a
rem single argument, --bootstrap-stdin.  The bootstrap line arrives on stdin.
rem
rem SIGFLOW_EDU_AGENT_PYTHON selects the interpreter; default is "python".
rem The package is imported from the adjacent src/ tree via PYTHONPATH, so no
rem installation step is required for development or for a portable install.

setlocal
set "here=%~dp0"
if defined SIGFLOW_EDU_AGENT_PYTHON (
  set "PY=%SIGFLOW_EDU_AGENT_PYTHON%"
) else (
  set "PY=python"
)
set "PYTHONPATH=%here%..\src;%PYTHONPATH%"
if exist "%here%..\..\sigflowAgent\sigflow_teaching_core\__init__.py" set "PYTHONPATH=%here%..\..\sigflowAgent;%PYTHONPATH%"
if exist "%here%..\..\sigflowAgent\ua10_module\src\ua10\__init__.py" set "PYTHONPATH=%here%..\..\sigflowAgent\ua10_module\src;%here%..\..\sigflowAgent\ua10_module\vendor;%PYTHONPATH%"
if not defined SIGFLOW_EDU_LOCAL_MODEL_DISABLE if not defined SIGFLOW_EDU_LOCAL_MODEL_CONFIG if exist "%here%..\.local\deepseek.json" set "SIGFLOW_EDU_LOCAL_MODEL_CONFIG=%here%..\.local\deepseek.json"
rem Optional local diagnostics: set SIGFLOW_EDU_AGENT_STDERR_LOG to a file path
rem to keep the sidecar's stderr (tracebacks and model/gateway warnings). The
rem host only reads stdout for the ready line, so this does not affect the handshake.
if defined SIGFLOW_EDU_AGENT_STDERR_LOG (
  "%PY%" -m sigflow_edu_agent %* 2>>"%SIGFLOW_EDU_AGENT_STDERR_LOG%"
) else (
  "%PY%" -m sigflow_edu_agent %*
)
set "code=%ERRORLEVEL%"
endlocal & exit /b %code%
