# SigFlow 文档权威来源矩阵

| 主题域 | 唯一权威路径 | 兼容/辅助路径 | 边界说明 |
| --- | --- | --- | --- |
| 机器可读接口契约 | `contracts/edu-agent/v1/` | [`../interfaces/README.md`](../interfaces/README.md) | 仅链接，不复制 |
| 主构建与调试指南 | [`../guides/build.md`](../guides/build.md) | [`../BUILD.md`](../BUILD.md)（单跳存根） | 兼容 `tools/windows.ps1` 与旧链接 |
| Edu-Agent 跨团队协议与决策 | `docs/edu-agent/` | [`../interfaces/README.md`](../interfaces/README.md) | 被 `agent/` 与 `main/agent/` 直接引用，原位冻结 |
| Agent GUI 规格 | `docs/agent/` | [`../README.md`](../README.md) | 被 `main/agent/gui/*.h` 注释引用，原位冻结 |
| `sigflowAgent` 模块开发文档 | [`../../sigflowAgent/docs/README.md`](../../sigflowAgent/docs/README.md) | 既有 10 个单跳存根 | 复用其六类目录体系 |
| TraceBridge 专题设计 | [`../features/tracebridge/README.md`](../features/tracebridge/README.md) | `doc/TraceBridge/`（单跳存根） | 统一归入 `docs/features/tracebridge/` |
| 虚拟 FPGA 总览与报告 | [`../features/virtual-fpga/README.md`](../features/virtual-fpga/README.md) | [`../../README_VIRTRO.md`](../../README_VIRTRO.md)（单跳存根） | `docs/virtual/` 与 `evidence/` 原位冻结 |
| 界面原型与设计资产 | [`../../GUI/README.md`](../../GUI/README.md) | 无 | 被 `verify_phase5.py` 与 P2–P5 哈希锁定 |

返回：[`docs/project/README.md`](README.md) · [`docs/README.md`](../README.md)
