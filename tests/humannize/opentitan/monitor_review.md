# UART 监视器独立复核修正

2026-12-10，按 DeepSeek 静态审查 A-2/A-3 核查现有未提交 UART 仿真实现。监视器原在停止位中心才确定完整停止位结束时间，导致前半停止位未检查；现改为在起始沿确定时间窗口，并加入仅修改监视器输入、不修改 DUT 的低电平故障注入。仿真脚本同时增加固定源码工作树干净性检查。

运行：`pwsh -NoProfile -File tests/humannize/opentitan/run_uart_tx_sim.ps1 -OutDir build-n1-oracle-review`。重新生成并编译后，send=0xA5/expect=0xA5 通过，错误期望 0x5A 返回 1；停止位 offset 0、15、31 的低电平各返回 1，且明确报告 stop_full_ok=0 和帧错误。仅运行这些受限用例，不声称监视器完备或 oracle 已获领域签署。

本次外部帧观察输出：start_edge=40、txempty_cycle=40、txidle_rise=327、intr_tx_done_rise=329、stop_full_end=360。数字是该固定配置与薄驱动的结果，不能推导系统停钟安全；TXIDLE 相对于停止位的规范解释仍需领域复核。构建保留了位宽和工具头文件宏重定义警告。
