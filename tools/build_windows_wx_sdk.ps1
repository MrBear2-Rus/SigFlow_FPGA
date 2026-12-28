param([string]$Destination = '')
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent $PSScriptRoot
$Python = Join-Path $Repo 'agent/.venv/Scripts/python.exe'
$PreviousPythonHome = $env:PYTHONHOME
$PreviousPythonPath = $env:PYTHONPATH
try {
    $env:PYTHONHOME = $null; $env:PYTHONPATH = $null
    $Repo = (& $Python -I -S -c "from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve())" $Repo).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve canonical checkout with standalone Python' }
} finally { $env:PYTHONHOME = $PreviousPythonHome; $env:PYTHONPATH = $PreviousPythonPath }
$Python = Join-Path $Repo 'agent/.venv/Scripts/python.exe'
$CMake = Join-Path $env:ProgramFiles 'CMake/bin/cmake.exe'
$Source = Join-Path $Repo '3rd/wx-source-3.3.1'
$Build = Join-Path $Repo 'build-wx-sdk'
if (-not $Destination) { $Destination = Join-Path $Repo '3rd/wx-clean-rebuilt' }
$Destination = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $Destination) { throw "Destination already exists; choose a new SDK prefix: $Destination" }
if (-not (Test-Path -LiteralPath (Join-Path $Source 'CMakeLists.txt'))) { throw 'Provide wxWidgets 3.3.1 source under 3rd/wx-source-3.3.1 first.' }
$Saved = @{}
$Names = @('PATH','PYTHONHOME','PYTHONPATH','CONDA_PREFIX','CONDA_DEFAULT_ENV','CONDA_SHLVL','CMAKE_PREFIX_PATH','CMAKE_INCLUDE_PATH','CMAKE_LIBRARY_PATH','CPATH','CPLUS_INCLUDE_PATH','C_INCLUDE_PATH','LIBRARY_PATH','LIB','INCLUDE','PKG_CONFIG_PATH','PKG_CONFIG_LIBDIR','CONDA_PYTHON_EXE','TEMP','TMP','TMPDIR')
foreach ($name in $Names) { $Saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
function Run([string]$File, [string[]]$Arguments) { & $File @Arguments; if ($LASTEXITCODE) { throw "SDK command failed: $File ($LASTEXITCODE)" } }
try {
    foreach ($name in $Names) { [Environment]::SetEnvironmentVariable($name, $null, 'Process') }
    New-Item -ItemType Directory -Force -Path $Build | Out-Null
    $env:TEMP=$Build; $env:TMP=$Build; $env:TMPDIR=$Build
    $env:PATH = (@((Join-Path $Repo '3rd/mingw-msvcrt/mingw64/bin'),(Join-Path $Repo '3rd/build-tools'),(Split-Path $CMake),(Join-Path $env:SystemRoot 'System32'),$env:SystemRoot) -join ';')
    $Arguments = @('-S',$Source,'-B',$Build,'-G','MinGW Makefiles','-DCMAKE_BUILD_TYPE=Debug',"-DCMAKE_C_COMPILER=$Repo/3rd/mingw-msvcrt/mingw64/bin/gcc.exe","-DCMAKE_CXX_COMPILER=$Repo/3rd/mingw-msvcrt/mingw64/bin/g++.exe","-DCMAKE_RC_COMPILER=$Repo/3rd/mingw-msvcrt/mingw64/bin/windres.exe","-DCMAKE_MAKE_PROGRAM=$Repo/3rd/build-tools/mingw32-make.exe",'-DwxBUILD_SHARED=ON','-DwxBUILD_MONOLITHIC=OFF','-DwxBUILD_SAMPLES=OFF','-DwxBUILD_TESTS=OFF')
    foreach ($lib in @('REGEX','ZLIB','EXPAT','LIBJPEG','LIBPNG','LIBTIFF','LIBWEBP')) { $Arguments += "-DwxUSE_$lib=builtin" }
    Run $CMake $Arguments
    Run $CMake @('--build',$Build,'--parallel','4','--target','wxbase','wxcore','wxnet','wxxml','wxadv','wxaui','wxgl','wxhtml','wxpropgrid','wxqa','wxribbon','wxrichtext','wxstc','wxxrc')
    Run $Python @((Join-Path $Repo 'tools/stage_wx_sdk.py'),$Source,$Build,$Destination)
    $Audit = @((Join-Path $Repo 'tools/check_pe_import_names.py'),'--runtime-dir',(Join-Path $Destination 'debug/bin'),'--runtime-dir',(Join-Path $Repo '3rd/mingw-msvcrt/mingw64/bin'),'--json-out',(Join-Path $Build 'sdk-audit.json'))
    foreach ($dll in Get-ChildItem (Join-Path $Destination 'debug/bin') -Filter '*.dll') { $Audit += @('--binary',$dll.FullName) }
    Run $Python $Audit
    Write-Output "SDK assembled and audited: $Destination"
} finally { foreach ($name in $Names) { [Environment]::SetEnvironmentVariable($name,$Saved[$name],'Process') } }
