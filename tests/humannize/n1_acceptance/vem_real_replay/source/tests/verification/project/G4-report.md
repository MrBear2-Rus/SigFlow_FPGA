# G4 报告：首个通用平台可交付版本（P4）

本报告回答 G4：**是否为"首个通用平台可交付版本"**——SV/UVM 核心 profile、验证工程/组件
接入、SVA/功能与代码覆盖、统一任务/回归/重放，均经**两类不同 DUT** 验证；不以 UART 单例
通过作为平台验收。所有结论都指向可重放的证据目录。

工作前置：Gemini 远程合并已结束（`MERGE_HEAD` 等不存在、无未合并路径、工作树静默），
合并提交 `5de1c8f` 在历史中，其上为 `ce952df fix(build): enable MinGW big object support`。

## 1. 任务与证据总表

| 任务 | 交付 | 证据 |
|---|---|---|
| P4-01 后端与构建缓存统一 | [backend/toolchain.py](tests/verification/project/backend/toolchain.py)、[cache.py](tests/verification/project/backend/cache.py)、[stages.py](tests/verification/project/backend/stages.py)；两个既有入口改为薄壳 | 夹具：miss → **hit 0.3 s** → 改内容 miss → 还原 hit；UVM：miss（~7 min）→ **hit 1 s**；改 title 仍 hit、改 C++ flags 必 miss |
| P4-02 Verification API 与身份/Schema | [contracts/verification/v1/](contracts/verification/v1/)（run/attempt/job/artifact/error/revision + README）、[model.py](tests/verification/project/backend/model.py) | [selftest_p4_02.py](tests/verification/project/backend/selftest_p4_02.py) **24/24**；老契约夹具 `conformance --case P1-01-negative` **PASS** |
| P4-03 产物隔离与判定 | [artifacts.py](tests/verification/project/backend/artifacts.py) + runner 接线 | [selftest_p4_03.py](tests/verification/project/backend/selftest_p4_03.py) **12/12**；真实产物带 sha256：`run_log` 3936 B `ED683EC9…`、`wave` 9217 B `6BD63D41…` |
| P4-04 Regression 与资源控制 | [supervisor.py](tests/verification/project/backend/supervisor.py)、[regression.py](tests/verification/project/backend/regression.py)、[run_regression.py](tests/verification/project/runner/run_regression.py) | [selftest_p4_04.py](tests/verification/project/backend/selftest_p4_04.py) **24/24**；真实两 seed 回归 `.artifacts/rg/20261125T025754`：`planned=2, closed=true`，两格 passed、身份互异、第二格缓存命中 |
| P4-05 重放与报告 | [report.py](tests/verification/project/backend/report.py)、[replay.py](tests/verification/project/backend/replay.py)、[replay CLI](tests/verification/project/runner/replay.py) | [selftest_p4_05.py](tests/verification/project/backend/selftest_p4_05.py) **24/24**；真实失败重放 **`reproduced=true`**，签名 `assert=FA-#;mismatch=#;uvm_error=SF_CHECK;uvm_error=SF_SCOREBOARD` |
| P4-06 CI 与发布基线 | [run_ci.py](tests/verification/project/runner/run_ci.py)、[P4-CI.md](tests/verification/project/P4-CI.md) | CI smoke `.artifacts/ci/20261125T033136-smoke`：**13/13 stage 通过、exit 0**，产出 `ci-report.json` + `report.json` + `junit.xml` |
| P4-07 平台通用性与 G4 | [selftest_p4_07.py](tests/verification/project/backend/selftest_p4_07.py) | 静态审计 **全 PASS**（核心 16 个 Python 模块 + 2 个 SV 包无实例名）；动态：**隐藏 UART 后 CI smoke 仍 exit 0** |

## 2. 两类 DUT 走同一套入口

| 入口 | UART（时序类） | 全加器（组合类） |
|---|---|---|
| build/run | `run_project.py --project uart_link` | `run_project.py --project full_adder` |
| 断言 | `bind sf_uart_link sf_uart_props`（4 条性质） | `bind full_adder sf_fa_props`（2 条即时断言 + 组合 settle） |
| 功能覆盖 | `uart.cg_uart` 18 bins | `fa.cg_fa` 10 bins（可达 100%） |
| 缺陷 | UA-D1..D4（如 `UA-01=30`、`UA-02=1`） | FA-D1..D3（`FA-01=1/2/3`） |
| regression | 同 `run_regression.py`，仅换 `--project/--test` | 同左 |
| replay | `replay.py --attempt … --scenario …` | 同左（真实重放证据在 `sum_defect`） |
| report | `run_ci.py` 的 `report.json` / `junit.xml` | 同左 |

