# Human-Centered AI4RTL Engineering 技术架构

日期为 2026-11-22。本文依据当前工作树静态检查和本地规划提出架构。源码存在、接口声明和历史验收分别提供不同证据强度。本轮没有编译运行、启动厂商工具或实板复验。

## 当前基础映射

路径均相对 SigFlow_Cmake 仓库根目录。

| 能力 | 本轮直接核实的文件 | 状态与支撑 | 尚需验证或补充 |
|---|---|---|---|
| RTL Parser | external/slang-sdk/include/slang/parsing/Parser.h，external/slang-sdk/svlang.dll | Parser SDK 在树中，能够提供语法解析基础 | SDK 存在不证明宿主所有语法和编辑流程已接通，需检查集成调用及语言子集 |
| RTL 编辑 IR、图码双向同步 | 本轮快速文件索引未定位可独立确认的编辑 IR 实现 | 作为项目目标保留，当前状态待进一步核实 | 明确权威模型、变更事务、冲突和语义检查，不能直接宣称通用双向转换已完成 |
| Yosys 综合 | InnerPlugin/eda-synth-yosys/src/YosysSynthesizer.cpp，YosysArtifactValidator.cpp；main/FpgaYosysExecutor.cpp | 已有综合执行与产物校验源码 | 工具安装、版本和实际设计上的成功范围需运行验证 |
| Verilator 仿真 | InnerPlugin/eda-sim-verilator/src/VerilatorSimulator.cpp，VerilatorRunJob.cpp | 插件与作业实现源码可用于产生仿真证据 | 调度语义、初始化和采样假设必须随证据保留 |
| FPGA 实现 | InnerPlugin/eda-pnr-nextpnr/src/NextpnrLogParser.cpp；main/fpga/NextpnrLogParser.cpp | 有 nextpnr 报告接入点 | 工艺/器件适配、时序目标与工具端到端尚需具体案例验证 |
| TraceBridge | main/debug/TraceBridgeWindow.cpp，TraceBridgeRecovery.cpp；rtl/debug/sf_micro_ila.sv，sf_multiclock_capture.sv；docs/TraceBridge-Full-Acceptance.md | GUI、恢复逻辑、采集 RTL 与历史验收材料在树中 | 实板连接、采样机制和各历史 bitstream 要逐次核实；不能把旧采集绑定到新 RTL |
| 信号和多视图导航 | main/agent/gui/AgentSelectionContext.cpp，AgentNavigation.cpp；main/SVGParser.cpp | 有选择上下文、导航和图形解析代码 | 全层次 signal-label 稳定身份与跨优化映射尚待专项检查 |
| Python 与 C++ 通信 | main/agent/AgentApiClient.h；core/src/eda-agent-gateway/GatewayServer.h；agent/src/sigflow_edu_agent/gateway_client.py；sigflowAgent/sigflow_teaching_core/clients/gateway.py | 已有本地 HTTP 契约、身份 token、会话与 run 接口。当前声明多为 edu.api.v1 | 工程版应复用已核实公共契约并显式注册能力，不能推断教育模式已经开放工程写入 |
| 证据和任务状态 | core/src/eda-agent-gateway/SnapshotService.cpp，ReceiptStore.cpp，EventStore.cpp，WaveformService.cpp，ReportNormalizer.cpp | 版本快照、回执、事件、波形和报告服务源码存在 | 需要逐个入口验证证据版本约束和失效传播 |
| 细粒度权限 | GatewayServer.h 的 uiToken、grantStorePath；UiAuthorizationService.cpp；GrantStore.cpp | 已有 UI 身份分离及授权存储基础 | 空 token 的脚手架配置、生产调用策略和受保护设计对象的执行前复验要专项检查 |

AgentApiClient.h 中 U2 TeachingAction 的注释把动作限定为只读集合，并对 execute_plan 等操作关闭入口。这是当前接口边界的直接证据。工程版控制体系应增加独立的、经检查的写入契约。

## 六层架构及依赖

```mermaid
flowchart TD
 H[Human Interaction\n理解 审查 追问 修改] --> C[Engineering Control\n授权 约束 事务 版本检查]
 A[AI Agent\n提出计划与补丁] --> C
 C --> S[RTL Semantic Layer\n权威源码 AST 编辑模型]
 S --> T[EDA Tools\n综合 仿真 形式验证 STA]
 S --> V[Hardware Structure\n层次 信号 数据依赖]
 T --> E[Provenance and Evidence\n不可变产物与主张]
 S --> E
 E --> R[HRER 派生视图]
 V --> R
 R --> H
 E --> A
```

结构解析先提供对象和依赖，追溯绑定版本变化，证据层才能判断主张何时成立。控制层从第一阶段就应约束写入，图形干预随后扩大支持范围。任意完整图码同步不是启动条件。

## HRER 的定义和数据对象

Human-Readable Engineering Representation 是对某一工程快照、结构对应和证据主张的可交互派生视图。权威源码与编辑模型承担可编辑语义，HRER 保存展示、查询及可追溯链接所需数据，避免建立第二套自行演化的硬件真值。

核心对象包括 DesignSnapshot、DesignEntity、EntityRelation、ChangeSet、Claim、EvidenceArtifact、Constraint、Operation、ReviewDecision。快照记录源码内容哈希、顶层、参数、宏、约束、工具版本和运行配置。结构实体使用快照内 ID，跨快照关系由显式映射记录。EvidenceArtifact 记录输入快照、命令、工具版本、退出状态、报告位置和有效范围。Claim 记录对象、可检查谓词、依赖和适用条件。

主张状态至少区分 supported、refuted、unknown、stale。时序改善主张必须绑定前后相同目标与比较条件，仿真通过主张绑定激励和采样语义。缺失运行结果不能自动转成成功。新版本到来后先判断依赖是否变化，复用需要可检查依据，否则进入 stale 并计划重验。

## 综合优化与图码事务

综合可能合并状态、常量传播、复制逻辑或重编码状态机。源码实体与综合网表使用多对多关系，关系带工具来源、适用快照和证明/启发式状态。无法恢复的对应显式标记未知。命名相似度只支持导航候选，不支持行为保持结论。

首轮图形编辑限定为明确子集，例如顶层连接和参数修改。用户动作产生类型化操作，控制层检查预期版本、保护范围和权限，生成候选源码，再解析、检查和验证，最后原子提交源码与映射。失败保留候选和诊断，成功使受影响证据失效。回滚恢复源码快照与配置，同时对外部设备和已发生的工具副作用单独报告恢复情况。

## 最小实施顺序

1. 为已有 Snapshot、Receipt、Waveform 和 Report 服务增加统一的主张与产物版本关系，先完成一条仿真主张在 RTL 修改后的失效演示。
2. 在 GUI 提供主张、相关实体、证据位置和适用条件的联动展示，用人工核查的结构对应作起点。
3. 接入结构化受限补丁和预期版本检查，验证保护模块、并发编辑、取消及回滚。

验收分别记录错误保留证据、过度失效、证据定位时间、约束违反率、接管时间和功能回归。当前架构是研究设计，表中的代码位置只证明已有接入基础。
