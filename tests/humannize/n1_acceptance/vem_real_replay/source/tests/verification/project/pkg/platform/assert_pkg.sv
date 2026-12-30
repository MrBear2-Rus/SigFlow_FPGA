`include "uvm_macros.svh"

// SigFlow P3-02 -- assertion binding and identity conventions.
//
// Protocol packages own their properties. The platform only provides the identity
// and reporting conventions, so no design-specific assertion lives here:
//
//   * every property declares an `assert_id`, the REQ it enforces, and its source
//     location, and registers itself once at time 0;
//   * a violation reports the same identity plus the simulation time, so an
//     external consumer maps assert_id -> REQ -> source -> time without parsing
//     protocol text;
//   * a properties module is attached with `bind`, never by editing the RTL or the
//     tb interconnect, and carries its own VERSION so a checker package can be
//     versioned independently of the design.
//
// Verification scope of an assertion is recorded per construct in
// fixtures/p3-01-sva/sva_capability.json: only constructs listed as claimed there
// may be used by an instance property.

package sf_assert_pkg;
  import uvm_pkg::*;

  typedef enum {SF_ASSERT_FUNCTIONAL, SF_ASSERT_RESET, SF_ASSERT_PROTOCOL} sf_assert_kind_e;

  class sf_assert_info extends uvm_object;
    `uvm_object_utils(sf_assert_info)

    string            assert_id;
    string            req_id;
    string            source;
    int               source_line = 0;   // 0 = the props author did not state a line
    string            inst_name;
    sf_assert_kind_e  kind;

    function new(string name = "sf_assert_info");
      super.new(name);
      assert_id = "";
      req_id    = "";
      source    = "";
      inst_name = "";
      kind      = SF_ASSERT_FUNCTIONAL;
    endfunction
  endclass

  // One registry for the whole run: registration at time 0, violation counting and
  // reporting from any bound module.
  class sf_assert_registry extends uvm_object;
    `uvm_object_utils(sf_assert_registry)

    static sf_assert_info entries[$];
    static int unsigned   violations_by_id[string];
    static int unsigned   total_violations;
    static bit            dumped;

    function new(string name = "sf_assert_registry");
      super.new(name);
    endfunction

    static function void reset();
      entries.delete();
      violations_by_id.delete();
      total_violations = 0;
      dumped = 0;
    endfunction

    static function void register(string assert_id, string req_id, string source,
                                  string inst_name, sf_assert_kind_e kind, int source_line = 0);
      sf_assert_info info;
      info = sf_assert_info::type_id::create(assert_id);
      info.assert_id = assert_id;
      info.req_id    = req_id;
      info.source    = source;
      info.source_line = source_line;
      info.inst_name = inst_name;
      info.kind      = kind;
      entries.push_back(info);
      $display("SF_ASSERT_REGISTRY assert_id=%s req=%s kind=%s instance=%s source=%s line=%0d",
               assert_id, req_id, kind.name(), inst_name, source, source_line);
    endfunction

    static function void note_violation(string assert_id, string req_id, string inst_name);
      violations_by_id[assert_id] = violations_by_id.exists(assert_id)
                                    ? violations_by_id[assert_id] + 1 : 1;
      total_violations++;
      $display("SF_ASSERT_VIOLATION assert_id=%s req=%s instance=%s time=%0t",
               assert_id, req_id, inst_name, $time);
    endfunction

    static function void report();
      if (dumped)
        return;
      dumped = 1;
      $display("SF_ASSERT_SUMMARY total=%0d distinct=%0d registered=%0d",
               total_violations, violations_by_id.num(), entries.size());
    endfunction
  endclass
endpackage
