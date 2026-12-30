// SigFlow P2 -- UART testbench top.
//
// Owns the clock (the only place a clock exists for this instance), instantiates
// the design, and binds the virtual interface. The clock period is a testbench
// property; the DUT's divider ratio comes from its parameters, so the same RTL
// runs faster here than on hardware without being modified.

module tb_uart_top;
  import uvm_pkg::*;
  import sf_platform_pkg::*;
  import sf_uart_pkg::*;

  uart_if uart_bus();

  always #5ns uart_bus.clk = ~uart_bus.clk;

  sf_uart_link #(.CLK_HZ(12000), .BAUD(1000)) dut (
      .clk(uart_bus.clk),
      .rst_n(uart_bus.rst_n),
      .tx_byte(uart_bus.tx_byte),
      .tx_start(uart_bus.tx_start),
      .tx_busy(uart_bus.tx_busy),
      .tx(uart_bus.tx),
      .rx(uart_bus.rx),
      .rx_byte_valid(uart_bus.rx_byte_valid),
      .rx_byte(uart_bus.rx_byte));

  string wave_file;

  // Checker attachment by bind: the RTL and the platform core contain no UART
  // property. The property module comes from the UART component package.
  bind sf_uart_link sf_uart_props u_props (
      .clk(clk),
      .rst_n(rst_n),
      .tx(tx),
      .rx(rx),
      .tx_byte(tx_byte),
      .tx_start(tx_start),
      .tx_busy(tx_busy),
      .rx_byte_valid(rx_byte_valid),
      .rx_byte(rx_byte));

  initial begin
    // P5-01: publish the design instance identity for failure links.
    $display("SF_INSTANCE role=dut index=0 name=dut module=sf_uart_link");
    uart_bus.rst_n    = 1'b1;   // the driver owns reset sequencing; start released
    uart_bus.rx       = 1'b1;
    uart_bus.tx_start = 1'b0;
    uart_bus.tx_byte  = 8'h00;

    // The runner supplies an absolute path plusarg, so every scenario keeps its
    // own waveform instead of overwriting a shared dump file.
    wave_file = "";
    if ($value$plusargs("SF_WAVE=%s", wave_file)) begin
      $dumpfile(wave_file);
      $dumpvars(0, tb_uart_top);
    end

    uvm_config_db#(virtual uart_if)::set(null, "uvm_test_top.env.agent_0", "vif", uart_bus);
    run_test();
  end
endmodule
