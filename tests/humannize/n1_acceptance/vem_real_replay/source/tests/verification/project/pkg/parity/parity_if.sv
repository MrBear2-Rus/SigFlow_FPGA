// SigFlow P5-05 -- parity generator interface.
//
// Combinational, like the full adder, but with a wide stimulus bus and a strobe, so a
// component template that assumed 1-bit operands would not fit.

interface parity_if;
  logic [7:0] data;
  logic       en;
  logic       parity_odd;
  logic       valid;

  modport DRV (output data, en, input parity_odd, valid);
  modport MON (input data, en, parity_odd, valid);
endinterface
