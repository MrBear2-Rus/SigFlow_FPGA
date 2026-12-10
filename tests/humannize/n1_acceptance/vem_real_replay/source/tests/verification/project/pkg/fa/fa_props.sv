`timescale 1ns/1ps
`include "uvm_macros.svh"

// SigFlow P3-02 -- full_adder properties, bound into the design.
//
// The combinational instance has no clock, so its checkers are immediate assertions
// in an explicit-sensitivity block: the same binding mechanism and the same registry
// identity as the clocked instance, with no invented clock or reset.
//
// Two details this file exists to get right, both found by running it:
//   * `always_comb` with a counter in the action block re-triggers itself
//     (DIDNOTCONVERGE), so the sensitivity list is explicit;
//   * an immediate assertion on a combinational DUT sees stale outputs at the
//     input-change delta, so it waits `SETTLE_NS` before sampling.
//
// The obligations are written in independent forms rather than copied from the RTL:
// an arithmetic form over both outputs, and a majority form over the carry.
//
// Checker package version: 0.1.0

module sf_fa_props (
    input logic a,
    input logic b,
    input logic cin,
    input logic sum,
    input logic cout
);
  import sf_assert_pkg::*;

  localparam string VERSION   = "0.1.0";
  localparam string INSTANCE  = "full_adder";
  localparam string SOURCE    = "examples/full_adder/src/full_adder.v";
  // Source lines: the RTL statement each property checks.
  localparam int    SETTLE_NS = 1;

  int unsigned fa01 = 0;
  int unsigned fa02 = 0;

  initial begin
    sf_assert_registry::register("FA-01", "FA-REQ-001", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 6);  // source line
    sf_assert_registry::register("FA-02", "FA-REQ-002", SOURCE, INSTANCE, sf_assert_pkg::SF_ASSERT_FUNCTIONAL, 7);  // source line
    $display("SF_ASSERT_PACKAGE instance=%s version=%s properties=2", INSTANCE, VERSION);
  end

  always @(a or b or cin or sum or cout) begin
    #(SETTLE_NS * 1ns);
    // FA-01: the two outputs together are the arithmetic sum of the inputs.
    fa_01: assert ({cout, sum} == (a + b + cin))
      else begin
        fa01++;
        sf_assert_registry::note_violation("FA-01", "FA-REQ-001", INSTANCE);
      end

    // FA-02: two or more asserted inputs must produce a carry (majority form).
    fa_02: assert (($countones({a, b, cin}) < 2) || cout)
      else begin
        fa02++;
        sf_assert_registry::note_violation("FA-02", "FA-REQ-002", INSTANCE);
      end
  end

  final begin
    $display("SF_ASSERT_LOCAL instance=%s version=%s FA-01=%0d FA-02=%0d",
             INSTANCE, VERSION, fa01, fa02);
    sf_assert_registry::report();
  end
endmodule
