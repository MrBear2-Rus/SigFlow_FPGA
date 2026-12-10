# 新增验证组件与实例：接入清单

本清单面向**独立接入者**：按步骤加入一个组件/实例，不需要修改平台核
（`backend/`、`runner/run_*.py`、`pkg/platform/`），也不需要复制整个工程改名。

## 1. 组件（协议/检查能力）需要什么

| 文件 | 必需 | 作用 |
|---|---|---|
| `<name>_if.sv` | 是 | 接口（时钟/复位/信号，或组合端口） |
| `sf_<name>_pkg.sv` | 是 | item / config / model / agent / scoreboard / env / tests / coverage |
| `<name>_props.sv` | 否 | 断言包，由 tb 顶层 `bind` 挂载；平台核不含协议语义 |
| 覆盖义务（JSON） | 否 | 声明 bin 集合与豁免理由（见 `fixtures/p3-05-closure/`） |

组件必须自报版本：`localparam string VERSION = "x.y.z";` 并在
`components/registry.json` 的 `components[]` 里登记 `name/version/path/files/depends_on`。

## 2. 实例需要什么

一个 `<case>.verification.json`，字段：

```jsonc
{
  "case_id": "...",
  "design":    { "top_module": "...", "sources": ["..."], "mutants": { "id": ["..."] } },
  "verification": {
    "interfaces": ["pkg/<comp>/<name>_if.sv"],
    "packages":   ["pkg/platform/platform_pkg.sv", "pkg/platform/assert_pkg.sv",
                   "pkg/<comp>/sf_<name>_pkg.sv"],
    "properties": ["pkg/<comp>/<name>_props.sv"],       // 可选
    "tb_top": "...tb_<name>_top.sv",
    "tb_top_module": "tb_<name>_top",
    "coverage": false,                                   // --coverage 不能用于 UVM 构建
    "cxx_flags": "-O1 -Wa,-mbig-obj"                     // 本机 UVM 构建的可用组合
  },
  "tests": [ { "id": "...", "test": "<uvm_test_class>", "expect": "pass|verification_fail|assertion_fail|uvm_fatal",
               "markers": ["..."], "absent_markers": ["..."], "error_ids": ["..."], "mutant": "..." } ]
}
```

并在 `components/registry.json` 的 `instances[]` 里登记 `case_id/component/project/design`。

## 3. 断言如何接入（不改平台核）

在 tb 顶层用 `bind`：

```systemverilog
bind <design_top> <name>_props u_props (/* 端口按名连接 */);
```

性质模块在 `initial` 里调用 `sf_assert_registry::register(assert_id, req_id, source, instance, kind)`，
违反时调用 `note_violation(...)`；这样失败证据能带上 `assert_id → REQ → source → time`。

## 4. 自检清单（提交前）

1. `python tests/verification/project/backend/selftest_p5_05.py` —— 组件可发现、依赖可解析、项目引用路径正确、核心无协议名；
2. `python tests/verification/project/runner/run_project.py --project <case> --list` —— 场景可见；
3. 至少一个正例：`run_project.py --project <case> --test <positive>`；
4. 至少一个负例（预置缺陷或注入）：按 `expect` 判定生效；
5. `python tests/verification/project/runner/debug_link.py --attempt <该 attempt>` —— 失败能生成关联（P5-01）；
6. `python tests/verification/project/runner/run_ci.py --profile smoke` —— 平台基线仍通过。

## 5. 禁止事项

- **禁止修改** `backend/`、`runner/run_*.py`、`pkg/platform/` 来适配某个设计；
- 禁止把协议字段（波特率、帧格式、UART 特有信号）写进平台核；
- 禁止用"复制整个工程改名"充当复用；复用单位是组件 + 项目文档；
- 禁止在没有独立夹具核对的情况下宣称覆盖/时间/周期语义正确。
