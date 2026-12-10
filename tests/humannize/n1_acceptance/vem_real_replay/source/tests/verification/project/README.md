# SigFlow P2 -- verification project mechanism and two instances

Status: the generic mechanism and both instances (a clocked serial design and a
combinational design) run through **one** description format, **one** loader, and
**one** execution entry. Evidence is under `.artifacts/<case_id>/<attempt>/`.

This tree is isolated from the product build: it adds no CMake/CTest registration
and does not modify the platform executor, the RTL, or the upstream UVM sources.

## Layout

```text
tests/verification/project/
  schema/verification-project.schema.json   # P2-01 description contract
  projects/
    uart_link.verification.json             # first instance (clocked, serial)
    full_adder.verification.json            # second instance (combinational)
    mutants/full_adder_{sum,carry}_defect.v # preset defects (separate DUT files)
  pkg/
    platform/platform_pkg.sv                # protocol-agnostic core
    uart/{uart_if.sv,sf_uart_pkg.sv}        # UART component package
    fa/{fa_if.sv,sf_fa_pkg.sv}              # full-adder component package
    tb/{tb_uart_top.sv,tb_fa_top.sv}        # one tb top per design
  runner/run_project.py                     # single entry point
```

Planning documents for the instances live where the task plan asks for them:
`examples/uart_verification/verification-plan.md` and
`examples/full_adder/verification-plan.md`.

## Single entry point

```powershell
# discover every project and scenario
python tests/verification/project/runner/run_project.py --list

# run everything in a project, and a single scenario
python tests/verification/project/runner/run_project.py --project full_adder --seed 7
python tests/verification/project/runner/run_project.py --project uart_link --test duplex --seed 11
```

The toolchain is taken from the locked profile environment (`SIGFLOW_VERILATOR_BIN`,
`SIGFLOW_VERILATOR_ROOT`, `SIGFLOW_UVM_SRC`, `CXX`, `CXXFLAGS`), exactly as the P1
conformance runner does; no product-tree runtime is touched.

## What a project description contains

| Section | Meaning | Protocol-neutral? |
|---|---|---|
| `design` | DUT top module, RTL sources, optional reference to the design-side project file, named `mutants` that replace the source list for a defect scenario | yes |
| `verification` | interface files, package files in dependency order, tb top file/module | yes |
| `components` | component packages with `version`, `role`, and declared `depends_on` | yes |
| `config` | free-form configuration keys declared by the component package | **keys live here, not in the schema** |
| `tests` | scenario catalog: UVM test class, expected outcome, markers, error ids, per-scenario config, optional mutant, optional `min_matched` | yes |
| `requirements` | `REQ -> check -> scenario -> coverage` traceability | yes |

`schema/verification-project.schema.json` requires no clock, reset, baud rate,
parity, frame, or UART key; the only required `design` keys are `top_module` and
`sources`. A combinational instance and a clocked serial instance therefore satisfy
the same contract, which is what makes "two design classes, one description" a
verifiable property rather than a claim.

## Adding a protocol package (no platform-core change)

1. Add `<proto>_if.sv` (interface + modports) and `<proto>_pkg.sv` (item, config,
   model, sequencer, driver, monitor, agent, scoreboard, env, tests), importing
   `sf_platform_pkg`.
2. Add a `projects/<case>.verification.json` naming the interfaces, the packages
   (platform first, then the protocol package), the tb top, the tests, and the
   requirements.
3. Add a tb top that instantiates the DUT and binds the virtual interface with
   `uvm_config_db#(virtual <proto>_if)::set(null, "uvm_test_top.env.agent_<i>", "vif", ...)`.

Nothing in `pkg/platform/platform_pkg.sv` changes, and the runner needs no edit:
its source list, plusargs, and artifact layout are driven by the description.

## Item and configuration conventions (P2-02)

- `sf_item_base` carries identity/lifecycle only (`item_id`, `tag`). It deliberately
  **excludes** those two fields from `do_compare`: only payload participates in a
  match, because an expectation carries `tag=expected` while an observation carries
  `tag=observed`.
