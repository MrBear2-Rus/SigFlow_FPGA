# P5 规划（调试、GUI 与复用验证）

目标：**等 Gemini 远程合并结束后做完 P5**（P5-01..P5-05 + G5）。

## 0. 前置状态（本轮实测）

| 检查 | 结果 |
|---|---|
| 合并状态 | `MERGE_HEAD`/`CHERRY_PICK_HEAD`/`REBASE_HEAD` 均不存在；HEAD 从 `ce952df` 前进到 **`b0b894e fix(virtual): pin toolchain and runtime for Explorer launches`** |
| 是否仍在写 | **是**：`main/virtual/VirtualProjectSessionBuilder.cpp`、`main/virtual/VirtualSessionController.cpp` 在本轮开始前 15 秒被修改 |
| 并发改动量 | 68 个已跟踪改动 + 157 个未跟踪条目（非本会话） |

结论：**写入阶段暂缓**。P5-02/03/04/05 要改 `main/`、`core/`、GUI，必须等 Gemini 收工，否则会互相覆盖。
本轮只做只读侦察 + 不与 Gemini 冲突的验证侧交付（P5-01 的关联契约与产出器都在 `tests/verification/`、
`contracts/` 下）。

## 1. 现有基础（只读侦察结论）

| 层 | 关键文件 | 已有能力 |
|---|---|---|
| 会话控制 | `core/src/eda-rtl-sim/SimulationSessionController.{h,cpp}` | 加载网表、即时求值、原子批量输入、force/release、watch 跟踪、`SimWaveSample` |
| 后端接口 | `core/src/eda-rtl-sim/ISimulationBackend.h` | `SetInput`/`ForceSignal`/`ReleaseSignal`/`ReadSignal`/`ListMemories`/`ReadMemorySlice`，Zhdl/Cxxrtl/Verilator 三种实现 |
| 时钟 | `core/src/eda-rtl-sim/ClockRegistry.{h,cpp}` | `AutoRegisterFromPorts`、`LevelAt`、**`CollectEdgesInWindow(tStart,tEnd)`** —— 周期控制与"不把 eval 次数当时钟周期"的底座 |
| 波形 | `tests/rtl_sim/rtl_p1_wave_tests.cpp`、`tests/plugins/eda_wave_vcd_smoke.cpp`、`tests/tracebridge/WavePerformanceCompareSmoke.cpp`、`WaveSessionSmoke.cpp` | 已有 VCD/波形读取与性能对比冒烟 |
| 调试关联 | `main/debug/`（DebugSession、CaptureDecoder、DebugMappingBuilder、DebugContract、DebugFingerprint、DiagnosticCatalog…） | 已有 debug 契约/映射/指纹/诊断目录（主要面向 tracebridge 硬件路径） |
| 验证侧 | `tests/verification/project/backend/`（P4） | 已能解析失败证据：assert_id、scoreboard scope、仿真时间、波形路径、revision 锁 |

## 2. 任务映射与计划

### P5-01 统一调试关联（本轮已开工，验证侧）

- **已做**：`contracts/verification/v1/debug-link.schema.json` + `backend/debuglink.py`
  —— 从一次 attempt 的失败证据生成关联记录：`source{file,line}`、`design/instance`、
  `signal`、`tick/unit`（仿真时间，单位 ps）、`uvm_component`、`transaction`、`wave{path,begin,end}`、
  `revision`（含 toolchain/工程 hash），并用 `failure_id` 串起来。
- **防串线**：每条关联都带 `revision.attempt_id` 与 `instance`，合并时若 revision 不同则拒绝（自检覆盖）。
- **待接**：把 `DebugSession`/`DebugMappingBuilder` 接到这些关联（要改 `main/debug`，等静默）。

### P5-02 FST 读取与查询基准

- **先验证现有路径**：跑 `tests/rtl_sim/rtl_p1_wave_tests`、`eda_wave_vcd_smoke`、`WavePerformanceCompareSmoke`，
  记录现有读取/索引行为（不新建读取器）。
