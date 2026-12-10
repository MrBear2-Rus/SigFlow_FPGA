// SigFlow P5-05 -- parity generator testbench top.
//
// Combinational, no clock and no reset (like the full adder), but with the wide bus and
// strobe the parity component needs. Two DUT/interface pairs are elaborated so the agent
// count stays a configuration decision.

module tb_parity_top;
  import uvm_pkg::*;
  import sf_platform_pkg::*;
  import sf_parity_pkg::*;

  parity_if parity_bus0();
  parity_if parity_bus1();

  sf_parity_link dut_0 (
      .data(parity_bus0.data), .en(parity_bus0.en),
      .parity_odd(parity_bus0.parity_odd), .valid(parity_bus0.valid));

  sf_parity_link dut_1 (
      .data(parity_bus1.data), .en(parity_bus1.en),
      .parity_odd(parity_bus1.parity_odd), .valid(parity_bus1.valid));

  string wave_file;

  bind sf_parity_link sf_parity_props u_props (
      .data(data),
      .en(en),
      .parity_odd(parity_odd),
      .valid(valid));

  initial begin
    $display("SF_INSTANCE role=dut index=0 name=dut_0 module=sf_parity_link");
    $display("SF_INSTANCE role=dut index=1 name=dut_1 module=sf_parity_link");
    wave_file = "";
    if ($value$plusargs("SF_WAVE=%s", wave_file)) begin
      $dumpfile(wave_file);
      $dumpvars(0, tb_parity_top);
    end
    uvm_config_db#(virtual parity_if)::set(null, "uvm_test_top.env.agent_0", "vif", parity_bus0);
    uvm_config_db#(virtual parity_if)::set(null, "uvm_test_top.env.agent_1", "vif", parity_bus1);
    run_test();
  end
endmodule
