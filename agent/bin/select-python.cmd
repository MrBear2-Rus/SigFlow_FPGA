@echo off
rem Select an explicit or project-local Python; never search ambient PATH.
if defined SIGFLOW_EDU_AGENT_PYTHON (
  set "PY=%SIGFLOW_EDU_AGENT_PYTHON%"
) else if exist "%~dp0python.exe" (
  set "PY=%~dp0python.exe"
) else if exist "%~dp0..\.venv\Scripts\python.exe" (
  set "PY=%~dp0..\.venv\Scripts\python.exe"
) else if exist "%~dp0..\..\runtime\python\python.exe" (
  set "PY=%~dp0..\..\runtime\python\python.exe"
) else (
  echo Agent Python is not configured. Create agent\.venv with standalone CPython or set SIGFLOW_EDU_AGENT_PYTHON. 1>&2
  exit /b 2
)
set "PYTHONHOME="
set "PYTHONPATH="
set "PYTHONNOUSERSITE=1"
"%PY%" -I -S -c "import os,sys; sys.exit(0 if sys.version_info >= (3,11) and not os.path.isdir(os.path.join(sys.base_prefix,'conda-meta')) else 2)"
if errorlevel 1 (
  echo Agent requires standalone Python 3.11 or newer; Conda interpreters are not selected implicitly. 1>&2
  exit /b 2
)
exit /b 0
