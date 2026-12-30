# 研发验收包局部检查

`validator.py` 校验 sigflow.acceptance.v0 本地测试证据的最小字段、命令、非空且通过的带断言案例、零退出码及受控根内产物的完整 SHA-256。它还执行本地审批记录一致性检查：candidate 的 `approved_by` 必须为 null；approved 的申请人与批准人去除首尾空格并 casefold 后必须不同（拒绝明显自授权）；`approval.base_source_digest`/`contract_digest` 必须与当前 source/contract 一致（拒绝旧批准）；`approved_at` 不得在未来、`expires_at` 不得已过期；`oracle_paths` 必须是非空相对路径；artifact 不得位于 oracle 路径下。它不能验证来源摘要真实性、测试集合是否覆盖要求、角色权限或沙箱隔离；也不能代替独立评审。针对预期拒绝的测试，case 状态为测试断言通过，拒绝码和未改变状态仍须由测试本身断言并保留证据。

运行 `python -m unittest discover -s tests/humanize/acceptance -v`，或者运行 CTest 的 `he9_n1_05_bundle_checks`。目前覆盖 30+ 个负例变体，包括缺字段、失败/跳过、无断言、路径越界、缺失或篡改产物、自授权、过期/旧批准、改 oracle 路径等；这不是 N1-T05 的完整威胁模型或授权验收。

`manifest.schema.json` 只描述静态字段形状；重复 case ID、路径解析、文件存在和摘要必须调用 `validator.validate()` 才会检查。入口调查见 `entrypoints.md`，其中风险是待验证事项，不代表已修复。

`tests/humanize/n1_acceptance/capture_compiler_deps.py` 可记录现有 GCC `.obj.d` 依赖及当前内容摘要；一次本机运行读取了 485 个依赖文件，识别 1574 个唯一输入，输出在忽略的 `build-n1-baseline/compiler-inputs-postbuild.json`。这是多次增量构建后的观察，不代表最初构建时的完整输入，也不包含未被编译器依赖文件记录的配置、链接或运行期输入。对应 CTest `he9_n1_01_compiler_deps` 验证正常输入和缺失依赖拒绝，不等于 N1-T01 全部验收。


批准记录不能由证据生产者自行写入后生效。`validate(..., trusted_approval_digest=...)` 对 approved 包要求调用方通过独立可信审批渠道取得完整包的规范 JSON SHA-256；包内自报的 digest 不作为可信输入。`approval_binding_digest()` 只计算绑定值，不认证身份。可信渠道负责确认批准人的身份、权限及角色分离；本仓库目前没有接入该渠道，真实包保持 candidate/null。审批绑定覆盖整个包，因此替换工具、构建、输入、测试或产物记录都会使旧批准失效。

`validate()` 返回 True 表示本地证据检查通过，candidate 不代表已批准。需要批准的消费者必须传 `require_approved=True`；缺少可信摘要或 candidate 都会拒绝。该接口不提供操作系统沙箱或身份认证服务。

`he9_n1_05_acceptance_bundles` 从 `../n1_acceptance/bundles/N1-T01` 到 `N1-T05` 读取五套历史候选夹具。命令、清单和日志中的旧路径属于采集记录，请保留原始字节。该测试只验证包内一致性。用 `check_bundle_freshness.py` 与当前源码比较时，移动或删除的路径会报告为缺失。新证据请用 `tests/humanize/support/make_acceptance_bundles.py --output build-n1-fresh-proof/bundles` 写入独立目录。
