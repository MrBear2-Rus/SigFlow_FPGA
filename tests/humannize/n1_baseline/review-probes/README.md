# N1-T01 工具功能探针

2026-12-10：使用仓库 external/fpga-tools/runtime 下的 Yosys 0.49 和 Verilator 5.052，对 n1_probe.v 执行读取、层级检查和 lint；再分别运行 invalid.v 语法错误负例。Yosys 正例命令：`yosys -Q -T -p "read_verilog tests/humannize/n1_baseline/review-probes/n1_probe.v; hierarchy -check -top n1_probe; proc; check -assert; stat"`。Verilator 正例命令：`verilator_bin --lint-only --top-module n1_probe tests/humannize/n1_baseline/review-probes/n1_probe.v`。负例分别使用 `read_verilog .../invalid.v` 和 `verilator_bin --lint-only .../invalid.v`。正例退出码均为 0，负例均为 1；日志保留原始输出。此测试只验证简单组合 Verilog，不代表支持 OpenTitan UART 的 SystemVerilog 或完整仿真。

本机 slang 单独命令行工具未定位；现有 RTL project CTest 使用链接库，但完整 SV 前端能力仍需独立验证。
