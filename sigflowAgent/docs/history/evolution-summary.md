# SigFlow Agent（U1/U2）演进与里程碑摘要

> **口径与边界声明（严禁跨版本重归属）**：
> - 本文基于 `sigflowAgent/docs/history/` 与 `sigflowAgent/docs/evidence/stages/` 现有受控记录提炼，旨在降低历史检索噪音，**不替代**原阶段报告中的细粒度架构约束与原始验证数据。
> - 下表所有测试数、通过/跳过/失败记录均**严格绑定原提交、日期与环境**，**不代表**在后续目录盘点基准 `a81ac6fdd9ebb6fc109e6568bc4a582648b277e5` 或当前工作区重新通过功能验收。
> - 尚未完成的外部联合签收条件（真实审阅 L4 材料、S2 生产 detector、UA-11 冻结 ModelCase 与双教师评分、原生目标平台手工交互签收等）继续保持未决状态。

## 1. 阶段演进总览

| 阶段区间 | 适用提交 / 日期 | 核心问题与目标 | 关键架构决策与约束 | 接口 / 边界变化 | 历史验证依据（含跳过/失败边界） | 未决与遗留项 |
| --- | --- | --- | --- | --- | --- | --- |
| **Stage 4–14 & U1 D1–D12** | 2026-10 早期迭代（含 `u1-d1..d12`、`stage-4..14`） | 建立教学主循环 E0–E7、分级提示 L1–L3、课程 RAG 接入、Gateway 证据校验与学生编辑闭环 | 确立纯解释终止、有界模型/工具预算、严格工程锚点（背景与历史不得冒充工程事实）、`course:` 省略命名空间与工程省略分离 | `u2.host.v1` 独立宿主路由 `/api/v1/teaching/...`；DeepSeek 本地配置与规则降级路径确立 | `closed-loop-verification.json`、`closed-loop-d12-verification.json`、`closed-loop-deepseek.json`、`evaluation-deepseek-config.json`（开发评测 40 场景，非冻结集） | 真实课堂教学质量与模型稳定性待冻结批次与教师评审 |
| **Stage 15–21** | 2026-10 中旬（`stage-15..21`） | 课程宿主化、真实仿真/波形读取（先预测再观察）、L4 持久化双确认与可信参考宿主 | 预测 challenge 绑定独立预期（不得从观测反推）；L4 实行两次确认 + `DurableReferenceGate` 同键核销；普通 HTTP L4 保持关闭 | 引入 `WaveformReader` 认证读取与 `ReviewedMaterialProvider` 内部正文端口雏形 | `verification-stage15.json`、`verification-stage16.json`、`verification-stage17-19.json`、`verification-stage20.json`、`verification-stage21.json` | 真实审阅材料、教师身份认证与 GUI 原生 L4 通道待独立交付 |
| **Stage 22–27** | 2026-10 下旬（`stage-22..27`） | 依赖审计、UA-10 教学记忆端口与可信启动注入、连续三次同类错误建议、冻结评测入口与受控动态刺激 | `MemoryAdapter` 与学习历史只读投影解耦；连续三次同类错误仅由已提交合格 tool 观察派生，不自动升级、不额外调模型 | 明确 `record_teaching_fact` / `get_teaching_context` DTO 与 `sigflow_u2` 独立依赖边界 | `verification-stage22-23.json`、`verification-stage24.json`、`verification-stage25-27.json`（当时 658 项回归记录） | U3 持久化去重、删除 tombstone 与跨实例学习身份续接待联合验收 |
| **Stage 28–31** | `04648a9`（2026-10-21） | 正式共享宿主组合适配、包名隔离、操作级记忆围栏、L4 内部正文端口与 UA-08 评测预检 | 独立命名空间 `sigflow_u2`（分发 `sigflow-u2-teaching`，Python >=3.11）与 U1 `sigflow_edu_agent` 共存；`SharedTeachingAdapter` 固定完整 Evidence 摘要；`preflight` 缺冻结集返回 `blocked`（退出 1）不造假 | 形成 `edu.u2.shared-projection.v1` 内部组合投影；`MemoryAdapter` 增加操作级连接/授权/撤销围栏；`Runtime.reference_body` 仅限可信内部调用 | `verification-stage28-31.json`（当时 710 项回归、离线 wheel 4/4、开发评测 40/40、独立 U2 3 Job；历史失败与复测记录均保留） | 团队冻结 ModelCase（>=40 场景）未到位，`preflight` 保持 `blocked` |
| **Stage 32–34** | `04648a9`（2026-10-21） | 将 `SharedTeachingAdapter` 正式接入 U1 Sidecar，验证真实 Core/Gateway 综合与仿真闭环 | U1 显式 `--u2-teaching` 启用 `/api/v1/u2` 扩展，复用 U1 认证与端口；默认基础 `edu.api.v1` 保持 B 阶段范围不变；不恢复旧 GUI demo | 发布 `u1.u2-teaching.v1` 本地扩展路由；持久化外部 session/run 与 `TeachingHandle` 关联；显式 `recover` 隔离重启旧卡 | `verification-stage32-34.json`、`shared-stage34-synthesis.json`（2 真实 Yosys Job）、`shared-stage34-simulation.json`（3 真实 Job、0 模型调用） | 原生 GUI 当时尚未消费 `/api/v1/u2`；早期综合闲置连接与仿真 409 `project_busy` 修复均留档 |
| **Stage 35** | `deb6bd9`（2026-10-22） | 适配上游 U1 22 文件更新（脱敏/超时/启动器），修复组合测试可移植性与 POSIX `.gitattributes` LF | 保留 U1 末端脱敏 503 拒绝规则；可选 U2 组合测试按版本与包存在性显式跳过而非硬崩；测试自行初始化独立临时目录 | `agent/bin/.gitattributes` 锁定 POSIX 启动器 LF；U1 保持 Python >=3.9 声明，U2 保持 >=3.11 | `verification-stage35.json`、`shared-stage35-simulation.json`、`loopback-stage35.json`（U1 326 项 1 跳过，U2 719 项 37 跳过，0 失败/错误；首次回环遇 WinError 10048/10055 已留档） | 未操作原生 GUI；未重编 C++（复用当时 Core/Gateway 二进制并记摘要） |
| **新版工作区与辅助分区** | `cba9ee1` / `60f3b4c` / `988570e`（2026-11-04 ~ 2026-11-18） | 接入本地 UA-10 组合、教学证据时间线、课程引用/学习记录/检查器只读投影、L4 规格增量与原生 GUI 读回烟测 | compose 默认装配本地 UA-10（可显式关闭，缺失降级）；SQLite 读取上限 1 秒；L4 正式 HTTP 能力继续关闭 | `/api/v1/u2` 扩展只读辅助分区与时间线；`features/l4-reference/` 建立 Spec/Design/Contract/ADR/Task/Verification 专题 | `status.md` 登记：2026-11-17/18 Windows Python 3.13.5 U2 回归 733 项（36 跳过，0 失败/错误）；默认桌面 `edu_native_reading_smoke` 1/1 通过；隔离桌面复现 `0xc0000142`（USER32 初始化） | 隔离桌面 `0xc0000142` 环境限制、目标平台手工签收、L4 实现与 UA-07/08 外部输入仍未完成 |
| **SA-001 ~ SA-003 子目录基线 v1** | 盘点源 `a81ac6f`；工作区 `8c0e2936` + SA-003（2026-12-30） | 核对 `sigflowAgent/` 475 项受控文件、4 包发行边界、打包消费者与 5 份入口治理文档 | 保留 4 份独立 `pyproject.toml` 不合并；继承总表 `CI-03.2`/`03.3`/`07.4`/`09`；区分目录盘点基准与历史功能验收 | `sigflowAgent/README.md` 修正为可信宿主 `--bootstrap-stdin` 握手与 Windows `.cmd` 平台限定；`docs/interfaces/README.md` 锁定 `contracts/edu-agent/v1/` 权威 | Codex 独立复核 `SA-003` PASS（5/5 SHA 匹配、470/470 无漂移、94 处内联链接零断链、16 份兼容页单跳无环） | 5 份文档待提交决策；与 `configuration-manage-1229`（`18b36e0`）整合方式待定 |

## 2. 关键留存历史入口（摘要不替代以下原文）

如需查阅细粒度字段、契约围栏或历史现场，请直接阅读保留在工作树中的权威历史原文：

- **交付口径与边界**：[2026-10-22 交付快照](u2-completion-status.md)、[2026-11-04 新版实施顺序](u2-next-implementation-2026-11-04.md)、[本地阶段总清单](task.md)
- **可信组合与核心架构**：[2026-10-21 可信组合交接](u2-integration-handoff-2026-10-21.md)、[阶段 28 共享适配器](stages/stage-28-shared-adapter.md)、[阶段 29 记忆适配器](stages/stage-29-memory-adapter.md)、[阶段 30 参考正文端口](stages/stage-30-reference-body.md)
- **正式 U1 联调与适配**：[阶段 34 正式 U1 验收](stages/stage-34-formal-u1-acceptance.md)、[阶段 35 当前适配](stages/stage-35-current-adaptation.md)、[阶段 35 回环排错](stages/stage-35-loopback-closeout.md)
- **当前能力与回归状态**：[U2 能力与验收状态](../status.md)
