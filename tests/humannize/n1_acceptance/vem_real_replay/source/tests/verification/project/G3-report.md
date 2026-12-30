# G3 报告：SV/UVM 环境检查能力证明（P3）

本报告回答 G3 的问题：**这套环境是否具备检查能力，而不是只会生成激励的 TB**；并把 P3-01..P3-07
的结论、证据与缺口一次列清。所有数字都来自可重放的 attempt，路径形如
`tests/verification/project/.artifacts/<case>/<attempt>/`。

- 工具：Verilator 5.052（`bin/verilator_bin.exe`，SHA-256 `829A1DDC…9184`）、g++ 12.2.0、
  UVM 2020.3.1（`78c06547…1544`）、`-DUVM_NO_DPI --binary --timing -Wno-fatal`
- 两个 DUT 类：UART（时序类，`rtl/debug/sf_uart_link.sv`）与全加器（组合类，`examples/full_adder/src/full_adder.v`）
- RTL、`tests/CMakeLists.txt`、`task.md` 本次未修改；所有改动都在 `tests/verification/project/` 与
  `examples/*/verification-plan.md`

## 1. 结论摘要

| 能力 | 状态 | 关键证据 |
|---|---|---|
| SVA 语义能力（正/负行为） | 12 个构造中 **11 个 claimed**，1 个 UNCLAIMED，1 个 rejected | `p3-01-sva/20261124T031536.111866Z-dd608c53` |
| 断言绑定并可检出缺陷（两类 DUT 同一机制） | 4+2 条性质，`bind` 挂载，干净 run 0 违例 | `uart_link/20261124T143913.292286Z-5d9aff21`、`full_adder/20261124T052351.222016Z-ec8d31fb` |
| 功能覆盖（covergroup） | UART 18 bins / FA 10 bins，可达 100% | `uart_link/20261124T083523.332339Z-d1595612` |
| 代码覆盖工具链 | `--coverage` 可用但**不能**用于 UVM 构建 | `p3-04-coverage/20261124T042838.338247Z-58ad3a41` |
| 覆盖闭环（gap → 定向 → 100%） | random-only 61.11% → directed/复现 **100%** | `coverage_closure_uart_cg_uart.json` |
| 跨类缺陷矩阵 | **7/7 检出**，两类各 ≥2，签名互不重复 | `fixtures/p3-06-defects/defect_registry.json` |
| 只有激励没有检查？ | **否**：6 个缺陷由断言/框架检查器检出，其中 2 个记分板完全没看到 | 见 §4 |

## 2. REQ → test/seed → checker → bin → 证据

### UART（时序类）

| REQ | 场景 / seed | 检查器 | 覆盖 bin | 证据 |
|---|---|---|---|---|
| UART-REQ-001 | `tx_single`（byte 0xA5，seed 11） | 独立串行解码器 + `SF_SCOREBOARD.tx`；断言 UA-01（空闲高） | `cp_dir.tx`、`cp_class.other` | `20261124T143210` PASS |
| UART-REQ-002 | `rx_single`（0x3C） | `SF_SCOREBOARD.rx`；断言 UA-03（停止位为高才发 valid） | `cp_dir.rx` | `20261124T143210` PASS |
| UART-REQ-003 | `duplex` | 两个方向各自 checker，禁止交叉匹配 | `cp_dir.tx/rx` 交叉 | `20261124T143210` PASS |
| UART-REQ-004 | `back_to_back`（3 帧） | 按序匹配，无丢失/重复 | `cp_class` 多类 | `20261124T143210` PASS |
| UART-REQ-005 | `reset_mid_frame` | `flush_reset()` 后无假 missing；断言 UA-04（异步复位清 busy，**不加** disable iff） | — | `20261124T143210` PASS |
| UART-REQ-006 | `busy_stuck_defect` | 断言 UA-02（接受的 start 下一拍必须 busy） | — | `20261124T141716`（`UA-02=1`） |

### 全加器（组合类）

