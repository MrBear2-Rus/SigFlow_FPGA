# G5 报告：在 SigFlow 中查测试、运行、失败定位与覆盖缺口

## 0. 结论先说

| G5 要求 | 状态 | 证据类型 |
|---|---|---|
| 查测试（有哪些用例、期望是什么） | ✅ | 面板运行测试 + `projects/*.json` + `view-model.json` |
| 运行（跑一个/一批用例） | ✅ 工具链级；⚠️ **GUI 内一键运行未接入** | CLI 实测 + CI smoke 14/14 |
| 失败定位（跳到源码/实例/时间/波形） | ✅ | P5-01 debug links + 面板失败详情列（headless 断言通过） |
| 覆盖缺口查看 | ✅ | 面板覆盖列（取最弱 covergroup）+ P3/P4 覆盖证据 |
| 验证基础设施通过**第二 DUT**，不绑定 UART | ✅ | 全加器独立项目 + 无 UART 运行 CI 仍 exit 0 |

"运行"已接入界面（本轮补做）：面板新增「运行选中用例」按钮，点选一行即由 `wxEXEC_ASYNC` 异步启动
`run_project.py`（带 `--project/--test/--seed/--prune-objects/--cxx-flags`），**不阻塞 UI 线程**，子进程自己写
证据，点「刷新」重新读取视图模型。命令构造是纯函数（`RunCommandFor`），已由 headless 测试断言；异步启动对
越界/无目标行会拒绝。

**失败→波形**：面板新增「跳到波形」按钮与双击激活。`TraceViewPanel::JumpToTime()` 是新加的公开入口，
面板通过 `SetWaveJump` 回调让宿主（MainFrame）打开该失败行的波形并定位到失败 tick（实测 tick=6000 ps）；
无宿主或越界时明确拒绝。**仍未做**：Hierarchy/原理图导航（只接了波形）。

**视觉证据**：`verification_center_check` 在设置 `SIGFLOW_PANEL_PNG` 时会显示真实 wx 框架并把面板
渲染成 PNG（`.artifacts/p5/panel-real.png`）：可见 `regression: planned=2 closed=yes | ci: 48/48 stages (full)`
以及 `full_adder`/`parity_link` 的失败行、`FA-01` 链接与 coverage 列。另有 `gui_probe.ps1` 启动真实
`sigflow.exe` 并抓到启动窗（UIA 可见 Start/New Project/Open Project/Exit）。

**仍存边界**：**产品进程内**的"打开项目 → 切到验证中心"仍需要人工点一次（wx 按钮不支持 UIA Invoke，
坐标点击受 DPI 影响）；面板本身不弹结果，运行结果仍以 `.artifacts` 与视图模型呈现。

## 1. 四条旅程（用户视角）

### 旅程一：查测试

| 步骤 | 工具/界面 | 实测证据 |
|---|---|---|
| 看到有哪些实例与用例 | 「验证中心」面板（列出 case/test/state/coverage/failure） | headless 面板测试：`rows=8`（3 个实例、29 个测试的聚合视图） |
| 看到每个用例的期望（正例/注入缺陷） | `projects/*.verification.json` 的 `tests[].expect` | `run_project.py --list` 输出含 `expect`；CI 用同一字段推导选择 |
| 机器可读的同一份数据 | `.artifacts/p5/view-model.json`（`sigflow.verification-center.v1`） | `viewmodel.py` 产出，`projects=3 tests=29 attempts=5 failures=4` |

### 旅程二：运行

| 步骤 | 命令 | 实测证据 |
|---|---|---|
| 跑单个用例 | `run_project.py --project full_adder --test all_combos --seed 7` | PASS；缓存命中时 1 s（miss 时约 7 min 构建） |
| 跑一批（矩阵/种子） | `run_regression.py --project full_adder --test all_combos --seeds 7,101` | `planned=2, closed=true`，两格 passed、身份互异 |
| 跑平台基线 | `run_ci.py --profile smoke` | **14/14 阶段通过、exit 0**，产出 `ci-report.json`/`report.json`/`junit.xml` |

### 旅程三：失败定位

