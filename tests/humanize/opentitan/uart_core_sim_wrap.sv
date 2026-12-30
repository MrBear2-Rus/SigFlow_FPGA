// Thin simulation wrapper around fixed OpenTitan uart_core for restricted 8N1 TX observation.
// Does not modify or replace DUT internals.
module uart_core_sim_wrap (
  input  logic        clk_i,
  input  logic        rst_ni,
  input  logic        tx_en_i,
  input  logic [15:0] nco_i,
  input  logic [7:0]  wdata_i,
  input  logic        wdata_qe_i,
  output logic        tx_o,
  output logic        status_txempty_o,
  output logic        status_txidle_o,
  output logic        status_txfull_o,
  output logic        intr_tx_done_o
);
  import uart_reg_pkg::*;

  uart_reg2hw_t reg2hw;
  uart_hw2reg_t hw2reg;
  logic intr_tx_done_q;

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      intr_tx_done_q <= 1'b0;
    end else if (hw2reg.intr_state.tx_done.de) begin
      intr_tx_done_q <= hw2reg.intr_state.tx_done.d;
    end
  end

  always_comb begin
    reg2hw = '0;
    reg2hw.ctrl.tx.q             = tx_en_i;
    reg2hw.ctrl.nco.q            = nco_i;
    reg2hw.wdata.q               = wdata_i;
    reg2hw.wdata.qe              = wdata_qe_i;
    reg2hw.intr_enable.tx_done.q = 1'b1;
    reg2hw.intr_state.tx_done.q  = intr_tx_done_q;
  end

  logic unused_lsio;
  logic unused_tw, unused_te, unused_rw, unused_ro, unused_rf, unused_rb, unused_rt, unused_rp;

  uart_core dut (
    .clk_i              (clk_i),
    .rst_ni             (rst_ni),
    .reg2hw             (reg2hw),
    .hw2reg             (hw2reg),
    .rx                 (1'b1),
    .tx                 (tx_o),
    .lsio_trigger_o     (unused_lsio),
    .intr_tx_watermark_o(unused_tw),
    .intr_tx_empty_o    (unused_te),
    .intr_rx_watermark_o(unused_rw),
    .intr_tx_done_o     (intr_tx_done_o),
    .intr_rx_overflow_o (unused_ro),
    .intr_rx_frame_err_o(unused_rf),
    .intr_rx_break_err_o(unused_rb),
    .intr_rx_timeout_o  (unused_rt),
    .intr_rx_parity_err_o(unused_rp)
  );

  assign status_txempty_o = hw2reg.status.txempty.d;
  assign status_txidle_o  = hw2reg.status.txidle.d;
  assign status_txfull_o  = hw2reg.status.txfull.d;
endmodule
