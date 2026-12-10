# Pro 工程契约：v0 工作草案

本目录开始登记 Pro 工程契约；[families.json](families.json)记录当前规划的 11 个契约族和首次冻结任务。它只是索引，不表示任何族的生产 Schema 已冻结、权限已实现或兼容性已验证。

N1-T02 应先定义 Context、Problem、Evidence 的最小形状与 C++/Python 共用的正负样例；完成前须明确契约负责人、支持的 Schema 校验子集及与既有 jobs、edu-agent、verification、SEIR 的映射。上下文与证据必须明确快照和目标，不能用路径存在证明命题为真。现有 C++ SimpleSchemaRegistry 是子集实现，严格引用需要显式启用；跨对象一致性和授权仍需领域校验。

当前依赖 N1-T01 基线验收，目录与索引属于预备工作，不代表任务已完成。

`context.schema.json`、`problem.schema.json`、`evidence.schema.json` 是供评审的最小形状草案，使用 Draft 7 子集；它们未定义全部工程输入，也不验证对象间 target/snapshot 一致性、证据真实性或权限。证据摘要明确区分 whole、prefix 和 slice；缺失摘要允许表示尚未封存。Python 草案测试覆盖每种对象的合法示例及缺 ID、缺 target、版本错误、空 snapshot 四类拒绝；C++ 同样例校验、跨对象检查与兼容适配仍待完成。

`golden.json` 是 C++ 与 Python 共用的 37 个草案样例。C++ 使用 `SimpleSchemaRegistry` 严格引用模式，Python 使用 `jsonschema` Draft 7；本次两端均通过同一组样例。这不覆盖跨对象 target 不一致、所有保证轴或完整生产调用链，；两端测试已注册到 CTest。



claim.schema.json 是命题四轴及事实/推断状态的形状草案；通过 Schema 仅证明字段和枚举合法，不证明命题正确或状态组合有效。



`scope_golden.json` 用于 C++ `SameProScope` 和 Python `same_pro_scope` 的一致性测试：不同 snapshot/target、缺失、空值或错误类型均拒绝。该函数只比较已提供的两个作用域，不提供身份认证、Schema 校验或数据适用性；尚未接入生产调用链。

