# Claim v0 的最小组合约束

本轮审查发现独立枚举会接受 not_run/pass/proved 等矛盾组合。v0 现在通过已支持的 allOf/anyOf/not 组合关键字约束：execution=not_run 时 check_result=unknown、assurance=none；assurance=proved 时 execution=completed 且 check_result=pass。未新增 if/then 依赖。

这些只是最小一致性条件，不能证明一个 pass 或 proved 声明真实。applicability 与原始检查结果保持独立：已完成且通过的历史 proof 可以是 stale，不能因过期而篡改原结果，也不能因此继续作为有效保证使用。证据来源、适用域和权限仍由后续服务校验。

新增 8 个共享组合样例，其中 6 个拒绝、2 个合法（含 stale 历史证明）；两端先复现拒绝样例未被拦截，修改后均通过。golden.json 当前共 45 个形状/组合样例；生产冻结与独立验收仍待完成。