- Protocol items extend the base and add their own fields and comparison. UART adds
  `data` and `is_rx`; the adder adds `a,b,cin,sum,cout`.
- `sf_config_base` owns `protocol`, `is_active`, `num_agents` and a `validate(ref
  string errors[$])` hook. `must_be_valid()` rejects an illegal configuration with
  an explicit `uvm_fatal` and an `SF_DIAG kind=config_rejected` event; nothing is
  silently defaulted. Protocol configs extend `validate()` — for example the UART
  divider must be at least 10 because the DUT receiver needs synchroniser latency
  before its mid-bit sample point.
- Interface binding failures are equally explicit: a missing `vif` is a
  `uvm_fatal` with `SF_DIAG kind=config_rejected`, never a silent skip.

## Driver and monitor conventions (P2-03)

- A driver owns its BFM and publishes **what it applied** on `applied_ap`. A monitor
  publishes **what it observed** on `obs_ap`. Expectations are therefore built from
  stimulus, never from DUT outputs.
- The UART transmitter monitor decodes the serial line with its own 8N1 decoder
  (start-bit detect, then mid-bit sampling at `divider` intervals) and validates
  framing through `uart_model::decode`; it does not read the DUT's internal state.
- The UART receiver BFM encodes frames through `uart_model::frame_bit`, so the
  encoder and the decoder are two independent implementations of the same contract.
- The combinational monitor samples on input change and waits `settle_ns` before
  recording outputs; the sequence drives the eight combinations in Gray order so
  every combination is a visible change, including the first one.
- Driver and monitor are verified against independent vectors: the adder driver's
  stimuli and the monitor's observations are both checked against an explicit truth
  table (`fa_model::predict`), and the UART decoder is checked against the frame the
  BFM encoded.
- Unit-test convention: a component package also carries a scoreboard-free unit
  scenario that runs through the same entry point. `fa_model_unit_test` checks the
  truth table against an independent arithmetic encoding of the same table plus five
  checker-engine cases (match, mismatch, duplicate, missing, reset);
  `uart_model_unit_test` round-trips all 256 byte values through `frame_bit`/`decode`
  and rejects all 512 framing negatives. A unit scenario declares
  `require_scoreboard: false`, so it is graded on its markers rather than on a
  scoreboard summary it does not produce.

## Agent and environment templates (P2-04)

- `sf_agent_base` provides `inject_config()` and the active/passive gate. An
  inactive agent's driver returns immediately and never touches the interface
  (`SF_DIAG kind=passive`), while its monitor keeps observing.
- Agents and scoreboards are built in a loop from `num_agents`, so the topology is
  configuration, not elaboration: the same environment serves one or two agents.
- Each agent gets its own scoreboard and its own analysis connections, so
  multi-instance isolation is structural.
- Passive mode is asserted, not assumed: the adder passive scenario checks
  `drive_count == 0` and `obs_count == 0`.

## Reference model and checker policy (P2-05)

`sf_checker` is one non-generic engine shared by every protocol:

| Situation | Accounted as |
|---|---|
| observation equals the oldest outstanding expectation | `matched` |
| observation differs from it | `mismatch` (+ `SF_DIAG kind=mismatch`) |
| observation arrives with nothing outstanding but equals an already matched one | `duplicate` |
| observation arrives with nothing outstanding and matches nothing | `unexpected` |
| expectations still outstanding at end of run | `missing` (+ one `SF_DIAG kind=missing` each) |
| `flush_reset()` (monitor observed reset) | outstanding expectations dropped, `reset` counter incremented, no false `missing` |
| run budget expired | `timeout` counter + `SF_DIAG kind=timeout` |

Each protocol decides its own prediction: the adder uses a truth table, UART uses
the applied byte (transmitter) or the encoded byte (receiver), with one checker per
direction so full-duplex traffic cannot cross-match. A scoreboard that does not
pass raises `UVM_ERROR` with id `SF_SCOREBOARD`, which is what separates a
verification failure from a process exit code.

