# 单图编辑引擎 C++ 迁移：一条命令跑完全部验收
#
#   pwsh -File Lab_Bear2\RTL_Viewer_Bear2\tools\graph-edit-cpp\tests\run-acceptance.ps1
#
# 依次执行：配置 + 构建 → M1 codec → M6 事务 → M0–M4 差分（含重开持久化）。
# 任何一步失败即以非零码退出；差分报告路径会打印在最后。

param(
    [string]$BuildDir = "build-local",
    [string]$Gen = "",
    [switch]$SkipBuild,
    [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path "$PSScriptRoot\..\..\..\..\..").Path
Set-Location $repo

$mingw = "E:\download\x86_64-12.2.0-release-posix-seh-rt_v10-rev0\mingw64\bin"
if (Test-Path $mingw) { $env:PATH = "$mingw;$env:PATH" }
$env:PATH = "$repo\$BuildDir;$repo\external\fpga-tools\runtime\yosys\bin;$env:PATH"

$failures = @()

function Step([string]$Name, [scriptblock]$Body) {
    Write-Host ""
    Write-Host "==== $Name ====" -ForegroundColor Cyan
    $stepExit = 0
    try {
        & $Body
        if ($null -ne $LASTEXITCODE) { $stepExit = $LASTEXITCODE }
    } catch {
        # Windows PowerShell 5.1 can turn a native command's stderr into a
        # terminating error under $ErrorActionPreference = "Stop".  Treat it
        # as a failed step, record it, and still print the final summary.
        $stepExit = 1
        Write-Host "FAILED: $Name ($($_.Exception.Message))" -ForegroundColor Red
    }
    if ($stepExit -ne 0) {
        $script:failures += $Name
        Write-Host "FAILED: $Name (exit $stepExit)" -ForegroundColor Red
    } else {
        Write-Host "OK: $Name" -ForegroundColor Green
    }
}

if (-not $SkipBuild) {
    Step "configure ($BuildDir)" {
        if ($Gen) { cmake -S . -B $BuildDir -G $Gen 2>&1 | Out-Host }
        else { cmake -S . -B $BuildDir 2>&1 | Out-Host }
    }
    if ($failures.Count -gt 0) {
        Write-Host "SUMMARY acceptance FAILED: $($failures -join ', ')" -ForegroundColor Red
        exit 1
    }
    Step "build rtlviewer + acceptance tools" {
        cmake --build $BuildDir --target rtlviewer graph-edit-cli graph-edit-codec-test `
            graph-edit-transaction-test graph-edit-snapshot-probe `
            graph-edit-u2_layers_test graph-edit-u2_types_test graph-edit-u2_behavior_test `
            graph-edit-u2_identity_test graph-edit-u2_store_test graph-edit-u2_invariants_test `
            graph-edit-u2_component_test graph-edit-u2_session_e2e_test `
            graph-edit-u2_behavior_ast_test graph-edit-u2_yosys_reference_test `
            graph-edit-u2_library_test graph-edit-u2_component_library_e2e_test -j 8 2>&1 | Out-Host
    }
}

Step "M1 DTO/codec runtime acceptance" {
    & "$repo\$BuildDir\graph-edit-codec-test.exe"
}
Step "M6 transaction / recovery acceptance" {
    & "$repo\$BuildDir\graph-edit-transaction-test.exe"
}
Step "U2.1-U2.7 layered IR / identity acceptance" {
    $u2 = @(
        "graph-edit-u2_layers_test", "graph-edit-u2_types_test", "graph-edit-u2_behavior_test",
        "graph-edit-u2_identity_test", "graph-edit-u2_store_test",
        "graph-edit-u2_invariants_test", "graph-edit-u2_component_test",
        "graph-edit-u2_session_e2e_test", "graph-edit-u2_behavior_ast_test",
        "graph-edit-u2_yosys_reference_test", "graph-edit-u2_library_test",
        "graph-edit-u2_component_library_e2e_test"
    )
    foreach ($suite in $u2) {
        & "$repo\$BuildDir\$suite.exe"
        if ($LASTEXITCODE -ne 0) {
            $script:failures += $suite
            Write-Host "FAILED: $suite (exit $LASTEXITCODE)" -ForegroundColor Red
        }
    }
    # Do not reset $LASTEXITCODE here: the Step() wrapper inspects it, and a
    # forced zero would hide a failing final suite from that check.  Failures
    # are already accumulated in $script:failures; the final summary exits 1.
}
Step "M0-M4 Python/C++ differential (15 fixtures, reopen persistence)" {
    $diffArgs = @("$repo\Lab_Bear2\RTL_Viewer_Bear2\tools\graph-edit-cpp\tests\differential\diff_runner.py", "--build-dir", $BuildDir)
    if ($KeepTemp) { $diffArgs += "--keep" }
    & python @diffArgs
}

Write-Host ""
if ($failures.Count -gt 0) {
    Write-Host "SUMMARY acceptance FAILED: $($failures -join ', ')" -ForegroundColor Red
    exit 1
}
$report = Join-Path $repo "Lab_Bear2\RTL_Viewer_Bear2\tools\graph-edit-cpp\tests\differential\report.json"
Write-Host "SUMMARY acceptance passed" -ForegroundColor Green
Write-Host "differential report: $report"
Write-Host "note: this suite reports only the checks actually run; review their scope before drawing conclusions."
exit 0