| REQ | 场景 / seed | 检查器 | 覆盖 bin | 证据 |
|---|---|---|---|---|
| FA-REQ-001 | `all_combos`（8 组合 Gray 序，seed 7） | 真值表记分板 + 断言 FA-01（`{cout,sum}==a+b+cin`） | `cp_combo` 8 bins | `20261124T052351` PASS，`100.00%` |
| FA-REQ-002 | `all_combos` | 断言 FA-02（`$countones>=2` → cout） | `cp_cout` 2 bins | 同上 |
| FA-REQ-003/004/005 | `inject_missing` / `inject_duplicate` / `inject_reset` | `sf_checker` 的 missing/duplicate/reset 计数 | — | `20261124T052351` PASS |
| FA-REQ-006/007/008 | `sum_defect` / `carry_defect` / `sum_or_defect` | FA-01/FA-02 + 记分板 | — | `20261124T092318` 3/3 |

## 3. SVA 缺口（不以关闭断言掩盖）

- `--assert` 始终开启；干净场景下 `SF_ASSERT_SUMMARY total=0`（UART/FA 均如此），说明性质在合法设计上静默。
- 12 个构造中 **11 个**有"满足静默 + 违反恰好触发一次"的双向证据（`sva_capability.json` 的 `claimed`）。
- **`within` 记为 UNCLAIMED**：满足时静默，但违反激励未触发，行为未建立，因此任何实例性质都不使用它。
- **`strong(...)` 记为 rejected**：`%Error-UNSUPPORTED: Unsupported: strong property in assert`，属硬编译错误，不是静默丢弃。
- 三条方法论发现也写进能力记录：`assert property(...)` 缺 `else` 会把动作块放进 PASS 分支（首版夹具因此把 200+ 次成功报成失败）；`disable iff` 对非复位变量不可信（探针漏放过一次违例，窗口改用信号通道/活动前提门控）；空闲时不匹配的序列算子（`throughout`）会被报成失败，必须加活动前提。

## 4. 缺陷矩阵：7/7 检出，签名互不重复

| Id | 机制 | 检出者 | 观测签名 |
|---|---|---|---|
| UA-D1 | 空闲电平不是高 | 断言 UA-01 | `UA-01=30, total=30, distinct=1`；**记分板仍 pass** |
| UA-D2 | 数据位 MSB 先发 | tx 记分板 | `matched=0 mismatch=1`（0x96 被重组成 0x69） |
| UA-D3 | 停止位恒低 | 监视器成帧检查 | `SF_DIAG kind=uart_framing_error raw=0x14a` + `SF_FRAMING_ERRORS count=1` + `missing=1` |
| UA-D4 | `tx_busy` 恒 0 | 断言 UA-02 | `UA-02=1, distinct=2`；**记分板仍 pass** |
| FA-D1 | 单组合 sum 错 | FA-01 + 记分板 | `FA-01=1, FA-02=0`，`mismatch=1` |
| FA-D2 | `11*` 行 carry 错 | FA-01 + FA-02 + 记分板 | `FA-01=2, FA-02=2`，`mismatch=2` |
| FA-D3 | sum 用 OR 代替 XOR | FA-01 + 记分板 | `FA-01=3, FA-02=0`，`mismatch=3` |

三个加法器缺陷的机制与签名两两不同；UA-D1/UA-D4 **只有断言能看见**，这正是"检查能力"的直接证据。
本集合**不**外推为"任意 bug 都能检出"。

此外，矩阵跑出两个真实盲点并已修正（记录在 `defect_registry.json.blind_spots_found`）：
0xA5 位序对称导致 UA-D2 首轮不可见；成帧非法的字节曾被当作有效观测发布导致 UA-D3 首轮不可见。

## 5. 错误分类（功能 / UVM 兼容 / 环境 / 未知）

