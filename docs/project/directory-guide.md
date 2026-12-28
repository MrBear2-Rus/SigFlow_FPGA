# SigFlow 目录结构与产物路径规范

## 1. 源码与模块边界（保留现状，不批量重命名）

| 目录 | 定位 | 边界说明 |
| --- | --- | --- |
| `main/`、`core/`、`include/`、`InnerPlugin/`、`Plugin_DeepSeek/`、`rtl/` | C++ 桌面主程序、核心库、内置插件、调试 RTL | 维持现有 CMake 目标与头文件边界 |
| `agent/` | 正式 stdlib-only Python Sidecar 宿主、启动器与测试 | `agent/src/sigflow_edu_agent/` 为唯一正式实现（22 个 `.py`） |
| `sigflowAgent/` | U2 教学核心、UA-10 记忆模块、RAG/Embedding 与模块文档 | 复用 `sigflowAgent/docs/` 六类体系 |
| `contracts/edu-agent/v1/` | 机器可读 OpenAPI/Schema/Fixtures | 唯一受控契约源，禁止复制 |
| `tests/`、`examples/`、`registry/` | 跨模块测试、示例工程与虚拟板卡注册表 | 保留模块内自有 `tests/` |
| `tools/`、`cmake/` | 公共工程工具与 CMake 构建模块 | 模块专用工具保留在对应模块内 |
| `3rd/`、`external/` | 第三方编译依赖与外部 FPGA 工具运行时 | 职责分离，禁止整目录合并 |
| `GUI/` | 冻结的 HTML 原型与 UI SPEC | 被 Phase 5 验证脚本与证据哈希锁定，原位冻结 |

## 2. 未来新生成产物约定（`out/`）

后续新生成的本地构建、运行日志、打包产物与报告约定输出至：

- `out/build/`（新构建目录）
- `out/logs/`（运行与构建日志）
- `out/packages/`（本地候选包）
- `out/reports/`（本地验证报告）

> **重要边界**：既有 `build-gcc/`、`build-main/`、`build-main-msvcrt/`、`build-windows-debug/`、既有 SDK 以及根目录历史日志（`build.log`、`run.log`、`_gcc.txt`）与大包（`3rd.zip`、`external.zip`、`tools.zip`）在目录基线 v1 中**一律原位保留**，不搬动、不删除、不转换旧 `CMakeCache.txt`。

返回：[`docs/project/README.md`](README.md) · [`docs/README.md`](../README.md)
