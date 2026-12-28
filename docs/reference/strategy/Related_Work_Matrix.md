# Related Work Matrix

日期为 2026-11-22。本表是围绕任务书问题进行的定向调查，覆盖学术论文、规范和工程技术。核心时间窗为 2020—2026，2013 年 PROV 和 2019 年交互指南作为基础来源保留。阅读深度如实记录，摘要中的实验结果均是作者报告，未在本轮复现。涉及是否存在系统性空白的判断仍需要滚雪球查新和全文复核。

## 重点论文与规范

| ID | 核实的书目信息与来源 | 问题、方法与实验 | 可支持的结论、局限和 SigFlow 落点 | 阅读深度 |
|---|---|---|---|---|
| R01 | Ben Shneiderman. *Human-Centered Artificial Intelligence: Reliable, Safe & Trustworthy*. 2020, International Journal of Human–Computer Interaction. [DOI](https://doi.org/10.1080/10447318.2020.1741118)、[作者预印本](https://arxiv.org/abs/2002.04087) | 提出自动化程度与人类控制可以同时增强的设计框架，以系统设计和组织保证讨论可靠性 | 为人类持续控制提供理论定位。概念性论证，不能据此认定某个 RTL GUI 已改善理解或可靠性。借鉴控制、审计与责任界面 | 作者摘要及出版元数据 |
| R02 | Saleema Amershi 等. *Guidelines for Human-AI Interaction*. CHI 2019. [DOI](https://doi.org/10.1145/3290605.3300233)、[作者机构项目](https://www.microsoft.com/en-us/research/project/guidelines-for-human-ai-interaction/) | 归纳并经四阶段过程验证交互指南，涉及能力告知、纠错、反馈和随时间适应 | 可建立能力边界、撤销和纠错交互清单。通用指南需要硬件任务实验证实，完整作者列表以 DOI 页面为准 | 原始机构说明及出版摘要 |
| R03 | Shraddha Barke, Michael B. James, Nadia Polikarpova. *Grounded Copilot: How Programmers Interact with Code-Generating Models*. PACMPL/OOPSLA 2023，预印本 2022. [原文入口](https://arxiv.org/abs/2206.15000)、[作者 PDF](https://cseweb.ucsd.edu/~npolikarpova/publications/oopsla23-copilot.pdf) | 观察 20 位参与者使用 Copilot 完成跨四种语言任务，扎根理论分析，识别 acceleration/exploration 两种模式 | 交互需求取决于用户是否已有明确方案。RTL 研究需控制经验和任务模式，不能从软件用户直接推导硬件效应 | 原始摘要与元数据，PDF 方法细节未精读 |
| R04 | J. D. Zamfirescu-Pereira, Richmond Y. Wong, Bjoern Hartmann, Qian Yang. *Why Johnny Can’t Prompt: How Non-AI Experts Try (and Fail) to Design LLM Prompts*. CHI 2023. [DOI](https://doi.org/10.1145/3544548.3581388)、[作者 PDF](https://people.eecs.berkeley.edu/~bjoern/papers/zamfirescu-johnny-chi2023.pdf) | 通过交互研究考察非 AI 专家的提示设计行为，发现试验偏机会性、缺少系统检验 | 需要显式约束及系统反馈。参与者场景是聊天机器人提示设计，不能直接证明 RTL 工程师也发生同等程度失控 | 作者 PDF 检索可见摘要及书目信息 |
| R05 | Zhuolun He, Haoyuan Wu, Xinyun Zhang, Xufeng Yao, Su Zheng, Haisheng Zheng, Bei Yu. *ChatEDA: A Large Language Model Powered Autonomous Agent for EDA*. IEEE TCAD 2024，预印本 2023. [原文](https://arxiv.org/abs/2308.10204)、[DOI](https://doi.org/10.1109/TCAD.2024.3383347) | AutoMage 加工具执行，分解任务、生成脚本，管理 RTL 到 GDSII 流程；作者比较模型任务能力 | 自动流程和工具编排已有方法。SigFlow 需单独测人类能否识别变更风险及接管。摘要未给出这类人类结果 | 原始摘要与元数据 |
| R06 | Shailja Thakur, Jason Blocklove, Hammond Pearce, Benjamin Tan, Siddharth Garg, Ramesh Karri. *AutoChip: Automating HDL Generation Using LLM Feedback*. 2023 预印本，2024 v2；本轮未核实正式会场. [原文](https://arxiv.org/abs/2311.04887) | 编译与仿真反馈驱动迭代生成，使用 HDLBits 和多个模型比较，作者报告工具反馈提高准确性 | 可借鉴确定性验证闭环。基准模块成功率未测工程理解、变更审批或大工程接管 | 原始摘要与元数据 |
| R07 | Yao Lu, Shang Liu, Qijun Zhang, Zhiyao Xie. *RTLLM: An Open-Source Benchmark for Design RTL Generation with Large Language Model*. ASP-DAC 2024，预印本 2023. [原文](https://arxiv.org/abs/2308.05345) | 自然语言到 RTL，分语法、功能、设计质量三个目标，并评估 self-planning | 工程质量需要多个独立维度。人类理解和控制应额外测量，不能以生成通过率替代 | 原始摘要、作者与 journal reference |
| R08 | Keyi Zhang, Zain Asgar, Mark Horowitz. *Bringing Source-Level Debugging Frameworks to Hardware Generators*. DAC 2022. [原文](https://arxiv.org/abs/2203.05742)、[DOI](https://doi.org/10.1145/3489517.3530603) | hgdb 通过符号映射连接生成器源码与 RTL 仿真状态，支持断点和前后向调试；作者报告低于 5% 仿真开销 | 跨表示调试已有直接近邻。SigFlow 需标出映射覆盖及多对多关系。这里的源码调试不自动解决优化后任意干预迁移 | 原始摘要与元数据 |
| R09 | Léuson Da Silva, Paulo Borba, Toni Maciel, Wardah Mahmood, Thorsten Berger, João Moisakis, Aldiberg Gomes, Vinícius Leite. *Detecting Semantic Conflicts with Unit Tests*. JSS 2024，预印本 2023. [原文](https://arxiv.org/abs/2310.02395)、[DOI](https://doi.org/10.1016/j.jss.2024.112070) | SAM 用生成测试作为部分规格，研究 51 个合并场景、80 多对变更，分析测试生成与可测性变换 | 行为级冲突可以超出文本 diff。测试只给部分规格，无法证明所有硬件时序行为等价。可借鉴变更见证和回归验证 | 原始摘要与元数据 |
| R10 | Luc Moreau, Paolo Missier（编辑）. *PROV-DM: The PROV Data Model*. W3C Recommendation 2013. [规范](https://www.w3.org/TR/prov-dm/) | 实体、活动、责任主体、派生关系和集合构成通用来源模型；规范及实现报告 | 来源记录已有标准。HRER 应复用这些关系并增加设计版本、工具配置和证据有效性。记录来源本身不能保证结论正确 | 规范摘要及结构章节 |
| R11 | Yu-Tung Liu, Cunxi Yu. *VeriTrace: Human-Like Temporal Exploration Completes Agentic Action Space*. 2026 预印本. [原文](https://arxiv.org/abs/2608.02878) | Inspector 独立选择信号、时间窗口与迭代深度，在 VerilogEval-V2 评测诊断和修复；作者宣称达到满分 | 主动波形探索已有直接近邻。用户理解、证据版本及人类约束仍需不同实验。满分是特定作者评测结论 | 本轮原始搜索摘要；abs 打开失败，全文待读 |
| R12 | Shu Gu, Matthew Youngman, Yuqin Zhao, Cristian Sestito, Ali Siddique, Ramesh Krishnamurthy, Danial Chitnis, Themis Prodromakis. *LATCH: LLM-Assisted Timing Closure Harness for Post-Route FPGA Optimisation*. 2026 预印本. [原文](https://arxiv.org/abs/2610.16625) | 本地前轮已抽读论文首页，比较 recipe、直接操作和程序生成三种控制粒度，并比较顺序、分支、经验库搜索 | 受限动作和经验复用已有工程证据。收益与执行可靠性存在权衡。对人类理解和接管的效应未在该抽读范围确认 | 本地先前首页抽读，本轮 abs 获取失败；不能视为全文审计 |

## 七类研究范式及边界

| 研究方向 | 对象与解决问题 | 技术方法 | 人类参与 | 局限 | SigFlow 可借鉴内容 |
|---|---|---|---|---|---|
| 自动化设计 | RTL 生成及 EDA 任务 | 工具反馈、多步编排、受限动作 | 规格与最终验收 | 自动通过与可接管性是不同因变量 | R05–R07、R12 的执行基线 |
| 结果解释 | 生成代码和变更的自然语言描述 | 摘要、代码定位、检索 | 阅读和追问 | 无证据引用时难判断真假 | 每条主张关联产物和运行 |
| 工程理解 | 用户对工程与生成结果的心理模型 | 交互研究、结构视图、导航 | 持续阅读和探索 | 软件结论向硬件迁移需要实验 | R03 的任务模式、R04 的约束反馈 |
| Provenance | 设计、运行、修改及责任来源 | 实体—活动—主体关系 | 审计与追责 | 来源完整不能替代验证 | R10 的通用数据模型 |
| 硬件结构与源码调试 | 源码实体及仿真信号 | 符号表、映射、断点 | 调试下钻 | 优化、多对多映射和历史状态困难 | R08，映射置信度与未映射区域 |
| 验证证据解释 | 是否通过及为什么失败 | 仿真、反例、生成测试 | 查阅证据、裁决 | 测试覆盖和适用版本限制结论 | R06、R09、R11 的局部证据 |
| 人类决策与工程控制 | 约束、纠错和接管 | 权限、可逆动作、显式承诺与反馈 | 持续控制 | 过多确认和过度自动化都可能增加成本 | R01–R04，测审批正确性及接管时间 |

## 查新判断与后续核对

语法树 diff、符号映射、波形探索、来源记录、生成后验证和人类纠错都有成熟基础或直接近邻。把它们接入 GUI 构成系统工程贡献，算法原创性需单独论证。

候选研究空间是跨版本证据有效性、行为差异见证与人类约束的共同表示，以及由此产生的审查和接管效果。当前检索只能支持“已有分散基础，值得做任务级比较”，尚不足以认定无人研究完整组合。必须进一步补齐解释代码生成、程序理解、硬件语义差分和 interactive hardware design 的全文对照，特别检索 human-in-the-loop RTL review、semantic hardware diff、evidence-grounded design review 和工程 provenance 的交叉研究。

工程技术补充入口包括 [CIRCT Debug Dialect](https://circt.llvm.org/docs/Dialects/Debug/) 和 [EQY](https://yosyshq.readthedocs.io/projects/eqy/en/latest/)。这两项用于实现路线调查，本轮未逐页审计，不能从文档名称推断已支持 SigFlow 的具体场景。
