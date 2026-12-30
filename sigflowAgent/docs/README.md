# SigFlow Agent 开发文档

本目录为 `sigflowAgent` 的唯一模块文档入口，沿用 `guides/`、`interfaces/`、`features/`、`reference/`、`history/`、`evidence/` 六类体系。产品级总配置项登记表见 [`docs/project/configuration-items.csv`](../../docs/project/configuration-items.csv)（本模块继承 `CI-03.2`、`CI-03.3`、`CI-07.4`、`CI-09`）。

## 关键入口

| 目标 | 文档 |
| --- | --- |
| 启动、配置和本地验证 | [模块入口](../README.md) · [环境指南](guides/environment.md) · [课程库说明](guides/rag-integration.md) · [DeepSeek 配置](guides/deepseek-local-config.md) |
| 可选本地向量检索（UA-09） | [UA-09 Gemma Dense 安装声明](ua09/GEMMA_DENSE.md) |
| 对接 GUI、U1、Gateway 或 UA-10 | [接口索引](interfaces/README.md) · [GUI 与 U1/U2 教学接口](interfaces/u1-u2-teaching.md) · [机器契约变更记录（权威源）](../../contracts/edu-agent/v1/CHANGELOG.md) |
| 确认当前能力、依赖和验收缺口 | [U2 状态](status.md) |
| 接手 L4 增量 | [L4 专题](features/l4-reference/README.md) · [实施任务](features/l4-reference/task.md) |

## 配套文档

- [教学主循环](reference/teaching-runtime.md)、[教学策略](reference/policy-v1.md)与[教师评审](reference/teacher-review.md)记录运行边界与教学质量的核查方式。
- [教学辅助内容](features/teaching-support/README.md)涵盖时间线、课程引用、学习记录和检查器状态。
- [课程 RAG](features/course-rag/README.md)汇总部署、检索接入、资料来源和交付版本。
- [UA-10 模块说明](../ua10_module/README.md)与[UA-10 接入说明](../ua10_module/docs/U2_INTEGRATION.md)维护学习记忆子包边界。

## 历史与验收

- [U1/U2 演进与里程碑摘要](history/evolution-summary.md)作为历史回溯首入口，汇总阶段决策、接口变化与未决项。
- [验收证据](evidence/README.md)提供阶段里程碑索引、原始跑批归档边界与未来产物落点规则。
- [开发历史](history/README.md)保留被活跃文档引用的关键实施记录、交接说明与旧状态快照。
- [目录与维护规则](documentation-layout-plan.md)说明目录基线、四包边界、既有兼容页策略与文档瘦身维护规则。
