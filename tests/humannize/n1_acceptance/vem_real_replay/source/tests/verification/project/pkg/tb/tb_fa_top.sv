// SigFlow P2 -- full_adder testbench top.
//
// Deliberately has no clock and no reset: this design class is combinational, and
// the same platform description/runner drives it. Two DUT/interface pairs are
// elaborated so the agent count can be changed by configuration (1 or 2) without
// editing this file.

module tb_fa_top;
  import uvm_pkg::*;
  import sf_platform_pkg::*;
  import sf_fa_pkg::*;

  fa_if fa_bus0();
  fa_if fa_bus1();

  full_adder dut_0 (
      .a(fa_bus0.a), .b(fa_bus0.b), .cin(fa_bus0.cin),
      .sum(fa_bus0.sum), .cout(fa_bus0.cout));

  full_adder dut_1 (
      .a(fa_bus1.a), .b(fa_bus1.b), .cin(fa_bus1.cin),
      .sum(fa_bus1.sum), .cout(fa_bus1.cout));

  string wave_file;

  // Checker attachment by bind: immediate assertions from the full_adder component
  // package. Both elaborated instances get their own checker, and no clock or reset
  // is invented for a combinational design.
  bind full_adder sf_fa_props u_props (
      .a(a),
      .b(b),
      .cin(cin),
      .sum(sum),
      .cout(cout));

  initial begin
    // P5-01: publish the design instance identity so a failure link can name the
    // instance it belongs to. A combinational design has no clock, so this is the only
    // place the mapping between UVM agent index and design instance can be stated.
    $display("SF_INSTANCE role=dut index=0 name=dut_0 module=full_adder");
    $display("SF_INSTANCE role=dut index=1 name=dut_1 module=full_adder");
    // The runner supplies an absolute path plusarg, so every scenario keeps its
    // own waveform instead of overwriting a shared dump file.
    wave_file = "";
    if ($value$plusargs("SF_WAVE=%s", wave_file)) begin
      $dumpfile(wave_file);
      $dumpvars(0, tb_fa_top);
    end
    uvm_config_db#(virtual fa_if)::set(null, "uvm_test_top.env.agent_0", "vif", fa_bus0);
    uvm_config_db#(virtual fa_if)::set(null, "uvm_test_top.env.agent_1", "vif", fa_bus1);
    run_test();
  end
endmodule