两个实例的**代码路径完全一致**：`run_ci.py` 的用例选择按项目文档推导（不写死实例名），
`run_project.py` 的构建/运行/断言/覆盖全部由项目 JSON 驱动。

## 3. 新增一个设计需要什么（审计结论）

`selftest_p4_07.py` 实测的两个实例足迹：

| 实例 | 文件数 | 行数 | 场景 | 诱变体 | 注册方式 |
|---|---|---|---|---|---|
| uart_link | 7 | 1818 | 16 | 4 | `projects/uart_link.verification.json` |
| full_adder | 7 | 1368 | 11 | 3 | `projects/full_adder.verification.json` |

新增设计清单（**不改核心业务逻辑**）：

1. 设计源文件（RTL）；
2. 接口文件（`*_if.sv`）与协议组件包（item/config/model/agent/scoreboard/env/tests）；
3. 可选：断言包（`*_props.sv`，用 `bind` 挂载，不进平台核）；
4. 一个 `<case>.verification.json`（design / verification / tests / mutants）；
5. 需要时补覆盖义务文件（`fixtures/p3-05-closure/`）与诱变体（`projects/mutants/`）。

平台核（`backend/`、`pkg/platform/`、runner 入口）**无需改动**；CI 会自动纳入新项目文档。

## 4. 资源与性能基线（本机）

CI smoke 实测（同一台机器、串行、`--cxx-flags "-O1 -Wa,-mbig-obj"`）：

| 分组 | 耗时 |
|---|---|
| platform（工具链 + 4 个契约自检 + 夹具 + 覆盖审计） | ~20 s |
| uart_link（3 个场景，缓存部分命中） | 313 s |
| full_adder（3 个场景） | 626 s |

约束基线：单个 UVM 构建需 2–3 GB 内存且约 7 分钟；`max_parallel=1`；默认 `-O3` 会
`cc1plus: out of memory`，`-O0` 撞 PE 段上限，**`-O1 -Wa,-mbig-obj` 是可用组合**；
证据树过深会触发 Windows 路径上限，故对象目录外置（`--object-root`）。

## 5. 尚未解决/未声明的部分（诚实边界）

- `--coverage` 无法用于 UVM 构建（PE 段上限），per-bin 覆盖只存在于非 UVM 夹具；UVM 实例
  以 covergroup 自身百分比闭环（分母来自声明 bin 数）。
- `within` 的违反行为未建立（UNCLAIMED），`strong(...)` 被工具拒绝；实例性质不使用它们。
- 约束随机在本 profile 阻塞；闭环用定向 + seed 扫描。
- P4-07 的"新增第三个设计"未实做：只做了足迹审计 + 无 UART 运行 + 清单；若要求第三个 DUT
  的端到端证据，需另加一个实例（预计 7 文件、一次约 7 分钟的 UVM 构建）。
- 本报告不外推：只覆盖这两类 DUT 与已声明的 SVA/覆盖/缺陷集合，不声称对所有设计或所有 bug 有效。

## 6. 复现

```powershell
. tests\verification\conformance\.artifacts\harness\env.ps1; $ErrorActionPreference='Continue'

# 平台基线（CI smoke，约 15–20 分钟首次，命中缓存后更快）
python tests/verification/project/runner/run_ci.py --profile smoke

# 契约与机制自检（秒级）
python tests/verification/project/backend/selftest_p4_02.py
python tests/verification/project/backend/selftest_p4_03.py
python tests/verification/project/backend/selftest_p4_04.py
python tests/verification/project/backend/selftest_p4_05.py
python tests/verification/project/backend/selftest_p4_07.py --run

# 双 seed 回归
python tests/verification/project/runner/run_regression.py --project full_adder --test all_combos `
  --seeds 7,101 --cxx-flags "-O1 -Wa,-mbig-obj"

# 单失败重放
python tests/verification/project/runner/replay.py `
  --attempt tests/verification/project/.artifacts/full_adder/<attempt> --scenario sum_defect `
  --cxx-flags "-O1 -Wa,-mbig-obj"
```