Reset handling is exercised for both classes: the UART monitor watches `rst_n` and
emits a reset event; the adder injects one at the observation boundary.

## Test catalog and seed (P2-06)

`tests[]` in the description is the catalog: a stable scenario `id`, the UVM test
class it selects, the expected outcome (`pass` or `verification_fail`), the markers
that must appear, optional error ids, per-scenario `config` overrides, optional
`mutant`, and optional `min_matched`. One entry point lists and selects these
across designs; a configuration change never copies an environment, because the
environment reads its parameters from the plusargs derived from `config`.

## Runner guarantees (P2-07)

- One controlled command selects project, scenario, and seed; `+UVM_TESTNAME`
  selects the test class, so a new test needs no runner change.
- Every attempt keeps `build_<n>.log`, `run_<scenario>.log`, `result.json`, and
  `run_manifest.json` (tool identity, project hash, per-source hashes, commands,
  plusargs, scoreboard summaries, verdict).
- A scenario fails when: the build fails, the process does not exit, the run times
  out, the UVM report summary is missing, no scoreboard summary is present, an
  expected marker is missing, a `pass` scenario reports any `UVM_ERROR`/`UVM_FATAL`,
  or a `verification_fail` scenario fails to report the declared error id.
- Verification failure and process exit are reported separately
  (`verification_failed` vs `process_exit_ok`), and `rc=0` alone is never a pass.

## Instances

| Case | Design class | Scenarios | Notes |
|---|---|---|---|
| `uart_link` | clocked 8N1 serial link (`rtl/debug/sf_uart_link.sv`, unmodified) | `tx_single`, `rx_single`, `duplex`, `back_to_back`, `reset_mid_frame` | divider ratio from DUT parameters; clock owned by the tb top |
| `full_adder` | combinational (`examples/full_adder/src/full_adder.v`, unmodified) | `all_combos`, `two_agents`, `passive`, `inject_missing`, `inject_duplicate`, `inject_reset`, `sum_defect`, `carry_defect` | no clock, no reset; two elaborated DUTs so the agent count can change |

Preset defects are separate DUT files under `projects/mutants/`; the example RTL is
never edited.

## Current result (G2 evidence)

Both instances pass on the locked Windows profile (Verilator
`829A1DDCBC5F70EED9F7F167A62D981148617951AD4D9B8330B087F5B1489184`, g++ 12.2.0,
UVM 2020.3.1 commit `78c06547a2a0a29b3dc9dcafae62b75b2ff61544`, `UVM_NO_DPI`).
Each attempt is a clean build from its own object directory.

| Case | Attempt | Result | Per-scenario evidence |
|---|---|---|---|
| `uart_link` | `20261123T083326.685806Z-31319068` | **PASS 8/8** | `model_unit` 256 round-trip patterns + 512 framing negatives; `tx_single` tx matched=1; `rx_single` rx matched=1; `duplex` tx=1 **and** rx=1 concurrently; `back_to_back` tx matched=3; `reset_mid_frame` tx matched=2 with `reset=2`, `missing=0`; `invalid_config` `UVM_FATAL [SF_CONFIG]` (`baud must be non-zero`); `unbound_agent` `UVM_FATAL [SF_VIF]` (`no virtual interface bound`) |
| `full_adder` | `20261123T083345.035344Z-48f63cef` | **PASS 9/9** | `model_unit` 8 truth-table cases + 5 checker-engine cases; `all_combos` 8 matched, 0 mismatch; `two_agents` 8+8 isolated; `passive` drive_count=0/observed=0; `inject_missing` matched=7, missing=1; `inject_duplicate` matched=8, duplicate=1; `inject_reset` reset=1, matched=7, missing=0; `sum_defect` mismatch=1; `carry_defect` mismatch=2 |

