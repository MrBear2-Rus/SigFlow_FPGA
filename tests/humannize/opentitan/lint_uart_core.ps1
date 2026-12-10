param([string]$SourceRoot = 'build-n1-opentitan', [string]$Verilator = 'external/fpga-tools/runtime/verilator/bin/verilator_bin.exe')
$ErrorActionPreference = 'Stop'
$sha = (& git -C $SourceRoot rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $sha -ne '7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2') { throw 'OpenTitan checkout does not match fixed revision' }
$dirty = & git -C $SourceRoot status --porcelain --untracked-files=all
if ($LASTEXITCODE -ne 0 -or $dirty) { throw 'OpenTitan checkout is modified or cannot be checked' }
$files = @(
 'hw/ip/prim/rtl/prim_util_pkg.sv', 'hw/ip/prim/rtl/prim_count_pkg.sv',
 'hw/ip/uart/rtl/uart_reg_pkg.sv', 'hw/ip/prim/rtl/prim_cdc_rand_delay.sv',
 'hw/ip/prim_generic/rtl/prim_flop.sv', 'hw/ip/prim_generic/rtl/prim_flop_2sync.sv',
 'hw/ip/prim/rtl/prim_fifo_sync_cnt.sv', 'hw/ip/prim/rtl/prim_fifo_sync.sv',
 'hw/ip/prim/rtl/prim_intr_hw.sv', 'hw/ip/uart/rtl/uart_rx.sv',
 'hw/ip/uart/rtl/uart_tx.sv', 'hw/ip/uart/rtl/uart_core.sv'
) | ForEach-Object { Join-Path $SourceRoot $_ }
& $Verilator --lint-only -Wno-fatal -DSYNTHESIS --top-module uart_core "-I$SourceRoot/hw/ip/prim/rtl" @files
exit $LASTEXITCODE
