# P4 进度记录（执行/结果/回归/CI）

目标：**在 Gemini 远程代码合并结束后做完 P4**（P4-01..P4-07 + G4）。

## 0. 前置审计（合并状态）

| 检查 | 结果 |
|---|---|
| 合并是否结束 | `MERGE_HEAD`/`CHERRY_PICK_HEAD`/`REBASE_HEAD` 均不存在；无未合并路径（`git diff --diff-filter=U` 为空） |
| HEAD | `ce952df fix(build): enable MinGW big object support`，其父为 `5de1c8f Merge remote-tracking branch 'origin/SigFlow_FPGA_CMake' into feat/virtual-fpga-phase5` —— 远程合并已成为历史提交 |
| 并发写入 | 最近 30 分钟内仓库无文件写入（工作树静默） |
| 工作树 | 63 个已跟踪文件被修改、156 个未跟踪条目；**均非本会话所为**，本轮未触碰 |
| 合并带进来的构建修复 | `ce952df` 为产品 CMake 增加 `-Wa,-mbig-obj`（注释说明：>2^15 section 时旧汇编器会静默截断）——与本文的验证构建（Verilator `--binary`）无关 |

结论：合并前置条件满足，可以开始 P4。

## 1. P4-01 后端与构建缓存统一

**实现**（新后端库 `tests/verification/project/backend/`，两个既有入口都改为它的薄壳，没有第三条管线）：

| 模块 | 作用 |
|---|---|
| `toolchain.py` | 唯一工具发现点：Verilator（路径/版本/sha256）、g++（路径/版本）、UVM（git HEAD + src 树摘要）、python、make；产出 `fingerprint` 与 `fingerprint_digest` |
| `cache.py` | 内容寻址构建缓存：键覆盖**每个被读取文件的内容**（路径+sha256）、`-I` 目录内容、宏定义、flags、top module、工具链指纹；条目保存构建目录 + `manifest.json` |
| `stages.py` | 失败分阶段：`build` / `elaboration` / `cpp` / `run`（+`none`），每条诊断保留原始行 |

**接入**：`runner/run_project.py`、`runner/run_fixture.py` 现在
1. 用 `Toolchain.discover()` 取代原先散落的工具查找，`result.json` 新增完整 `toolchain`（旧扁平字段保留，老消费者不破坏）；
2. 构建前算缓存键、命中则直接复用缓存里的可执行文件（不复制进 attempt，避免 UVM 模型成倍占盘）；
3. 未命中则正常构建，成功后落缓存；
4. 构建/运行失败按阶段分类，写入 `build.stage`/`build.diagnostics` 与 `scenario.stage`。

**已实测（非 UVM 夹具，`p3-01-sva`）**：

| run | 触发 | 结果 |
|---|---|---|
| 1 | 首次构建 | `hit=False, stored=True`，key `14CE3D0E5FA83640…` |
| 2 | 同输入 | **`hit=True`（reason=key matched）**，同 key，耗时 **0.3 s**，结论与 run1 相同（PASS） |
| 3 | 源文件追加一行注释 | `hit=False`，新 key `9D5CAF7CB3D44679…`（内容变化必须失效） |
| 4 | 还原文件 | **`hit=True`**，key 回到 `14CE3D0E5FA83640…`（键确定性） |

**已实测（UVM 项目，`full_adder/all_combos`）**：

| run | 触发 | 结果 |
|---|---|---|
| A | 首次构建（`-O1 -Wa,-mbig-obj`） | `hit=False, stored=True`，key `D9B1A942E6A7F0FD…`，构建约 7 分钟 |
| B | 仅改项目 `title` | **`hit=True`**，同 key，**1 s**；`cache.project_sha256` 记录为已变化，证明**元数据不进键** |
| C | 改 C++ 编译 flags | `hit=False`，新 key `DDDEBA60FB0619A0…`（flags 影响产物，必须失效） |

**内存/对象限制的处理（并入 P4-04 资源控制）**：默认 `-O3` 时 `cc1plus: out of memory`；`-O0` 使对象变大撞 PE 段上限（`file too big`）。
新增 `verification.cxx_flags` 项目字段与 `--cxx-flags` 覆盖（**进入缓存键**）；`-O1 -Wa,-mbig-obj` 在 9 GB 空闲内存下构建成功，
即"汇编器大对象支持 + 适度优化"是这台机器的可用组合。`-Wa,-mbig-obj` 与合并提交 `ce952df` 给产品 CMake 加的是同一类修复。