- **基准**：首次索引、已有索引打开、query 的耗时与内存，冷/热分账，P99；用独立小夹具核对值与时间。
- **决策点**：只有在测量证明缺口时才立项 `sgidx`/SGW（PLAN 明确要求）。
- **风险**：需要产品构建（`cmake -S . -B build-*`），必须等 Gemini 不再占用构建目录。

### P5-03 Session 与调试能力

- **验证项**：按时间/时钟周期步进（用 `ClockRegistry.CollectEdgesInWindow` 证明是周期而非 eval 次数）、
  pause/resume、inspection、**deposit/force/release 分别验证**、多时钟与稀疏事件不丢。
- **checkpoint**：作为**独立 profile** 登记，明确"不是任意时间逆行"。
- **不支持项**：逐条在报告中明示（例如某后端不支持 deposit 时，必须报 unsupported 而不是静默降级）。
- **风险**：`core/src/eda-rtl-sim` 属产品核，需等静默。

### P5-04 Verification Center 与 UI 集成

- **前提**：P4-06 的稳定 API（`contracts/verification/v1` + `run_ci.py` 产出的 `report.json`/`junit.xml`）已就绪。
- **范围**：Test Explorer、UVM 报告、覆盖/断言视图、回归摘要；复用既有波形/Hierarchy/RTL 导航，**不改老波形路径**。
- **约束**：GUI 只调用稳定 API；后台任务无 GUI 也能跑；长查询不阻塞 UI。
- **风险**：GUI 代码量大且 Gemini 在改 `main/`，优先级放在"API + 视图数据源"，UI 控件本身按可行性推进。

### P5-05 组件库分发与接入体验

- **已有**：P4-07 已证明"新增实例只需组件/配置/注册"，并给出足迹（7 文件/约 1400–1800 行）。
- **待做**：组件清单与版本（组件包 + 断言包 + 项目模板）、依赖与升级指南、示例；由**独立接入者**按文档加一个配置或组件。
- **验收**：能发现/加载/运行组件；版本冲突有诊断；协议语义不泄露到核（P4-07 的 AST 扫描可复用）；不以复制整工程改名当复用。

## 3. 执行顺序与阻塞

1. 先做与产品树无关的部分：P5-01 契约+产出器（本轮）、P5-05 文档与模板（可在 `tests/verification/` 内做）。
2. 轮询 Gemini 是否收工（每轮开头检查：无写入 ≥ 30 分钟、HEAD 稳定、无合并中间态）。
3. 静默后按 P5-02 → P5-03 → P5-04 推进，每步留证据（基准数据、能力记录、报告）。
4. G5 报告在 P5-02..05 有证据后写，明确"第二 DUT（全加器）已通过 + UART 非必需"。

## 4. 本轮进度（只读侦察 + 非冲突交付）

### P5-01 统一调试关联（验证侧已完成）

| 交付 | 说明 |
|---|---|
| [contracts/verification/v1/debug-link.schema.json](contracts/verification/v1/debug-link.schema.json) | 关联契约：`failure_id`/`kind`/`revision`/`obligation`/`design`/`time{tick,unit}`/`uvm`/`wave{path,begin,end,complete}`/`evidence`/`confidence` |
| [backend/debuglink.py](tests/verification/project/backend/debuglink.py) | 从 attempt 日志生成关联：断言注册表 → source/instance/REQ；违反行 → tick(ps)；scoreboard 摘要 → 组件与计数；framing → 诊断；UVM_ERROR 行**折叠**进同一 scoreboard 关联并补 tick；无签名的失败也产出 `inferred` 关联 |
| [runner/debug_link.py](tests/verification/project/runner/debug_link.py) | `--attempt <dir> [--scenario id]` → `<attempt>/debug_links.json` |
| [selftest_p5_01.py](tests/verification/project/backend/selftest_p5_01.py) | **24 项全 PASS**（schema 校验、tick 带单位、波形完整度不臆造、跨 revision 合并被拒、未解析失败仍标 inferred） |

真实 attempt（`full_adder/20261125T030540.463716Z-71b4fdbc`）产出 **3 条关联**：
`FA-01 @6000 ps`（sva_violation，带波形）、`uvm_test_top.env.sb_0 @10000 ps`、`SF_CHECK @10000 ps`（均为 scoreboard_mismatch，见波形）。

