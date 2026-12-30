# sigflowAgent · U2 教学主控

本模块维护 U2 教学主循环、会话宿主、工程证据适配、课程与学习记录接入，以及 DeepSeek 卡片生成。正式桌面端通过 U1 Sidecar 组合调用教学扩展，本模块也提供独立的开发和调试入口。

## 启动入口（可信宿主调用链 vs 独立开发）

需要 Python 3.11+。不同平台的解释器选择范围如下：
- **Windows `.cmd` 启动路径**：`agent/bin/sigflow-edu-agent.cmd`、`sigflowAgent/bin/sigflow-shared-u2.cmd`、`sigflowAgent/bin/sigflow-u2-host.cmd` 与 `sigflowAgent/bin/sigflow-deepseek.cmd` 统一经仓库 `agent/bin/select-python.cmd` 选择显式或项目本地 Python，不隐式回退至环境 `PATH` 或个人 Conda。
- **POSIX 启动路径**：`agent/bin/sigflow-edu-agent` 与 `sigflowAgent/bin/sigflow-u2-host` 使用环境变量 `SIGFLOW_EDU_AGENT_PYTHON`（未设置时默认 `python3`），不经过 Windows `select-python.cmd` 选择器。

- **可信 IDE / U1 宿主组合调用链（非交互终端一键命令）**：
  - `agent/bin/sigflow-edu-agent.cmd`（配合 `--u2-teaching`）及本模块转发脚本 `sigflowAgent/bin/sigflow-shared-u2.cmd`（POSIX 对应 `agent/bin/sigflow-edu-agent`）均作为**可信宿主调用入口**设计，不能在普通终端中不带握手协议直接启动服务。
  - 实际调用顺序：由可信 IDE / U1 宿主拉起 Sidecar 入口，传入 `--bootstrap-stdin` 并通过 `stdin` 交付启动握手 JSON 记录（缺少 `--bootstrap-stdin` 或合法启动记录时进程按生产边界返回退出码 `2`），随后宿主读取 `stdout` 就绪记录并继续健康检查与 `/api/v1/u2` 会话调用。完整握手与安全边界见 [Sidecar 启动协议](../docs/edu-agent/sigflow/sidecar-bootstrap.md)。
- **独立开发与评测入口（在 `sigflowAgent` 目录执行）**：
  ```powershell
  python -m venv .venv
  .\.venv\Scripts\python.exe -m sigflow_teaching_core --provider rule --once
  .\.venv\Scripts\python.exe -m sigflow_teaching_core.evaluation --suite tests/evaluation/development.json
  ```

规则模式与开发评测使用示例证据，无需 DeepSeek 密钥。课程检索默认读取仓库中的 `data/course.sqlite`。正式宿主、UA-10 和历史测试的运行范围见[环境指南](docs/guides/environment.md)，课程构建见[课程库说明](docs/guides/rag-integration.md)。

可选的本地语义检索见 [UA-09 Gemma Dense 安装声明](docs/ua09/GEMMA_DENSE.md)。

## DeepSeek

以下命令在仓库根目录执行。Windows 本机配置以当前用户身份加密保存，`test` 使用内置示例发送一次 API 请求。

```powershell
.\sigflowAgent\bin\sigflow-deepseek.cmd configure --model deepseek-flash
.\sigflowAgent\bin\sigflow-deepseek.cmd status
.\sigflowAgent\bin\sigflow-deepseek.cmd test
```

环境变量、加密配置位置和调用边界见 [DeepSeek 配置](docs/guides/deepseek-local-config.md)。

## 四个独立 Python 发行包边界

本目录包含 4 份独立 `pyproject.toml`，各自维护独立的发行边界（不合并）：

| 发行配置 | 发行名 | 导入包 | 定位 |
| --- | --- | --- | --- |
| `pyproject.toml` | `sigflow-teaching-core` | `sigflow_teaching_core` | U2 教学主循环、宿主、RAG 与 DeepSeek 适配（纯标准库核心） |
| `ua10_module/pyproject.toml` | `sigflow-ua10` | `ua10` | UA-10 学习事件与派生记忆模块（依赖 `sigflow-ua10-memory==0.1.0`） |
| `embedding_module/pyproject.toml` | `sigflow-embedding` | `sigflow_embedding` | 可选 Gemma 稠密向量检索模块（重依赖隔离在 `[inference]`） |
| `ua10_module/vendor/memory/pyproject.toml` | `sigflow-ua10-memory` | `memory` | UA-10 内嵌 SQLite 学习记忆与概念表子包（依赖 `PyYAML>=6.0`） |

## 依赖分层与发布打包边界

- **标准库教学核心**：`sigflow-teaching-core` 声明零第三方必选依赖，日常规则模式、FTS5 课程检索与离线测试无需额外重依赖。
- **UA-10 与课程构建**：启用 UA-10 记忆（`sigflow-ua10-memory`）或课程 YAML 重建（`sigflow-teaching-core[course-build]`）需要 `PyYAML>=6.0`。
- **可选重依赖与历史依赖**：`sigflow-embedding[inference]` / `sigflow-ua10[bge,lightmem]` 仅在启用向量推理或对应评测时安装；`requirements-ucagent-smoke.txt` 仅用于历史 UCAgent smoke 场景，非全员必装。
- **发布脚本打包范围**：仓库 `tools/package_agent_release.py` 构建 `agent` 与 `sigflow_teaching_core` 两份 wheel 发行包（复制两者的 `pyproject.toml`、`README.md`、核心包源码及 `bin/` 作为构建输入，实际 wheel 内容受 `setuptools` 规则约束）；该脚本**不打包** `ua10_module/`、`embedding_module/`、`data/course.sqlite` 或全部 `docs/`，不等于打包整个 `sigflowAgent`。

## 结构、受控资源与生成物保护

| 位置 | 职责 |
| --- | --- |
| `sigflow_teaching_core/` | 主循环、教学策略、宿主状态、RAG 与工程证据适配 |
| `ua10_module/`、`embedding_module/` | 独立学习记忆子包（含 `vendor/memory`）与可选向量检索子包 |
| `bin/`、`tools/`、`examples/` | 启动与兼容转发入口、索引/演示工具与公开用法示例 |
| `data/` | 受控课程资源（`course.sqlite` 为受控输入，非临时缓存） |
| `tests/`、`integration/` | Python 核心回归/夹具及顶层 CMake 接入的 C++ 集成测试 |
| `docs/` | 开发指南、接口说明、功能专题、验收证据与历史记录 |

- **受控资源与生成物边界**：`data/course.sqlite`、`ua10_module/vendor/memory/data/concepts.yaml`、`sigflow_teaching_core/rag/resources/courses/*` 与 `tests/fixtures/` 为受控资产；`.venv/`、`__pycache__/`、本地模型权重与向量索引为本地生成物。
- **隐私与密钥保护**：真实 `.local/` 配置、加密凭据及真实 `.env` 严禁纳入版本控制或在文档中记录正文。

从[开发文档](docs/README.md)查找完整入口。GUI 联调见[接口索引](docs/interfaces/README.md)（机器契约权威在仓库 [`contracts/edu-agent/v1/`](../contracts/edu-agent/v1/CHANGELOG.md)），能力与历史验收边界见[U2 状态](docs/status.md)。