**证据目录**：`tests/verification/project/.artifacts/<case>/<attempt>/result.json`（`build.cache`、`build.stage`、`cache` 统计）。

**分阶段分类已实测**：同一次失败被归到 `cpp`（`make ... exited with 2` + `cc1plus: out of memory`），而不是被误报成设计错误；运行阶段失败则归 `run`。

## 2. P4-02 Verification API 与身份/Schema

**契约**（新目录 `contracts/verification/v1/`，与既有 `contracts/edu-agent/v1` 并存，不改写它的信封）：

| 文件 | 内容 |
|---|---|
| `run.schema.json` | Run：`run_id`（请求身份，重试不变）/ `job_id` / `build` / `test` / `state` / `attempts` / `artifacts` / `errors` |
| `attempt.schema.json` | Attempt：`attempt_id`（执行身份，每次新分配）/ `stage` / `seed` / `inputs_digest` / `toolchain_digest` / `cache` |
| `job.schema.json` | Job：调度身份 + `budget`（wall_clock/cpu/memory/disk）+ `process`（pid/reaped/cancel） |
| `artifact.schema.json` | 产物：kind + sha256 + bytes + `complete` + `expected` |
| `error.schema.json` | 封闭错误码枚举（build_syntax…domain_rejected）+ `stage` + `evidence` + `identity` |
| `revision.schema.json` | design / verification / toolchain 三方锁 |
| `README.md` | 身份模型、状态投影规则、错误码、演进与兼容说明 |

**实现**：`backend/model.py`（值对象 + 身份校验 + `run_from_project_result` 适配器）。

**已实测**（`backend/selftest_p4_02.py`，24/24 PASS，无仿真器依赖）：

| 完成条件 | 证据 |
|---|---|
| 同输入重试有新执行身份 | 重试得到新 `attempt_id`、`run_id` 不变、`inputs_digest` 相同 |
| 不混用 run_id/job_id | 命名空间校验；把 `run_` 当 `attempt_id`、把 `job_` 当 `run_id` 均被拒绝 |
| 域错误不污染封闭信封 | 失败 run 正常序列化为文档；错误码 ∈ 封闭枚举；每条错误带 stage |
| 契约自校验 | 6 个 schema 对实际文档全部校验通过 |
| 适配老结果 | 适配器把真实 `result.json` 映射为 v1 文档并通过 schema 校验，attempt 数 = scenario 数 |
| 老契约夹具仍通过 | `python tests/verification/conformance/run.py --case P1-01-negative` → **PASS** |

## 3. P4-03 产物隔离与判定

**实现**：`backend/artifacts.py`（登记 sha256/bytes/complete/expected；`expected_kinds(stage, profile)`；`judge()`；`verdict_with_uvm_errors()`），并接入 `run_project.py`：
每个场景记录 `artifacts[]` 与 `artifact_verdict`，缺失**期望**产物即判 FAIL。

**已实测**（`backend/selftest_p4_03.py`，12/12 PASS）：

| 完成条件 | 证据 |
|---|---|
| compile 失败不要求不存在的波形 | `stage=cpp` 时只期望 `build_log`；`wave` 不计入缺失 |
| 成功路径缺报告不能 pass | traced+covered profile 下缺 wave/coverage → `judge.ok=False`，缺失项被具名 |
| rc=0 + UVM_ERROR 仍 fail | `verdict_with_uvm_errors(0, ["SF_SCOREBOARD"], ...)` → fail，理由含 `uvm_errors` |
| 产物带 hash 与完整度 | 真实运行：`run_log` 3936 B sha `ED683EC9…`、`wave` 9217 B sha `6BD63D41…`、`coverage` `expected=false/complete=false`（未开启覆盖时不被误要求） |
| 同 top 不覆盖 | 两个 attempt 目录各自持有 `Vtb_top.exe` |

## 4. P4-04 Regression 与资源控制

**实现**：[supervisor.py](tests/verification/project/backend/supervisor.py)（独立进程组、超时、取消、进程树清扫、孤儿探测）+ [regression.py](tests/verification/project/backend/regression.py)（矩阵去重、预算、闭合状态计数）+ [run_regression.py](tests/verification/project/runner/run_regression.py)（真实回归入口，每格一个 job 目录）。

**自检**（`backend/selftest_p4_04.py`，24 项全 PASS）：