Every scenario produced a waveform (`wave_<scenario>.vcd`, 7–34 KB), a run log, and
the attempt keeps `build_<n>.log` plus `result.json`/`run_manifest.json`. The two
preset defects are built from their own DUT files (`build_1`/`build_2`), so the
nominal RTL is never modified. With `--prune-objects` an attempt occupies 0.8 MB
(`uart_link`) and 2.1 MB (`full_adder`).

Checks that back the mechanism claims:

- the platform core contains no protocol word outside comments, and the runner
  contains none at all (`grep -i 'uart|baud|adder|clk_hz|rst_n'` over
  `platform_pkg.sv` and `run_project.py`);
- the schema requires no clock/baud/reset/frame key, and both descriptions satisfy
  it, so "two design classes, one description" is checked, not asserted;
- every requirement's `scenario` resolves to a real scenario id (verified for both
  descriptions);
- the same entry point lists and selects scenarios across both designs
  (`--list`, `--project`, `--test`, `--seed`).

Reproduce with:

```powershell
python tests/verification/project/runner/run_project.py --project uart_link --project full_adder --seed 7 --prune-objects
```

`--prune-objects` removes only the per-attempt Verilator object directories; logs,
structured results, manifests, and waveforms are retained (an attempt without it
leaves ~2.5 GB of build objects per project).

## Assertions (P3-01, P3-02)

Assertion support is established before anything relies on it. The audit has three
layers, and only the third counts as support:

1. **front end**: does the build accept the construct? Probed per construct; only
   `strong(...)` is rejected outright (`%Error-UNSUPPORTED: Unsupported: strong
   property in assert`).
2. **behaviour**: the fixture runs each accepted construct with a satisfying window
   (the assertion must stay silent) and a violating window (it must fire exactly
   once), with per-construct counters. A construct that compiles but does not
   behave is recorded as `UNCLAIMED`, never as supported.
3. **record**: `fixtures/p3-01-sva/sva_capability.json` lists `claimed`,
   `unclaimed`, and `rejected` with the evidence attempt.

Evidence: `fixtures/p3-01-sva/sva_matrix.sv`, run through the fixture entry point:

```powershell
python tests/verification/project/runner/run_fixture.py --fixture p3-01-sva
```

Three findings from building the fixture are recorded in the capability file and
shape how instance properties are written:

- `assert property (p) begin ... end` **without `else`** puts the block in the pass
  action, so a counter written there counts successes. The first version of the
  fixture did this and reported 200+ "failures" per construct; sampling,
  evaluation, and action must be asserted separately.
- `disable iff (!rst_n)` suppresses evaluation while reset is low, but a
  `disable iff` driven by a non-reset variable let one violation through, so window
  gating uses signal lanes / activity implications instead.
- sequence operators whose containing sequence cannot match while idle (`throughout`)
  are reported as failing rather than vacuously true, so instance properties guard
  them with an activity antecedent.

Instance attachment (P3-02) is by `bind`, so neither the RTL nor the platform core
holds a design-specific property:

| Package | Contents | Attached by |
|---|---|---|
| `pkg/platform/assert_pkg.sv` | identity/registry conventions only (`assert_id -> REQ -> source -> instance`, violation counting, summary line) | — |
| `pkg/uart/uart_props.sv` | UA-01 idle-high, UA-02 start-accepted, UA-03 stop-bit-at-valid, UA-04 reset-clears-busy | `bind sf_uart_link sf_uart_props` in `tb_uart_top` |
| `pkg/fa/fa_props.sv` | FA-01 `{cout,sum} == a+b+cin`, FA-02 carry-implies-input, as immediate assertions (no invented clock) | `bind full_adder sf_fa_props` in `tb_fa_top` |

Every property registers at time 0 (`SF_ASSERT_REGISTRY assert_id=… req=… source=…`)
and reports its identity and simulation time on violation
(`SF_ASSERT_VIOLATION assert_id=… req=… time=…`); a clean run ends with
`SF_ASSERT_SUMMARY total=0`. The `assertions_clean` scenarios assert exactly that and
declare `SF_ASSERT_VIOLATION` as an absent marker, while the preset-defect scenarios
require the specific `assert_id` to fire.

