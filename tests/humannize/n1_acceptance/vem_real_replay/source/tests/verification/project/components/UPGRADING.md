# 组件与平台升级指南（P5-05）

升级分三类：**组件版本**、**项目文档结构**、**平台工具链**。每类都会让旧的缓存键或旧的
报告字段失效，本指南说明如何判断影响面、如何验证、什么不能悄悄改。

## 1. 组件版本升级

| 步骤 | 做什么 | 验证 |
|---|---|---|
| 1 | 改组件包内的 `VERSION` 字符串与 `components/registry.json` 的 `components[].version` | `python tests/verification/project/backend/selftest_p5_05.py`（semver + 文件存在 + 依赖解析） |
| 2 | 检查依赖约束：`depends_on` 用 `^x.y.z`/`~x.y.z`/精确版本 | 同上；冲突会打印双方（`platform ^2.0.0 requested, 1.0.0 installed (covered by …)`） |
| 3 | 重跑受影响实例的正例与一个负例 | `run_project.py --project <case> --test <positive>` 与 `--test <defect>` |
| 4 | 重跑平台基线 | `run_ci.py --profile smoke`（smoke 会自动纳入所有项目文档） |

**破坏性变更（必须升主版本）**：组件改名、删除/重命名 `assert_id`、改变 item 字段语义、
删除覆盖组。这些会让缺陷注册表（`fixtures/p3-06-defects/defect_registry.json`）的
`expected_signature` 与覆盖义务（`fixtures/p3-05-closure/coverage_obligations.json`）失配，
必须同步更新并在变更说明里列出。

**兼容性变更（可升次/修订版本）**：增加新 assert、增加新覆盖组、增加新测试场景。

## 2. 项目文档结构升级

- 新增**可选**字段：老文档必须继续可用（runner 用 `.get()` 读，缺省即默认值）。
- 新增**必填**字段：必须同时提供迁移脚本或一次性批量改写，并在报告里记录改了哪些文件。
- 判定语义变更（`expect` 取值、marker 语义）：属于破坏性变更，需同时更新
  `contracts/verification/v1` 的相关 schema 与 `selftest_p4_*`。

验证：`python tests/verification/project/runner/run_project.py --list` 能列出全部场景；
`run_ci.py --profile smoke` 通过；`viewmodel.py` 能生成视图模型。

## 3. 平台工具链升级（Verilator / g++ / UVM）

缓存键包含工具链指纹（`Toolchain.fingerprint_digest()`），因此**升级后所有构建都会 miss**，
这是正确行为，不是缺陷。

| 步骤 | 做什么 |
|---|---|
| 1 | 记录新版本：`python -c "from backend.toolchain import Toolchain; print(Toolchain.discover().as_dict())"` |
| 2 | 用新工具链跑一个**小夹具**（`run_fixture.py --fixture p3-01-sva`）确认基本可用 |
| 3 | 跑一个 UVM 正例与一个负例（确认 checker 仍能检出） |
| 4 | 记录新基线耗时与内存（`run_ci.py` 报告的 `timings_s`） |
| 5 | 更新 `P4-progress.md` / `G4-report.md` 里的锁定版本号；旧证据要标注"旧工具链下产生" |

**不能做的事**：为了让新工具链通过而放宽 checker、降低覆盖义务、跳过负例。若某能力在新工具链下
确实不支持（例如 `--coverage` 撞 PE 段上限），把它记为 `unsupported` 并写进报告，而不是静默关闭。

## 4. 缓存与产物

| 场景 | 做法 |
|---|---|
| 只想丢弃缓存 | 删除 `.artifacts/build-cache`（内容寻址，重建即可） |
| 想清理旧证据 | `python tests/verification/artifacts_prune.py --keep 3`（**只报告**），确认后加 `--apply --confirm DELETE` |
| 想强制重建 | `run_project.py --no-cache` |

## 5. 验收清单（每次升级）

1. `selftest_p4_02/03/04/05`、`selftest_p5_01/05`、`selftest_p6_01/02` 全绿；
2. `run_p5_checks.py` → 4/4 PASS；
3. `run_ci.py --profile smoke` → 全部阶段通过，`closed=true`、`failed=0`；
4. 至少一个**负例**仍按预期被检出（否则升级把检测能力弄丢了）；
5. 报告里记录：工具链版本、耗时、内存、任何新增的 `unsupported`。
