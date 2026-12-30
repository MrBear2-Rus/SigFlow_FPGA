param([string]$SourceRoot = 'build-n1-opentitan', [string]$Verilator = 'external/fpga-tools/runtime/verilator/bin/verilator_bin.exe')
# Load the module belonging to this PowerShell host; inherited PSModulePath may contain PS7 modules.
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility') -ErrorAction Stop
$sha = (& git -C $SourceRoot rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $sha -ne '7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2') { throw 'OpenTitan checkout does not match fixed revision' }
$dirty = & git -C $SourceRoot status --porcelain --untracked-files=all
if ($LASTEXITCODE -ne 0 -or $dirty) { throw 'OpenTitan checkout is modified or cannot be checked' }
$manifest = Get-Content -Raw -Encoding utf8 (Join-Path $PSScriptRoot 'uart_core_input_hashes.json') | ConvertFrom-Json
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $Verilator).Hash.ToLowerInvariant() -ne $manifest.verilator_sha256) { throw 'Verilator binary digest mismatch' }
foreach ($inputFile in $manifest.inputs) {
    $path = Join-Path $SourceRoot $inputFile.path
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant() -ne $inputFile.sha256) { throw "Input digest mismatch: $($inputFile.path)" }
}
$files = @(
 'hw/ip/prim/rtl/prim_util_pkg.sv', 'hw/ip/prim/rtl/prim_count_pkg.sv',
 'hw/ip/uart/rtl/uart_reg_pkg.sv', 'hw/ip/prim/rtl/prim_cdc_rand_delay.sv',
 'hw/ip/prim_generic/rtl/prim_flop.sv', 'hw/ip/prim_generic/rtl/prim_flop_2sync.sv',
 'hw/ip/prim/rtl/prim_count.sv', 'hw/ip/prim/rtl/prim_fifo_sync_cnt.sv', 'hw/ip/prim/rtl/prim_fifo_sync.sv',
 'hw/ip/prim/rtl/prim_intr_hw.sv', 'hw/ip/uart/rtl/uart_rx.sv',
 'hw/ip/uart/rtl/uart_tx.sv', 'hw/ip/uart/rtl/uart_core.sv'
) | ForEach-Object { Join-Path $SourceRoot $_ }
& $Verilator --lint-only -Wno-fatal -DSYNTHESIS --top-module uart_core "-I$SourceRoot/hw/ip/prim/rtl" @files
exit $LASTEXITCODE
