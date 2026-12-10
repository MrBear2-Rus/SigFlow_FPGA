# Pro 工程契约：v0 工作草案

本目录开始登记 Pro 工程契约；[families.json](families.json)记录当前规划的 11 个契约族和首次冻结任务。它只是索引，不表示任何族的生产 Schema 已冻结、权限已实现或兼容性已验证。

N1-T02 应先定义 Context、Problem、Evidence 的最小形状与 C++/Python 共用的正负样例；完成前须明确契约负责人、支持的 Schema 校验子集及与既有 jobs、edu-agent、verification、SEIR 的映射。上下文与证据必须明确快照和目标，不能用路径存在证明命题为真。现有 C++ SimpleSchemaRegistry 是子集实现，严格引用需要显式启用；跨对象一致性和授权仍需领域校验。

当前依赖 N1-T01 基线验收，目录与索引属于预备工作，不代表任务已完成。
