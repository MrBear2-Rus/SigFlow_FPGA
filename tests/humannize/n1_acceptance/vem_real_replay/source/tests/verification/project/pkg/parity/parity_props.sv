`timescale 1ns/1ps
`include "uvm_macros.svh"

// SigFlow P5-05 -- parity generator properties, bound into the design.
//
// Same shape as the full-adder checker (combinational, immediate assertions in an
// explicit-sensitivity block, no invented clock), but the obligation is different: a
// wide bus and a strobe instead of 1-bit operands. The two checks are written in
// independent forms rather than copied from the RTL expression.
//
// Checker package version: 0.1.0

module sf_parity_props (
    input logic [7:0] data,
    input logic       en,
    input logic       parity_odd,
    input logic       valid
);
  import sf_assert_pkg::*;

  localparam string VERSION   = "0.1.0";
  localparam string INSTANCE  = "parity_link";
  localparam string SOURCE    = "tests/verification/project/pkg/parity/rtl/sf_parity_link.sv";
  localparam int    SETTLE_NS = 1;

  int unsigned pa01 = 0;
  int unsigned pa02 = 0;

  initial begin
    sf_assert_registry::register("PA-01", "PARITY-REQ-001", SOURCE, INSTANCE,
                                 sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 14);  // source line
    sf_assert_registry::register("PA-02", "PARITY-REQ-002", SOURCE, INSTANCE,
                                 sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 15);  // source line
    $display("SF_ASSERT_PACKAGE instance=%s version=%s properties=2", INSTANCE, VERSION);
  end

  always @(data or en or parity_odd or valid) begin
    #(SETTLE_NS * 1ns);
    // PA-01: odd parity means the bit is 1 exactly when the byte has an even number of
    // ones. Stated as a count, not as the RTL's reduction operator.
    pa_01: assert (parity_odd == ((9 - $countones({1'b0, data})) % 2 == 1))
      else begin
        pa01++;
        sf_assert_registry::note_violation("PA-01", "PARITY-REQ-001", INSTANCE);
      end

    // PA-02: the strobe is a pass-through obligation, independent of the data path.
    pa_02: assert (valid == en)
      else begin
        pa02++;
        sf_assert_registry::note_violation("PA-02", "PARITY-REQ-002", INSTANCE);
      end
  end

  final begin
    $display("SF_ASSERT_LOCAL instance=%s version=%s PA-01=%0d PA-02=%0d",
             INSTANCE, VERSION, pa01, pa02);
    sf_assert_registry::report();
  end
endmodule
