# 验收证据

本目录存放 `sigflowAgent` 阶段验收摘要与可追溯 JSON 结果。阅读时请结合[演进与里程碑摘要](../history/evolution-summary.md)及对应[开发历史](../history/README.md)，严格核对原提交、日期、环境与适用范围，**不得将历史证据重归属为当前提交的功能验收**。

## 1. 关键里程碑与活跃文档引用索引

| 类别 | 文件 | 适用场景 / 来源说明 |
| --- | --- | --- |
| **活跃指南引用** | [closed-loop-deepseek.json](stages/closed-loop-deepseek.json) · [evaluation-deepseek-config.json](stages/evaluation-deepseek-config.json) | 被 `guides/deepseek-local-config.md` 直接引用的 DeepSeek 闭环与配置评测记录 |
| **活跃状态引用** | [verification-stage32-34.json](stages/verification-stage32-34.json) | 被 `status.md` 引用的 Stage 32–34 U1/U2 联合验证汇总（`04648a9`） |
| **最终适配里程碑（Stage 35）** | [verification-stage35.json](stages/verification-stage35.json) · [shared-stage35-simulation.json](stages/shared-stage35-simulation.json) · [evaluation-stage35.json](stages/evaluation-stage35.json) · [preflight-stage35.json](stages/preflight-stage35.json) · [loopback-stage35.json](stages/loopback-stage35.json) | `deb6bd9` 完整 U1/U2 回归、真实仿真闭环、开发评测、UA-08 预检与回环诊断（注：`evaluation-stage35.json` 与 `evaluation-stage34.json`、`preflight-stage35.json` 与 `preflight-stage31.json` 虽逐字节相同，但对应不同阶段身份，均独立登记） |
| **独立综合场景（Stage 34）** | [shared-stage34-synthesis.json](stages/shared-stage34-synthesis.json) · [shared-stage34-simulation.json](stages/shared-stage34-simulation.json) | Stage 34 真实 Yosys 综合（2 Job）与仿真场景（Stage 35 仿真不替代综合场景） |
| **前序阶段汇总** | `stages/verification-stage15.json` ~ `stages/verification-stage28-31.json`、`stages/closed-loop-verification.json`、`stages/closed-loop-d12-verification.json` | 保留各里程碑阶段汇总与被历史原文直接链接的原始记录 |

## 2. 阶段原始运行输出与归档边界

- 全部 `stages/*.json` 均无运行代码、测试夹具或脚本的直接读取消费，属于历史阶段跑批产物。
- 以下 9 份无活跃/留存文档入链的中间原始跑批输出已列入 SA-004 归档移出候选（完整提交坐标 `8c0e29368bc57b0615ac0a311e1f923951bc29cd`，保留独立阶段身份）：
  - `closed-loop-stage17-wave.json`、`dynamic-stage31.json`、`evaluation-stage19.json`、`evaluation-stage27.json`、`evaluation-stage31.json`、`evaluation-stage34.json`、`gui-stage23.json`、`preflight-stage31.json`、`simulation-stage23.json`。

## 3. 未来验收产物入库规则

1. **日常跑批与复测输出**：新增复测、开发评测和回归的原始 JSON 优先写入构建目录或 CI 产物，**不直接追加提交至 `evidence/stages/`**。
2. **正式冻结证据**：新的功能验收汇总可放在 `evidence/<feature>/` 并由对应功能的 `verification.md` 链接；入库前须明确标注提交号、日期、运行环境、场景范围、跳过/失败项及保留理由。