**已知缺口（已收尾）**：scoreboard 关联原本 `design.instance` 为空。现在两个 tb 顶层在 time 0 发布
`SF_INSTANCE role=dut index=N name=… module=…`，`debuglink` 按 scope 里的 `agent_N|sb_N` 索引配对，
单实例时直接归到该实例（标 `derived`/`inferred`）。实测：`full_adder/20261125T044319.026025Z-cca1a60a`
的 scoreboard 关联现在带着 **`inst=dut_0 module=full_adder`**，断言关联 `FA-01 @6000 ps` 带波形；
`selftest_p5_01.py` 已加入该断言并通过。

### P5-05 组件库分发与接入体验（验证侧已完成大部分）

| 交付 | 说明 |
|---|---|
| [components/registry.json](tests/verification/project/components/registry.json) | 平台 + 两个协议组件的版本/路径/文件/依赖/产出，外加 `externals`（uvm/verilator）与实例登记 |
| [backend/components.py](tests/verification/project/backend/components.py) | 发现、semver 解析（`^`/`~`/精确）、依赖冲突诊断（列出双方与覆盖者）、未知组件提示已有项、实例与项目文档一致性校验、核心泄漏审计 |
| [components/COMPONENT-TEMPLATE.md](tests/verification/project/components/COMPONENT-TEMPLATE.md) | 独立接入者清单：要哪些文件、项目 JSON 字段、`bind` 接入、6 步自检、禁止事项 |
| [selftest_p5_05.py](tests/verification/project/backend/selftest_p5_05.py) | **全 PASS**（发现/版本/冲突/未知项/实例引用/核心无协议名/模板要素） |

**待补**（属 P5-05 收尾）：由"独立接入者"按模板真的加一个配置或组件并跑通——需要一个新实例的端到端证据
（约 7 文件 + 一次 UVM 构建），放在 Gemini 收工后做。

**已完成的接入者路径（配置型）**：新增 [full_adder_sweep.verification.json](tests/verification/project/projects/full_adder_sweep.verification.json)
——同一设计、同一组件，**只加一个项目文档**（无新 SV、无核心改动），登记在注册表 `instances[]`（标注
`variant: configuration-only`）。实测：

| 检查 | 结果 |
|---|---|
| 被 runner 发现 | `run_project.py --list` 出现 `full_adder_sweep`（2 个场景） |
| 直接运行 | `.artifacts/full_adder_sweep/20261125T045243.295554Z-39dc59fc` → **PASS 2/2**，且**构建缓存命中**（与 full_adder 同一 build key） |
| 注册表校验 | `selftest_p5_05.py` 断言：变体复用同一组件与同一设计源、`variant` 已标注 |
| 首次踩坑 | 最初漏了 `num_agents=2`，`fa_two_agents_test` 如实报 `SF_CHECK` 失败——说明配置型实例的错误会被检出而不是被吞掉 |

**仍待补**：新建**组件**（含 SV 文件）的端到端证据，等产品树静默后做（需要一次 UVM 构建）。

### P5-02 FST/波形读取与查询基准（已开工：先测现有路径）

**第一步：跑现有产品测试，不新建读取器。** `build-local/rtl_p1_wave_tests.exe`（11/24 17:01 构建）13 项检查全 PASS，
其中已含现有查询路径的实测：`LiveTraceStore per-signal Query returns exact 100 records`、
`ValueAtTick binary-search succeeds`、`binary-search query fast (<50ms, got 4us)`、时间旅行观测、`BackwardImpactCone` 剪枝。

**第二步：独立基准**（[tests/verification/p5/wave_bench.cpp](tests/verification/p5/wave_bench.cpp)，直接 g++ 编译
`core/src/eda-virtual-board/LiveTraceStore.cpp`，**不改产品 CMake**）。夹具可手算：信号 s 在 tick `i*10` 的值为
`(s*32+i)&0xFF` 的 8 位串，基准同时校验 `ValueAtTick` 的值与 `Query` 窗口的条数与边界。