| 步骤 | 数据 | 实测证据 |
|---|---|---|
| 找到失败的 checker 与 REQ | `debug_links.json` 的 `obligation{checker,req_id,source_file}` | `FA-01 → FA-REQ-001 → examples/full_adder/src/full_adder.v` |
| 定位到设计实例 | `design{instance,module}` | tb 发布 `SF_INSTANCE`，面板/链接显示 `inst=dut_0 module=full_adder` |
| 定位到时间与波形区间 | `time{tick,unit}` + `wave{path,begin,end,complete}` | `FA-01 @6000 ps`，波形存在且完整 |
| 交易/组件上下文 | `uvm{component,transaction}` | `uvm_test_top.env.sb_0`，`count=1 matched=7` |
| 一键重现同一失败 | `replay.py --attempt … --scenario sum_defect` | **`reproduced=true`**，签名 `assert=FA-#;mismatch=#;uvm_error=SF_CHECK;uvm_error=SF_SCOREBOARD` |
| 界面里看到这些 | 面板选中失败行 → 详情区显示 kind/checker/instance/tick/wave/confidence | headless 断言 `FAIL row carries tick/instance detail` **PASS** |

### 旅程四：覆盖缺口

| 步骤 | 数据 | 实测证据 |
|---|---|---|
| 看每个用例的覆盖 | 面板覆盖列 = 该行**最弱** covergroup | headless 断言 `coverage values reach the panel` **PASS** |
| 看缺口与未覆盖原因 | `fixtures/p3-05-closure/coverage_obligations.json` + `check_coverage_closure.py` | 闭合 18/18；缺口记录 11/18 并带豁免理由 |
| 覆盖与执行状态分开统计 | `report.json` 的 `execution` 与 `coverage` 两栏 | P4-05 自检断言"分栏" |

## 2. 第二 DUT 的证据（不绑定 UART）

| 检查 | 结果 |
|---|---|
| 全加器独立项目（组合类，与 UART 时序类不同） | `projects/full_adder.verification.json`，11 场景，10/10 通过 + 3/3 预置缺陷检出 |
| 平台核不含 UART 语义 | `selftest_p4_07.py` AST 扫描：16 Python 模块 + 2 SV 包无实例名 |
| **移除 UART 后仍能跑另一类** | 隐藏 `uart_link.verification.json` 后 `run_ci.py --profile smoke` **exit 0** |
| 新增实例只加配置 | `full_adder_sweep`：一条新项目文档、零 SV、零核心改动 → PASS 2/2，CI 自动纳入（14/14） |

## 3. 组件与接入（P5-05）

| 能力 | 证据 |
|---|---|
| 组件发现/版本 | `components/registry.json` + `components.py`；semver（`^`/`~`/精确） |
| 版本冲突诊断 | `version conflict: platform ^2.0.0 requested, 1.0.0 installed (covered by uart, full_adder)` |
| 未知组件诊断 | `unknown component 'spi' (known: full_adder, uart)` |
| 协议语义不泄露 | 核心泄漏审计（跳过 docstring/`help=`）0 命中 |
| 接入清单 | `components/COMPONENT-TEMPLATE.md`（6 步自检 + 禁止事项） |
| 复不用"复制整工程" | 配置型实例 = 1 个 JSON；新实例足迹 7 文件/1368–1818 行（按需） |

## 4. 未做与限制（不隐藏）

1. **GUI 内运行**：面板只读，没有"选中即跑"按钮；运行在 CLI（`run_project/run_regression/run_ci`）。
2. **新建组件（含新 SV）**：文档与足迹已给，但本轮没有从零写一个全新协议组件并跑通——只有"配置型实例"的
   端到端证据。若要严格的"新组件"证据，需要约 7 文件 + 一次 UVM 构建（7 分钟/次，本机内存需 ≥8 GB 空闲）。
3. **面板运行时**只验证了 headless 构造（真实面板源码 + wxApp + 真实视图模型），没有截图；产品内"打开项目后
   看到验证中心页"这一步依赖人工或未来的 MainFrame 冒烟测试。
4. **P5-02 的索引结论**基于 LiveTraceStore 基准（160k/800k 记录），未覆盖 2M+ 记录；触发条件已写入 `P5-plan.md`。

## 5. 复现

```powershell
. tests\verification\conformance\.artifacts\harness\env.ps1; $ErrorActionPreference='Continue'

# 视图模型（查测试 / 运行结果 / 覆盖 / 失败关联）
python tests/verification/project/backend/viewmodel.py --out tests/verification/project/.artifacts/p5/view-model.json

# 面板运行时验证（真实面板源码 + wxApp）
powershell -File tests/verification/p5/build_verification_center_check.ps1
tests\verification\p5\bin\verification_center_check.exe tests\verification\project\.artifacts\p5\view-model.json

# 失败定位与重放
python tests/verification/project/runner/debug_link.py --attempt tests/verification/project/.artifacts/full_adder/<attempt>
python tests/verification/project/runner/replay.py --attempt tests/verification/project/.artifacts/full_adder/<attempt> --scenario sum_defect --cxx-flags "-O1 -Wa,-mbig-obj"

# 平台基线
python tests/verification/project/runner/run_ci.py --profile smoke
```
