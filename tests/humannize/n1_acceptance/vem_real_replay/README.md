# VEM 真实产物重放结果

2026-12-10：full_adder 全部 11 个场景符合其预期，两项 VEM 自检实际读取本轮真实产物并通过，零 SKIP。原始 DUT、测试台和判定方法未修改。

原验证工程被 Git 忽略，本包显式保存本次读取的源码字节及 source-manifest。主流程先从这些源码生成和编译四组 UVM 模型；O0 触发 COFF 字符串表上限，改回历史已成功的 O1 后编译成功，但归档时因缺 Unix shell 失败。两轮失败原日志保留在本机路径，摘要和结尾索引见 failure-log-index.json。

恢复时只复用了本轮新编译的 O1 对象，没有使用旧产品可执行文件或历史模型缓存。四组对象在链接前后逐个核对摘要不变；补入 Git 的 sh/cat/xargs 环境后完成归档和链接，再完整执行全部 11 个场景。恢复的精确命令、对象摘要、新可执行摘要见 resume/link-records.json；VEM 两项自检日志及真实 result/run_manifest/wave 均在 resume 下。

resume/driver-executed.py 保存实际执行的恢复脚本；仓库工具随后将对象根目录从固定路径改为读取原 attempt 参数。replay_vem_real.py 也已补齐 Unix 工具环境，后续无需重现缺 shell 的失败。执行时输入、外部工具前置依赖和环境见 initial-replay.json。源文件字节在恢复前后核对一致。

本次是实现者重放证据，不是独立评审或人工 G1 签署。未对系统级安全、完整 UART 行为或全部产品功能作结论。