| 类型 | 实例 | 判据 |
|---|---|---|
| **功能错误** | 7 个预置缺陷；`SF_SCOREBOARD` 的 mismatch/missing/duplicate；`SF_ASSERT_VIOLATION`；`SF_FRAMING_ERRORS` | 由检查器在合法激励下报告，且同场景的干净设计通过 |
| **UVM 兼容错误** | `UVM_FATAL [SF_CONFIG]`（非法 divider/未知 inject 被拒）、`UVM_FATAL [SF_VIF]`（虚接口缺失）；UVM 2020.3.1 需 `-DUVM_NO_DPI`；`$urandom(seed)` 在 UVM 内不可复现（P1-08） | 由框架拒绝路径或平台受限项产生，RTL 无关 |
| **环境错误** | `cc1plus: out of memory`（RAM 不足，本次 2.8 GB 空闲时复现）；`Vtb_*_vm_classes_Slow_0.o: file too big`（`--coverage` 撞 MinGW PE 段上限）；`verilator_coverage`（Perl）缺 `Pod/Usage.pm`；`+verilator+seed=11` 参数形式错误（应为 `+verilator+seed+11`） | 与设计行为无关；修的是构建/命令行，不是断言 |
| **未知** | `within` 的违反行为；约束 `randomize()` 是否可在别的工具链恢复；UVM 构建能否获得 per-bin 覆盖记录 | 已登记为 UNCLAIMED/阻塞项，未用缩小分母或关闭断言"解决" |

## 6. 覆盖闭环（P3-05）

| 扫掠 | 样本 | 18 bins 覆盖 |
|---|---|---|
| `coverage_sweep_random`（seed 11，纯随机） | 32 | 61.11%（11/18，**gap 7**） |
| `coverage_sweep_directed`（seed 11，+ 边界前缀） | 40 | **100.00%**（18/18） |
| `coverage_sweep_replay`（seed 101，+ 边界前缀） | 40 | **100.00%** |

缺口由**定向激励**补齐（四个取值类在两个方向各来一次），不是靠删 bin：义务文件列出全部 18 个
声明 bin，豁免必须写理由（当前 0 个豁免）。约束随机在本 profile 阻塞，扫描的可复现性来自进程 seed。

## 7. 复现命令

```powershell
# 环境（会重置 ErrorActionPreference，之后必须设回 Continue）
. tests\verification\conformance\.artifacts\harness\env.ps1; $ErrorActionPreference='Continue'

# P3-01 能力矩阵
python tests/verification/project/runner/run_fixture.py --fixture p3-01-sva --prune-objects

# P3-04 代码覆盖审计
python tests/verification/project/runner/audit_coverage.py

# P3-02/03/05/06 UART（时序类）与全加器（组合类）
python tests/verification/project/runner/run_project.py --project uart_link --seed 11 --prune-objects
python tests/verification/project/runner/run_project.py --project full_adder --seed 7 --prune-objects

# 覆盖闭环
python tests/verification/project/runner/check_coverage_closure.py `
  --attempt <attempt 目录> --obligations tests/verification/project/fixtures/p3-05-closure/coverage_obligations.json `
  --group uart.cg_uart
```

## 8. 限制与不外推

1. **每次构建占 2–3 GB RAM**：两个 UVM 构建并行会 `cc1plus: out of memory`，必须串行；本轮有多条构建因此失败并重跑。
2. **`--coverage` 不能用于 UVM 构建**（PE 段上限），per-bin 覆盖只存在于非 UVM 夹具；UVM 实例用 covergroup 自身的百分比（分母来自义务文件的声明 bin 数）。
3. **covergroup 源码路径写入 bin 名**：Windows 反斜杠使 `...\uart_pkg.sv` 变成非法 `\u` 转义；文件名以 `u/x/数字` 开头的含 covergroup 文件会编译失败（已通过改名规避，bin 内路径字符串不可信）。
4. **约束随机阻塞**：闭环用定向 + seed 扫描，不是 constrained random。
5. **本报告不外推**：只覆盖这两个 DUT 类与已声明的 12 个 SVA 构造、7 个缺陷；不声称对所有 bug 或所有 SVA 构造有效。
6. **证据与文件名的关系**：全加器的干净证据来自 `20261124T052351`，其包内容与当前 `pkg/fa/sf_fa_pkg.sv` 相同（该文件 12:52 写入后未再修改，13:47 仅做改名，因为 `\f`/`\u` 转义会破坏 C++ 生成）。改名后的那次重跑在
   `20261124T150308` 因 `cc1plus: out of memory`（当时仅 2.1–2.5 GB 空闲内存）未能完成构建，属 §5 的环境错误，不是代码缺陷；
   UART 的 `busy_stuck_defect` 同样如此（检测证据为 `20261124T141716`，改 REQ 标签后的重跑 `20261124T145459`/`20261124T145644` 均因内存不足中止）。
