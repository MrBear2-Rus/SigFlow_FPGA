// SigFlow P3-06 preset defect (mutant) -- full_adder_sum_or
//
// Origin: examples\full_adder\src\full_adder.v (unmodified in the tree)
// Exactly one change:
//   assign sum = a ^ b ^ cin;
//   -> assign sum = a | b | cin;
//
// Mechanism: the sum output is computed with OR instead of XOR
// Designated checker: assertion FA-01 ({cout,sum} == a+b+cin) and the truth-table scoreboard

`timescale 1ns/1ps
module full_adder(
    input wire a, b, cin,
    output wire sum, cout
);
    assign sum = a | b | cin;
    assign cout = (a & b) | (a & cin) | (b & cin);
endmodule
