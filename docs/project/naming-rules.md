# SigFlow 命名规则与配置项标识规范

1. **新增英文文档**：统一使用 `kebab-case.md`（例如 `directory-guide.md`）。
2. **历史中文与既有文档**：保留原文件名、历史日期与批次号，不做全仓风格化改名。
3. **当前指南 vs 历史记录**：当前有效指南使用稳定名（如 `docs/guides/build.md`），历史阶段记录保留日期或批次号（如 `SigFlow-Plan-0823.md`）。
4. **源码与脚本**：Python 沿用 `snake_case`，C++ 沿用所属模块既有风格，CMake 固定入口保持原大小写；环境变量、CLI 参数与 JSON 契约字段名不因目录整理重命名。
5. **配置样例与密钥**：`*.example.*` 样例贴近所属模块存放并登记在 [`configuration-items.csv`](configuration-items.csv)；真实密钥与个人配置严禁进入受控仓库或文档候选。
6. **兼容存根**：旧路径如需保持兼容，仅放单跳重定向存根指向唯一权威正文，禁止嵌套跳转或维护双份正文。

返回：[`docs/project/README.md`](README.md) · [`docs/README.md`](../README.md)
