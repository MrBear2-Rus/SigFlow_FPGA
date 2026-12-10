# Pro 工程契约：v0 工作草案

本目录登记 Pro 工程契约。它是**草案索引**，不表示任何族的生产 Schema 已冻结、权限已实现或兼容性已验证；只有 `families.json` 中 `frozen: true` 的族才可被引用为冻结契约，当前没有任何族满足该条件。

N1-T02 先定义 Context、Problem、Evidence、Claim 的最小形状与 C++/Python 共用正负样例；契约负责人、支持的 Schema 校验子集及与既有 jobs、edu-agent、verification、SEIR 的映射见下文。上下文与证据必须明确快照和目标，不能用路径存在证明命题为真。现有 C++ `SimpleSchemaRegistry` 是子集实现，严格引用需要显式启用；跨对象一致性和授权仍需领域校验。

当前依赖 N1-T01 基线验收。目录、索引、golden 和双端测试属于实现证据，但独立评审、领域 owner 具名和 N1-T06 门禁签署仍未完成，不得把本目录的状态写成 `DONE`。

## 11 个契约族的版本与 owner

版本以本仓库实际落盘的 schema/常量字符串为准；`draft-0.0` 表示**尚未冻结**，不得当作兼容性承诺。`owner_role` 是问责角色，不是已具名的人；任务领取时才记录具名 owner/reviewer。

| 族 | 名称 | 版本 | owner_role | 当前状态 | 已落盘 schema |
|---|---|---|---|---|---|
| C01 | Context/Entity/SourceAuthority | `sigflow.pro.context.v0` | `pro-context-owner` | 最小草案，未冻结 | `context.schema.json` |
| C02 | Problem/Intent/Frame | `sigflow.pro.problem.v0` | `pro-problem-owner` | 最小草案，未冻结 | `problem.schema.json` |
| C03 | Task/Team/Blackboard | `draft-0.0` | `pro-task-owner` | 未冻结，无 schema | — |
| C04 | Tool/Capability/Privacy | `draft-0.0` | `pro-tool-owner` | 未冻结，无 schema | — |
| C05 | Edit/PatchSet/Candidate | `draft-0.0` | `pro-edit-owner` | 未冻结，无 schema | — |
| C06 | Evidence/Claim/Applicability | `sigflow.pro.evidence.v0` + `sigflow.pro.claim.v0` | `pro-evidence-owner` | 最小草案，未冻结 | `evidence.schema.json`、`claim.schema.json` |
| C07 | VerificationSummary/Challenge | `draft-0.0` | `pro-verification-owner` | 未冻结，无 schema | — |
| C08 | HumanDecision/Waiver | `draft-0.0` | `human-decision-owner` | 未冻结，无 schema | — |
| C09 | Grant/Approval/Commit | `draft-0.0` | `control-plane-owner` | 未冻结，无 schema | — |
| C10 | Knowledge/Experiment | `draft-0.0` | `knowledge-owner` | 未冻结，无 schema | — |
| C11 | Attention/EventCursor | `draft-0.0` | `attention-owner` | 未冻结，无 schema | — |

## 与既有 jobs / edu-agent / verification / SEIR 的适配映射

适配原则：**既有对象保留自己的身份和权威，Pro 契约只引用、不复制、不改写。** 下列映射是字段级说明；没有适配器代码的地方明确标为“未接线”。

