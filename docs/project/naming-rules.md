# SigFlow 命名规则与配置项标识规范

1. **新增英文文档**：统一使用 `kebab-case.md`（例如 `directory-guide.md`）。
2. **历史中文与既有文档**：保留原文件名、历史日期与批次号，不做全仓风格化改名。
3. **当前指南 vs 历史记录**：当前有效指南使用稳定名（如 `docs/guides/build.md`），历史阶段记录保留日期或批次号（如 `SigFlow-Plan-0823.md`）。
4. **源码与脚本**：Python 沿用 `snake_case`，C++ 沿用所属模块既有风格，CMake 固定入口保持原大小写；环境变量、CLI 参数与 JSON 契约字段名不因目录整理重命名。
5. **配置样例与密钥**：`*.example.*` 样例贴近所属模块存放并登记在 [`configuration-items.csv`](configuration-items.csv)；真实密钥与个人配置严禁进入受控仓库或文档候选。
6. **兼容存根**：旧路径如需保持兼容，仅放单跳重定向存根指向唯一权威正文，禁止嵌套跳转或维护双份正文。

返回：[`docs/project/README.md`](README.md) · [`docs/README.md`](../README.md)

## 公共配置规则 v1

- CMake 项目选项和进程环境使用 `SIGFLOW_<域>_<用途>`，全大写，下划线分词。构建目标用 `BUILD_`，拉取用 `FETCH_`，目录用 `_ROOT` 或 `_DIR`，版本引用用 `_TAG`。布尔选项默认值和可用条件随代码登记。CMake、wx、Python、工具链外部约定大小写保持不变。
- 预设用小写连字符，按平台、运行库、构建类型排序。Python/JSON 键用小写下划线，长选项用 `--kebab-case`，PowerShell 参数按 `-PascalCase`。协议字段变更须走契约版本评审。
- [CSV](configuration-items.csv) 的 `old_name` 均为已弃用兼容输入。CMake 同时指定时新名优先，旧名产生弃用提示。切换工具链需空构建目录。脚本优先采用非空的新变量。Verilator 优先查 `SIGFLOW_VERILATOR`，再查 `VERILATOR_BIN`，安装根 `VERILATOR_ROOT` 另有用途。
- 桌面及 U2 DeepSeek 按组选择四个 `SIGFLOW_EDU_MODEL_*` 输入（PROVIDER、API_KEY、NAME、BASE_URL），任一存在即不从旧组补值。旧组单独使用仍生效。CONFIG_SOURCE 只描述来源。独立 U1 还支持 OpenAI 兼容端点，选 DeepSeek 时务必显式提供对应地址和模型。`SIGFLOW_EDU_LOCAL_MODEL_CONFIG` 为启动器 JSON，`SIGFLOW_DEEPSEEK_CONFIG` 是加密存储路径，两者不可互换。
- `SIGFLOW_PYTHON3` 用于工具子进程，`SIGFLOW_EDU_AGENT_PYTHON` 用于隔离的教学服务。`SIGFLOW_ROOT` 属于仿真路径，`SIGFLOW_REPOSITORY_ROOT` 属于虚拟工程。Shell 环境和 CMake 缓存即使同名也须分别传值。`SIGFLOW_SLANG_ROOT` 仅用于独立 N1 契约测试。
- 新增或迁移时先查重，在同一提交中更新 CSV、使用方、示例与回归。外部旧名移除须经维护者评审并给出迁移说明，禁止把真实凭据写入表或日志。
- 课程 SQLite 文件统一用 `--course-db`，Gemma 本地模型目录用 `--gemma-model`，DeepSeek 的 `--model` 仍表示服务端模型 ID。命令行别名与新名共用同一个参数，重复传入时沿用 argparse 的最后一次赋值。课程测试快照用 `SIGFLOW_COURSE_SNAPSHOT`，兼容 `SIGFLOW_YSYX_SNAPSHOT`。
