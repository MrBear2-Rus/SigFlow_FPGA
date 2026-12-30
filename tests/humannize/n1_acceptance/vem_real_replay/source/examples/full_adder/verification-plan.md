# full_adder 验证实例计划（P2-09，第二类别）

- 实例 ID：`full_adder`
- 设计类别：**组合逻辑**（3 输入全加器，无时钟、无复位）
- DUT：`examples/full_adder/src/full_adder.v`（未修改）
- 项目描述：[`projects/full_adder.verification.json`](../../tests/verification/project/projects/full_adder.verification.json)
- 组件包：`sf_fa_pkg`（依赖 `sf_platform_pkg`）
- 运行入口：`python tests/verification/project/runner/run_project.py --project full_adder`

## 1. 为什么选这类

它与 UART 在接口形态、时序、预言方式上完全不同：没有时钟与复位、DUT 是纯组合、观测发生在输入变化之后而不是时钟沿。用同一份描述格式、同一个加载器、同一个执行/报告入口把它跑通，才能证明接入机制是通用的，而不是把 UART 的特例包装成"框架"。

## 2. 结构与关键约定

| 组件 | 职责 | 关键点 |
|---|---|---|
| `fa_if` | `a/b/cin` 与 `sum/cout`；**没有** clock/reset | 不虚构时钟或复位 |
| `fa_item` | 输入 + 观测输出，两者都参与比较 | 输出错误即 mismatch |
| `fa_config` | `settle_ns`、`inject`；`settle_ns==0` 被显式拒绝 | 组合 DUT 必须给出稳定窗口 |
| `fa_model` | **显式真值表**（8 条 case），不是照抄 RTL 布尔式 | 模型独立于实现 |
| `fa_driver` | 施加输入→发布 applied→等 `settle_ns` | 期望来自激励 |
| `fa_monitor` | 轮询检测输入变化，稳定后采样输出 | 变化检测 + 稳定窗口 |
| `fa_scoreboard` | 用真值表把 applied 变成期望，再与观测按序匹配 | 复用 `sf_checker` |

序列按 **Gray 序**驱动 8 种组合（001→011→010→110→111→101→100→000），保证每一种组合都表现为一次可见的输入变化，包括第一次（初始态 000 放在最后）。

## 3. 需求追溯

| REQ | 来源 | 检查 | 场景 | 覆盖意图 |
|---|---|---|---|---|
| FA-REQ-001 | `full_adder.v:6` | 真值表 over `sum` | `all_combos` | COV-FA-SUM（8 组合） |
| FA-REQ-002 | `full_adder.v:7` | 真值表 over `cout` | `all_combos` | COV-FA-COUT（8 组合） |
| FA-REQ-003 | P2-05 验收 | `sf_checker.missing_count` | `inject_missing` | COV-FA-CHECK（丢失） |
| FA-REQ-004 | P2-05 验收 | `sf_checker.duplicate_count` | `inject_duplicate` | COV-FA-CHECK（重复） |
| FA-REQ-005 | P2-05 验收 | `flush_reset()` | `inject_reset` | COV-FA-CHECK（复位） |
| FA-REQ-006 | 预置缺陷 `full_adder_sum_defect.v` | mismatch | `sum_defect` | COV-FA-DEFECT（sum） |
| FA-REQ-007 | 预置缺陷 `full_adder_carry_defect.v` | mismatch | `carry_defect` | COV-FA-DEFECT（carry） |
| FA-REQ-008 | 预置缺陷 `full_adder_sum_or.sv` | FA-01 断言 + mismatch | `sum_or_defect` | COV-FA-DEFECT（sum-or） |

## 4. 场景清单

| 场景 ID | UVM test | 期望 | 完成条件 |
|---|---|---|---|
| `all_combos` | `fa_all_combos_test` | pass | 8 个期望、8 个匹配、scoreboard pass、`FA_COMBOS_PASS` |
| `two_agents` | `fa_two_agents_test` | pass | 配置给出 2 个 agent，各自 8/8 匹配且互不串扰，`FA_TWO_AGENT_PASS` |
| `passive` | `fa_passive_test` | pass | `drive_count==0`、`obs_count==0`、无期望，`FA_PASSIVE_PASS` |
| `inject_missing` | `fa_inject_missing_test` | verification_fail | `missing==1`、`matched==7`、checker 不通过，`FA_INJECT_MISSING_DETECTED` |
| `inject_duplicate` | `fa_inject_duplicate_test` | verification_fail | `duplicate==1`、`matched==8`、checker 不通过，`FA_INJECT_DUPLICATE_DETECTED` |
| `inject_reset` | `fa_inject_reset_test` | pass | `reset==1`、`missing==0`、`matched==7`，`FA_INJECT_RESET_CLEAN` |
| `sum_defect` | `fa_all_combos_test` | verification_fail | 预置 sum 缺陷被 mismatch 检出，`SF_CASE_FAIL` + `SF_SCOREBOARD` |
| `carry_defect` | `fa_all_combos_test` | verification_fail | 预置 carry 缺陷被 mismatch 检出，`SF_CASE_FAIL` + `SF_SCOREBOARD` |

两个预置缺陷各自只在一种输入组合上出错（sum：`a=1,b=0,cin=1`；carry：`a=1,b=1,cin=0`），因此"检出"必然是 scoreboard 的按值比对生效，而不是整体崩掉。

## 5. 配置

| 键 | 值 | 说明 |
|---|---|---|
| `num_agents` | 1（`two_agents` 场景覆盖为 2） | 拓扑来自配置，不改环境代码 |
| `active` | 1（`passive` 场景覆盖为 0） | 被动不驱动 |
| `settle_ns` | 1 | 组合输出稳定窗口 |
| `budget_ns` | 20000 | 场景预算 |

## 6. 证据

`tests/verification/project/.artifacts/full_adder/<attempt>/` 下有 `build_<n>.log`（nominal 与两个 mutant 各自构建）、`run_<场景>.log`、`result.json`、`run_manifest.json`。

## 7. 限制

- 只覆盖 3 输入单比特全加器；多位行波进位结构未建。
- 不做随机输入激励（8 组合穷举已完备），seed 目前不影响激励。
- 组合 DUT 无复位，因此 `inject_reset` 演示的是"检查器在观测边界收到 reset 事件"的策略，而不是 DUT 复位行为（DUT 复位由 UART 实例覆盖）。
