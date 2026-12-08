`ifndef SYNTHESIS
`timescale 1ns/1ps
module tb;
    reg a, b, cin;
    wire sum, cout;
    top dut(.a(a), .b(b), .cin(cin), .sum(sum), .cout(cout));
    initial begin
        a = 0;
        b = 0;
        cin = 0;
        #10;
        cin = 1;
        #10;
        b = 1;
        cin = 0;
        #10;
        cin = 1;
        #10;
        a = 1;
        b = 0;
        cin = 0;
        #10;
        cin = 1;
        #10;
        b = 1;
        cin = 0;
        #10;
        cin = 1;
        #10;
        $finish;
    end
endmodule
`endif
