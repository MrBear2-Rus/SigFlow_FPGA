`include "uvm_macros.svh"

// SigFlow P2 -- protocol-agnostic platform core.
//
// This package holds everything that must NOT know about a specific protocol:
// the base item identity/lifecycle, the base configuration contract with
// explicit validity rejection, the expectation/checker engine used by every
// scoreboard, the unified diagnostic event format, the base agent contract for
// active/passive operation, and the base test.
//
// Protocol packages (uart, full_adder, ...) import this package and add their own
// interface, item fields, driver/monitor BFMs, references model, and sequences.
// Nothing here mentions UART, baud rates, serial frames, clocks, or resets; a
// combinational instance can use the same base classes as a clocked one.

package sf_platform_pkg;
  import uvm_pkg::*;

  // ---------------------------------------------------------------------------
  // Unified diagnostic event. Every checker outcome goes through this one format
  // so an external consumer never has to parse protocol-specific text.
  // ---------------------------------------------------------------------------
  function void sf_emit_diag(string kind, string scope, string detail);
    $display("SF_DIAG kind=%s scope=%s detail=%s", kind, scope, detail);
  endfunction

  // ---------------------------------------------------------------------------
  // Base item: identity and lifecycle only. Derived items add their own fields
  // and must extend do_copy/do_compare/convert2string.
  // ---------------------------------------------------------------------------
  class sf_item_base extends uvm_sequence_item;
    `uvm_object_utils(sf_item_base)

    int unsigned item_id;
    string       tag;

    function new(string name = "sf_item_base");
      super.new(name);
      item_id = 0;
      tag     = "";
    endfunction

    virtual function void do_copy(uvm_object rhs);
      sf_item_base typed_rhs;
      if (!$cast(typed_rhs, rhs)) begin
        `uvm_fatal("SF_COPY", "copy source is not an sf_item_base")
        return;
      end
      super.do_copy(rhs);
      item_id = typed_rhs.item_id;
      tag     = typed_rhs.tag;
    endfunction

    // Only payload participates in a match. item_id and tag are routing and
    // lifecycle metadata: the expectation carries tag=expected while the
    // observation carries tag=observed, so comparing them would make every
    // payload comparison fail by construction.
    virtual function bit do_compare(uvm_object rhs, uvm_comparer comparer);
      sf_item_base typed_rhs;
      if (!$cast(typed_rhs, rhs))
        return 0;
      return super.do_compare(rhs, comparer);
    endfunction

    virtual function string convert2string();
      return $sformatf("id=%0d tag=%s", item_id, tag);
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Base configuration. The component package sets `protocol` and its own fields;
  // validate() is the single place where an illegal configuration is rejected,
  // and rejection is explicit (uvm_fatal) rather than silently defaulted.
  // ---------------------------------------------------------------------------
  class sf_config_base extends uvm_object;
    `uvm_object_utils(sf_config_base)

    string       protocol;
    bit          is_active;
    int unsigned num_agents;

    function new(string name = "sf_config_base");
      super.new(name);
      protocol   = "";
      is_active  = 1;
      num_agents = 1;
    endfunction

    virtual function void do_copy(uvm_object rhs);
      sf_config_base typed_rhs;
      if (!$cast(typed_rhs, rhs)) begin
        `uvm_fatal("SF_CFG_COPY", "copy source is not an sf_config_base")
        return;
      end
      super.do_copy(rhs);
      protocol   = typed_rhs.protocol;
      is_active  = typed_rhs.is_active;
      num_agents = typed_rhs.num_agents;
    endfunction

    // Derived configs extend this with their own constraints.
    virtual function void validate(ref string errors[$]);
      if (protocol == "")
        errors.push_back("protocol must be declared by the component package");
      if (num_agents == 0)
        errors.push_back("num_agents must be >= 1");
    endfunction

    function bit is_valid(ref string errors[$]);
      errors.delete();
      validate(errors);
      return (errors.size() == 0);
    endfunction

    function void must_be_valid(string who);
      string errors[$];
      if (!is_valid(errors)) begin
        foreach (errors[i])
          sf_emit_diag("config_rejected", who, errors[i]);
        // Explicit rejection: an illegal configuration never proceeds silently.
        `uvm_fatal("SF_CONFIG", $sformatf("%s rejected an illegal configuration (%0d problem(s))",
                                          who, errors.size()))
      end
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Expectation / checker engine.
  //
  // Contract:
  //   expect(obj)  - records an expectation built by the instance's reference
  //                  model or by the applied stimulus; order is preserved.
  //   observe(obj) - matches against the oldest outstanding expectation.
  //                  * equal            -> matched
  //                  * different        -> mismatch
  //                  * none outstanding -> duplicate (matches an already matched
  //                                        expectation) or unexpected
  //   flush_reset  - drops outstanding expectations and records one reset event,
  //                  so a reset does not look like a missing transaction.
  //   finalize()   - converts expectations still outstanding at end of run into
  //                  missing, and any deadline overrun into timeout.
  //
  // The engine is intentionally non-generic (uvm_object handles) so a single
  // implementation serves every protocol item.
  // ---------------------------------------------------------------------------
  class sf_checker extends uvm_object;
    string       scope;
    uvm_object   expected[$];
    uvm_object   matched[$];

    int unsigned matched_count;
    int unsigned mismatch_count;
    int unsigned missing_count;
    int unsigned duplicate_count;
    int unsigned unexpected_count;
    int unsigned reset_count;
    int unsigned timeout_count;
    bit          finalized;

    function new(string scope_name = "checker");
      super.new(scope_name);
      scope = scope_name;
    endfunction

    function void add_expectation(uvm_object obj);
      if (obj == null) begin
        sf_emit_diag("checker_error", scope, "expect() received a null handle");
        unexpected_count++;
        return;
      end
      expected.push_back(obj);
    endfunction

    function void observe(uvm_object obj);
      uvm_object exp;
      bit        equal;

      if (obj == null) begin
        sf_emit_diag("checker_error", scope, "observe() received a null handle");
        unexpected_count++;
        return;
      end

      if (expected.size() == 0) begin
        // Nothing outstanding: distinguish a duplicate from a pure surprise.
        equal = 1'b0;
        foreach (matched[i]) begin
          if (!equal && obj.compare(matched[i]))
            equal = 1'b1;
        end
        if (equal) begin
          duplicate_count++;
          sf_emit_diag("duplicate", scope, obj.convert2string());
        end
        else begin
          unexpected_count++;
          sf_emit_diag("unexpected", scope, obj.convert2string());
        end
        return;
      end

      exp = expected.pop_front();
      if (obj.compare(exp)) begin
        matched_count++;
        matched.push_back(exp);
      end
      else begin
        mismatch_count++;
        sf_emit_diag("mismatch", scope,
                     $sformatf("expected[%s] observed[%s]",
                               exp.convert2string(), obj.convert2string()));
      end
    endfunction

    function void flush_reset(string why);
      int unsigned dropped;
      dropped = expected.size();
      expected.delete();
      reset_count++;
      sf_emit_diag("reset", scope, $sformatf("%s dropped=%0d kept_matched=%0d",
                                             why, dropped, matched.size()));
    endfunction

    function void note_timeout(string why);
      timeout_count++;
      sf_emit_diag("timeout", scope, why);
    endfunction

    // Call once at end of run (check_phase). Idempotent.
    function void finalize();
      if (finalized)
        return;
      finalized = 1;
      if (expected.size() != 0) begin
        missing_count += expected.size();
        foreach (expected[i])
          sf_emit_diag("missing", scope, expected[i].convert2string());
        expected.delete();
      end
    endfunction

    function bit pass();
      finalize();
      return (mismatch_count == 0) && (missing_count == 0) &&
             (duplicate_count == 0) && (unexpected_count == 0);
    endfunction

    function void report_summary();
      finalize();
      $display("SF_SCOREBOARD scope=%s matched=%0d mismatch=%0d missing=%0d duplicate=%0d unexpected=%0d reset=%0d timeout=%0d pass=%0d",
               scope, matched_count, mismatch_count, missing_count,
               duplicate_count, unexpected_count, reset_count, timeout_count, pass());
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Base agent contract: configuration injection plus active/passive gating.
  // Active agents may drive their interface; passive agents must not.
  // ---------------------------------------------------------------------------
  class sf_agent_base extends uvm_component;
    `uvm_component_utils(sf_agent_base)

    sf_config_base cfg;
    bit            is_active;

    function new(string name = "sf_agent_base", uvm_component parent = null);
      super.new(name, parent);
      cfg       = null;
      is_active = 1'b0;
    endfunction

    virtual function void inject_config(sf_config_base c);
      if (c == null) begin
        sf_emit_diag("config_rejected", get_full_name(), "agent received a null configuration");
        `uvm_fatal("SF_AGENT", $sformatf("%s: null configuration", get_full_name()))
        return;
      end
      cfg       = c;
      is_active = c.is_active;
      sf_emit_diag("agent_config", get_full_name(),
                   $sformatf("protocol=%s active=%0d num_agents=%0d",
                             c.protocol, is_active, c.num_agents));
    endfunction
  endclass

  // ---------------------------------------------------------------------------
  // Base test: one place that decides the verification verdict, kept separate
  // from the process exit code.
  // ---------------------------------------------------------------------------
  class sf_test_base extends uvm_test;
    `uvm_component_utils(sf_test_base)

    bit          checks_passed;
    bit          scenario_timed_out;

    function new(string name = "sf_test_base", uvm_component parent = null);
      super.new(name, parent);
      checks_passed = 1;
      scenario_timed_out = 0;
    endfunction

    function void check_value(bit condition, string label);
      if (!condition) begin
        checks_passed = 1'b0;
        sf_emit_diag("check_failed", get_full_name(), label);
        `uvm_error("SF_CHECK", label)
      end
    endfunction

    // Derived tests override and call super for the common verdict line.
    virtual function void report_outcome(string case_name);
      if (checks_passed && !scenario_timed_out)
        $display("SF_CASE_PASS case=%s", case_name);
      else
        $display("SF_CASE_FAIL case=%s checks_passed=%0d timed_out=%0d",
                 case_name, checks_passed, scenario_timed_out);
    endfunction
  endclass
endpackage
