# 组件示例包（P5-05）

本目录是"新增接入"的可运行示例集。每个示例都是**一个项目文档 + 已存在的组件**，
不需要新 SV、不改平台核。

## 示例一览

| 示例 | 组件 | 新文件 | 证明什么 |
|---|---|---|---|
| `full_adder_sweep` | `full_adder` | `projects/full_adder_sweep.verification.json` | 只用配置就能新增一个可运行实例：2 个场景、构建与 `full_adder` 同键（缓存命中），CI 自动纳入 |
| `uart_link` | `uart` | `projects/uart_link.verification.json` | 一个完整的时序类实例（16 场景、4 诱变体、覆盖组） |
| **`parity_link`** | **`parity`（本轮新建）** | `pkg/parity/*`（6 个文件）+ `projects/parity_link.verification.json` + 注册表一行 | **从零新增一个完整 UVM 组件**：8 位总线 + 选通（与两个既有类都不同），512 样本穷举、断言 PA-01/PA-02、覆盖组 9 bin |

`parity` 的三条路径都实测通过（证据见 `P5-plan.md`）：
正例 `sweep_512` 512/512 matched、覆盖 100%；注入缺失 negative 得到 `missing=1`；
RTL 诱变 `parity_even_defect` 被 `SF_ASSERT_VIOLATION assert_id=PA-01` 在 t=3000 抓到。

`full_adder_sweep` 就是接入模板的活样本：把它复制成 `<你的case>.verification.json`、
改 `case_id` / `design.sources` / `verification.*` / `tests`，再在
`components/registry.json` 的 `instances[]` 里登记一行，即可被 runner、CI、regression、
replay、Verification Center 同时发现。

## 运行示例

```powershell
. tests\verification\conformance\.artifacts\harness\env.ps1; $ErrorActionPreference='Continue'

# 1. 它被发现了
python tests/verification/project/runner/run_project.py --list

# 2. 跑起来（首次构建约 7 分钟；同构建输入再跑会命中缓存，约 1 秒）
python tests/verification/project/runner/run_project.py --project full_adder_sweep --seed 7 `
  --prune-objects --object-root tests/verification/project/.artifacts/obj `
  --cxx-flags "-O1 -Wa,-mbig-obj"

# 3. 进 CI 基线（无需改脚本，新项目文档会被自动选中）
python tests/verification/project/runner/run_ci.py --profile smoke
```

## 一个示例的字段含义

```jsonc
{
  "case_id": "full_adder_sweep",              // 唯一 id；产物目录、报告键都用它
  "design":        { "top_module", "sources", "mutants" },
  "verification":  { "interfaces", "packages", "properties", "tb_top",
                     "tb_top_module", "coverage", "cxx_flags" },
  "config":        { "settle_ns", "budget_ns" },   // 项目级默认，可被场景覆盖
  "tests": [ { "id", "test", "expect", "markers", "absent_markers", "config", "mutant" } ]
}
```

`expect` 决定判定方式：`pass`（必须通过）、`verification_fail`（必须失败）、
`assertion_fail`、`uvm_fatal`。负例的 `markers` / `absent_markers` 就是"必须出现/必须不出现"的证据。

## 不该做的事

- 不要复制整个工程改名来"新增实例"——复用单位是**组件 + 一个项目文档**；
- 不要在 `backend/`、`runner/run_*.py`、`pkg/platform/` 里加设计专用分支（`selftest_p4_07.py`
  与 `selftest_p5_05.py` 会扫出来）；
- 不要用 `coverage: true` 去构建 UVM 实例（MinGW 对象过大），用 covergroup 百分比；
- 不要把版本升级当成"改完就跑"——见 [UPGRADING.md](UPGRADING.md)。