| 完成条件 | 证据 |
|---|---|
| 不重复扫描同 seed 冒充随机回归 | `build_matrix(["all_combos","sum_defect"], [7,7,101], [{},{}])` → 4 格、**8 个重复被去掉** |
| 同 seed retry / 不同 seed 新 run | 不同 seed 得到不同 `run_id`；每格独立 `attempt_id` |
| 状态计数闭合 | pass/cancel/timeout/blocked 四种场景 `report.closed()` 均为 True |
| 失败/取消保留部分证据 | 取消格 `partial=True`、job 记录 `cancel_requested`、job 目录保留 |
| 中止后无孤儿进程 | 取消与超时后 `process_alive(pid)` 均为 False；`reaped=True` |
| 预算 | 首格吃满 wall clock → `timeout=1, blocked=2`，blocked 均带 budget 理由 |

**真实回归**（`full_adder/all_combos` × seed 7,101）：`regression.json` 显示 `planned=2, duplicates_removed=0, closed=true`，两格 `state=passed`、run/attempt 身份互不相同、各自独立证据目录、第二格**构建缓存命中**（同 build key、不同 seed）。

**顺带解决**：深层证据树 + 生成文件长名触发 Windows 路径上限（`%Error: Can't write file`），新增 `--object-root` 把 Verilator 对象目录外置到短路径；回归目录同时缩短为 `.artifacts/rg/<stamp>/jNN`。

## 5. P4-05 重放与报告

**实现**：[report.py](tests/verification/project/backend/report.py)（规范化 JSON + JUnit XML + 脱敏 + flaky 规则）+ [replay.py](tests/verification/project/backend/replay.py)（结构化 replay spec + 工具链锁 + 签名比对）+ [replay CLI](tests/verification/project/runner/replay.py)。

**自检**（`backend/selftest_p4_05.py`，24 项全 PASS）：spec 不含时间戳/run/attempt 身份；数字被归一（`mismatch=1` 与 `mismatch=2` 同签名）；翻转判定可检出；工具链锁不匹配时报告 lock 差异；报告不含绝对路径；执行状态与覆盖分栏；JUnit 可解析且带 `type=code` 与归一签名；失败后重试通过 → `flaky=true`。

**真实重放**（注入缺陷 `sum_defect`）：`replay.py --attempt … --scenario sum_defect` → **`reproduced=true`**，期望与观测签名完全一致：`assert=FA-#;mismatch=#;uvm_error=SF_CHECK;uvm_error=SF_SCOREBOARD`；spec 与结果落在 `<attempt>/replay/`。

## 6. P4-06 CI 与发布基线

**实现**：[run_ci.py](tests/verification/project/runner/run_ci.py)（6 阶段：工具链锁 → 4 个契约自检 → 能力夹具 → 实例正例 → 实例缺陷 → 报告）+ 接入说明 [P4-CI.md](tests/verification/project/P4-CI.md)。

**实测**（smoke）：`.artifacts/ci/20261125T033136-smoke` → **13/13 阶段通过、exit 0**，产出 `ci-report.json`、`report.json`、`junit.xml`。
耗时基线：platform ~20 s、uart_link 313 s、full_adder 626 s。用例选择**按项目文档推导**（不写死实例名），新项目文件落下即被纳入。
`full` profile 覆盖两个项目的全部场景（本轮未整跑，属已知耗时项）。

## 7. P4-07 平台通用性与 G4

**实现**：[selftest_p4_07.py](tests/verification/project/backend/selftest_p4_07.py)（AST 级依赖扫描 + 足迹测量 + 无实例运行）。

**实测**：
- 平台核 16 个 Python 模块 + 2 个 SV 包中**无任何实例名**（跳过 docstring 与 `help=`，字符串字面量与标识符都检查）；
- 实例足迹：uart_link 7 文件/1818 行/16 场景/4 诱变体，full_adder 7 文件/1368 行/11 场景/3 诱变体，均以**项目文档**注册；
- 入口脚本均不写死实例名；混合分类报告按 case/test 隔离，计数闭合；
- 动态：**隐藏 UART 项目后 CI smoke 仍 exit 0**，随后项目文档已还原。

**G4 报告**：[G4-report.md](tests/verification/project/G4-report.md)（任务证据总表、两类 DUT 同一入口对照、新增设计清单、资源/性能基线、诚实边界）。

## 8. 状态

P4-01..P4-07 与 G4 均已完成并有实测证据。未做项（明确记录，不算完成）：
- `full` profile 未整跑（耗时约 2 小时）；
- 未实做"第三个设计"的端到端证据（只做了足迹审计 + 无 UART 运行 + 清单）。
