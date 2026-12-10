`include "uvm_macros.svh"

// SigFlow P2/P3 -- full_adder instance package.
//
// Second design class (combinational). It reuses the platform core unchanged and
// adds only what is specific to this design: the item fields, the truth-table
// reference model, the combinational driver/monitor, the sequences, the tests, the
// functional coverage, and the assertion-free unit test. No clock, reset, baud rate,
// serial frame, or UART field appears here.

package sf_fa_pkg;
  import uvm_pkg::*;
  import sf_platform_pkg::*;

  localparam int FA_COMBOS = 8;

  // ---------------------------------------------------------------------------
  // Item: inputs plus observed outputs. Both are compared, so a wrong DUT output is
  // a mismatch rather than a silently accepted observation.
  // ---------------------------------------------------------------------------
  class fa_item extends sf_item_base;
    `uvm_object_utils(fa_item)

    bit a;
    bit b;
    bit cin;
    bit sum;
    bit cout;

    function new(string name = "fa_item");
      super.new(name);
      a = 0; b = 0; cin = 0; sum = 0; cout = 0;
    endfunction

    virtual function void do_copy(uvm_object rhs);
      fa_item typed_rhs;
      if (!$cast(typed_rhs, rhs)) begin
        `uvm_fatal("FA_COPY", "copy source is not an fa_item")
        return;
      end
      super.do_copy(rhs);
      a = typed_rhs.a; b = typed_rhs.b; cin = typed_rhs.cin;
      sum = typed_rhs.sum; cout = typed_rhs.cout;
    endfunction

    virtual function bit do_compare(uvm_object rhs, uvm_comparer comparer);
      fa_item typed_rhs;
      if (!$cast(typed_rhs, rhs))
        return 0;
      return super.do_compare(rhs, comparer) &&
             (a == typed_rhs.a) && (b == typed_rhs.b) && (cin == typed_rhs.cin) &&
             (sum == typed_rhs.sum) && (cout == typed_rhs.cout);
    endfunction

    virtual function string convert2string();
      return $sformatf("a=%0b b=%0b cin=%0b -> sum=%0b cout=%0b [%s]",
                       a, b, cin, sum, cout, tag);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Configuration: only this package's fields. The core validate() contract is
  // extended, so an illegal settle time or an unknown injection mode is rejected
  // explicitly instead of silently defaulted.
  // ---------------------------------------------------------------------------
  class fa_config extends sf_config_base;
    `uvm_object_utils(fa_config)

    int unsigned settle_ns;
    string       inject;   // none | missing | duplicate | reset

    function new(string name = "fa_config");
      super.new(name);
      protocol  = "full_adder";
      settle_ns = 1;
      inject    = "none";
    endfunction

    virtual function void validate(ref string errors[$]);
      super.validate(errors);
      if (settle_ns == 0)
        errors.push_back("settle_ns must be >= 1 for a combinational DUT");
      if (inject != "none" && inject != "missing" &&
          inject != "duplicate" && inject != "reset")
        errors.push_back($sformatf("unknown inject mode '%s'", inject));
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Reference model: an explicit truth table, not a copy of the RTL expression.
  // ---------------------------------------------------------------------------
  class fa_model extends uvm_object;
    `uvm_object_utils(fa_model)

    function new(string name = "fa_model");
      super.new(name);
    endfunction

    function void predict(bit a, bit b, bit cin, output bit sum, output bit cout);
      case ({a, b, cin})
        3'b000: begin sum = 1'b0; cout = 1'b0; end
        3'b001: begin sum = 1'b1; cout = 1'b0; end
        3'b010: begin sum = 1'b1; cout = 1'b0; end
        3'b011: begin sum = 1'b0; cout = 1'b1; end
        3'b100: begin sum = 1'b1; cout = 1'b0; end
        3'b101: begin sum = 1'b0; cout = 1'b1; end
        3'b110: begin sum = 1'b0; cout = 1'b1; end
        3'b111: begin sum = 1'b1; cout = 1'b1; end
        default: begin sum = 1'b0; cout = 1'b0; end
      endcase
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Functional coverage (P3-03) for the combinational instance. The declared space is
  // the eight input combinations crossed with the carry output: 8 + 2 + 16 = 26 bins.
  // Reported separately from code coverage and from the UART package's bin set: no bin
  // set is shared between design classes.
  // ---------------------------------------------------------------------------
  class fa_coverage extends uvm_object;
    `uvm_object_utils(fa_coverage)

    bit a;
    bit b;
    bit cin;
    bit cout;
    int unsigned samples;

    covergroup cg_fa;
      cp_combo: coverpoint {a, b, cin} {
        bins c000 = {3'b000};
        bins c001 = {3'b001};
        bins c010 = {3'b010};
        bins c011 = {3'b011};
        bins c100 = {3'b100};
        bins c101 = {3'b101};
        bins c110 = {3'b110};
        bins c111 = {3'b111};
      }
      cp_cout: coverpoint cout {
        bins no_carry = {1'b0};
        bins carry    = {1'b1};
      }
      // No cross here on purpose: crossing the eight input combinations with the
      // carry output would declare eight impossible pairs (a combination cannot
      // produce both carry values), which inflates the denominator and caps coverage
      // below 100% for a provably exhaustible truth table.
    endgroup

    function new(string name = "fa_coverage");
      super.new(name);
      a = 0; b = 0; cin = 0; cout = 0;
      samples = 0;
      cg_fa = new();
    endfunction

    function void sample(bit in_a, bit in_b, bit in_cin, bit out_cout);
      a    = in_a;
      b    = in_b;
      cin  = in_cin;
      cout = out_cout;
      samples++;
      cg_fa.sample();
    endfunction

    function void report(string inst);
      $display("SF_COVERAGE name=fa.cg_fa instance=%s req=FA-REQ-001,FA-REQ-002 samples=%0d coverage=%0.2f bins=10 combo=8 cout=2 cross=0",
               inst, samples, cg_fa.get_inst_coverage());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Sequencer / sequence. The eight combinations are driven in Gray order so every
  // stimulus is a visible change on the combinational interface, including the first
  // one (the idle value 000 is driven last).
  // ---------------------------------------------------------------------------
  class fa_sequencer extends uvm_sequencer #(fa_item);
    `uvm_component_utils(fa_sequencer)

    function new(string name = "fa_sequencer", uvm_component parent = null);
      super.new(name, parent);
    endfunction
  endclass

  class fa_all_combos_seq extends uvm_sequence #(fa_item);
    `uvm_object_utils(fa_all_combos_seq)

    function new(string name = "fa_all_combos_seq");
      super.new(name);
    endfunction

    task body();
      bit [2:0] order[FA_COMBOS];
      fa_item   req;

      order[0] = 3'b001; order[1] = 3'b011; order[2] = 3'b010; order[3] = 3'b110;
      order[4] = 3'b111; order[5] = 3'b101; order[6] = 3'b100; order[7] = 3'b000;

      for (int i = 0; i < FA_COMBOS; i++) begin
        req = fa_item::type_id::create($sformatf("fa_req_%0d", i));
        start_item(req);
        req.a   = order[i][2];
        req.b   = order[i][1];
        req.cin = order[i][0];
        req.tag = "applied";
        finish_item(req);
      end
    endtask
  endclass

  // ---------------------------------------------------------------------------
  // Driver: applies the inputs, publishes exactly what it applied, then waits for the
  // combinational settle. Expectations therefore come from the stimulus, never from
  // the DUT's outputs, and are published before the monitor can sample.
  // ---------------------------------------------------------------------------
  class fa_driver extends uvm_driver #(fa_item);
    `uvm_component_utils(fa_driver)

    virtual fa_if vif;
    bit           is_active;
    int unsigned  settle_ns;
    int unsigned  drive_count;
    uvm_analysis_port #(fa_item) applied_ap;

    function new(string name = "fa_driver", uvm_component parent = null);
      super.new(name, parent);
      is_active   = 1;
      settle_ns   = 1;
      drive_count = 0;
      applied_ap  = new("applied_ap", this);
    endfunction

    task drive(fa_item it);
      fa_item published;
      vif.a   = it.a;
      vif.b   = it.b;
      vif.cin = it.cin;
      drive_count++;
      // Publish before any settle delay, so the monitor can never observe a settled
      // output before its expectation exists.
      published = fa_item::type_id::create("applied");
      published.copy(it);
      published.tag = "applied";
      applied_ap.write(published);
      #(settle_ns * 1ns);
    endtask

    task run_phase(uvm_phase phase);
      if (!is_active) begin
        // Passive agent: the driver must never touch the interface.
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
  // Monitor: samples the combinational interface on change and publishes what it
  // observed. The injection modes are environment faults used to prove the checker
  // detects loss (missing), duplication and reset handling.
  // ---------------------------------------------------------------------------
  class fa_monitor extends uvm_component;
    `uvm_component_utils(fa_monitor)

    virtual fa_if vif;
    int unsigned  settle_ns;
    string        inject;
    int unsigned  obs_count;
    fa_coverage   cov;
    bit           last_a;
    bit           last_b;
    bit           last_cin;
    uvm_analysis_port #(fa_item) obs_ap;

    function new(string name = "fa_monitor", uvm_component parent = null);
      super.new(name, parent);
      settle_ns = 1;
      inject    = "none";
      obs_count = 0;
      cov       = new("monitor_coverage");
      last_a    = 0;
      last_b    = 0;
      last_cin  = 0;
      obs_ap    = new("obs_ap", this);
    endfunction

    task run_phase(uvm_phase phase);
      fa_item obs;
      forever begin
        #(settle_ns * 1ns);
        if (vif.a != last_a || vif.b != last_b || vif.cin != last_cin) begin
          last_a   = vif.a;
          last_b   = vif.b;
          last_cin = vif.cin;
          obs_count++;

          if (inject == "reset" && obs_count == 4) begin
            obs = fa_item::type_id::create("reset_evt");
            obs.tag = "reset";
            obs_ap.write(obs);
          end
          else if (inject == "missing" && obs_count == FA_COMBOS) begin
            // Drop the last observation: in-order matching then reports exactly one
            // missing transaction without shifting the preceding matches.
            sf_emit_diag("inject_missing", get_full_name(), "final observation dropped");
          end
          else begin
            obs = fa_item::type_id::create("obs");
            obs.a    = vif.a;
            obs.b    = vif.b;
            obs.cin  = vif.cin;
            obs.sum  = vif.sum;
            obs.cout = vif.cout;
            obs.tag  = "observed";
            cov.sample(obs.a, obs.b, obs.cin, obs.cout);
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
  // Agent: active/passive gating, interface binding, and the analysis fan-out to the
  // parent environment. A missing interface binding is rejected explicitly.
  // ---------------------------------------------------------------------------
  class fa_agent extends sf_agent_base;
    `uvm_component_utils(fa_agent)

    fa_sequencer   sqr;
    fa_driver      drv;
    fa_monitor     mon;
    fa_config      cfg_fa;
    virtual fa_if  vif;

    uvm_analysis_port #(fa_item) applied_ap;
    uvm_analysis_port #(fa_item) obs_ap;

    function new(string name = "fa_agent", uvm_component parent = null);
      super.new(name, parent);
      applied_ap = new("applied_ap", this);
      obs_ap     = new("obs_ap", this);
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if (!$cast(cfg_fa, cfg)) begin
        sf_emit_diag("config_rejected", get_full_name(), "agent did not receive an fa_config");
        `uvm_fatal("SF_AGENT", $sformatf("%s: expected fa_config", get_full_name()))
        return;
      end
      if (!uvm_config_db#(virtual fa_if)::get(this, "", "vif", vif)) begin
        sf_emit_diag("config_rejected", get_full_name(), "no virtual interface bound");
        `uvm_fatal("SF_VIF", $sformatf("%s: virtual fa_if binding missing", get_full_name()))
        return;
      end

      sqr = fa_sequencer::type_id::create("sqr", this);
      drv = fa_driver::type_id::create("drv", this);
      mon = fa_monitor::type_id::create("mon", this);

      drv.vif       = vif;
      drv.is_active = is_active;
      drv.settle_ns = cfg_fa.settle_ns;
      mon.vif       = vif;
      mon.settle_ns = cfg_fa.settle_ns;
      mon.inject    = cfg_fa.inject;
    endfunction

    function void connect_phase(uvm_phase phase);
      super.connect_phase(phase);
      drv.seq_item_port.connect(sqr.seq_item_export);
      drv.applied_ap.connect(applied_ap);
      mon.obs_ap.connect(obs_ap);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Scoreboard: one analysis imp, three item roles. Expectations are built from the
  // applied stimulus through the truth-table model; observations are matched against
  // them in order. A verification failure is reported as UVM_ERROR so it stays
  // separable from the process exit code.
  // ---------------------------------------------------------------------------
  class fa_scoreboard extends uvm_component;
    `uvm_component_utils(fa_scoreboard)

    uvm_analysis_imp #(fa_item, fa_scoreboard) analysis_imp;
    sf_checker chk;
    fa_model   model;
    int unsigned expected_count;

    function new(string name = "fa_scoreboard", uvm_component parent = null);
      super.new(name, parent);
      analysis_imp   = new("analysis_imp", this);
      chk            = new("scoreboard");
      model          = new("model");
      expected_count = 0;
    endfunction

    function void write(fa_item it);
      fa_item exp;
      bit     psum;
      bit     pcout;

      if (it.tag == "reset") begin
        chk.flush_reset("monitor observed reset");
        return;
      end

      if (it.tag == "applied") begin
        model.predict(it.a, it.b, it.cin, psum, pcout);
        exp = fa_item::type_id::create("exp");
        exp.a    = it.a;
        exp.b    = it.b;
        exp.cin  = it.cin;
        exp.sum  = psum;
        exp.cout = pcout;
        exp.tag  = "expected";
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
  // Environment: agent/scoreboard topology comes from configuration, so the same
  // environment serves one or many agents without editing the platform core.
  // ---------------------------------------------------------------------------
  class fa_env extends uvm_env;
    `uvm_component_utils(fa_env)

    fa_config      cfg;
    fa_agent       agents[$];
    fa_scoreboard  boards[$];
    fa_agent       agent;
    fa_scoreboard  board;

    function new(string name = "fa_env", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void build_phase(uvm_phase phase);
      int unsigned num_agents;
      int unsigned active;
      int unsigned settle;
      super.build_phase(phase);

      cfg = fa_config::type_id::create("cfg");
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
      if ($test$plusargs("SF_INJECT_RESET"))     cfg.inject = "reset";
      cfg.must_be_valid(get_full_name());

      for (int i = 0; i < cfg.num_agents; i++) begin
        agent = fa_agent::type_id::create($sformatf("agent_%0d", i), this);
        agent.inject_config(cfg);
        agents.push_back(agent);
        board = fa_scoreboard::type_id::create($sformatf("sb_%0d", i), this);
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
  class fa_test_base extends sf_test_base;
    `uvm_component_utils(fa_test_base)

    fa_env env;
    int unsigned budget_ns;

    function new(string name = "fa_test_base", uvm_component parent = null);
      super.new(name, parent);
      budget_ns = 20000;
    endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      if ($value$plusargs("SF_BUDGET_NS=%d", budget_ns)) ;
      env = fa_env::type_id::create("env", this);
    endfunction

    task run_sequence_on(int unsigned agent_index);
      fa_all_combos_seq seq;
      seq = fa_all_combos_seq::type_id::create($sformatf("seq_%0d", agent_index));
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
      phase.raise_objection(this, "hold run phase for the full_adder scenario");
      run_with_budget();
      phase.drop_objection(this, "full_adder scenario finished");
    endtask
  endclass

  // Nominal: all eight combinations on one agent.
  class fa_all_combos_test extends fa_test_base;
    `uvm_component_utils(fa_all_combos_test)

    function new(string name = "fa_all_combos_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.boards.size() == 1, "one scoreboard for one agent");
      check_value(env.boards[0].expected_count == FA_COMBOS,
                  $sformatf("eight expectations were built (%0d)", env.boards[0].expected_count));
      check_value(env.boards[0].chk.matched_count == FA_COMBOS,
                  $sformatf("eight observations matched (%0d)", env.boards[0].chk.matched_count));
      check_value(env.boards[0].chk.pass(), "scoreboard reported a clean pass");
      if (checks_passed)
        $display("FA_COMBOS_PASS expected=%0d matched=%0d", env.boards[0].expected_count,
                 env.boards[0].chk.matched_count);
      report_outcome("full_adder_all_combos");
    endfunction
  endclass

  // Two agents: topology from configuration, per-instance isolation.
  class fa_two_agents_test extends fa_test_base;
    `uvm_component_utils(fa_two_agents_test)

    function new(string name = "fa_two_agents_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(!scenario_timed_out, "scenario completed inside the run budget");
      check_value(env.agents.size() == 2, "two agents were built from configuration");
      check_value(env.boards.size() == 2, "one scoreboard per agent");
      foreach (env.boards[i]) begin
        check_value(env.boards[i].expected_count == FA_COMBOS,
                    $sformatf("agent %0d built eight expectations", i));
        check_value(env.boards[i].chk.matched_count == FA_COMBOS,
                    $sformatf("agent %0d matched eight observations in isolation", i));
        check_value(env.boards[i].chk.pass(),
                    $sformatf("agent %0d scoreboard passed", i));
      end
      if (checks_passed)
        $display("FA_TWO_AGENT_PASS agents=%0d per_agent_matched=%0d",
                 env.agents.size(), env.boards[0].chk.matched_count);
      report_outcome("full_adder_two_agents");
    endfunction
  endclass

  // Passive: the agent must not drive, and with no stimulus nothing is observed.
  class fa_passive_test extends fa_test_base;
    `uvm_component_utils(fa_passive_test)

    function new(string name = "fa_passive_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    task run_phase(uvm_phase phase);
      // No sequence is started: a passive agent must leave the interface alone.
      phase.raise_objection(this, "hold run phase for the passive observation window");
      #(budget_ns * 1ns);
      phase.drop_objection(this, "passive window finished");
    endtask

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(env.agents[0].drv.drive_count == 0,
                  "passive agent never drove the interface");
      check_value(env.agents[0].mon.obs_count == 0,
                  "passive agent observed no stimulus");
      check_value(env.boards[0].expected_count == 0,
                  "passive agent produced no expectations");
      if (checks_passed)
        $display("FA_PASSIVE_PASS drive_count=%0d observed=%0d",
                 env.agents[0].drv.drive_count, env.agents[0].mon.obs_count);
      report_outcome("full_adder_passive");
    endfunction
  endclass

  // Checker negatives: loss, duplication, reset cleanup.
  class fa_inject_missing_test extends fa_test_base;
    `uvm_component_utils(fa_inject_missing_test)

    function new(string name = "fa_inject_missing_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(env.boards[0].chk.missing_count == 1,
                  "checker reported exactly one missing transaction");
      check_value(env.boards[0].chk.matched_count == FA_COMBOS - 1,
                  "seven observations matched");
      check_value(!env.boards[0].chk.pass(), "checker refused to pass with a loss");
      if (checks_passed)
        $display("FA_INJECT_MISSING_DETECTED missing=%0d matched=%0d",
                 env.boards[0].chk.missing_count, env.boards[0].chk.matched_count);
      report_outcome("full_adder_inject_missing");
    endfunction
  endclass

  class fa_inject_duplicate_test extends fa_test_base;
    `uvm_component_utils(fa_inject_duplicate_test)

    function new(string name = "fa_inject_duplicate_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(env.boards[0].chk.duplicate_count == 1,
                  "checker reported exactly one duplicate transaction");
      check_value(env.boards[0].chk.matched_count == FA_COMBOS,
                  "eight observations matched");
      check_value(!env.boards[0].chk.pass(), "checker refused to pass with a duplicate");
      if (checks_passed)
        $display("FA_INJECT_DUPLICATE_DETECTED duplicate=%0d matched=%0d",
                 env.boards[0].chk.duplicate_count, env.boards[0].chk.matched_count);
      report_outcome("full_adder_inject_duplicate");
    endfunction
  endclass

  class fa_inject_reset_test extends fa_test_base;
    `uvm_component_utils(fa_inject_reset_test)

    function new(string name = "fa_inject_reset_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      super.check_phase(phase);
      check_value(env.boards[0].chk.reset_count == 1,
                  "checker observed exactly one reset and cleaned up");
      check_value(env.boards[0].chk.missing_count == 0,
                  "reset cleanup did not turn into a false missing transaction");
      check_value(env.boards[0].chk.matched_count == FA_COMBOS - 1,
                  "the transactions after the reset matched");
      if (checks_passed)
        $display("FA_INJECT_RESET_CLEAN reset=%0d missing=%0d matched=%0d",
                 env.boards[0].chk.reset_count, env.boards[0].chk.missing_count,
                 env.boards[0].chk.matched_count);
      report_outcome("full_adder_inject_reset");
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Unit test: no agent, no DUT stimulus. It checks the reference model against an
  // independent arithmetic encoding of the same truth table, and it checks the shared
  // checker engine directly (match, mismatch, duplicate, missing, reset). This is the
  // component's independent-vector convention: a protocol package is verifiable
  // without any testbench traffic.
  // ---------------------------------------------------------------------------
  class fa_model_unit_test extends sf_test_base;
    `uvm_component_utils(fa_model_unit_test)

    function new(string name = "fa_model_unit_test", uvm_component parent = null);
      super.new(name, parent);
    endfunction

    function void check_phase(uvm_phase phase);
      fa_model    model;
      sf_checker  chk;
      fa_item     exp_item;
      fa_item     obs_item;
      bit         psum;
      bit         pcout;
      bit         esum;
      bit         ecout;
      int unsigned ones;

      super.check_phase(phase);

      model = new("unit_model");

      // 1) truth table vs an arithmetic encoding (count of asserted inputs).
      for (int i = 0; i < FA_COMBOS; i++) begin
        bit a;
        bit b;
        bit cin;
        a   = i[2];
        b   = i[1];
        cin = i[0];
        ones = a + b + cin;
        esum  = (ones == 1 || ones == 3) ? 1'b1 : 1'b0;
        ecout = (ones >= 2) ? 1'b1 : 1'b0;
        model.predict(a, b, cin, psum, pcout);
        check_value((psum === esum) && (pcout === ecout),
                    $sformatf("model matches arithmetic for a=%0b b=%0b cin=%0b", a, b, cin));
      end

      // 2) checker engine: a matching observation.
      chk = new("unit_checker_match");
      exp_item = fa_item::type_id::create("exp");
      exp_item.a = 1'b1; exp_item.b = 1'b0; exp_item.cin = 1'b1;
      exp_item.sum = 1'b0; exp_item.cout = 1'b1; exp_item.tag = "expected";
      obs_item = fa_item::type_id::create("obs");
      obs_item.copy(exp_item);
      obs_item.tag = "observed";
      chk.add_expectation(exp_item);
      chk.observe(obs_item);
      check_value(chk.matched_count == 1 && chk.pass(), "checker matched an identical payload");

      // 3) checker engine: a payload difference is a mismatch.
      chk = new("unit_checker_mismatch");
      exp_item = fa_item::type_id::create("exp2");
      exp_item.a = 1'b1; exp_item.b = 1'b1; exp_item.cin = 1'b0;
      exp_item.sum = 1'b0; exp_item.cout = 1'b1; exp_item.tag = "expected";
      obs_item = fa_item::type_id::create("obs2");
      obs_item.copy(exp_item);
      obs_item.cout = 1'b0;
      obs_item.tag = "observed";
      chk.add_expectation(exp_item);
      chk.observe(obs_item);
      check_value(chk.mismatch_count == 1 && !chk.pass(), "checker flagged a payload difference");

      // 4) checker engine: a repeated observation is a duplicate.
      chk = new("unit_checker_duplicate");
      exp_item = fa_item::type_id::create("exp3");
      exp_item.a = 1'b0; exp_item.b = 1'b1; exp_item.cin = 1'b1;
      exp_item.sum = 1'b0; exp_item.cout = 1'b1; exp_item.tag = "expected";
      obs_item = fa_item::type_id::create("obs3");
      obs_item.copy(exp_item);
      obs_item.tag = "observed";
      chk.add_expectation(exp_item);
      chk.observe(obs_item);
      chk.observe(obs_item);
      check_value(chk.duplicate_count == 1 && !chk.pass(), "checker flagged a duplicate observation");

      // 5) checker engine: an unmet expectation is missing.
      chk = new("unit_checker_missing");
      exp_item = fa_item::type_id::create("exp4");
      exp_item.a = 1'b1; exp_item.b = 1'b1; exp_item.cin = 1'b1;
      exp_item.sum = 1'b1; exp_item.cout = 1'b1; exp_item.tag = "expected";
      chk.add_expectation(exp_item);
      check_value(!chk.pass() && chk.missing_count == 1, "checker reported a missing transaction");

      // 6) checker engine: a reset clears outstanding expectations.
      chk = new("unit_checker_reset");
      exp_item = fa_item::type_id::create("exp5");
      exp_item.a = 1'b0; exp_item.b = 1'b0; exp_item.cin = 1'b1;
      exp_item.sum = 1'b1; exp_item.cout = 1'b0; exp_item.tag = "expected";
      chk.add_expectation(exp_item);
      chk.flush_reset("unit reset");
      check_value(chk.reset_count == 1 && chk.pass(),
                  "reset dropped the expectation without reporting a missing");

      if (checks_passed)
        $display("FA_MODEL_UNIT_PASS combos=%0d checker_cases=5", FA_COMBOS);
      report_outcome("full_adder_model_unit");
    endfunction
  endclass
endpackage
