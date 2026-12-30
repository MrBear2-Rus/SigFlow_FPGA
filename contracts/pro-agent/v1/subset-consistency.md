# Schema 子集一致性补充

2026-12-10。`subset_golden.json` 的 18 个样例由 C++ 和 Python 共用，补足原 45 个契约样例：显式 Draft 7 根文档内的引用忽略同级 type/enum/allOf/not，引用目标自身仍须满足；另有其他方言保留 sibling 的对照样例，以及畸形计数边界、not 内的畸形计数、整数值浮点边界等。

修复前，C++ 对 `draft7-ref-ignores-type` 返回失败，而 Python 返回成功，已实际复现。修复后，两端通过全部样例。只有根文档明确声明 Draft 7 的引用采用该行为；未声明或其他方言保持原实现行为。本次没有实现完整的多方言 Schema 引擎，也没有验证跨文档的方言继承。

`minLength/maxLength/minItems/maxItems/minProperties/maxProperties` 的已访问约束必须为有限非负整数值。格式不合法会让 Validate 返回 false 和错误信息，不能因 JSON 类型转换抛异常，也不能因处于 not 中把 Schema 错误反转为通过。这不是完整元 Schema 验证器；其他未支持关键字和引用深度限制仍按已有支持范围处理。

兼容性核对：当前 contracts 下声明 Draft 7 的 `.schema.json` 中，未发现带校验关键字 sibling 的 `$ref` 对象。变更后重新编译八个基线目标与 C++ parity 目标；原八项加 C++/Python 两项契约测试共十项，通过精确 CTest 集合核对后全部通过。`schema_cpp` 是同一 C++ 目标的别名，没有作为额外独立证据计数。日志与源文件摘要见 tests/humannize/n1_acceptance/schema_subset_review。

本次修改了 SchemaRegistry 生产源码；此前源码副本的证据保持原时间与原输入，不将旧快照声称为这些后续修改的完整重建证明。N1/G1 仍需在最终输入冻结后复核和独立评审。

## 普通嵌套与引用跳数

另复现了 20 层对象、只有一次 `$ref` 的合法样例被误报“引用链过深”。现在对象/组合器嵌套深度与实际引用跳数分别计数：普通结构仍有 64 层上限，沿校验路径的引用跳数仍最多 16。新增同形状错误叶值拒绝例，并单独验证自引用循环仍以引用上限拒绝。双端 18 个边界样例通过；重新链接八项基线并复跑八项加双端共十项，全部通过。该轮独立日志位于 tests/humannize/n1_acceptance/schema_ref_depth_review，不覆盖或替换前一轮 16 例的历史证据。
