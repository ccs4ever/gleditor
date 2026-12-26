# Round 1 critique: Xanadu/ZigZag Purist (vagent-harmonization-and-missing-features-implementation-plan.md)

Tally: 2 BLOCKING, 3 MAJOR, 4 MINOR. VERDICT: NOT CONVERGED.

## BLOCKING (condensed)
1. (Track 3B item 3 vs Track 4A/P32) Opt<T> two contradictory authoritative cell encodings —
   functor-term "defined once" spec vs landed erased payload-or-noneCell; different marks
   semantics; line 299-305 marks analysis only correct under functor-term assumption.
2. (Track 1C items 5-6, Track 4C) LANDED/RESIDUAL/PENDING markers + file:line anchors
   systematically stale — AVL, restatement sweep, hypertime store-validation, Track 4C lowering
   all landed; implementer would re-implement finished work.

## MAJOR (condensed)
3. (Track 1C item 5/P39) marshalTermExpr flat +d.step encoding NON-INJECTIVE — compound args
   splice into parent rank; +d.marshal records no arity; g(f(a),b) ≡ g(f,a,b);
   beliefTermEquals/termUnifies never consult +d.marshal; #FIND exposes nested fields as parent
   fields; marshalPatternExpr omits marks; wire codec can only refuse marked children.
4. (Track 3A) Canonical-cell int64 payloads (none/[]) stored UNMARKED via scalar channel —
   never harvested by promote → stale cell refs → #OPT_IS_SOME misreads persisted none.
5. (P39) d.marshal minted lazily, filed in NO dimension vocabulary → fork hazard across
   seal/regenesis (lineage.hpp:66-75 warns exactly this for unfiled mints).

## MINOR (selected)
- MicroVersion rides stringly "@…" Str channel; @HEAD dynamism vs freeze-at-eval unstated (R4/R7).
- Two divergent varsRecord helpers (records.hpp scoped find-or-mint vs fragment.cpp unscoped
  always-append) → duplicate-key shadowing on +d.vars.
- Clause +d.grab/+d.spin single-occupancy relies on fresh-head-per-clause by construction;
  learned-clause paths could evict silently. exportSymbol same hazard.
- #RANK_* shape sniff keys on +d.grab presence — d.grab reused across 4 roles → misclassification.