| 规模 | 记录数 | 冷（append+commit+seal） | Query p50 / p99 | ValueAtTick p50 / p99 | 正确性 |
|---|---|---|---|---|---|
| 8×20k | 160,000 | 211 ms（1.32 µs/rec） | 0.90 / 1.90 µs | 12.60 / 36.20 µs | PASS |
| 8×100k | 800,000 | 4,543 ms（5.68 µs/rec） | 1.70 / 6.10 µs | 117.50 / 387.10 µs | PASS |
| 16×50k | 800,000 | 4,539 ms（5.67 µs/rec） | 1.70 / 4.60 µs | 59.20 / 184.30 µs | PASS |

证据：`.artifacts/p5/wave-bench/bench_*.json`。

**读数（诚实）**：
1. **Query 几乎不随规模变化**（0.9→1.7 µs），是按 chunk 的页式读取，现有路径够用；
2. **ValueAtTick 随"每信号深度"恶化**：同 800k 记录，8×100k 时 p99 387 µs，16×50k 时 184 µs ⇒ 单信号事件越多越慢；
3. **冷建（commit+seal）是主要成本**且超线性：5× 记录 → 21× 时间（1.32→5.68 µs/rec），2M 记录预估 >10 s；
4. 8×100k 与 16×50k 的冷时间几乎相同 ⇒ 冷成本**按总记录数**而非信号数计。

**内存（峰值工作集，含 store 与进程）**：160k 记录 39 MB（258 B/rec）；800k 记录 170–171 MB（224 B/rec，8×100k 与
16×50k 相同 ⇒ 按记录数计）。

**格式核对（独立夹具）**：[wave_format_check.cpp](tests/verification/p5/wave_format_check.cpp) 自写 VCD 夹具
（clk 每 10 ns 翻转、bus 在 25/50 ns 变化、timescale 1ns），用产品 `VcdWaveformBackend` 打开并核对：
2 个信号、timescale `1ns`、时间范围 `[0,50]`、7 个 `ValueAt` 全部与手写值一致、`Query` 窗口条数与时间序正确
（**23/23 PASS**，`.artifacts/p5/wave-format/wave_format_check.log`）。

**FST 结论（重要）**：产品代码里 **没有任何 FST 解析器**——只有 `InnerPlugin/eda-wave-vcd`（`VcdWaveformBackend`）。
但 UI 与网关**接受 `.fst`**：`TraceViewPanel.cpp:901` 文件对话框过滤 `*.vcd;*.fst`、`GatewayServer.cpp:433` 允许
`.fst`、`ArtifactService.cpp:56` 映射 `application/fst`。实测把假 `.fst`/`.lxt` 交给该后端：**被拒绝且报错明确**
（`Invalid or unsupported VCD: …`），**且不残留半成品信号**（`clear()` 先执行）。即：不会静默错读，但
"UI 可选 FST、引擎不解析"是真实缺口，记为 `CAPABILITY format.fst unsupported`。

**2M 记录规模（本轮补测，**触发了我自己定的阈值**）**：8 信号 × 250k = 2,000,000 记录 →
冷建 **35.7 s**（16.9 µs/rec）、Query p99 **21.7 µs**、**ValueAtTick p99 2038 µs（2.0 ms）**、峰值内存 **418 MB**（219 B/rec）。
证据：`.artifacts/p5/wave-bench/bench_8x250000.json`。

**新增第三个组件（P5-05 收口）**：`pkg/parity/` 从零实现一个 **8 位奇偶校验 + 选通** 的 UVM 组件
（`parity_if.sv`、`parity_props.sv`、`sf_parity_pkg.sv` 共 10 个类、`rtl/sf_parity_link.sv`、
`rtl/sf_parity_link_even_defect.sv` 诱变体、`tb/tb_parity_top.sv`），并在注册表登记 `parity` 组件与
`parity_link` 实例。实测（均为真实 UVM 构建 + 仿真）：

| 场景 | 结果 |
|---|---|
| `sweep_512`（正例，256 data × en） | `SF_SCOREBOARD matched=512 mismatch=0 missing=0`，`PARITY_SWEEP_PASS`，覆盖 `parity.cg_parity` **100%（9 bin）** |
| `inject_missing`（环境故障 negative） | `SF_DIAG kind=inject_missing` → `missing=1`、`pass=0`，按 `expect=verification_fail` 通过 |
| `parity_even_defect`（RTL 诱变，极性翻转） | `SF_ASSERT_VIOLATION assert_id=PA-01 ... time=3000`，按 `expect=verification_fail` 通过 |

