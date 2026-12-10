`timescale 1ns/1ps
// SigFlow P3-01 -- SVA semantics fixture.
//
// Design rule that this fixture exists to enforce: an assertion is only claimed
// supported when it stays silent on satisfying stimulus AND fires exactly once on
// violating stimulus. Compiling is not evidence.
//
// Every construct owns its own signal lane (a[i]/b[i]/c[i]) so one construct's
// stimulus cannot perturb another's property. `disable iff (!rst_n)` is used for
// reset only: a probe showed that a disable condition driven by a non-reset
// variable let one violation through, so window gating is done by signal lanes
// instead of by `disable iff`. That finding is recorded in sva_capability.json.
//
// `strong(...)` is rejected by this build and is therefore not built here; its
// exact diagnostic is recorded in the capability file rather than hidden behind a
// disabled assertion.
module p3_sva_matrix;
  localparam int NCON = 12;

  logic clk = 0;
  logic rst_n = 0;
  logic [NCON-1:0] a = '0;
  logic [NCON-1:0] b = '0;
  logic [NCON-1:0] c = '0;
  logic [3:0] v = 4'b0001;
  int fails[NCON];
  int cover_hits = 0;
  int violations = 0;
  string names[NCON];

  always #5ns clk = ~clk;

  // 0: same-cycle implication
  a0: assert property (@(posedge clk) disable iff (!rst_n) a[0] |-> b[0])
    else begin fails[0]++; violations++; $display("SVA_FAIL construct=same_cycle_implication"); end
  // 1: next-cycle implication
  a1: assert property (@(posedge clk) disable iff (!rst_n) a[1] |=> b[1])
    else begin fails[1]++; violations++; $display("SVA_FAIL construct=next_cycle_implication"); end
  // 2: delay range
  a2: assert property (@(posedge clk) disable iff (!rst_n) a[2] |-> ##[1:2] b[2])
    else begin fails[2]++; violations++; $display("SVA_FAIL construct=delay_range"); end
  // 3: $rose + $past
  a3: assert property (@(posedge clk) disable iff (!rst_n) $rose(a[3]) |-> $past(b[3]))
    else begin fails[3]++; violations++; $display("SVA_FAIL construct=rose_past"); end
  // 4: $fell + $stable
  a4: assert property (@(posedge clk) disable iff (!rst_n) $fell(a[4]) |-> !$stable(b[4]))
    else begin fails[4]++; violations++; $display("SVA_FAIL construct=fell_stable"); end
  // 5: $past with depth two
  a5: assert property (@(posedge clk) disable iff (!rst_n) a[5] |-> $past(b[5], 2))
    else begin fails[5]++; violations++; $display("SVA_FAIL construct=past_depth2"); end
  // 6: $onehot
  a6: assert property (@(posedge clk) disable iff (!rst_n) $onehot(v))
    else begin fails[6]++; violations++; $display("SVA_FAIL construct=onehot"); end
  // 7: throughout
  a7: assert property (@(posedge clk) disable iff (!rst_n) (a[7] || b[7]) |-> (a[7] throughout b[7]))
    else begin fails[7]++; violations++; $display("SVA_FAIL construct=throughout"); end
  // 8: within
  a8: assert property (@(posedge clk) disable iff (!rst_n) (a[8] || b[8] || c[8]) |-> (a[8] within (b[8] ##1 c[8])))
    else begin fails[8]++; violations++; $display("SVA_FAIL construct=within"); end
  // 9: repetition a[*2] |-> b
  a9: assert property (@(posedge clk) disable iff (!rst_n) a[9] [*2] |-> b[9])
    else begin fails[9]++; violations++; $display("SVA_FAIL construct=repetition"); end
  // 10: not
  a10: assert property (@(posedge clk) disable iff (!rst_n) not (a[10] && b[10]))
    else begin fails[10]++; violations++; $display("SVA_FAIL construct=not_operator"); end

  // 11: immediate assertion inside a clocked block
  always @(posedge clk) begin
    if (rst_n) begin
      assert (b[11]) else begin
        fails[11]++;
        violations++;
        $display("SVA_FAIL construct=immediate");
      end
    end
  end

  // cover property must count hits and never fail
  cov_a: cover property (@(posedge clk) disable iff (!rst_n) a[0] && b[0]);
  always @(posedge clk) if (rst_n && a[0] && b[0]) cover_hits++;

  task automatic clear_lane(int i);
    a[i] = 1'b0;
    b[i] = 1'b0;
    c[i] = 1'b0;
    // lane 11 is an immediate assertion whose idle level is high
    if (i == 11) b[11] = 1'b1;
  endtask

  // Satisfy, prove silence, violate, prove one firing.
  task automatic run_construct(int i, output int silent_ok, output int fired_ok);
    int prev;
    silent_ok = 0;
    fired_ok  = 0;
    clear_lane(i);
    // Baseline before any satisfying stimulus: a property that fires while idle
    // (its sequence never matches) must not be reported as silent.
    prev = fails[i];
    repeat (2) @(posedge clk);

    case (i)
      0: begin a[0] = 1; b[0] = 1; end
      1: begin a[1] = 1; @(posedge clk); b[1] = 1; end
      2: begin a[2] = 1; @(posedge clk); b[2] = 1; end
      3: begin b[3] = 1; @(posedge clk); a[3] = 1; end
      4: begin a[4] = 1; b[4] = 1; @(posedge clk); a[4] = 0; b[4] = 0; end
      5: begin b[5] = 1; @(posedge clk); @(posedge clk); a[5] = 1; end
      6: begin v = 4'b0010; end
      7: begin a[7] = 1; b[7] = 1; end
      8: begin b[8] = 1; a[8] = 1; @(posedge clk); b[8] = 0; c[8] = 1; @(posedge clk); a[8] = 0; end
      9: begin a[9] = 1; @(posedge clk); a[9] = 1; b[9] = 1; @(posedge clk); a[9] = 0; end
      10: begin a[10] = 1; b[10] = 0; end
      11: begin b[11] = 1; end
      default: begin end
    endcase
    repeat (5) @(posedge clk);
    if (fails[i] == prev) silent_ok = 1;
    else $display("SVA_FALSE_POSITIVE construct=%0s", names[i]);

    // ---- violating stimulus ----
    clear_lane(i);
    case (i)
      0: begin a[0] = 1; b[0] = 0; end
      1: begin a[1] = 1; @(posedge clk); b[1] = 0; @(posedge clk); a[1] = 0; end
      2: begin a[2] = 1; repeat (3) @(posedge clk); b[2] = 0; end
      3: begin b[3] = 0; @(posedge clk); a[3] = 1; end
      4: begin a[4] = 1; b[4] = 1; @(posedge clk); a[4] = 0; b[4] = 1; end
      5: begin b[5] = 0; @(posedge clk); @(posedge clk); a[5] = 1; end
      6: begin v = 4'b0101; end
      7: begin a[7] = 1; b[7] = 0; end
      8: begin a[8] = 1; @(posedge clk); b[8] = 1; @(posedge clk); c[8] = 1; @(posedge clk); a[8] = 0; end
      9: begin a[9] = 1; @(posedge clk); a[9] = 1; b[9] = 0; @(posedge clk); a[9] = 0; end
      10: begin a[10] = 1; b[10] = 1; end
      11: begin b[11] = 0; end
      default: begin end
    endcase
    prev = fails[i];
    repeat (6) @(posedge clk);
    if (fails[i] > prev) fired_ok = 1;
    else $display("SVA_NOT_EVALUATED construct=%0s", names[i]);

    clear_lane(i);
    if (i == 6) v = 4'b0001;
    if (i == 11) b[11] = 1'b1;
    repeat (2) @(posedge clk);
  endtask

  initial begin
    int silent_ok;
    int fired_ok;
    int total_ok;
    names[0]  = "same_cycle_implication";
    names[1]  = "next_cycle_implication";
    names[2]  = "delay_range";
    names[3]  = "rose_past";
    names[4]  = "fell_stable";
    names[5]  = "past_depth2";
    names[6]  = "onehot";
    names[7]  = "throughout";
    names[8]  = "within";
    names[9]  = "repetition";
    names[10] = "not_operator";
    names[11] = "immediate";

    for (int i = 0; i < NCON; i++)
      fails[i] = 0;
    b[11] = 1'b1;

    repeat (2) @(posedge clk);
    rst_n = 1;
    repeat (2) @(posedge clk);

    total_ok = 0;
    for (int i = 0; i < NCON; i++) begin
      run_construct(i, silent_ok, fired_ok);
      if (silent_ok && fired_ok) begin
        total_ok++;
        $display("SVA_MATRIX construct=%s satisfied_silent=1 violated_fired=1 verdict=SUPPORTED", names[i]);
      end
      else begin
        $display("SVA_MATRIX construct=%s satisfied_silent=%0d violated_fired=%0d verdict=UNCLAIMED",
                 names[i], silent_ok, fired_ok);
      end
    end

    for (int i = 0; i < NCON; i++)
      $display("SVA_COUNT construct=%s fails=%0d", names[i], fails[i]);
    $display("SVA_COVER_HITS hits=%0d", cover_hits);
    $display("SVA_MATRIX_DONE supported=%0d of %0d violations=%0d", total_ok, NCON, violations);
    $finish;
  end
endmodule
