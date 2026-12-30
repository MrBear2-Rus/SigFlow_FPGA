# SigFlow 运行库与构建脚本

## Windows

顶层构建在 `WIN32` 分支包含 [WindowsDllTargets.cmake](WindowsDllTargets.cmake)。该模块只定义函数，由调用处注册目标。

| 时机 | 入口 | 职责 |
| --- | --- | --- |
| 配置与生成 | `sigflow_gcc_runtime`、`sigflow_collect_wx_runtime`、`sigflow_add_runtime_stage` | 从所选编译器查询 GCC 运行库，按链接配置选择 wx DLL，为各配置生成清单并注册 `sigflow_runtime`。 |
| 每次构建 | [DeployWindowsDlls.cmake](DeployWindowsDlls.cmake) | `sigflow_runtime` 通过 `cmake -DMANIFEST=… -P` 读取清单，拒绝缺失文件与同名冲突，按内容增量复制。即使应用没有重新链接也能修复 DLL。 |
| 应用链接后 | [ResetExeIntegrity.cmake](ResetExeIntegrity.cmake) | 通过 `cmake -DEXE=… -P` 单独处理可执行文件的完整性标签。`icacls` 失败时提示并继续。1229-v1 构建指南所列旧入口转发至此。 |
| 显式审计 | `sigflow_add_runtime_audit` | 注册依赖应用的 `sigflow_check_runtime`，调用 [PE 检查器](../tools/check_pe_import_names.py) 检查传递导入、架构与符号。仅查应用运行目录与系统目录，不借用环境 PATH。 |

运行 `cmake --build <构建目录> --target sigflow_check_runtime` 后，在构建目录查看 `runtime-audit.json`。审计失败会使该目标失败。

## Unix

[StageUnixLibraries.cmake](StageUnixLibraries.cmake) 仅在 Unix 链接后运行。它用 `ldd` 枚举依赖，用可选的 `readelf` 解析 SONAME，将项目树外的非基础库复制到 `SIGFLOW_RUNTIME_LIBS_DIR`。缺少 `ldd` 时跳过。登记项为 `CFG-0068` 和 `CFG-0069`。

## 应用输入

主程序和原生 GUI 冒烟测试共用 [Windows 资源](../main/res/sigflow.rc)。[本地模型模板](../main/agent/LocalModelConfig.h.in) 与使用方 `AgentModelSettings.cpp` 同目录。仅启用 `SIGFLOW_EMBED_LOCAL_MODEL` 时才在构建目录生成私有头文件 `generated/LocalModelConfig.h`，请勿提交该文件。