过程中修掉的两个真问题（都已留在组件注释里）：驱动器与监视器在同一时步竞争导致**整体错位一帧**
（驱动改为 `settle_ns + 1` 保持），以及监视器 `last_*` 初值等于第 1 个激励导致**首个激励被吞**
（加 `first_seen`）。

**决策（更新）**：
- ≤800k 记录：冷建 ≤4.6 s、ValueAtTick p99 ≤0.39 ms → **不需要索引**；
- **≥2M 记录：冷建 35.7 s > 15 s 阈值，触发条件已满足** → 对 2M 级 trace，"首次索引即构建"不可接受，
  应立项**增量/sealed-chunk 冷建**或 `sgidx` 索引（优先降低冷建，而不是优化 query——query 一直很好）；
- ValueAtTick 的退化随"单信号深度"走（800k/100k 深度 = 387 µs；2M/250k 深度 = 2.0 ms），
  仍 < 16 ms 帧预算，但不是"可忽略"。

**既有面板侧读取路径的旁证**：`tracebridge_wave_session_smoke.exe` → `TraceBridge wave session PASS`；
`rtl_p1_wave_tests.exe` 13 项 PASS（含 `ValueAtTick` 二分、时间旅行观测、`BackwardImpactCone` 剪枝）。
这两者覆盖的是波形栈本身；面板的 `OpenTrace/JumpToTime` 由 headless 面板测试覆盖（见 P5-04）。

### P5-03 Session 与调试能力（已实测）

产品树静默 39 分钟、HEAD 稳定后进入产品侧。**不改产品 CMake、不写产品构建目录**：新增独立检查程序
[session_debug_check.cpp](tests/verification/p5/session_debug_check.cpp)，用 [build_session_debug.ps1](tests/verification/p5/build_session_debug.ps1)
直接链接 `build-local` 的预构建静态库（含 include 目录与运行 DLL 复制）。

11 项能力实测（`.artifacts/p5/session/session_debug_check.log`，**SUMMARY PASS failures=0**）：

| 完成条件 | 证据 |
|---|---|
| 不把 eval 次数冒充时钟周期 | `StepClockCycles(clk,1)` → 时间 +10000 ps；`(clk,5)` → +50000 ps；并记录计数器原值 `deltaCycles=0 totalCycles=6 evaluatedCells=0`，周期数由**时间**确认而非 `evaluatedCells` |
| 多时钟各自周期 | `clk`=10 ns、`clk2`=25 ns；`StepClockCycles(clk2,2)` → +50000 ps（不是 2×10 ns） |
| 时间步进是另一种单位 | `StepTimePs(12345)` → 精确 +12345 ps，非整周期 |
| deposit 与 force 不同 | 驱动 `din=0x11` → `q=0x11`；`ForceSignalAndEval(0xAA)` 后驱动 `0x33` 仍读到 `0xAA` |
| release 独立 | `ReleaseSignalAndEval` 后驱动 `0x55` 生效 |
| 稀疏事件不丢 | `tick` 低 100 周期 `slow=0`；`tick` 高 3 周期后 `slow=3`（按周期而非按求值），且旧时刻值 `ReadSignalAtTime(slow, t_low)` 仍可读 |
| **不支持项明示** | `CAPABILITY pause_resume unsupported`（header 无 Pause/Resume）、`CAPABILITY checkpoint unsupported`（无 checkpoint API；`ReadSignalAtTime` 是录制回放，**不是任意时间逆行**） |

### P5-04 Verification Center（已交付稳定数据源，UI 面未做）

[backend/viewmodel.py](tests/verification/project/backend/viewmodel.py) 从 `.artifacts` + `projects/` 生成
`sigflow.verification-center.v1` 视图模型：`projects`（含 29 个测试与期望/标记）、`runs`（每个 case 的最新
attempt，含 verdict/cache/stage/覆盖/波形）、`coverage`、`failures`（P5-01 的 debug links）、`regression`、`ci`。
**headless 可跑**（本条就是无 GUI 执行）：`.artifacts/p5/view-model.json`，实测 `projects=3, tests=29,
attempts=5, failures=4, ci=14/14, regression planned=2 closed=true`。