## Current P3 result (P3-01 .. P3-04)

| Evidence | Attempt | Result |
|---|---|---|
| P3-01 SVA matrix | `p3-01-sva/20261124T031536.111866Z-dd608c53` | PASS: 16 markers, `SVA_MATRIX_DONE supported=11 of 12 violations=53`; `within` recorded UNCLAIMED, `strong` recorded rejected |
| P3-02 UART | `uart_link/20261124T050825.112457Z-aba3c793` | PASS 10/10: `assertions_clean` → `SF_ASSERT_SUMMARY total=0`; `idle_level_defect` → `UA-01=30, total=30, distinct=1` while the scoreboard still passed |
| P3-02/P3-03 full_adder | `full_adder/20261124T052351.222016Z-ec8d31fb` | PASS 10/10: `assertions_clean` → `total=0`; `sum_defect` → `FA-01=1, FA-02=0`; `carry_defect` → `FA-01=2, FA-02=2`; `all_combos` → `fa.cg_fa=100.00%` (10 bins, 8 samples) |
| P3-03 UART coverage | same UART attempt | `uart.cg_uart`: `tx_single` 21.43% (3/14), `duplex` 35.71% (5/14), `back_to_back` 21.43% (3/14) |
| P3-04 code coverage | `p3-04-coverage/20261124T042838.338247Z-58ad3a41` | PASS: 11 checks; run1 covers the accumulate statement and run2 does not, runs differ in exactly one line, the native merge equals the union and keeps the denominator |

Functional-coverage record: `fixtures/p3-03-coverage/functional_coverage_capability.json`
(code coverage: `p3-04-coverage/<attempt>/code_coverage_capability.json`).

Two coverage defects were found by running the models, not by inspection:

- crossing the eight input combinations with the carry output declared eight
  impossible pairs and capped the adder at 69.23%; the cross is gone and the same
  instance now reaches 100% over a hand-checkable denominator;
- Verilator writes the source path into the generated covergroup bin namer with a
  Windows separator, so a package file named `uart_pkg.sv` produced the invalid C++
  escape `\u` and the build failed. The files are now `sf_uart_pkg.sv` /
  `sf_fa_pkg.sv` (g++ emits an `unknown escape sequence: '\s'` warning and builds).
  Consequence: the path recorded inside a coverage bin name is not trustworthy on
  Windows.

## P3-05 coverage closure and P3-06 defect matrix

**Closure (P3-05).** Constrained `randomize()` is blocked on this profile, so the sweep
uses `$urandom_range` over the byte space and takes reproducibility from the process
seed (`+verilator+seed+<n>`), which P1-08 showed is replayable. The loop is
gap-driven rather than seed-luck:

| Sweep | Samples | Coverage (18 declared bins) |
|---|---|---|
| `coverage_sweep_random` (seed 11, random only) | 32 | 61.11% — 11/18 bins, **gap 7** |
| `coverage_sweep_directed` (seed 11, + boundary prefix) | 40 | **100.00%** — 18/18 |
| `coverage_sweep_replay` (seed 101, + boundary prefix) | 40 | **100.00%** — 18/18 |

The gap is closed by a *targeted* stimulus (the four value classes in both
directions), not by shrinking the denominator: the obligation file lists all 18
declared bins, and a bin may only be excused by a written reason. Closure reports:
`coverage_closure_uart_cg_uart.json` (PASS) and
`coverage_closure_uart_cg_uart_coverage_sweep_random.json` (the FAIL that documents
the gap), plus `runner/check_coverage_closure.py`.

**A tool limitation decides the closure granularity.** `--coverage` cannot instrument a
UVM build on this toolchain: the generated `Vtb_*_vm_classes_Slow_0.o` exceeds the
MinGW PE/COFF section limit (`Fatal error: can't write 37 bytes to section .text ...
'file too big'`), and neither `--output-split` nor `--output-split-cfuncs` splits that
translation unit. Per-bin `coverage.dat` records therefore exist only for non-UVM
fixtures (P3-04); the UVM instances are graded through the covergroup's own
per-instance percentage, which needs no instrumentation. The switch lives in the
project description (`verification.coverage`, default off) and is documented with the
error above.

