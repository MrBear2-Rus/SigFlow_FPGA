# 从实际源码副本重建的补充证据

2026-12-10。本次只复核 N1-T01 基线，不能代替独立评审或 G1 签署。

## 实际结果

- 源码捕获 HEAD：`62755f146840b09dbb00fc7424b97161fe6ab54f`。快照含 13722 个实际文件、694199820 字节及一个已删除 tracked 路径；不只保存摘要/补丁。完整字节副本位于本机忽略目录 `build-n1-source-proof-v2/source`，未把大型副本提交到 Git。
- 在该副本配置并新建 `build-n1-source-proof-v2/build`，八个目标均重新编译成功；CTest 先核对八个确切名称，再执行，八项通过。测试 PATH 不含旧构建目录，TEMP/TMP/LOCALAPPDATA 均指向新目录。
- 379 个 `.obj.d` 观察到 1364 个唯一输入：580 个在源码副本内、4 个在新构建目录、189 个来自原第三方目录、591 个来自外部工具链。消费到的快照输入均与已封存字节匹配；没有读回原工作区的应用源码。产物/工具后验身份见 `post-observation.json`，它们不证明整个机器输入已不可变。
- 两项 VEM 自检断言通过，但各自跳过了缺失真实 `full_adder` 产物的检查。它们没有获得完整验收通过；`rebuild_source_snapshot.py --audit-only` 对本次证据按预期返回非零。不得把这些 SKIP 计作 pass。

## 保留的失败和差异

初次配置因旧配置要求私有模型文件而失败，未复制私有凭据。仅对本次基线副本设置 `SIGFLOW_EMBED_LOCAL_MODEL=OFF`，并将 source/build/wx 路径指向副本；外部工具、Yosys 源和运行时仍是同机前置依赖。另一配置失败暴露 Atlas 未跟踪源码未被选入；修正捕获源集合后重新生成 v2 快照，未关闭 Atlas 来绕过缺失文件。两个失败日志均保留。

VEM 首次运行生成五个源码目录内的 `.pyc`，已将这五个文件及摘要保留到快照的 runtime 目录，映射见 `replay-result.json`。随后用 `PYTHONDONTWRITEBYTECODE=1` 重放八项基线与两项自检，保持原日志；最后对 13722 个快照文件重新核对字节和精确清单，无额外源码注入。严格验证器会拒绝未知新增源码，不放宽成忽略所有新文件。

## 复跑

在具备原外部依赖的同机工作区运行，输出目录必须不存在：

```powershell
python tests/humannize/n1_acceptance/snapshot_source.py --output build-n1-source-replay-next
python tests/humannize/n1_acceptance/rebuild_source_snapshot.py --snapshot build-n1-source-replay-next --configure-record tests/humannize/n1_baseline/build/configure.result.json
python tests/humannize/n1_acceptance/record_source_replay.py --snapshot build-n1-source-replay-next
```

新驱动禁用 Python 字节码写入，并在结尾审计 VEM skip；没有真实产物时会保留记录并失败，不自动当作完整通过。已保存的本次运行来自加入该最终审计前的驱动，事后审计已实际执行并拒绝。

这份记录没有打包外部编译器、Yosys 全源码、链接器/系统库，也不证明 DLL 的真实加载事件。源码副本没有独立 `.git`，旧依赖捕获器的 `head_at_observation` 可能指向上层工作区；源码身份必须使用本目录 `manifest.json` 的 HEAD 和文件摘要。快照复制不是原子文件系统事务，复制后核对不能排除并发改动又恢复。下一步仍需补真实 VEM 产物与独立重放，N1-T01 不得标 DONE。

## 当前工作区影响核对

补充提交后，另将 580 个快照内的编译器实际输入与当前原工作区逐项比较，全部摘要仍相同，见 `current-input-reconciliation.json`。该比较只覆盖这些输入，不把新增测试、配置与工具脚本视为整棵工作区完全相同。两个新增 CTest 目标 `he9_n1_01_source_snapshot`、`he9_n1_06_plan_renderer` 已核对准确目标集合并单独通过；后者只检验文档渲染，不能证明 G1 获得批准。