| 既有对象 | 字段/对象 | 映射到 Pro 族 | 映射规则 | 状态 |
|---|---|---|---|---|
| `contracts/verification/v1/job.schema.json` | `job_id` | C03 Task/Team/Blackboard | `job_id` 是调度身份；Pro Task 只能把它作为执行绑定，不能把 `job_id` 当成 Task ID，也不能重发同一 `job_id` 表示新任务 | 契约已落盘；Pro 适配未接线 |
| `contracts/verification/v1/job.schema.json` | `run_id`、`attempt_id` | C07 / C06 | `run_id` 是请求身份，`attempt_id` 是执行身份；Pro 的 verification summary 引用二者，不得互换 | 同上 |
| `contracts/verification/v1/job.schema.json` | `budget`、`process` | C04 Tool/Capability/Privacy | 预算、取消和进程回收是能力/权限事实，不是模型可自批的额度 | 未接线 |
| `contracts/verification/v1/run.schema.json` | `revision` | C01 Context/Entity/SourceAuthority | `revision.design.sources_digest`、`revision.verification.project_sha256`、`revision.toolchain` 共同构成 Pro scope 的来源；Pro `scope.snapshot_id` 必须由适配器派生/校验，不能直接复制字符串 | 契约已落盘；派生规则未实现 |
| `contracts/verification/v1/run.schema.json` | `test` | C02 Problem/Intent/Frame | `test_id`/`uvm_test`/`seed`/`config` 是验证意图的一部分；Pro Problem 引用它，不与之同名混用 | 未接线 |
| `contracts/verification/v1/run.schema.json` | `state`、`attempts` | C07 VerificationSummary/Challenge | state 是 attempt 的投影；Pro summary 必须保留“投影”语义，不能把 `passed` 外推为行为等价 | 未接线 |
| `contracts/verification/v1/artifact.schema.json` | `kind`、`sha256`、`complete` | C06 Evidence/Claim/Applicability | artifact 是证据不是判定；`complete=false` 或摘要缺失必须保持 `incomplete/unknown`，不得转成 pass | 契约已落盘；Pro 引用未接线 |
| `contracts/verification/v1/error.schema.json` | `code`、`stage` | C06 Evidence/Claim/Applicability | 封闭错误码是失败事实的证据；Pro claim 不得把错误改写成成功 | 未接线 |
| `contracts/edu-agent/v1/schemas/snapshot.schema.json` | `snapshot_id`、`input_fingerprint`、`sources`、`target` | C01 Context/Entity/SourceAuthority | 这是教学/agent 域的不可变输入身份；Pro 只能经显式 adapter 引用，不能假定 `snap-` 格式等于 Pro `snapshot_id` | 契约已落盘；adapter 未实现 |
| `contracts/edu-agent/v1/schemas/grant.schema.json` | `grant_id`、`plan_hash`、`revision`、`snapshot_id`、`status` | C09 Grant/Approval/Commit | grant 只能由 UI 身份签发，Agent 只能查询/使用；Pro 的批准主体必须来自可信宿主，模型输出不能自授权 | 契约已落盘；Pro 授权未接线 |
| `contracts/edu-agent/v1/schemas/diagnostic.schema.json` | 诊断记录 | C06 Evidence/Claim/Applicability | 诊断是证据；是否成为 claim 需要独立判据 | 未接线 |
| `contracts/edu-agent/v1/schemas/job-report-view.schema.json` | job report view | C07 VerificationSummary/Challenge | 只作为投影/视图引用，不替代 attempt 事实 | 未接线 |
| `contracts/edu-agent/v1/schemas/event.schema.json`、`agent-event.schema.json` | 事件 | C11 Attention/EventCursor | 事件游标语义尚未冻结；不得用数组下标冒充稳定 cursor | 未接线 |
| SEIR `Lab_Bear2/RTL_Viewer_Bear2/tools/seir-core/seir_core.py` | `Snapshot`、`IrVersion`、`Origin`、`Module` | C01 Context/Entity/SourceAuthority | snapshot/freeze/origin/typed scope 可作为 Pro context 的真实来源证据；SEIR schema 是 `sigflow.seir/0.1` 原型，不是 Pro 生产契约 | 原型存在；未接入 Pro |
| SEIR `seir_source.py` | `SourceDocument` | C01 Context/Entity/SourceAuthority | 源码字节/区间是 source authority 的原始材料；路径与 span 不能单独证明命题为真 | 原型存在；未接入 Pro |
| SEIR `seir_relation.py` | `RelationRecord`、`RelationGraph` | C06 Evidence/Claim/Applicability | 源↔展开的多对多关系是派生证据；不得当成独立正确性证明 | 原型存在；未接入 Pro |
| SEIR `seir_edit.py` | `EditIntent`、`PatchPlan`、`Transaction` | C05 Edit/PatchSet/Candidate | `base_version`、`old_sha256`/`new_sha256`、`PatchEdit` 的字节区间可映射为候选补丁证据；Pro 不得把“可应用”当成“等价” | 原型存在；未接入 Pro |
| SEIR `seir_proof.py` | `sigflow.seir-proof/1` | C07 VerificationSummary/Challenge | 这是 Yosys `equiv_*` 对一个参考模型的证明结果；仍不证明 IR == 人的意图，也不覆盖四态/时序 | 原型存在；未接入 Pro |
| SEIR `seir_store.py` | `sigflow.seir-store/2` | C06 Evidence/Claim/Applicability | 内容寻址存储是证据存放设施；CAS 不等于事务，不等于跨服务一致 | 原型存在；未接入 Pro |
| U2 `graph_edit/u2_layers.h` | `IrLayer::source`、`elaborated` | C01 Context/Entity/SourceAuthority | 源/展开层是 scope 和 typed context 的来源；`view_layout` 不进入语义摘要 | C++ 已实现；Pro 映射未接线 |
| U2 `u2_layers.h` | `IrLayer::edit` | C05 Edit/PatchSet/Candidate | 编辑层记录草稿变更，不等于已批准候选 | C++ 已实现；未接线 |
| U2 `u2_layers.h` | `IrLayer::relation`、`synthesis` | C06 Evidence/Claim/Applicability | 关系/综合产物是可追溯证据；不得把派生关系当成独立正确性证明 | C++ 已实现；未接线 |
| U2 `u2_layers.h` | `IrLayer::view_layout` | （无） | 布局/渲染提示不属于任何 Pro 语义族，禁止进入 semantic digest | 边界已声明 |

