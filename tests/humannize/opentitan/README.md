# OpenTitan UART 前端探针

在独立的 `build-n1-opentitan` 稀疏检出中使用上游提交 `7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2`，来源为 lowRISC/OpenTitan，源文件保留上游 Apache-2.0 许可。准备命令为 `git clone --filter=blob:none --no-checkout https://github.com/lowRISC/opentitan.git build-n1-opentitan`，随后 `git -C build-n1-opentitan sparse-checkout set hw/ip/uart hw/ip/prim hw/ip/prim_generic hw/ip/tlul hw/top_earlgrey/ip_autogen/uart` 并 checkout 上述提交。

在仓库根运行 `pwsh -NoProfile -File tests/humannize/opentitan/lint_uart_core.ps1`。2026-12-10 使用本仓库 Verilator 5.052，退出 0，报告 14 个模块，并有 3 条 WIDTHEXPAND 警告；第一次尝试遗漏 prim_count_pkg，报类型声明顺序错误，补包后成功。脚本检查提交和工作树状态，使用 SYNTHESIS 与 -Wno-fatal，警告保留。

这是 UART core 前端的局部检查，并非完整 uart 顶层依赖闭包、仿真、独立 TX oracle 或官方 DV 签核。文件列表外的 include 和 Verilator 自动定位文件尚须显式清点并校验；依赖工具及固定源码的内容哈希、失败负例和领域专家确认也仍待补齐。

后续补充：`prim_count.sv` 已显式列入命令，并记录 13 个显式源文件、5 个手工识别的头文件及 Verilator 二进制的 SHA-256；脚本执行前逐项核对。错用 Yosys 可执行文件的负例返回非零并报告摘要不匹配。此清单仍未通过工具依赖输出证明穷尽所有隐式输入，不能作为完整闭包证明。

UART 顶层补充：在上述稀疏检出的基础上执行 `git -C build-n1-opentitan sparse-checkout add hw/top_earlgrey/rtl`，运行 `pwsh -NoProfile -File tests/humannize/opentitan/lint_uart_top.ps1`。2026-12-10 的 Verilator 5.052 在 Earl Grey 包配置下退出 0，展开 44 个模块，报告 4 条 WIDTHEXPAND 警告；包含寄存器顶层、TL-UL 和 alert 路径。该命令使用 `-y` 自动查找模块，具体依赖尚未全部锁定；`-Wno-fatal` 不消除警告，也不代表仿真或功能验证。

依赖追踪：`pwsh -NoProfile -File tests/humannize/opentitan/lint_uart_top.ps1 -DependencyOutput build-n1-baseline/uart-deps` 以 `--cc --MMD` 生成 `Vuart__ver.d`；`python tests/humannize/opentitan/check_top_dependencies.py build-n1-baseline/uart-deps/Vuart__ver.d` 与本机记录的 51 个唯一输入及 SHA-256 比较。该清单针对本次 Earl Grey、SYNTHESIS 和 Verilator 配置，含工具自带文件；哈希在执行后采集，不证明执行期间文件未变化，其他配置需重新取证。

依赖模式现在在执行前校验记录的 51 项内容，强制 Verilator 重新展开，随后核对本次生成的依赖集合与摘要；错误源码目录负例返回非零。前后哈希仍不能排除执行期间修改后恢复的竞态，不能替代不可变快照。

Windows 构建启用契约测试时，`he9_n1_03_uart_core_frontend` 和 `he9_n1_03_uart_top_frontend` 已注册到 CTest，标签为 `n1;local-profile`。固定检出、工具或摘要不可用时测试失败，不计作跳过；其他平台尚无等效注册。测试只覆盖上述前端探针，不等于 N1-T03 完整验收。
