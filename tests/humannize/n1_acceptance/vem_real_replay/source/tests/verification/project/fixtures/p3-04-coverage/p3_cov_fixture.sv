`timescale 1ns/1ps
// SigFlow P3-04 -- code-coverage audit fixture.
//
// Deliberately tiny and countable by hand: four statements in one clocked block,
// reachable through three exclusive branches, plus a reset branch. Stimulus 1
// reaches the reset branch, mode 0 and mode 1; stimulus 2 reaches the reset branch
// and the "else" branch. Merging the two runs must cover all four.
//
// The design under instrumentation is `p3_cov_dut`; the top only drives it and is
// not the subject of the count.

module p3_cov_dut (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [1:0] mode,
    input  logic [7:0] din,
    output logic [7:0] dout
);
  logic [7:0] acc;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      acc <= 8'h00;                        // L1 reset branch
    else if (mode == 2'd0)
      acc <= din;                          // L2 load
    else if (mode == 2'd1)
      acc <= acc + din;                    // L3 accumulate
    else
      acc <= acc;                          // L4 hold
  end

  assign dout = acc;
endmodule

module p3_cov_top;
  logic       clk = 0;
  logic       rst_n = 0;
  logic [1:0] mode = 0;
  logic [7:0] din = 0;
  logic [7:0] dout;
  int         stim = 1;

  always #5ns clk = ~clk;

  p3_cov_dut dut (.clk(clk), .rst_n(rst_n), .mode(mode), .din(din), .dout(dout));

  initial begin
    void'($value$plusargs("STIM=%d", stim));
    repeat (2) @(posedge clk);
    rst_n = 1'b1;
    if (stim == 1) begin
      mode = 2'd0; din = 8'hA5; @(posedge clk);
      mode = 2'd1; din = 8'h01; @(posedge clk);
    end
    else begin
      mode = 2'd2; din = 8'hFF; @(posedge clk);
    end
    repeat (2) @(posedge clk);
    $display("COV_FIXTURE_DONE stim=%0d dout=0x%02h", stim, dout);
    $finish;
  end
endmodule
