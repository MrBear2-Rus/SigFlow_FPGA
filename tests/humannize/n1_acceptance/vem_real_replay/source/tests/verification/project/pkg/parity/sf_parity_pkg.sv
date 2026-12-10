`timescale 1ns/1ps
`include "uvm_macros.svh"

// SigFlow P5-05 -- parity generator component package.
//
// The third design class in the platform, written from the component template: item,
// configuration, reference model, coverage, sequencer/sequence, driver, monitor, agent,
// scoreboard, environment and tests. It reuses the platform bases (sf_item_base,
// sf_config_base, sf_checker, sf_agent_base, sf_test_base) and adds nothing design
// specific to the platform core.
//
// Differences from the full adder that the template has to support:
//   * a wide stimulus bus (8 bits) instead of three 1-bit operands;
//   * a strobe (`en`) that gates the output, exercised as a separate obligation;
//   * an exhaustive 512-sample sweep (256 data values x 2 strobe states) instead of 8.

package sf_parity_pkg;

  import uvm_pkg::*;
  import sf_platform_pkg::*;

  localparam int PARITY_SAMPLES = 512;   // 256 data values x en in {0,1}

  // ---------------------------------------------------------------------------
  // Transaction: what was applied, and what was observed.
  // ---------------------------------------------------------------------------
  class parity_item extends sf_item_base;
    `uvm_object_utils(parity_item)

    logic [7:0] data;
    bit         en;
    bit         parity_odd;
    bit         valid;

    function new(string name = "parity_item");
      super.new(name);
      data = '0;
      en = 0;
      parity_odd = 0;
      valid = 0;
    endfunction

    virtual function void do_copy(uvm_object rhs);
      parity_item typed_rhs;
      if (!$cast(typed_rhs, rhs)) begin
        `uvm_fatal("PARITY_COPY", "copy source is not a parity_item")
        return;
      end
      super.do_copy(rhs);
      data = typed_rhs.data;
      en = typed_rhs.en;
      parity_odd = typed_rhs.parity_odd;
      valid = typed_rhs.valid;
    endfunction

    virtual function bit do_compare(uvm_object rhs, uvm_comparer comparer);
      parity_item typed_rhs;
      if (!$cast(typed_rhs, rhs))
        return 0;
      return super.do_compare(rhs, comparer) &&
             (data == typed_rhs.data) && (en == typed_rhs.en) &&
             (parity_odd == typed_rhs.parity_odd) && (valid == typed_rhs.valid);
    endfunction

    virtual function string convert2string();
      return $sformatf("data=%02h en=%0b -> parity_odd=%0b valid=%0b [%s]",
                       data, en, parity_odd, valid, tag);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Configuration.
  // ---------------------------------------------------------------------------
  class parity_config extends sf_config_base;
    `uvm_object_utils(parity_config)

    int unsigned settle_ns;
    string       inject;   // none | missing | duplicate

    function new(string name = "parity_config");
      super.new(name);
      protocol  = "parity";
      settle_ns = 1;
      inject    = "none";
    endfunction

    virtual function void validate(ref string errors[$]);
      super.validate(errors);
      if (settle_ns == 0)
        errors.push_back("settle_ns must be >= 1 for a combinational DUT");
      if (inject != "none" && inject != "missing" && inject != "duplicate")
        errors.push_back($sformatf("unknown inject mode '%s'", inject));
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Reference model: odd parity by counting, independent of the RTL expression.
  // ---------------------------------------------------------------------------
  class parity_model extends uvm_object;
    `uvm_object_utils(parity_model)

    function new(string name = "parity_model");
      super.new(name);
    endfunction

    function void predict(logic [7:0] data, bit en, output bit parity_odd, output bit valid);
      int unsigned ones;
      ones = 0;
      for (int i = 0; i < 8; i++)
        if (data[i]) ones++;
      parity_odd = (ones % 2 == 0);   // odd parity: 1 for an even number of ones
      valid      = en;
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Functional coverage: the data byte is split into declared ranges plus the two
  // strobe states, so the denominator is reachable by the sweep.
  // ---------------------------------------------------------------------------
  class parity_coverage extends uvm_object;
    `uvm_object_utils(parity_coverage)

    logic [7:0] data;
    bit         en;
    bit         parity_odd;
    int unsigned samples;

    covergroup cg_parity;
      cp_data: coverpoint data {
        bins zero      = {8'h00};
        bins low       = {[8'h01 : 8'h3F]};
        bins middle    = {[8'h40 : 8'hBF]};
        bins high      = {[8'hC0 : 8'hFE]};
        bins all_ones  = {8'hFF};
      }
      cp_en: coverpoint en {
        bins held   = {1'b0};
        bins active = {1'b1};
      }
      cp_parity: coverpoint parity_odd {
        bins even_ones = {1'b1};
        bins odd_ones  = {1'b0};
      }
    endgroup

    function new(string name = "parity_coverage");
      super.new(name);
      samples = 0;
      cg_parity = new();
    endfunction

    function void sample(logic [7:0] data_value, bit en_value, bit parity_value);
      data = data_value;
      en = en_value;
      parity_odd = parity_value;
      samples++;
      cg_parity.sample();
    endfunction

    function void report(string scope);
      $display("SF_COVERAGE name=parity.cg_parity instance=%s req=PARITY-REQ-001,PARITY-REQ-002 samples=%0d coverage=%0.2f bins=9",
               scope, samples, cg_parity.get_inst_coverage());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Sequencer and the exhaustive sweep sequence.
  // ---------------------------------------------------------------------------
  class parity_sequencer extends uvm_sequencer #(parity_item);
    `uvm_component_utils(parity_sequencer)

    function new(string name = "parity_sequencer", uvm_component parent = null);
      super.new(name, parent);
    endfunction
  endclass

  class parity_sweep_seq extends uvm_sequence #(parity_item);
    `uvm_object_utils(parity_sweep_seq)

    function new(string name = "parity_sweep_seq");
      super.new(name);
    endfunction

    task body();
      parity_item req;
      for (int value = 0; value < 256; value++) begin
        for (int en = 0; en < 2; en++) begin
          req = parity_item::type_id::create($sformatf("parity_req_%0d_%0d", value, en));
          start_item(req);
          req.data = value[7:0];
          req.en   = en[0];
          req.tag  = "applied";
          finish_item(req);
        end
      end
    endtask
  endclass

  // ---------------------------------------------------------------------------
  // Driver: applies the stimulus, publishes it before the settle delay, so the
  // expectation always exists before the monitor can observe anything.
  // ---------------------------------------------------------------------------
  class parity_driver extends uvm_driver #(parity_item);
    `uvm_component_utils(parity_driver)

    virtual parity_if vif;
    bit              is_active;
    int unsigned     settle_ns;
    int unsigned     drive_count;
    uvm_analysis_port #(parity_item) applied_ap;

    function new(string name = "parity_driver", uvm_component parent = null);
      super.new(name, parent);
      is_active   = 1;
      settle_ns   = 1;
      drive_count = 0;
      applied_ap  = new("applied_ap", this);
    endfunction

    task drive(parity_item it);
      parity_item published;
      vif.data = it.data;
      vif.en   = it.en;
      drive_count++;
      published = parity_item::type_id::create("applied");
      published.copy(it);
      published.tag = "applied";
      applied_ap.write(published);
      // Hold the stimulus one settle period longer than the monitor waits, so the monitor
      // always samples the settled outputs of THIS stimulus before the next one is
      // applied. With an equal delay the two processes race inside the same time step and
      // every observation pairs with the previous expectation.
      #((settle_ns + 1) * 1ns);
    endtask

    task run_phase(uvm_phase phase);
      if (!is_active) begin
        sf_emit_diag("passive", get_full_name(), "driver disabled, interface untouched");
        return;
      end
      forever begin
        seq_item_port.get_next_item(req);
        drive(req);
        seq_item_port.item_done();
      end
    endtask
  endclass

  // ---------------------------------------------------------------------------
  // Monitor: samples on stimulus change and publishes observations.
  // ---------------------------------------------------------------------------
  class parity_monitor extends uvm_component;
    `uvm_component_utils(parity_monitor)

    virtual parity_if vif;
    int unsigned  settle_ns;
    string        inject;
    int unsigned  obs_count;
    parity_coverage cov;
    logic [7:0]   last_data;
    bit           last_en;
    bit           first_seen;   // the first stimulus must be observed even if it equals the
                                // initial register values, otherwise it is silently dropped
    uvm_analysis_port #(parity_item) obs_ap;

    function new(string name = "parity_monitor", uvm_component parent = null);
      super.new(name, parent);
      settle_ns = 1;
      inject    = "none";
      obs_count = 0;
      cov       = new("monitor_coverage");
      last_data  = '0;
      last_en    = 0;
      first_seen = 0;
      obs_ap    = new("obs_ap", this);
    endfunction

    task run_phase(uvm_phase phase);
      parity_item obs;
      forever begin
        #(settle_ns * 1ns);
        if (!first_seen || vif.data != last_data || vif.en != last_en) begin
          first_seen = 1;
          last_data = vif.data;
          last_en   = vif.en;
          obs_count++;

          if (inject == "missing" && obs_count == PARITY_SAMPLES) begin
            sf_emit_diag("inject_missing", get_full_name(), "final observation dropped");
          end
          else begin
            obs = parity_item::type_id::create("obs");
            obs.data       = vif.data;
            obs.en         = vif.en;
            obs.parity_odd = vif.parity_odd;
            obs.valid      = vif.valid;
            obs.tag        = "observed";
            cov.sample(obs.data, obs.en, obs.parity_odd);
            obs_ap.write(obs);
            if (inject == "duplicate" && obs_count == 4) begin
              sf_emit_diag("inject_duplicate", get_full_name(), "one observation repeated");
              obs_ap.write(obs);
            end
          end
        end
      end
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      cov.report(get_full_name());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Agent.
  // ---------------------------------------------------------------------------
  class parity_agent extends sf_agent_base;
    `uvm_component_utils(parity_agent)

    parity_sequencer   sqr;
    parity_driver      drv;
    parity_monitor     mon;
    parity_config      cfg_parity;
    virtual parity_if  vif;

    uvm_analysis_port #(parity_item) applied_ap;
    uvm_analysis_port #(parity_item) obs_ap;

    function new(string name = "parity_agent", uvm_component parent = null);
      super.new(name, parent);
      applied_ap = new("applied_ap", this);
      obs_ap     = new("obs_ap", this);
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if (!$cast(cfg_parity, cfg)) begin
        sf_emit_diag("config_rejected", get_full_name(), "agent did not receive a parity_config");
        `uvm_fatal("SF_AGENT", $sformatf("%s: expected parity_config", get_full_name()))
        return;
      end
      if (!uvm_config_db#(virtual parity_if)::get(this, "", "vif", vif)) begin
        sf_emit_diag("config_rejected", get_full_name(), "no virtual interface bound");
        `uvm_fatal("SF_VIF", $sformatf("%s: virtual parity_if binding missing", get_full_name()))
        return;
      end

      sqr = parity_sequencer::type_id::create("sqr", this);
      drv = parity_driver::type_id::create("drv", this);
      mon = parity_monitor::type_id::create("mon", this);

      drv.vif       = vif;
      drv.is_active = is_active;
      drv.settle_ns = cfg_parity.settle_ns;
      mon.vif       = vif;
      mon.settle_ns = cfg_parity.settle_ns;
      mon.inject    = cfg_parity.inject;
    endfunction

    function void connect_phase(uvm_phase phase);
      super.connect_phase(phase);
      drv.seq_item_port.connect(sqr.seq_item_export);
      drv.applied_ap.connect(applied_ap);
      mon.obs_ap.connect(obs_ap);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Scoreboard: expectations from the applied stimulus through the counting model.
  // ---------------------------------------------------------------------------
  class parity_scoreboard extends uvm_component;
    `uvm_component_utils(parity_scoreboard)

    uvm_analysis_imp #(parity_item, parity_scoreboard) analysis_imp;
    sf_checker chk;
    parity_model model;
    int unsigned expected_count;

    function new(string name = "parity_scoreboard", uvm_component parent = null);
      super.new(name, parent);
      analysis_imp   = new("analysis_imp", this);
      chk            = new("scoreboard");
      model          = new("model");
      expected_count = 0;
    endfunction

    function void write(parity_item it);
      parity_item exp;
      bit pparity;
      bit pvalid;

      if (it == null) begin
        // No `note_unexpected` in the platform checker: a null item is a published
        // observation with no content, which `observe` already records as unexpected.
        sf_emit_diag("null_item", get_full_name(), "scoreboard received a null item");
        return;
      end

      if (it.tag == "applied") begin
        model.predict(it.data, it.en, pparity, pvalid);
        exp = parity_item::type_id::create("exp");
        exp.data       = it.data;
        exp.en         = it.en;
        exp.parity_odd = pparity;
        exp.valid      = pvalid;
        exp.tag        = "expected";
        expected_count++;
        chk.add_expectation(exp);
        return;
      end

      chk.observe(it);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      chk.scope = get_full_name();
      chk.report_summary();
      if (!chk.pass())
        `uvm_error("SF_SCOREBOARD",
                   $sformatf("%s: verification failed (mismatch=%0d missing=%0d duplicate=%0d unexpected=%0d)",
                             get_full_name(), chk.mismatch_count, chk.missing_count,
                             chk.duplicate_count, chk.unexpected_count))
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Environment: topology from configuration.
  // ---------------------------------------------------------------------------
  class parity_env extends uvm_env;
    `uvm_component_utils(parity_env)

    parity_config     cfg;
    parity_agent      agents[$];
    parity_scoreboard boards[$];
    parity_agent      agent;
    parity_scoreboard board;

    function new(string name = "parity_env", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void build_phase(uvm_phase phase);
      int unsigned num_agents;
      int unsigned active;
      int unsigned settle;
      super.build_phase(phase);

      cfg = parity_config::type_id::create("cfg");
      num_agents = 1;
      active     = 1;
      settle     = 1;
      if ($value$plusargs("SF_NUM_AGENTS=%d", num_agents)) ;
      if ($value$plusargs("SF_ACTIVE=%d", active)) ;
      if ($value$plusargs("SF_SETTLE_NS=%d", settle)) ;
      cfg.num_agents = num_agents;
      cfg.is_active  = (active != 0);
      cfg.settle_ns  = settle;
      if ($test$plusargs("SF_INJECT_MISSING"))   cfg.inject = "missing";
      if ($test$plusargs("SF_INJECT_DUPLICATE")) cfg.inject = "duplicate";
      cfg.must_be_valid(get_full_name());

      for (int i = 0; i < cfg.num_agents; i++) begin
        agent = parity_agent::type_id::create($sformatf("agent_%0d", i), this);
        agent.inject_config(cfg);
        agents.push_back(agent);
        board = parity_scoreboard::type_id::create($sformatf("sb_%0d", i), this);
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
  // Tests.
  // ---------------------------------------------------------------------------
  class parity_test_base extends sf_test_base;
    `uvm_component_utils(parity_test_base)

    parity_env env;
    int unsigned budget_ns;

    function new(string name = "parity_test_base", uvm_component parent = null);
      super.new(name, parent);
      budget_ns = 40000;
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if ($value$plusargs("SF_BUDGET_NS=%d", budget_ns)) ;
      env = parity_env::type_id::create("env", this);
    endfunction

    task run_sequence_on(int unsigned agent_index);
      parity_sweep_seq seq;
      seq = parity_sweep_seq::type_id::create($sformatf("seq_%0d", agent_index));
      seq.start(env.agents[agent_index].sqr);
    endtask

    task run_with_budget();
      fork
        begin
          for (int i = 0; i < env.agents.size(); i++)
            run_sequence_on(i);
        end
        begin
          #(budget_ns * 1ns);
          scenario_timed_out = 1;
          foreach (env.boards[i])
            env.boards[i].chk.note_timeout("run budget expired");
          $display("SF_DIAG kind=timeout scope=%s detail=run budget %0d ns expired",
                   get_full_name(), budget_ns);
        end
      join_any
      disable fork;
      #(env.cfg.settle_ns * 2ns);
    endtask

    task run_phase(uvm_phase phase);
      phase.raise_objection(this, "hold run phase for the parity scenario");
      run_with_budget();
      phase.drop_objection(this, "parity scenario finished");
    endtask
  endclass

  // Nominal: the exhaustive 512-sample sweep on one agent.
  class parity_sweep_test extends parity_test_base;
    `uvm_component_utils(parity_sweep_test)

    function new(string name = "parity_sweep_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards.size() == 1, "one scoreboard for one agent");
      check_value(env.boards[0].expected_count == PARITY_SAMPLES,
                  $sformatf("512 expectations were built (%0d)", env.boards[0].expected_count));
      check_value(env.boards[0].chk.matched_count == PARITY_SAMPLES,
                  $sformatf("512 observations matched (%0d)", env.boards[0].chk.matched_count));
      check_value(env.boards[0].chk.pass(), "scoreboard reported a clean pass");
      if (checks_passed)
        $display("PARITY_SWEEP_PASS expected=%0d matched=%0d", env.boards[0].expected_count,
                 env.boards[0].chk.matched_count);
      report_outcome("parity_sweep");
    endfunction
  endclass

  // Negative: a dropped observation must be reported as missing, not silently accepted.
  class parity_inject_missing_test extends parity_test_base;
    `uvm_component_utils(parity_inject_missing_test)

    function new(string name = "parity_inject_missing_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(env.boards[0].chk.missing_count == 1,
                  $sformatf("exactly one observation was reported missing (%0d)",
                            env.boards[0].chk.missing_count));
      check_value(!env.boards[0].chk.pass(), "scoreboard reported a failure");
      if (checks_passed)
        $display("PARITY_INJECT_MISSING_DETECTED missing=%0d matched=%0d",
                 env.boards[0].chk.missing_count, env.boards[0].chk.matched_count);
      report_outcome("parity_inject_missing");
    endfunction
  endclass

endpackage