## 当前最小形状与测试边界

`context.schema.json`、`problem.schema.json`、`evidence.schema.json`、`claim.schema.json` 是供评审的最小形状草案，使用 Draft 7 子集；它们未定义全部工程输入，也不验证对象间 target/snapshot 一致性、证据真实性或权限。证据摘要明确区分 whole、prefix 和 slice；缺失摘要允许表示尚未封存。Python 草案测试覆盖每种对象的合法示例及缺 ID、缺 target、版本错误、空 snapshot 等拒绝；C++ 同样例校验与基础作用域比较已有对应测试；生产调用链的跨对象检查与兼容适配仍待完成。

`golden.json` 是 C++ 与 Python 共用的 45 个草案样例（含 36 个拒绝样例），另有 `subset_golden.json` 的 18 个 Schema 边界样例。C++ 使用 `SimpleSchemaRegistry` 严格引用模式，Python 使用 `jsonschema` Draft 7；本轮两端均通过同一组样例，已注册为 `he9_n1_02_schema_parity` 和 `he9_n1_02_schema_python`；旧 `schema_cpp` 别名已移除，不重复计数。这不覆盖跨对象 target 不一致、所有保证轴或完整生产调用链。

`scope_golden.json` 用于 C++ `SameProScope` 和 Python `same_pro_scope` 的一致性测试：不同 snapshot/target、缺失、空值或错误类型均拒绝。该函数只比较已提供的两个作用域，不提供身份认证、Schema 校验或数据适用性；尚未接入生产调用链。

## 未决项

- C03–C05、C07–C11 仍无生产 schema；不得以 `draft-0.0` 宣称冻结。
- 上表所有“未接线”的适配器仍需实现与负例，尤其是 jobs/edu-agent 身份不得混用、SEIR proof 不得外推为意图证明。
- 具名 owner/reviewer、独立重放和 N1-T06 签署未完成。
