# 图编辑写回保证范围复核

本轮修正 DSH 静态评审的 A1：模块和连线指纹不足以证明行为等价。

- VerifyWriteback 始终返回 equivalent=false、behavioral_assurance=unverified。非草稿编辑用 structural_match 表达结构对比结果，草稿只声明 elaboration_only。
- Commit 要求对应检查种类、成功结果和当前非空 candidate_digest 匹配；来源 CAS、备份、写后重建和失败回滚继续生效。
- 草稿写后核对实际重建指纹，不能将未初始化预期图当作等价基准。
- 旧提交记录的展示保留 legacy_equivalent，降级为 legacy_unverified；不改写历史原始记录。
- Windows 验收脚本配置失败立即退出，移除强制清零退出码。

验证：build-n1-baseline 重新编译三个目标；graph-edit-port_commit_test、graph-edit-port_rename_candidate_test、graph-edit-u2_draft_experience_test 全部通过。新增 signed 算术候选回归也通过；配置错误负例 test_configure_failure.py 通过。端口测试覆盖正常写回、源文件变化拒绝、结构结果不能宣称行为等价；草稿测试覆盖未验证拒绝、验证后来源变化拒绝、实际写回和历史展示。

保证边界：这里只完成结构/展开检查与行为保证声明的分离，没有新增形式等价证明。signed 示例使用 a >>> 1，四位 1000 的有符号与无符号结果不同；本回归检查 API 不给出虚假的等价结论，不把注释中的算术例子计作独立仿真结果。图编辑子树原为未跟踪工作区内容，本次只纳入实际修改的实现、验收脚本及对应测试；其余依赖仍需纳入可重建的最终源码闭包。此项局部通过不代表 N1 或 G1 验收通过。