**UI 面板已落地（本轮）**：`main/verification/VerificationCenterPanel.{h,cpp}`（读 view-model，含 case/test/state/
coverage/failure 列 + 失败详情：kind/checker/instance/tick/wave/confidence）。接入方式（**产品树改动，共 4 处**）：

| 文件 | 改动 |
|---|---|
| `CMakeLists.txt` | `target_sources(sigflow PRIVATE …)` 末尾追加 `main/verification/VerificationCenterPanel.cpp` |
| `main/MainFrame.h` | include 面板头 + 成员 `m_verificationCenterPanel` |
| `main/MainFrame.cpp` | `bottomNotebook->AddPage(m_verificationCenterPanel, "验证中心")` |
| `main/verification/*` | 新面板（新增文件） |

**已验证**：`cmake --build build-local --target sigflow` → `VerificationCenterPanel.cpp.obj` 编译 + `sigflow.exe` 链接成功
（BUILD_EXIT=0）；真实启动探测 `alive_after_10s=True`、无 stderr 错误。

**运行时验证（已做，非仅编译）**：产品启动先进入 `ProjectStartWindow`，`MainFrame` 要打开项目才创建，
因此新增 headless 构造测试 [verification_center_check.cpp](tests/verification/p5/verification_center_check.cpp)
（[build 脚本](tests/verification/p5/build_verification_center_check.ps1)），用真实 wxApp 构造**同一个面板源文件**并断言：

```
PASS the panel loads the view model            PASS coverage values reach the panel
PASS the panel produced rows (got 8)           PASS a failure row carries tick/instance detail (P5-01 links)
PASS the panel reports failures (got 4)         PASS a missing view model fails the load
PASS the status text says the model was loaded  PASS a missing view model produces no rows
                                               PASS a missing view model reports why
SUMMARY PASS failures=0
```

侧车记录（面板写在模型旁，GUI 无控制台）：`{"rows": 8, "failures": 4, "min_coverage": 100, "status": "loaded …"}`。
证据：`.artifacts/p5/panel/verification_center_check.log`。

**测试抓到的真缺陷（已修）**：面板最初用 nlohmann `.value()` 读字段，视图模型里 `wave.path` 等为 `null` 时
会抛 `json type_error.302`（进程终止）。改为 `Str()/Bool()` 安全取值后通过；另外"覆盖列"最初只算了全局最小值
却没写进每行，现按**该行最弱 covergroup**取值（避免一行绿掩盖缺口）。

**老波形路径**：未改动（`TraceViewPanel` 与 `m_wavePanel` 的 AddPage 保持原样）。

**界面内运行（本轮补做）**：面板加「运行选中用例」按钮，`wxEXEC_ASYNC` 异步启动 `run_project.py`，
不阻塞 UI；命令由纯函数 `RunCommandFor(row)` 构造（headless 测试断言含 `--project/--test/--cxx-flags`，
越界行拒绝）。headless 测试现为 **14/14 PASS**（`.artifacts/p5/panel/verification_center_check.log`）。

### 阻塞项（会话约束，不是技术问题）

- P5-02/03/04 需改 `core/`、`main/`、GUI 并构建设备树；`main/virtual/*` 在 12:35:15–19 仍被 Gemini 改写，
  HEAD 截至本轮为 `b0b894e`。为不覆盖对方工作，本轮未改产品树。
- 下一轮开头继续轮询：**无写入 ≥30 分钟 + HEAD 稳定 + 无合并中间态** 即开始 P5-02。

## 5. 诚实边界（先声明）

- P5-04 若因 Gemini 持续占用 `main/` 或 GUI 构建过重而无法完整交付，将只交付"稳定 API + 视图数据源"，
  并在 G5 报告里明确哪些 UI 面未做，不用截图或占位替代。
- P5-02 的自研索引（sgidx）只有在基准证明缺口后才立项；本轮不做。
