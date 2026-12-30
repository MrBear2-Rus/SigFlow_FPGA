// SigFlow P2 -- UART interface.
//
// 8N1 serial link with a parallel stimulus port. The platform core never sees
// this file's signal names: only the uart package and the tb top do.

interface uart_if;
  logic       clk;
  logic       rst_n;

  // Parallel stimulus port for the DUT's transmitter.
  logic [7:0] tx_byte;
  logic       tx_start;
  logic       tx_busy;

  // Serial line: DUT output (tx) and DUT input (rx), both idle high.
  logic       tx;
  logic       rx;

  // Parallel observation port of the DUT's receiver.
  logic       rx_byte_valid;
  logic [7:0] rx_byte;

  modport DRV (output tx_byte, tx_start, rx, rst_n, input clk, tx_busy, rx_byte_valid, rx_byte, tx);
  modport MON (input clk, rst_n, tx_byte, tx_start, tx_busy, tx, rx, rx_byte_valid, rx_byte);
endinterface
