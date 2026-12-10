# 研发验收包局部检查

`validator.py` 校验 sigflow.acceptance.v0 本地测试证据的最小字段、命令、非空且通过的带断言案例、零退出码及受控根内产物的完整 SHA-256。它不能验证来源摘要真实性、测试集合是否覆盖要求、角色权限或沙箱隔离；也不能代替独立评审。针对预期拒绝的测试，case 状态为测试断言通过，拒绝码和未改变状态仍须由测试本身断言并保留证据。

运行 `python -m unittest discover -s tests/humannize/acceptance -v`，或者运行 CTest 的 `he9_n1_05_bundle_checks`。目前覆盖 23 个缺字段、失败/跳过、无断言、路径越界、缺失或篡改产物等负例；这不是 N1-T05 的完整威胁模型或授权验收。

`manifest.schema.json` 只描述静态字段形状；重复 case ID、路径解析、文件存在和摘要必须调用 `validator.validate()` 才会检查。入口调查见 `entrypoints.md`，其中风险是待验证事项，不代表已修复。

`tests/humannize/n1_acceptance/capture_compiler_deps.py` 可记录现有 GCC `.obj.d` 依赖及当前内容摘要；一次本机运行读取了 485 个依赖文件，识别 1574 个唯一输入，输出在忽略的 `build-n1-baseline/compiler-inputs-postbuild.json`。这是多次增量构建后的观察，不代表最初构建时的完整输入，也不包含未被编译器依赖文件记录的配置、链接或运行期输入。对应 CTest `he9_n1_01_compiler_deps` 验证正常输入和缺失依赖拒绝，不等于 N1-T01 全部验收。