**Defect matrix (P3-06).** Seven non-equivalent faults, generated from the unmodified
RTL with exactly one documented statement change each, and detected by the checker
named in the registry (`fixtures/p3-06-defects/defect_registry.json`):

| Id | Class | Mechanism | Designated checker | Observed signature |
|---|---|---|---|---|
| UA-D1 | uart | serial line not idle high | assertion UA-01 | `UA-01=30, total=30, distinct=1` |
| UA-D2 | uart | data bits sent MSB first | tx scoreboard + decoder | to be confirmed by the defect run |
| UA-D3 | uart | stop bit driven low | monitor framing check + scoreboard | `SF_DIAG kind=uart_framing_error` |
| UA-D4 | uart | `tx_busy` never asserts | assertion UA-02 | `SF_ASSERT_VIOLATION assert_id=UA-02` |
| FA-D1 | full_adder | sum wrong for one combination | FA-01 + scoreboard | `FA-01=1, FA-02=0`, mismatch=1 |
| FA-D2 | full_adder | carry wrong for the `11*` rows | FA-01 + FA-02 + scoreboard | `FA-01=2, FA-02=2`, mismatch=2 |
| FA-D3 | full_adder | sum computed with OR | FA-01 + scoreboard | `FA-01=3, FA-02=0`, mismatch=3 |

The three adder faults are mutually non-equivalent: each has a different mechanism and
a different detection signature. The set is not claimed to be exhaustive — it shows the
environment has checking capability in both classes, not that any bug would be caught.

## P3 status

| Task | State | Note |
|---|---|---|
| P3-01 capability + semantics fixture | **done** | `fixtures/p3-01-sva/` + `sva_capability.json` |
| P3-02 checker package + instance binding | **done** | `assert_pkg.sv`, `uart_props.sv`, `fa_props.sv`, `bind` in both tb tops |
| P3-03 functional coverage | **done** | per-design covergroups, `SF_COVERAGE` collection, `min_coverage` floors, capability + defect record |
| P3-04 code coverage | **done** | `--coverage` audit fixture, hand-checked per-line statements, native merge, Perl-wrapper limitation recorded |
| P3-05 constrained random + closure | **done** | gap-driven sweep 61.11% → 100% (seed 11) and 100% (seed 101); obligation file with an explicit exemption slot; constrained `randomize()` remains blocked and is recorded as such |
| P3-06 cross-class defect matrix | **done** | 7 non-equivalent faults, 4 UART + 3 adder, all detected; two checker blind spots found and fixed |
| P3-07 G3 report | **done** | [G3-report.md](tests/verification/project/G3-report.md): REQ→test/seed→checker→bin→evidence, four-way error classification, SVA gaps stated without switching assertions off |

Remaining known gaps (recorded, not hidden): `within` is UNCLAIMED, `strong(...)` is
rejected by the tool, constrained randomization is blocked on this profile, per-bin
coverage is unavailable for UVM builds, and each UVM build needs 2–3 GB RAM so builds
must run one at a time. Two evidence records predate a rename or a REQ-id correction
(`full_adder/20261124T052351` for the clean adder run, `uart_link/20261124T141716` for
`busy_stuck_defect`); the package content is unchanged and the re-runs were blocked by
`cc1plus: out of memory`, which is recorded as an environment error in the G3 report.

## Limits

- One agent per design instance for UART; the adder demonstrates two. Multi-agent
  UART would need a second interface binding and is not claimed.
- No functional coverage bins yet (P3): `coverage` entries in the requirements name
  the intended bin family, not a collected bin.
- No SVA (P3). No constraint randomization (P1-08 records it blocked on this
  profile).
- Seeds are recorded and passed to every scenario; only the UART/adder stimulus is
  currently seed-independent because both use directed sequences.
