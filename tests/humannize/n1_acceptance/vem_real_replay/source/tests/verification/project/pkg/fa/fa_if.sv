// SigFlow P2 -- combinational full_adder interface.
//
// Deliberately minimised: three stimulus inputs and two observed outputs, no
// clock, no reset. A combinational instance must not invent a clock or a reset,
// and the platform core has no knowledge of either.

interface fa_if;
  logic a;
  logic b;
  logic cin;
  logic sum;
  logic cout;

  modport DRV (output a, b, cin, input sum, cout);
  modport MON (input a, b, cin, sum, cout);
endinterface
