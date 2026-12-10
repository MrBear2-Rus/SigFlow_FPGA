// SigFlow -- P5-05 new component: an 8-bit odd-parity generator with a valid strobe.
//
// A third design class, deliberately different from both existing ones: combinational
// like the full adder, but with a wide bus input (not 1-bit operands) and a handshake
// strobe, so a component template that only fits 1-bit DUTs would not generalise here.

`timescale 1ns/1ps
module sf_parity_link (
    input  wire [7:0] data,
    input  wire       en,
    output logic      parity_odd,
    output logic      valid
);
    // odd parity: 1 when the byte has an even number of ones
    assign parity_odd = ^data;  // defect: even parity
    assign valid      = en;
endmodule
