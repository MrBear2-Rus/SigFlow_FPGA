`include "uvm_macros.svh"

// SigFlow P2/P3 -- UART instance package (first design class).
//
// Reuses the platform core unchanged: the checker, the active/passive agent
// contract, the configuration-rejection path, and the unified diagnostics are all
// protocol-agnostic. What lives here is only what is UART-specific: the item fields,
// the 8N1 encoder/decoder model, the parallel and serial BFMs, the sequences, the
// tests, and the functional coverage.
//
// The prediction never comes from the DUT: the transmitter's expected byte is the
// byte the driver applied, and the receiver's expected byte is the byte the driver
// encoded onto the serial line.

package sf_uart_pkg;
  import uvm_pkg::*;
  import sf_platform_pkg::*;

  localparam int UART_TX = 0;
  localparam int UART_RX = 1;

  // ---------------------------------------------------------------------------
  // Item: one byte in one direction.
  // ---------------------------------------------------------------------------
  class uart_item extends sf_item_base;
    `uvm_object_utils(uart_item)

    bit [7:0] data;
    bit       is_rx;     // 0 = transmitter path, 1 = receiver path

    function new(string name = "uart_item");
      super.new(name);
      data  = 8'h00;
      is_rx = UART_TX;
    endfunction

    virtual function void do_copy(uvm_object rhs);
      uart_item typed_rhs;
      if (!$cast(typed_rhs, rhs)) begin
        `uvm_fatal("UART_COPY", "copy source is not a uart_item")
        return;
      end
      super.do_copy(rhs);
      data  = typed_rhs.data;
      is_rx = typed_rhs.is_rx;
    endfunction

    virtual function bit do_compare(uvm_object rhs, uvm_comparer comparer);
      uart_item typed_rhs;
      if (!$cast(typed_rhs, rhs))
        return 0;
      return super.do_compare(rhs, comparer) &&
             (data == typed_rhs.data) && (is_rx == typed_rhs.is_rx);
    endfunction

    virtual function string convert2string();
      return $sformatf("dir=%s data=0x%02h [%s]", is_rx ? "RX" : "TX", data, tag);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Configuration: the divider ratio is derived and validated here, not in the
  // platform core and not in the RTL.
  // ---------------------------------------------------------------------------
  class uart_config extends sf_config_base;
    `uvm_object_utils(uart_config)

    int unsigned clk_hz;
    int unsigned baud;
    int unsigned clk_period_ns;
    int unsigned settle_clocks;
    int unsigned budget_ns;
    string       inject;      // none | reset

    function new(string name = "uart_config");
      super.new(name);
      protocol      = "uart";
      clk_hz        = 12000;
      baud          = 1000;
      clk_period_ns = 10;
      settle_clocks = 2;
      budget_ns     = 2000000;
      inject        = "none";
    endfunction

    // Divider as programmed in the DUT: round(clk_hz / baud).
    function int unsigned divider();
      return (clk_hz + baud / 2) / baud;
    endfunction

    virtual function void validate(ref string errors[$]);
      super.validate(errors);
      if (baud == 0)
        errors.push_back("baud must be non-zero");
      else if (divider() < 10)
        // The DUT's receiver needs several clocks of synchroniser latency before its
        // mid-bit sample point; a divider below 10 samples outside the frame.
        errors.push_back($sformatf("divider %0d is too small for the DUT receiver (needs >= 10)",
                                   divider()));
      if (clk_period_ns == 0)
        errors.push_back("clk_period_ns must be non-zero");
      if (inject != "none" && inject != "reset")
        errors.push_back($sformatf("unknown inject mode '%s'", inject));
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Reference model: an independent 8N1 encoder/decoder. Bit 0 is the start bit, bits
  // 1..8 are the data LSB first, bit 9 is the stop bit.
  // ---------------------------------------------------------------------------
  class uart_model extends uvm_object;
    `uvm_object_utils(uart_model)

    function new(string name = "uart_model");
      super.new(name);
    endfunction

    function bit frame_bit(int unsigned index, bit [7:0] data);
      if (index == 0) return 1'b0;              // start
      if (index >= 1 && index <= 8) return data[index-1];
      return 1'b1;                              // stop
    endfunction

    // Returns 0 when the framing is illegal (bad start or stop bit).
    function bit decode(bit [9:0] raw, output bit [7:0] data);
      bit [7:0] value;
      value = 8'h00;
      for (int i = 0; i < 8; i++)
        value[i] = raw[i+1];
      data = value;
      return (raw[0] == 1'b0) && (raw[9] == 1'b1);
    endfunction

    // Transmitter prediction: the byte the driver applied.
    function bit [7:0] predict_tx(bit [7:0] applied);
      return applied;
    endfunction

    // Receiver prediction: the byte the driver encoded on the serial line.
    function bit [7:0] predict_rx(bit [7:0] driven);
      return driven;
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Functional coverage (P3-03). The bins are declared by this protocol package, not
  // by the platform: nothing here is visible to a combinational instance, and no
  // generic UART bin set leaks into the core. Sampling is explicit (no clocking
  // event) so the monitor controls exactly which observations are measured.
  //
  // Denominator: dir 2 + class 5 + cross 10 = 17 declared bins; report() prints both
  // the declared count and the tool's per-instance percentage so the numbers can be
  // reconciled.
  // ---------------------------------------------------------------------------
  // Plain class, deliberately not a uvm_object: a cross inside a UVM-registered
  // class makes the MinGW C++ emitter write an invalid universal-character escape
  // in this build, while the same covergroup in a plain class builds and samples
  // correctly. The holder needs no factory registration.
  class uart_coverage;

    bit       is_rx;
    bit [7:0] data;
    bit [1:0] data_class;   // 0 zero, 1 ones, 2 alternating, 3 other
    int unsigned samples;

    covergroup cg_uart;
      cp_dir: coverpoint is_rx {
        bins tx = {1'b0};
        bins rx = {1'b1};
      }
      // Value classes are computed by sample() and declared as single-value bins:
      // range and multi-value bins inside a UVM-registered class break the MinGW C++
      // emitter (invalid universal-character escape), and single-value bins keep the
      // denominator explicit.
      cp_class: coverpoint data_class {
        bins zero = {2'd0};
        bins ones = {2'd1};
        bins alt  = {2'd2};
        bins other = {2'd3};
      }
      // Low two bits: a finer dimension that random draws fill differently per seed,
      // so a seed change is visible in the sampled values even when the coarse bin set
      // is already saturated.
      cp_low2: coverpoint data[1:0] {
        bins p0 = {2'd0};
        bins p1 = {2'd1};
        bins p2 = {2'd2};
        bins p3 = {2'd3};
      }
      cross cp_dir, cp_class;
    endgroup

    function new(string name = "uart_coverage");
      is_rx   = 1'b0;
      data    = 8'h00;
      samples = 0;
      cg_uart = new();
    endfunction

    function void sample(bit rx_dir, bit [7:0] value);
      is_rx = rx_dir;
      data  = value;
      if (value == 8'h00)      data_class = 2'd0;
      else if (value == 8'hFF) data_class = 2'd1;
      else if (value == 8'h55 || value == 8'hAA) data_class = 2'd2;
      else                     data_class = 2'd3;
      samples++;
      cg_uart.sample();
    endfunction

    function void report(string inst);
      $display("SF_COVERAGE name=uart.cg_uart instance=%s req=UART-REQ-001,UART-REQ-002 samples=%0d coverage=%0.2f bins=18 dir=2 class=4 low2=4 cross=8",
               inst, samples, cg_uart.get_inst_coverage());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Sequencer and sequences.
  // ---------------------------------------------------------------------------
  class uart_sequencer extends uvm_sequencer #(uart_item);
    `uvm_component_utils(uart_sequencer)

    function new(string name = "uart_sequencer", uvm_component parent = null);
      super.new(name, parent);
    endfunction
  endclass

  class uart_tx_seq extends uvm_sequence #(uart_item);
    `uvm_object_utils(uart_tx_seq)

    bit [7:0]    bytes[$];
    bit          inject_reset;

    function new(string name = "uart_tx_seq");
      super.new(name);
      inject_reset = 0;
    endfunction

    task body();
      uart_item req;
      for (int i = 0; i < bytes.size(); i++) begin
        req = uart_item::type_id::create($sformatf("tx_%0d", i));
        start_item(req);
        req.data  = bytes[i];
        req.is_rx = UART_TX;
        req.tag   = (inject_reset && i == 1) ? "applied_reset" : "applied";
        finish_item(req);
      end
    endtask
  endclass

  class uart_rx_seq extends uvm_sequence #(uart_item);
    `uvm_object_utils(uart_rx_seq)

    bit [7:0] bytes[$];

    function new(string name = "uart_rx_seq");
      super.new(name);
    endfunction

    task body();
      uart_item req;
      for (int i = 0; i < bytes.size(); i++) begin
        req = uart_item::type_id::create($sformatf("rx_%0d", i));
        start_item(req);
        req.data  = bytes[i];
        req.is_rx = UART_RX;
        req.tag   = "applied";
        finish_item(req);
      end
    endtask
  endclass

  // ---------------------------------------------------------------------------
  // Driver. Owns reset sequencing, the parallel transmitter BFM, and the serial
  // receiver BFM. The receiver BFM is non-blocking so a full-duplex scenario can
  // transmit while a serial frame is being driven; a busy guard serialises
  // back-to-back receiver frames.
  // ---------------------------------------------------------------------------
  class uart_driver extends uvm_driver #(uart_item);
    `uvm_component_utils(uart_driver)

    virtual uart_if vif;
    bit             is_active;
    int unsigned    divider;
    int unsigned    clk_period_ns;
    string          inject;
    int unsigned    drive_count;
    bit             reset_done;
    bit             rx_busy;
    uart_model      model;

    uvm_analysis_port #(uart_item) applied_ap;

    function new(string name = "uart_driver", uvm_component parent = null);
      super.new(name, parent);
      is_active     = 1;
      divider       = 12;
      clk_period_ns = 10;
      inject        = "none";
      drive_count   = 0;
      reset_done    = 0;
      rx_busy       = 0;
      model         = new("driver_model");
      applied_ap    = new("applied_ap", this);
    endfunction

    task apply_reset(int unsigned clocks);
      vif.rst_n = 1'b0;
      vif.tx_byte  = 8'h00;
      vif.tx_start = 1'b0;
      vif.rx       = 1'b1;
      repeat (clocks) @(negedge vif.clk);
      vif.rst_n = 1'b1;
      repeat (2) @(negedge vif.clk);
    endtask

    task drive_tx(uart_item it);
      uart_item published;
      // Wait for the transmitter to be idle before starting a new frame.
      @(negedge vif.clk);
      while (vif.tx_busy) @(negedge vif.clk);
      vif.tx_byte  = it.data;
      vif.tx_start = 1'b1;
      published = uart_item::type_id::create("applied");
      published.copy(it);
      published.tag = "applied";
      applied_ap.write(published);
      drive_count++;
      @(negedge vif.clk);
      vif.tx_start = 1'b0;

      if (it.tag == "applied_reset" && !reset_done) begin
        // Mid-frame reset injection: abort the frame on purpose so the checker has
        // to clean up an outstanding expectation.
        reset_done = 1;
        sf_emit_diag("inject_reset", get_full_name(), "reset asserted mid-frame");
        repeat (5 * divider) @(negedge vif.clk);
        apply_reset(2 * divider);
      end
      else begin
        // Wait for the frame to be shifted out, so item_done means "the frame was
        // transmitted" and back-to-back items cannot overlap.
        @(negedge vif.clk);
        while (!vif.tx_busy) @(negedge vif.clk);
        while (vif.tx_busy) @(negedge vif.clk);
        repeat (2) @(negedge vif.clk);
      end
    endtask

    task drive_rx_frame(bit [7:0] data);
      rx_busy = 1'b1;
      for (int i = 0; i < 10; i++) begin
        vif.rx = model.frame_bit(i, data);
        repeat (divider) @(negedge vif.clk);
      end
      vif.rx = 1'b1;
      rx_busy = 1'b0;
    endtask

    task drive_rx(uart_item it);
      uart_item published;
      while (rx_busy) @(negedge vif.clk);
      published = uart_item::type_id::create("applied");
      published.copy(it);
      published.tag = "applied";
      applied_ap.write(published);
      drive_count++;
      // Non-blocking BFM: the frame is driven in the background so a transmitter
      // transaction can overlap with it (full duplex).
      fork
        drive_rx_frame(it.data);
      join_none
    endtask

    task run_phase(uvm_phase phase);
      if (!is_active) begin
        sf_emit_diag("passive", get_full_name(), "driver disabled, interface untouched");
        return;
      end
      apply_reset(4);
      forever begin
        seq_item_port.get_next_item(req);
        if (req.is_rx) drive_rx(req);
        else           drive_tx(req);
        seq_item_port.item_done();
      end
    endtask
  endclass

  // ---------------------------------------------------------------------------
  // Monitor: independent serial decoder for the DUT transmitter, parallel observation
  // for the DUT receiver, a reset watcher that emits a reset event, and functional
  // coverage sampling.
  // ---------------------------------------------------------------------------
  class uart_monitor extends uvm_component;
    `uvm_component_utils(uart_monitor)

    virtual uart_if vif;
    int unsigned    divider;
    int unsigned    clk_period_ns;
    bit             abort_decode;
    int unsigned    tx_count;
    int unsigned    rx_count;
    int unsigned    framing_errors;
    uart_model      model;
    uart_coverage   cov;
    uvm_analysis_port #(uart_item) obs_ap;

    function new(string name = "uart_monitor", uvm_component parent = null);
      super.new(name, parent);
      divider       = 12;
      clk_period_ns = 10;
      abort_decode  = 0;
      tx_count      = 0;
      rx_count      = 0;
      framing_errors = 0;
      model         = new("monitor_model");
      cov           = new("monitor_coverage");
      obs_ap        = new("obs_ap", this);
    endfunction

    task publish(string tag, bit is_rx, bit [7:0] data);
      uart_item obs;
      obs = uart_item::type_id::create("obs");
      obs.data  = data;
      obs.is_rx = is_rx;
      obs.tag   = tag;
      if (tag == "observed")
        cov.sample(is_rx, data);
      obs_ap.write(obs);
    endtask

    // Independent 8N1 decoder. Samples the line in the middle of every bit.
    task decode_loop();
      bit [9:0] raw;
      bit [7:0] data;
      bit       framing_ok;
      forever begin
        @(negedge vif.clk);
        if (vif.rst_n == 1'b0) continue;
        if (vif.tx == 1'b0) begin
          // Move to the middle of the start bit, then sample each bit centre.
          repeat (divider / 2) @(negedge vif.clk);
          if (vif.tx !== 1'b0) continue;
          raw = 10'h3FF;
          raw[0] = vif.tx;
          abort_decode = 0;
          for (int i = 1; i < 10; i++) begin
            repeat (divider) @(negedge vif.clk);
            // The reset watcher samples every clock, so a short reset that falls
            // between two bit samples still aborts the frame here.
            if (abort_decode || vif.rst_n == 1'b0) begin
              abort_decode = 1;
              i = 10;
            end
            else begin
              raw[i] = vif.tx;
            end
          end
          if (!abort_decode) begin
            framing_ok = model.decode(raw, data);
            if (!framing_ok) begin
              // A frame without a valid start/stop bit is not a byte: report it and do
              // not publish it, otherwise the checker would match data that was never
              // framed correctly.
              framing_errors++;
              sf_emit_diag("uart_framing_error", get_full_name(),
                           $sformatf("raw=0x%03h", raw));
            end
            else begin
              tx_count++;
              publish("observed", UART_TX, data);
            end
          end
        end
      end
    endtask

    task observe_loop();
      forever begin
        @(negedge vif.clk);
        if (vif.rst_n == 1'b1 && vif.rx_byte_valid == 1'b1) begin
          rx_count++;
          publish("observed", UART_RX, vif.rx_byte);
        end
      end
    endtask

    task reset_watch_loop();
      bit prev_rst;
      prev_rst = 1'b1;
      forever begin
        @(negedge vif.clk);
        if (prev_rst == 1'b1 && vif.rst_n == 1'b0) begin
          abort_decode = 1;
          publish("reset", UART_TX, 8'h00);
        end
        prev_rst = vif.rst_n;
      end
    endtask

    task run_phase(uvm_phase phase);
      fork
        decode_loop();
        observe_loop();
        reset_watch_loop();
      join_none
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      cov.report(get_full_name());
      if (framing_errors > 0)
        $display("SF_FRAMING_ERRORS count=%0d instance=%s", framing_errors, get_full_name());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Agent.
  // ---------------------------------------------------------------------------
  class uart_agent extends sf_agent_base;
    `uvm_component_utils(uart_agent)

    uart_sequencer  sqr;
    uart_driver     drv;
    uart_monitor    mon;
    uart_config     cfg_uart;
    virtual uart_if vif;

    uvm_analysis_port #(uart_item) applied_ap;
    uvm_analysis_port #(uart_item) obs_ap;

    function new(string name = "uart_agent", uvm_component parent = null);
      super.new(name, parent);
      applied_ap = new("applied_ap", this);
      obs_ap     = new("obs_ap", this);
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if (!$cast(cfg_uart, cfg)) begin
        sf_emit_diag("config_rejected", get_full_name(), "agent did not receive a uart_config");
        `uvm_fatal("SF_AGENT", $sformatf("%s: expected uart_config", get_full_name()))
        return;
      end
      if (!uvm_config_db#(virtual uart_if)::get(this, "", "vif", vif)) begin
        sf_emit_diag("config_rejected", get_full_name(), "no virtual interface bound");
        `uvm_fatal("SF_VIF", $sformatf("%s: virtual uart_if binding missing", get_full_name()))
        return;
      end

      sqr = uart_sequencer::type_id::create("sqr", this);
      drv = uart_driver::type_id::create("drv", this);
      mon = uart_monitor::type_id::create("mon", this);

      drv.vif           = vif;
      drv.is_active     = is_active;
      drv.divider       = cfg_uart.divider();
      drv.clk_period_ns = cfg_uart.clk_period_ns;
      drv.inject        = cfg_uart.inject;
      mon.vif           = vif;
      mon.divider       = cfg_uart.divider();
      mon.clk_period_ns = cfg_uart.clk_period_ns;
    endfunction

    function void connect_phase(uvm_phase phase);
      super.connect_phase(phase);
      drv.seq_item_port.connect(sqr.seq_item_export);
      drv.applied_ap.connect(applied_ap);
      mon.obs_ap.connect(obs_ap);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Scoreboard: one checker per direction, so full-duplex traffic cannot cross-match,
  // plus reset cleanup for both.
  // ---------------------------------------------------------------------------
  class uart_scoreboard extends uvm_component;
    `uvm_component_utils(uart_scoreboard)

    uvm_analysis_imp #(uart_item, uart_scoreboard) analysis_imp;
    sf_checker tx_chk;
    sf_checker rx_chk;
    uart_model model;
    int unsigned expected_tx;
    int unsigned expected_rx;

    function new(string name = "uart_scoreboard", uvm_component parent = null);
      super.new(name, parent);
      analysis_imp = new("analysis_imp", this);
      tx_chk       = new("tx_checker");
      rx_chk       = new("rx_checker");
      model        = new("model");
      expected_tx  = 0;
      expected_rx  = 0;
    endfunction

    function void write(uart_item it);
      uart_item exp;

      if (it.tag == "reset") begin
        tx_chk.flush_reset("monitor observed reset");
        rx_chk.flush_reset("monitor observed reset");
        return;
      end

      if (it.tag == "applied" || it.tag == "applied_reset") begin
        exp = uart_item::type_id::create("exp");
        exp.copy(it);
        exp.tag = "expected";
        if (it.is_rx) begin
          exp.data = model.predict_rx(it.data);
          expected_rx++;
          rx_chk.add_expectation(exp);
        end
        else begin
          exp.data = model.predict_tx(it.data);
          expected_tx++;
          tx_chk.add_expectation(exp);
        end
        return;
      end

      if (it.is_rx) rx_chk.observe(it);
      else          tx_chk.observe(it);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      tx_chk.scope = {get_full_name(), ".tx"};
      rx_chk.scope = {get_full_name(), ".rx"};
      tx_chk.report_summary();
      rx_chk.report_summary();
      if (!tx_chk.pass() || !rx_chk.pass())
        `uvm_error("SF_SCOREBOARD",
                   $sformatf("%s: verification failed (tx mismatch=%0d missing=%0d; rx mismatch=%0d missing=%0d)",
                             get_full_name(), tx_chk.mismatch_count, tx_chk.missing_count,
                             rx_chk.mismatch_count, rx_chk.missing_count))
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Environment.
  // ---------------------------------------------------------------------------
  class uart_env extends uvm_env;
    `uvm_component_utils(uart_env)

    uart_config     cfg;
    uart_agent      agents[$];
    uart_scoreboard boards[$];
    uart_agent      agent;
    uart_scoreboard board;

    function new(string name = "uart_env", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void build_phase(uvm_phase phase);
      int unsigned num_agents;
      int unsigned active;
      int unsigned clk_hz;
      int unsigned baud;
      int unsigned period;
      int unsigned budget;
      super.build_phase(phase);

      cfg = uart_config::type_id::create("cfg");
      num_agents = 1;
      active     = 1;
      clk_hz     = 12000;
      baud       = 1000;
      period     = 10;
      budget     = 2000000;
      if ($value$plusargs("SF_NUM_AGENTS=%d", num_agents)) ;
      if ($value$plusargs("SF_ACTIVE=%d", active)) ;
      if ($value$plusargs("SF_UART_CLK_HZ=%d", clk_hz)) ;
      if ($value$plusargs("SF_UART_BAUD=%d", baud)) ;
      if ($value$plusargs("SF_CLK_PERIOD_NS=%d", period)) ;
      if ($value$plusargs("SF_BUDGET_NS=%d", budget)) ;
      cfg.num_agents    = num_agents;
      cfg.is_active     = (active != 0);
      cfg.clk_hz        = clk_hz;
      cfg.baud          = baud;
      cfg.clk_period_ns = period;
      cfg.budget_ns     = budget;
      if ($test$plusargs("SF_INJECT_RESET")) cfg.inject = "reset";
      cfg.must_be_valid(get_full_name());

      for (int i = 0; i < cfg.num_agents; i++) begin
        agent = uart_agent::type_id::create($sformatf("agent_%0d", i), this);
        agent.inject_config(cfg);
        agents.push_back(agent);
        board = uart_scoreboard::type_id::create($sformatf("sb_%0d", i), this);
        boards.push_back(board);
      end
    endfunction

    function void connect_phase(uvm_phase phase);
      super.connect_phase(phase);
      for (int i = 0; i < agents.size(); i++) begin
        agents[i].applied_ap.connect(boards[i].analysis_imp);
        agents[i].obs_ap.connect(boards[i].analysis_imp);
      end
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Tests. Each test declares its own bytes, so the expected data never comes from
  // the DUT.
  // ---------------------------------------------------------------------------
  class uart_test_base extends sf_test_base;
    `uvm_component_utils(uart_test_base)

    uart_env     env;
    int unsigned budget_ns;
    bit          duplex;

    function new(string name = "uart_test_base", uvm_component parent = null);
      super.new(name, parent);
      budget_ns = 2000000;
      duplex    = 0;
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if ($value$plusargs("SF_BUDGET_NS=%d", budget_ns)) ;
      env = uart_env::type_id::create("env", this);
    endfunction

    task run_tx(bit [7:0] bytes[$], bit inject_reset);
      uart_tx_seq seq;
      seq = uart_tx_seq::type_id::create("tx_seq");
      seq.bytes = bytes;
      seq.inject_reset = inject_reset;
      seq.start(env.agents[0].sqr);
    endtask

    task run_rx(bit [7:0] bytes[$]);
      uart_rx_seq seq;
      seq = uart_rx_seq::type_id::create("rx_seq");
      seq.bytes = bytes;
      seq.start(env.agents[0].sqr);
    endtask

    // A frame takes 10 * divider clocks. Poll until the checkers have seen the
    // expected number of transactions, so the run never ends mid-frame.
    task wait_for_counts(int unsigned want_tx, int unsigned want_rx, int unsigned timeout_ns);
      int unsigned waited;
      waited = 0;
      while (waited < timeout_ns &&
             (env.boards[0].tx_chk.matched_count < want_tx ||
              env.boards[0].rx_chk.matched_count < want_rx)) begin
        #(env.cfg.clk_period_ns * 1ns);
        waited = waited + env.cfg.clk_period_ns;
      end
      #(4 * env.cfg.clk_period_ns * 1ns);
    endtask

    task run_phase(uvm_phase phase);
      phase.raise_objection(this, "hold run phase for the UART scenario");
      fork
        begin : scenario
          run_scenario();
        end
        begin : guard
          #(budget_ns * 1ns);
          scenario_timed_out = 1;
          foreach (env.boards[i]) begin
            env.boards[i].tx_chk.note_timeout("run budget expired");
            env.boards[i].rx_chk.note_timeout("run budget expired");
          end
          $display("SF_DIAG kind=timeout scope=%s detail=run budget %0d ns expired",
                   get_full_name(), budget_ns);
        end
      join_any
      disable fork;
      #(20 * env.cfg.clk_period_ns * 1ns);
      phase.drop_objection(this, "UART scenario finished");
    endtask

    virtual task run_scenario();
      // overridden by each test
    endtask
  endclass

  class uart_tx_single_test extends uart_test_base;
    `uvm_component_utils(uart_tx_single_test)

    function new(string name = "uart_tx_single_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_scenario();
      bit [7:0]  bytes[$];
      int unsigned tx_byte;
      // 0xA5 is symmetric in bit order, so it cannot reveal an ordering defect; the
      // byte is configurable and the defect scenarios choose an asymmetric value.
      tx_byte = 8'hA5;
      if ($value$plusargs("SF_TX_BYTE=%d", tx_byte)) ;
      bytes.push_back(tx_byte[7:0]);
      run_tx(bytes, 0);
      wait_for_counts(1, 0, 200000);
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards[0].expected_tx == 1, "one transmitter expectation was built");
      check_value(env.boards[0].tx_chk.matched_count == 1, "the transmitted byte was decoded");
      check_value(env.boards[0].tx_chk.pass(), "transmitter checker passed");
      if (checks_passed)
        $display("UART_TX_PASS matched=%0d", env.boards[0].tx_chk.matched_count);
      report_outcome("uart_tx_single");
    endfunction
  endclass

  class uart_rx_single_test extends uart_test_base;
    `uvm_component_utils(uart_rx_single_test)

    function new(string name = "uart_rx_single_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_scenario();
      bit [7:0] bytes[$];
      bytes.push_back(8'h3C);
      run_rx(bytes);
      wait_for_counts(0, 1, 200000);
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards[0].expected_rx == 1, "one receiver expectation was built");
      check_value(env.boards[0].rx_chk.matched_count == 1, "the received byte was observed");
      check_value(env.boards[0].rx_chk.pass(), "receiver checker passed");
      if (checks_passed)
        $display("UART_RX_PASS matched=%0d", env.boards[0].rx_chk.matched_count);
      report_outcome("uart_rx_single");
    endfunction
  endclass

  class uart_duplex_test extends uart_test_base;
    `uvm_component_utils(uart_duplex_test)

    function new(string name = "uart_duplex_test", uvm_component parent = null);
      super.new(name, parent);
      duplex = 1;
    endfunction

    task run_scenario();
      bit [7:0] tx_bytes[$];
      bit [7:0] rx_bytes[$];
      tx_bytes.push_back(8'h5A);
      rx_bytes.push_back(8'hC3);
      fork
        run_tx(tx_bytes, 0);
        run_rx(rx_bytes);
      join
      wait_for_counts(1, 1, 200000);
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards[0].tx_chk.matched_count == 1, "transmitter byte observed in duplex");
      check_value(env.boards[0].rx_chk.matched_count == 1, "receiver byte observed in duplex");
      check_value(env.boards[0].tx_chk.pass() && env.boards[0].rx_chk.pass(),
                  "both direction checkers passed in duplex");
      if (checks_passed)
        $display("UART_DUPLEX_PASS tx=%0d rx=%0d",
                 env.boards[0].tx_chk.matched_count, env.boards[0].rx_chk.matched_count);
      report_outcome("uart_duplex");
    endfunction
  endclass

  class uart_back_to_back_test extends uart_test_base;
    `uvm_component_utils(uart_back_to_back_test)

    function new(string name = "uart_back_to_back_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_scenario();
      bit [7:0] bytes[$];
      bytes.push_back(8'h01);
      bytes.push_back(8'h7F);
      bytes.push_back(8'h80);
      run_tx(bytes, 0);
      wait_for_counts(3, 0, 400000);
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards[0].expected_tx == 3, "three transmitter expectations were built");
      check_value(env.boards[0].tx_chk.matched_count == 3, "all three back-to-back frames decoded");
      check_value(env.boards[0].tx_chk.pass(), "back-to-back checker passed");
      if (checks_passed)
        $display("UART_B2B_PASS matched=%0d", env.boards[0].tx_chk.matched_count);
      report_outcome("uart_back_to_back");
    endfunction
  endclass

  class uart_reset_test extends uart_test_base;
    `uvm_component_utils(uart_reset_test)

    function new(string name = "uart_reset_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_scenario();
      bit [7:0] bytes[$];
      bytes.push_back(8'h11);
      bytes.push_back(8'h22);   // aborted mid-frame by the injected reset
      bytes.push_back(8'h33);
      run_tx(bytes, 1);
      wait_for_counts(2, 0, 400000);
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards[0].tx_chk.reset_count >= 1, "the checker observed the reset");
      check_value(env.boards[0].tx_chk.missing_count == 0,
                  "reset cleanup did not leave a false missing transaction");
      check_value(env.boards[0].tx_chk.matched_count == 2,
                  "the frames before and after the reset were matched");
      check_value(env.boards[0].tx_chk.pass(), "checker passed after the reset");
      if (checks_passed)
        $display("UART_RESET_PASS reset=%0d matched=%0d missing=%0d",
                 env.boards[0].tx_chk.reset_count, env.boards[0].tx_chk.matched_count,
                 env.boards[0].tx_chk.missing_count);
      report_outcome("uart_reset");
    endfunction
  endclass


  // ---------------------------------------------------------------------------
  // Seeded random sweep (P3-05). Constrained randomize() is blocked on this profile,
  // so the sweep uses $urandom_range over the byte space and takes its
  // reproducibility from the process seed (+verilator+seed), which P1-08 showed is
  // replayable. The pattern alternates directions so both directions and the
  // direction x value-class cross are exercised in one run.
  // ---------------------------------------------------------------------------
  class uart_random_seq extends uvm_sequence #(uart_item);
    `uvm_object_utils(uart_random_seq)

    int unsigned count;
    bit          directed;   // 0 = random only (shows coverage gaps), 1 = boundary prefix (closes them)

    function new(string name = "uart_random_seq");
      super.new(name);
      count    = 32;
      directed = 0;
    endfunction

    task body();
      uart_item req;
      int unsigned value;
      bit [7:0]    boundary[8];

      // Boundary prefix: the four declared value classes in both directions, so the
      // direction x class cross is reachable without relying on a lucky draw.
      boundary[0] = 8'h00; boundary[1] = 8'hFF; boundary[2] = 8'h55; boundary[3] = 8'hAA;
      boundary[4] = 8'h00; boundary[5] = 8'hFF; boundary[6] = 8'h55; boundary[7] = 8'hAA;

      if (directed) begin
        for (int i = 0; i < 8; i++) begin
          req = uart_item::type_id::create($sformatf("dir_%0d", i));
          start_item(req);
          req.data  = boundary[i];
          req.is_rx = (i >= 4);   // first four transmit, last four receive
          req.tag   = "applied";
          finish_item(req);
        end
      end

      for (int i = 0; i < count; i++) begin
        req = uart_item::type_id::create($sformatf("rand_%0d", i));
        start_item(req);
        value = $urandom_range(255, 0);
        req.data  = value[7:0];
        req.is_rx = (i % 2 == 1);
        req.tag   = "applied";
        finish_item(req);
      end
    endtask
  endclass

  class uart_coverage_sweep_test extends uart_test_base;
    `uvm_component_utils(uart_coverage_sweep_test)

    function new(string name = "uart_coverage_sweep_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_scenario();
      uart_random_seq seq;
      int unsigned    directed;
      directed = 0;
      if ($value$plusargs("SF_SWEEP_DIRECTED=%d", directed)) ;
      seq = uart_random_seq::type_id::create("sweep_seq");
      seq.count    = 32;
      seq.directed = (directed != 0);
      // The random tail alternates direction (even index transmits, odd receives)
      // and the directed prefix sends four of each; wait for the exact totals so the
      // run cannot end mid-stream and look like a scoreboard loss.
      begin
        int unsigned want_each;
        want_each = 32 / 2 + ((directed != 0) ? 4 : 0);
        seq.start(env.agents[0].sqr);
        wait_for_counts(want_each, want_each, 2000000);
      end
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "sweep completed inside the run budget");
      check_value(env.boards[0].tx_chk.pass() && env.boards[0].rx_chk.pass(),
                  "both direction checkers passed during the sweep");
      check_value(env.boards[0].tx_chk.matched_count >= 8,
                  $sformatf("at least eight transmitted bytes decoded (%0d)",
                            env.boards[0].tx_chk.matched_count));
      check_value(env.boards[0].rx_chk.matched_count >= 8,
                  $sformatf("at least eight received bytes observed (%0d)",
                            env.boards[0].rx_chk.matched_count));
      if (checks_passed)
        $display("UART_SWEEP_PASS tx=%0d rx=%0d",
                 env.boards[0].tx_chk.matched_count, env.boards[0].rx_chk.matched_count);
      report_outcome("uart_coverage_sweep");
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Unit test: no agent, no serial traffic. It exercises the encoder/decoder pair over
  // every byte value and the framing negatives, which is this component's
  // independent-vector convention.
  // ---------------------------------------------------------------------------
  class uart_model_unit_test extends sf_test_base;
    `uvm_component_utils(uart_model_unit_test)

    function new(string name = "uart_model_unit_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      uart_model model;
      bit [9:0]  raw;
      bit [7:0]  decoded;
      bit        ok;
      int unsigned good;
      int unsigned bad_start;
      int unsigned bad_stop;

      super.check_phase(phase);

      model = new("unit_model");

      // 1) encode then decode every byte value.
      good = 0;
      for (int v = 0; v < 256; v++) begin
        bit [7:0] value;
        value = v[7:0];
        for (int i = 0; i < 10; i++)
          raw[i] = model.frame_bit(i, value);
        ok = model.decode(raw, decoded);
        if (ok && (decoded == value))
          good++;
      end
      check_value(good == 256, $sformatf("round trip covered 256 byte patterns (%0d)", good));

      // 2) a frame with a bad start bit is rejected.
      bad_start = 0;
      for (int v = 0; v < 256; v++) begin
        bit [7:0] value;
        value = v[7:0];
        for (int i = 0; i < 10; i++)
          raw[i] = model.frame_bit(i, value);
        raw[0] = 1'b1;
        if (!model.decode(raw, decoded))
          bad_start++;
      end
      check_value(bad_start == 256, $sformatf("bad start bit rejected 256/256 (%0d)", bad_start));

      // 3) a frame with a bad stop bit is rejected.
      bad_stop = 0;
      for (int v = 0; v < 256; v++) begin
        bit [7:0] value;
        value = v[7:0];
        for (int i = 0; i < 10; i++)
          raw[i] = model.frame_bit(i, value);
        raw[9] = 1'b0;
        if (!model.decode(raw, decoded))
          bad_stop++;
      end
      check_value(bad_stop == 256, $sformatf("bad stop bit rejected 256/256 (%0d)", bad_stop));

      // 4) the LSB-first ordering is enforced by construction.
      check_value(model.frame_bit(1, 8'h01) == 1'b1 && model.frame_bit(2, 8'h01) == 1'b0,
                  "frame_bit sends the LSB first");

      if (checks_passed)
        $display("UART_MODEL_UNIT_PASS patterns=%0d framing_negatives=%0d", good,
                 bad_start + bad_stop);
      report_outcome("uart_model_unit");
    endfunction
  endclass
endpackage
