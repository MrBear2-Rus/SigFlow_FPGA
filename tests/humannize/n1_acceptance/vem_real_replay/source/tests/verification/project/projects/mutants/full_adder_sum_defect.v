`timescale 1ns/1ps
// SigFlow P2 -- preset defect (mutant) for the full_adder instance.
//
// The sum output is wrong only for the input combination a=1,b=0,cin=1
// (the correct sum is 0). The carry expression is unchanged. This file is a
// separate DUT used only by the defect-detection scenario; the example RTL under
// examples/full_adder/src is not modified.
module full_adder(
    input wire a, b, cin,
    output wire sum, cout
);
    assign sum  = (a == 1'b1 && b == 1'b0 && cin == 1'b1) ? 1'b1 : (a ^ b ^ cin);
    assign cout = (a & b) | (a & cin) | (b & cin);
endmodule
