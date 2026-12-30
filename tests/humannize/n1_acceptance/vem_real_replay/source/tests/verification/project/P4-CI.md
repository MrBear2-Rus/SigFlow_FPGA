# 验证平台 CI 与接入说明（P4-06）

一条命令跑平台基线，产出机器可读报告。本文说明它需要什么、做什么、产出什么、如何接入
新环境与新设计。

## 1. 一条命令

```powershell
# 环境（会重置 ErrorActionPreference，之后必须设回 Continue）
. tests\verification\conformance\.artifacts\harness\env.ps1; $ErrorActionPreference='Continue'

python tests/verification/project/runner/run_ci.py --profile smoke
python tests/verification/project/runner/run_ci.py --profile full      # 全部场景，耗时长
```

退出码：`0` 全通过；`1` 有失败用例；`2` 环境不可用（`blocked`，不是失败）。

## 2. 需要什么（新环境可重建）

| 项 | 要求 | 来源 |
|---|---|---|
| Verilator | 5.052，`bin/verilator_bin.exe` | `SIGFLOW_VERILATOR_BIN`（锁定 SHA-256 记录在报告里） |
| Verilator root | 同版本安装根 | `SIGFLOW_VERILATOR_ROOT` |
| UVM | 2020.3.1，源码树 | `SIGFLOW_UVM_SRC`（git HEAD 作为 revision 记录） |
| C++ 编译器 | g++ 12.2.0（MinGW-w64 x86_64） | `CXX` |
| Python | 3.9+（只用标准库） | 运行 CI 的解释器 |

缺少任一项时 CI 报 `blocked` 并写明缺什么，不会假装通过。

## 3. 做什么（6 个阶段）

| 阶段 | 内容 | 失败判据 |
|---|---|---|
| 1 toolchain lock | 解析工具并记录版本/指纹 | 缺工具 → `blocked` |
| 2 contract self-tests | P4-02/03/04/05 四个自检（身份、产物、回归、重放） | 任一非 0 退出 |
| 3 capability fixtures | P3-01 SVA 能力矩阵、P3-04 代码覆盖审计 | 任一非 0 退出 |
| 4 instance smoke | 每个项目按文档推导选正例/干净例/负例（smoke 3 个/项目） | 任一层非 0 退出 |
| 5 instance defects | 同上：负例（预置缺陷）必须按预期被检出 | 检出缺失即失败 |
| 6 report | `ci-report.json` + `report.json` + `junit.xml` | — |

`--profile full` 把阶段 4/5 扩展为该项目的全部场景。

## 4. 产出

```
.artifacts/ci/<stamp>-<profile>/
  ci-report.json        # 阶段结果、工具链指纹、耗时基线、执行汇总
  report.json           # 规范化用例报告（执行状态与覆盖分栏）
  junit.xml             # CI 系统可直接消费
  selftest_p4_0X.py.log # 每个阶段的完整输出
  fixture-*.log
  project-<case>-<test>.log
  projects/<case>/<attempt>/...   # 每个场景的 result.json / 日志 / 波形
```

报告规则（P4-05）：不含绝对路径、不含 UUID/时间戳作为语义字段；执行状态与覆盖分开统计；
`flaky` 单独计数；失败带 `code` + 归一化签名。

## 5. 如何接入一个新设计

1. 放设计源文件与接口/组件包（不进 `backend/`、不进 `pkg/platform/`）；
2. 需要断言时加 `*_props.sv`，在 tb 顶层用 `bind` 挂载；
3. 写 `projects/<case>.verification.json`（`design` / `verification` / `tests` / `mutants`）；
4. 可选：覆盖义务文件、诱变体、验证计划文档；
5. 重新跑 CI —— 新的项目文档会被自动纳入，无需改 CI 脚本。

`selftest_p4_07.py` 会核对这一点：平台核不得出现实例名（AST 级扫描，跳过 docstring 与
`help=`），入口只接受 id。

## 6. 已知限制（写进报告，不隐藏）

- 单个 UVM 构建约 7 分钟、需 2–3 GB 内存 → `max_parallel=1`，串行；
- 默认 `-O3` 会 `cc1plus: out of memory`；`-O0` 撞 PE 段上限；CI 默认
  `--cxx-flags "-O1 -Wa,-mbig-obj"`（可用组合，随结果一起记录）；
- 证据目录过深会触发 Windows 路径上限 → 对象目录外置到 `.artifacts/obj`；
- `--coverage` 不能用于 UVM 构建 → UVM 实例用 covergroup 百分比而非 per-bin；
- 约束随机阻塞 → 覆盖闭环用定向 + seed 扫描。
