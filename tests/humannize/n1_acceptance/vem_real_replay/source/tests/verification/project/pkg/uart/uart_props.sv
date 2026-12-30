`include "uvm_macros.svh"

// SigFlow P3-02 -- UART properties, bound into the design.
//
// Attached with `bind` from the testbench, so neither the RTL nor the platform core
// contains a single UART property. Every property is registered with its REQ id and
// source location, and reports its own identity on violation.
//
// Only constructs listed as `claimed` in fixtures/p3-01-sva/sva_capability.json are
// used here: |->, |=>, $rose, disable iff for reset, and boolean expressions.
// `within` (unclaimed) and `strong` (rejected) are deliberately absent.
//
// Checker package version: 0.1.0

module sf_uart_props (
    input logic       clk,
    input logic       rst_n,
    input logic       tx,
    input logic       rx,
    input logic [7:0] tx_byte,
    input logic       tx_start,
    input logic       tx_busy,
    input logic       rx_byte_valid,
    input logic [7:0] rx_byte
);
  import sf_assert_pkg::*;

  localparam string VERSION    = "0.1.0";
  localparam string INSTANCE   = "uart_link";
  localparam string SOURCE     = "rtl/debug/sf_uart_link.sv";
  // Source lines: the RTL statement each property checks.

  int unsigned ua01 = 0;
  int unsigned ua02 = 0;
  int unsigned ua03 = 0;
  int unsigned ua04 = 0;

  initial begin
    sf_assert_registry::register("UA-01", "UART-REQ-001", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 34);  // source line
    sf_assert_registry::register("UA-02", "UART-REQ-006", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_PROTOCOL, 45);  // source line
    sf_assert_registry::register("UA-03", "UART-REQ-002", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 51);  // source line
    sf_assert_registry::register("UA-04", "UART-REQ-005", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_RESET, 33);  // source line
    $display("SF_ASSERT_PACKAGE instance=%s version=%s properties=4", INSTANCE, VERSION);
  end

  // UA-01: while the transmitter is idle the serial line must be high (8N1 idle).
  ua_01: assert property (@(posedge clk) disable iff (!rst_n) !tx_busy |-> tx)
    else begin
      ua01++;
      sf_assert_registry::note_violation("UA-01", "UART-REQ-001", INSTANCE);
    end

  // UA-02: an accepted start request must raise tx_busy on the next cycle.
  ua_02: assert property (@(posedge clk) disable iff (!rst_n) (tx_start && !tx_busy) |=> tx_busy)
    else begin
      ua02++;
      sf_assert_registry::note_violation("UA-02", "UART-REQ-006", INSTANCE);
    end

  // UA-03: a received byte is only announced while the stop bit is high.
  ua_03: assert property (@(posedge clk) disable iff (!rst_n) rx_byte_valid |-> rx)
    else begin
      ua03++;
      sf_assert_registry::note_violation("UA-03", "UART-REQ-002", INSTANCE);
    end

  // UA-04: asynchronous reset clears the transmitter busy state. This property is
  // intentionally NOT gated by disable iff, because it has to hold exactly while
  // reset is asserted.
  ua_04: assert property (@(posedge clk) !rst_n |-> !tx_busy)
    else begin
      ua04++;
      sf_assert_registry::note_violation("UA-04", "UART-REQ-005", INSTANCE);
    end

  final begin
    $display("SF_ASSERT_LOCAL instance=%s version=%s UA-01=%0d UA-02=%0d UA-03=%0d UA-04=%0d",
             INSTANCE, VERSION, ua01, ua02, ua03, ua04);
    sf_assert_registry::report();
  end
endmodule
