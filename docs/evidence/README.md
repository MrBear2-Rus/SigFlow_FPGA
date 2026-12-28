# 验收记录与证据索引（`docs/evidence/`）

- **TraceBridge 验收记录**：
  - [TraceBridge 全量验收报告](tracebridge/TraceBridge-Full-Acceptance.md)
  - [TraceBridge P4 验收报告](tracebridge/TraceBridge-P4-Acceptance.md)
  - **资源对比报告（原位保留）**：[`../tracebridge_overlay_vs_direct_resource_comparison.md`](../tracebridge_overlay_vs_direct_resource_comparison.md)（因 `tools/compare_debug_integration_resources.ps1:185` 直接写入该路径，R-002 撤出迁移写集，延后 R-003 评估）
- **虚拟 FPGA 阶段证据（原位冻结）**：`docs/virtual/evidence/`（由 `tools/virtual/archive_stage_evidence.py` 管理）

返回：[`docs/README.md`](../README.md)
