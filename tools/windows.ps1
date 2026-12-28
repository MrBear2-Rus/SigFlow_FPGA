param([ValidateSet('configure','build','test','check','run')][string]$Action = 'build')
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent $PSScriptRoot
$Build = Join-Path $Repo 'build-windows-debug'
$Python = Join-Path $Repo 'agent/.venv/Scripts/python.exe'
$CMake = Join-Path $env:ProgramFiles 'CMake/bin/cmake.exe'
foreach ($required in @($Python, $CMake, (Join-Path $Repo '3rd/build-tools/mingw32-make.exe'), (Join-Path $Repo '3rd/wx-clean/manifest.json'))) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing build prerequisite: $required. See docs/BUILD.md (migration and Conda isolation)." }
}
$BuildVariables = @('CMAKE_PREFIX_PATH','CMAKE_INCLUDE_PATH','CMAKE_LIBRARY_PATH','CPATH','CPLUS_INCLUDE_PATH','C_INCLUDE_PATH','LIBRARY_PATH','LIB','INCLUDE','PKG_CONFIG_PATH','PKG_CONFIG_LIBDIR','CONDA_PYTHON_EXE')
# Resolve compatibility junctions before generating any new CMake paths.
$PreviousPythonHome = $env:PYTHONHOME
$PreviousPythonPath = $env:PYTHONPATH
try {
    $env:PYTHONHOME = $null; $env:PYTHONPATH = $null
    $Repo = (& $Python -I -S -c "from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve())" $Repo).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve canonical checkout with standalone Python' }
} finally { $env:PYTHONHOME = $PreviousPythonHome; $env:PYTHONPATH = $PreviousPythonPath }
if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve canonical checkout path' }
$Build = Join-Path $Repo 'build-windows-debug'
$Python = Join-Path $Repo 'agent/.venv/Scripts/python.exe'
$Names = @('PATH','TEMP','TMP','TMPDIR','PYTHONHOME','PYTHONPATH','CONDA_PREFIX','CONDA_DEFAULT_ENV','CONDA_SHLVL','SIGFLOW_EDU_AGENT_PYTHON')
$Names += $BuildVariables
$Saved = @{}
foreach ($name in $Names) { $Saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
$OriginalDirectory = Get-Location
function Invoke-Checked([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Command failed ($LASTEXITCODE): $Executable $($Arguments -join ' ')" }
}
try {
    New-Item -ItemType Directory -Path $Build -Force | Out-Null
    $env:PATH = (@($Build, (Split-Path $Python), (Join-Path $Repo '3rd/mingw-msvcrt/mingw64/bin'), (Join-Path $Repo '3rd/build-tools'), (Split-Path $CMake), (Join-Path $env:SystemRoot 'System32'), $env:SystemRoot) -join ';')
    $env:TEMP = $Build; $env:TMP = $Build; $env:TMPDIR = $Build
    $env:PYTHONHOME = $null; $env:PYTHONPATH = $null
    $env:CONDA_PREFIX = $null; $env:CONDA_DEFAULT_ENV = $null; $env:CONDA_SHLVL = $null
    foreach ($name in $BuildVariables) { [Environment]::SetEnvironmentVariable($name, $null, 'Process') }
    $env:SIGFLOW_EDU_AGENT_PYTHON = $Python
    Set-Location -LiteralPath $Repo
    Invoke-Checked $Python @('-I','-S','-c', "import os,sys; sys.exit(2 if os.path.isdir(os.path.join(sys.base_prefix,'conda-meta')) else 0)")
    if ($Action -ne 'run') { Invoke-Checked $CMake @('--preset','windows-msvcrt-debug') }
    if ($Action -in @('build','check','test')) { Invoke-Checked $CMake @('--build','--preset','windows-msvcrt-debug') }
    if ($Action -eq 'test') {
        Invoke-Checked $CMake @('--build',$Build,'--parallel','4','--target','job_tests','sig_tree_sync_smoke','k1_production_tests','edu_agent_sidecar_smoke','edu_gateway_smoke','edu_contract_smoke','edu_native_reading_smoke','edu_model_settings_smoke','edu_dashboard_controller_smoke')
        $CTest = Join-Path (Split-Path $CMake) 'ctest.exe'
        Invoke-Checked $CTest @('--test-dir',$Build,'--output-on-failure','--no-tests=error','-R','^(job_tests|sig_tree_sync_smoke|k1_port_index_roundtrip|k1_electrical_acceptance|edu_agent_sidecar_smoke|edu_gateway_smoke|edu_contract_smoke|edu_native_reading_smoke|edu_model_settings_smoke|edu_dashboard_controller_smoke)$')
        Invoke-Checked $Python @('-m','unittest','discover','-s','tests/cmake','-p','test_*.py','-v')
    }
    if ($Action -eq 'run') {
        Invoke-Checked $Python @((Join-Path $Repo 'tools/check_pe_import_names.py'),'--binary',(Join-Path $Build 'sigflow.exe'),'--binary',(Join-Path $Build 'plugins/DeepSeek_Assistant.dll'),'--runtime-dir',$Build)
        Start-Process -FilePath (Join-Path $Build 'sigflow.exe') -WorkingDirectory $Build
    }
} finally {
    Set-Location $OriginalDirectory
    foreach ($name in $Names) { [Environment]::SetEnvironmentVariable($name, $Saved[$name], 'Process') }
}
