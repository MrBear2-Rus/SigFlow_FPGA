param([string]$SourceRoot = 'build-n1-opentitan', [string]$Verilator = 'external/fpga-tools/runtime/verilator/bin/verilator_bin.exe', [string]$DependencyOutput = '')
# Load the module belonging to this PowerShell host; inherited PSModulePath may contain PS7 modules.
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility') -ErrorAction Stop
$sha = (& git -C $SourceRoot rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $sha -ne '7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2') { throw 'OpenTitan checkout does not match fixed revision' }
$dirty = & git -C $SourceRoot status --porcelain --untracked-files=all
if ($LASTEXITCODE -ne 0 -or $dirty) { throw 'OpenTitan checkout is modified or cannot be checked' }
$manifest = Get-Content -Raw -Encoding utf8 (Join-Path $PSScriptRoot 'uart_core_input_hashes.json') | ConvertFrom-Json
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $Verilator).Hash.ToLowerInvariant() -ne $manifest.verilator_sha256) { throw 'Verilator binary digest mismatch' }
if ($DependencyOutput) {
    if ((Resolve-Path -LiteralPath $SourceRoot).Path -ne (Resolve-Path -LiteralPath 'build-n1-opentitan').Path) { throw 'Recorded dependency profile requires the fixed checkout path' }
    & python (Join-Path $PSScriptRoot 'check_top_dependencies.py') --inputs-only
    if ($LASTEXITCODE -ne 0) { throw 'Recorded input verification failed before execution' }
}
$packages = @('hw/ip/prim/rtl/prim_util_pkg.sv','hw/ip/prim/rtl/prim_count_pkg.sv',
 'hw/top_earlgrey/rtl/top_pkg.sv','hw/ip/prim/rtl/prim_mubi_pkg.sv',
 'hw/ip/prim/rtl/prim_secded_pkg.sv','hw/ip/prim/rtl/prim_alert_pkg.sv',
 'hw/ip/tlul/rtl/tlul_pkg.sv','hw/top_earlgrey/rtl/autogen/top_racl_pkg.sv',
 'hw/ip/prim/rtl/prim_subreg_pkg.sv','hw/ip/uart/rtl/uart_reg_pkg.sv',
 'hw/ip/uart/rtl/uart.sv') | ForEach-Object { Join-Path $SourceRoot $_ }
$mode = if ($DependencyOutput) { @('--cc', '--MMD', '--no-skip-identical', '--Mdir', $DependencyOutput) } else { @('--lint-only') }
& $Verilator @mode -Wno-fatal -DSYNTHESIS --top-module uart "-I$SourceRoot/hw/ip/prim/rtl" `
 -y "$SourceRoot/hw/ip/prim/rtl" -y "$SourceRoot/hw/ip/prim_generic/rtl" `
 -y "$SourceRoot/hw/ip/tlul/rtl" -y "$SourceRoot/hw/ip/uart/rtl" @packages
$code = $LASTEXITCODE
if ($code -ne 0) { exit $code }
if ($DependencyOutput) {
    & python (Join-Path $PSScriptRoot 'check_top_dependencies.py') (Join-Path $DependencyOutput 'Vuart__ver.d')
    if ($LASTEXITCODE -ne 0) { throw 'Dependency verification failed after execution' }
}
exit 0
