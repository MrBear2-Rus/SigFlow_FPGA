# N1-T05：执行入口初步审查

取证范围为当前工作区对应文件的静态阅读，并非完整可达性或安全审计；Pro 可达性、调用者和运行期授权仍需逐路径确认。

| 入口 | 当前观察 | 风险与后续处理 |
|---|---|---|
| `main/verification/VerificationCenterPanel.cpp` `RunCommandFor` / `StartRun` | 按行构造命令字符串，使用 `wxExecute` 异步启动 runner | 核查输入来源、引用和终止/日志；N2-T04 迁入 CoreJob 或关闭 Pro 路径 |
| `main/debug/ReplayScenario.cpp` `ReplayRunner::Run` | 接收命令、切换进程工作目录，再以 `std::system` 执行 | 核查命令来源、全局工作目录并发影响和进程树；N2-T04 处置 |
| `tests/verification/vem/propose.py` `Proposer` 运行路径 | `subprocess.run` 以参数数组启动 runner，另有 `all()` 范围检查 | 参数数组不等于隔离；检查空集合、最终规范路径、脚本/RTL 副作用和进程取消 |
| `main/MainFrame.cpp` 插件装载与 JobService | `LoadPlugins` 和 JobService provider 均存在；另有 `wxExecute` | 区分可信插件、实际可达入口与授权；不能因存在 JobService 就认定所有路径已收口 |

目标边界：人类身份由可信宿主确定；Agent 的提案、候选写入、oracle 修改和最终批准分别授权，普通 Agent 不自发放权限或更改独立判据。实际权限 enforcement、网络和 OS 进程隔离需要后续实现与攻击性测试；当前审查不称现有系统已实现沙箱。
