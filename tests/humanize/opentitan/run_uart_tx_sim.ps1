param(
    [string]$SourceRoot = 'build-n1-opentitan',
    [string]$Verilator = 'external/fpga-tools/runtime/verilator/bin/verilator_bin.exe',
    [string]$OutDir = 'build-n1-fresh-proof/uart-tx-sim'
)
# Load the module belonging to this PowerShell host; inherited PSModulePath may contain PS7 modules.
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility') -ErrorAction Stop

$sha = (& git -C $SourceRoot rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $sha -ne '7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2') {
    throw 'OpenTitan checkout does not match fixed revision'
}
$dirty = & git -C $SourceRoot status --porcelain --untracked-files=all
if ($LASTEXITCODE -ne 0 -or $dirty) { throw 'OpenTitan checkout is modified or cannot be checked' }
$manifest = Get-Content -Raw -Encoding utf8 (Join-Path $PSScriptRoot 'uart_core_input_hashes.json') | ConvertFrom-Json
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $Verilator).Hash.ToLowerInvariant() -ne $manifest.verilator_sha256) {
    throw 'Verilator binary digest mismatch'
}
foreach ($inputFile in $manifest.inputs) {
    $path = Join-Path $SourceRoot $inputFile.path
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant() -ne $inputFile.sha256) {
        throw "Input digest mismatch: $($inputFile.path)"
    }
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$objDir = Join-Path $OutDir 'obj'
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

$files = @(
    'hw/ip/prim/rtl/prim_util_pkg.sv',
    'hw/ip/prim/rtl/prim_count_pkg.sv',
    'hw/ip/uart/rtl/uart_reg_pkg.sv',
    'hw/ip/prim/rtl/prim_cdc_rand_delay.sv',
    'hw/ip/prim_generic/rtl/prim_flop.sv',
    'hw/ip/prim_generic/rtl/prim_flop_2sync.sv',
    'hw/ip/prim/rtl/prim_count.sv',
    'hw/ip/prim/rtl/prim_fifo_sync_cnt.sv',
    'hw/ip/prim/rtl/prim_fifo_sync.sv',
    'hw/ip/prim/rtl/prim_intr_hw.sv',
    'hw/ip/uart/rtl/uart_rx.sv',
    'hw/ip/uart/rtl/uart_tx.sv',
    'hw/ip/uart/rtl/uart_core.sv'
) | ForEach-Object { Join-Path $SourceRoot $_ }
$wrap = Join-Path $PSScriptRoot 'uart_core_sim_wrap.sv'

& $Verilator --cc -Wno-fatal -DSYNTHESIS --top-module uart_core_sim_wrap `
    "-I$SourceRoot/hw/ip/prim/rtl" --Mdir $objDir @files $wrap
if ($LASTEXITCODE -ne 0) { throw 'Verilator --cc failed' }

$gpp = 'E:\download\x86_64-12.2.0-release-posix-seh-rt_v10-rev0\mingw64\bin\g++.exe'
if (-not (Test-Path -LiteralPath $gpp)) { $gpp = 'g++' }
$vInc = 'external/fpga-tools/runtime/verilator/share/verilator/include'
$cppSources = @(
    (Join-Path $PSScriptRoot 'uart_core_tx_sim_tb.cpp'),
    (Join-Path $vInc 'verilated.cpp'),
    (Join-Path $vInc 'verilated_threads.cpp')
) + (Get-ChildItem -Path $objDir -Filter '*.cpp' | ForEach-Object { $_.FullName })

$exe = Join-Path $OutDir 'uart_core_tx_sim.exe'
& $gpp -std=c++20 -O2 "-I$objDir" "-I$vInc" "-I$vInc/vltstd" @cppSources -o $exe
if ($LASTEXITCODE -ne 0) { throw 'g++ build of uart_core_tx_sim failed' }

Write-Host '=== Positive test: send 0xA5 expect 0xA5 ==='
& $exe --send 0xA5 --expect 0xA5
if ($LASTEXITCODE -ne 0) { throw 'Positive UART TX 0xA5 check failed' }

Write-Host '=== Negative test: send 0xA5 expect 0x5A (must fail) ==='
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$negOut = & $exe --send 0xA5 --expect 0x5A 2>&1
$negExit = $LASTEXITCODE
$ErrorActionPreference = $savedEap
$negOut | ForEach-Object { Write-Host $_ }
if ($negExit -eq 0) { throw 'Negative UART TX mismatch unexpectedly passed' }
Write-Host "Negative mismatch rejected as expected (exit=$negExit)"
foreach ($offset in @(0, 15, 31)) {
    $savedEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $faultOut = & $exe --send 0xA5 --expect 0xA5 --monitor-stop-low-offset $offset 2>&1
    $faultExit = $LASTEXITCODE
    $ErrorActionPreference = $savedEap
    $faultText = $faultOut | Out-String
    $faultOut | ForEach-Object { Write-Host $_ }
    if ($faultExit -ne 1 -or $faultText -notmatch 'stop_full_ok=0' -or
        $faultText -notmatch 'invalid or incomplete UART TX 8N1 frame') {
        throw "Monitor fault at stop offset $offset was not detected as a frame error"
    }
}
exit 0
