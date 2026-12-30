# SigFlow 文档总导航（目录基线 v1）

> 目录基线 v1 · 2026-12-30 · 本地合并验收版，待项目评审。

## 1. 核心入口

| 分类 | 入口 | 说明 |
| --- | --- | --- |
| 项目治理与配置项 | [`project/README.md`](project/README.md) | 目录结构、命名规范、配置项登记表（[`configuration-items.csv`](project/configuration-items.csv)）、权威矩阵 |
| 构建与运行指南 | [`guides/README.md`](guides/README.md) | 当前有效构建、综合调试与 FPGA 工具链指南（[`guides/build.md`](guides/build.md)） |
| 跨模块接口索引 | [`interfaces/README.md`](interfaces/README.md) | 指向 `contracts/edu-agent/v1/`（唯一机器契约源）、`docs/edu-agent/`、`sigflowAgent/docs/interfaces/` |
| 功能专题 | [`features/tracebridge/README.md`](features/tracebridge/README.md) · [`features/virtual-fpga/README.md`](features/virtual-fpga/README.md) | TraceBridge 调试专题、虚拟 FPGA M0–Phase 5 总览 |
| 参考与研究 | [`reference/README.md`](reference/README.md) | 架构分析、评审报告、跨平台研究、策略宣言 |
| 历史归档 | [`history/README.md`](history/README.md) | 已结束阶段计划、Harness 记录、旧规格与修复日志 |
| 验收与证据 | [`evidence/README.md`](evidence/README.md) | 受控验收记录索引（脚本锁定路径原位保留） |

## 2. 原位保留的文档与证据

- **机器可读契约（唯一源）**：[`../contracts/edu-agent/v1/CHANGELOG.md`](../contracts/edu-agent/v1/CHANGELOG.md)（目录 `contracts/edu-agent/v1/`）
- **Edu-Agent 决策与协议**：[`edu-agent/edu-agent-接口文档.md`](edu-agent/edu-agent-接口文档.md)（`docs/edu-agent/`，被 `agent/` 与 `main/agent/` 直接引用）
- **Agent GUI 规格**：[`agent/SigFlow-Edu-Agent-GUI-Spec.md`](agent/SigFlow-Edu-Agent-GUI-Spec.md)（`docs/agent/`，被 `main/agent/gui/*.h` 注释引用）
- **虚拟 FPGA 阶段报告与证据**：[`virtual/U1联合验收与M0收官报告.md`](virtual/U1联合验收与M0收官报告.md)（`docs/virtual/` 与 `docs/virtual/evidence/`）
- **模块级文档（复用既有六类结构）**：[`../sigflowAgent/docs/README.md`](../sigflowAgent/docs/README.md)

## 3. 冻结范围与变更流程

冻结版本为 1229-v1，契约沿用 edu-agent v1。冻结表示变更须经评审，文件权限保持不变。

| 范围 | 权威文档或目录 |
| --- | --- |
| 构建与工具链 | [构建指南](guides/build.md)、[FPGA 工具链](guides/FPGA工具链构建.md) |
| 架构与边界 | [技术架构](reference/strategy/Technical_Architecture.md)（设计基线，实施情况以代码和验收为准）、[目录边界](project/directory-guide.md) |
| 契约与宿主 | `contracts/edu-agent/v1/`、[接口文档](edu-agent/edu-agent-接口文档.md)、[启动协议](edu-agent/sigflow/sidecar-bootstrap.md)、[教学接口](../sigflowAgent/docs/interfaces/u1-u2-teaching.md) |
| 桌面交互 | [Agent GUI 规格](agent/SigFlow-Edu-Agent-GUI-Spec.md)、[TraceBridge 设计](features/tracebridge/SigFlow-TraceBridge-Design.md) |
| 配置治理 | [登记表](project/configuration-items.csv)、[字段说明](project/configuration-items.md)、[命名规则](project/naming-rules.md)、[权威矩阵](project/documentation-authority.md) |
| 证据与计划 | `docs/virtual/`、`docs/superpowers/plans/`、`sigflowAgent/docs/evidence/` 保留原位，旧证据只供追溯 |

变更提交列明涉及的 CI/CFG 编号、影响、兼容策略与回归结果。由模块维护者和项目管理评审，未指派维护者时由项目管理确认评审人。契约变更同步版本、CHANGELOG 与 fixtures 验证。通过后更新版本和索引，保留旧入口直达正文，新增证据单独归档。
