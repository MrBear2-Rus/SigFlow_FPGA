`timescale 1ns/1ps
// SigFlow P2 -- preset defect (mutant) for the full_adder instance.
//
// The carry output is wrong only for the input combination a=1,b=1,cin=0
// (the correct carry is 1). The sum expression is unchanged. This file is a
// separate DUT used only by the defect-detection scenario; the example RTL under
// examples/full_adder/src is not modified.
module full_adder(
    input wire a, b, cin,
    output wire sum, cout
);
    assign sum  = a ^ b ^ cin;
    assign cout = (a & b) ? 1'b0 : ((a & cin) | (b & cin));
endmodule
