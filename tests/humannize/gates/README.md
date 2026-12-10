# N1 / G1 gate materials

`n1.json` is prepared by `make_gate.py`. It is **not** a signature and it does
not make N1-T06 DONE.

Regenerate:

```powershell
python tests/humannize/gates/make_gate.py
```

The generator:

1. records `ctest --show-only=json-v1 -R "^he9_n1_"` and verifies the target set is non-empty (the current count is recorded in n1.json);
2. re-verifies the 100-file `tests/humannize/n1_baseline/manifest-sha256.txt` (0 mismatches);
3. runs the full `he9_n1_*` suite;
4. replays one success (`he9_n1_02_schema_parity`, exit 0) and one rejection (invalid CMake generator, exit 1);
5. re-validates all five candidate acceptance bundles.

Generated evidence is under `replays/` (`show-only-n1.json`, `baseline-verify.log`,
`build.log`, `full-suite.log`, `replay-success.log`, `replay-reject.log`).

## Pending (no self-approval)

- Independent review of N1-T01..T05 and the four T04 negative classes.
- UART/OpenTitan domain sign-off on the 51-input dependency profile and
  `tests/humannize/opentitan/tx_oracle_draft.md`.
- Compliance/legal review of the recorded Apache-2.0 LICENSE/NOTICE hashes.
- Human signature of N1-T06.
- N2 control-plane work for Pro execution bypasses, grant enforcement and
  file-lease/fault-injection closure.

`known_skips` in `n1.json` discloses the one internal transaction-test SKIP
(symbolic-link creation needs a privilege this account lacks). It is not counted
as a passed security case.

当前生成器只复核 baseline 证据清单内的文件，不能由此推断 build-local 未被写入；`build_local_check=NOT_MEASURED`。源码 HEAD 与 tracked diff 摘要也不包含未跟踪文件内容，不构成可重建的完整源码快照。拒绝回放必须同时观察退出码 1、配置失败摘要、未进入 build 阶段，不能把任意崩溃视为预期拒绝。
