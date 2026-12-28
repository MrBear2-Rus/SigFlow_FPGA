# SigFlow 文档总导航（目录基线 v1 候选）

> **状态声明**：本目录为 **N1-T01 · R-002 目录基线 v1 隔离候选**，尚未合入 `SigFlow_Cmake` 产品工作区。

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

## 2. 受控原位冻结目录（R-002 不搬动）

- **机器可读契约（唯一源）**：[`../contracts/edu-agent/v1/CHANGELOG.md`](../contracts/edu-agent/v1/CHANGELOG.md)（目录 `contracts/edu-agent/v1/`）
- **Edu-Agent 决策与协议**：[`edu-agent/edu-agent-接口文档.md`](edu-agent/edu-agent-接口文档.md)（`docs/edu-agent/`，被 `agent/` 与 `main/agent/` 直接引用）
- **Agent GUI 规格**：[`agent/SigFlow-Edu-Agent-GUI-Spec.md`](agent/SigFlow-Edu-Agent-GUI-Spec.md)（`docs/agent/`，被 `main/agent/gui/*.h` 注释引用）
- **虚拟 FPGA 阶段报告与证据**：[`virtual/U1联合验收与M0收官报告.md`](virtual/U1联合验收与M0收官报告.md)（`docs/virtual/` 与 `docs/virtual/evidence/`）
- **模块级文档（复用既有六类结构）**：[`../sigflowAgent/docs/README.md`](../sigflowAgent/docs/README.md)
- **冻结界面原型与 SPEC**：[`../GUI/README.md`](../GUI/README.md)
- **执行计划目录（含原未提交计划）**：`docs/superpowers/plans/`（原位冻结）
