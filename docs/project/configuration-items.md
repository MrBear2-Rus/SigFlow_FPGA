# SigFlow 配置项登记说明

本仓库的**产品级权威配置项登记表**位于同目录下的 [`configuration-items.csv`](configuration-items.csv)（含 26 项产品资产及逐键登记，沿用既有 `CI-01`–`CI-06` 编号体系并扩展至 `CI-10`，所有未确认维护者统一标注 `待核实`）。

## 1. 字段语义说明

- **`canonical_path`**：唯一权威正文或主目录路径（已迁移文档如 `CI-07.1`、`CI-07.2` 统一指向迁入后的唯一权威正文路径）。
- **`aliases`**：旧路径单跳兼容存根（如 `docs/BUILD.md`、`doc/TraceBridge/...`、`README_VIRTRO.md`）及其他关联入口路径。
- **`owner`**：未明确指派维护者时统一标注 `待核实`，不擅自编造。

- `interface` 区分资产、CMake 定义及自动探测、预设覆盖、环境、示例、配置类及命令行入口。按接口、文件、名称和子命令（scope）联合查询。CFG 编号稳定，新增时追加。`old_name` 是弃用拼法，`aliases` 是资产关联入口。
- `default` 记录声明值、默认表达式或回退行为。示例值只供参考。`preset-*` 值只在选中预设时覆盖。`source_version` 为登记版本，实际代码版本随 Git 提交追溯。
- 盘点范围为受控产品、构建和测试 CMake 声明、工具脚本及两个 Agent 包的静态入口。第三方源码、私有实验、历史回放、测试夹具、通用系统变量（预设显式清理项除外）、运行时消息和纯内部局部量不作为产品参数。

## 2. 26 项资产摘要（由权威 CSV 直接生成）

| 大类编号 | 顶层名称（来自权威 CSV） | 包含 CI 编号 | 项数 | 状态集合 | 权威主路径（`canonical_path`） |
| --- | --- | --- | ---: | --- | --- |
| `CI-01` | 需求与接口（顶层） | `CI-01`, `CI-01.1`, `CI-01.2` | 3 | `active` | `contracts/edu-agent/v1/` |
| `CI-02` | 桌面与工具（顶层） | `CI-02`, `CI-02.1`, `CI-02.2` | 3 | `active` | `main/` |
| `CI-03` | 教学服务（顶层） | `CI-03`, `CI-03.1`, `CI-03.2`, `CI-03.3` | 4 | `active`, `generated` | `agent/` |
| `CI-04` | 构建环境与工具链（顶层） | `CI-04`, `CI-04.1`, `CI-04.2`, `CI-04.3`, `CI-04.4` | 5 | `active`, `external-input`, `historical` | `CMakeLists.txt` |
| `CI-05` | 实验、测试与注册表 | `CI-05` | 1 | `active` | `tests/` |
| `CI-06` | 生产与交付 | `CI-06` | 1 | `active` | `tools/package_agent_release.py` |
| `CI-07` | 项目文档与规范体系（顶层） | `CI-07`, `CI-07.1`, `CI-07.2`, `CI-07.3`, `CI-07.4`, `CI-07.5` | 6 | `active`, `historical`, `needs-review` | `docs/` |
| `CI-08` | 界面原型与设计资产 | `CI-08` | 1 | `historical` | `GUI/` |
| `CI-09` | 配置样例与依赖锁定模板 | `CI-09` | 1 | `active` | `sigflowAgent/.env.example` |
| `CI-10` | 本地生成物与历史归档 | `CI-10` | 1 | `generated` | `out/（未来约定，尚未迁移）` |

## 3. 维护规则

1. **编号稳定**：不得重编或复用历史 `CI-xx` 编号；新增条目按大类追加子编号。
2. **状态枚举**：`active`、`compatibility`、`historical`、`generated`、`external-input`、`needs-review`。
3. **单源维护**：产品内所有文档引用均以 [`configuration-items.csv`](configuration-items.csv) 为唯一产品权威表；外部管理目录仅保存审计快照。
4. **安全边界**：真实 API Key、个人配置（`.local/`、真实 `.env`）严禁纳入受控配置项正文。

返回：[`docs/project/README.md`](README.md) · [`docs/README.md`](../README.md)
