#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/foreign_types.hpp"

#include <bit>
#include <cctype>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vagent/ast_clone.hpp"
#include "common/xanadu/vagent/bootstrap.hpp"
#include "common/xanadu/vagent/desugar.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/marshal.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/zigzag/zzcore.hpp"

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimVector;

DeclDisposition declDisposition(DeclKind kind) noexcept {
  switch (kind) {
  case DeclKind::Agent:
  case DeclKind::Event:
  case DeclKind::Goal:
  case DeclKind::Predicate:
  case DeclKind::Plan:
  case DeclKind::Method:
  case DeclKind::Answer:
  case DeclKind::Handler:
    return DeclDisposition::Lower;
  case DeclKind::Field:
  case DeclKind::Record:
  case DeclKind::Belief:
  case DeclKind::Question:
  case DeclKind::Skill:
  case DeclKind::Capacity:
  case DeclKind::Behavior:
    return DeclDisposition::Lower;
  case DeclKind::Lifecycle:
    return DeclDisposition::Stub;
  case DeclKind::Uses:
  case DeclKind::Install:
  case DeclKind::BehaviorUse:
    return DeclDisposition::Lower;
  }
  return DeclDisposition::Refuse;
}

namespace {

// Whether @p expr calls a `std:meta` verb that finds a declared head or
// replays one from its `+d.recipe` template. `register` and `validate` are not
// among them: without a lookup they only see heads the program built itself,
// and those carry the template build_fragment wrote.
bool exprReadsTemplates(const Expr *expr) {
  static const std::unordered_set<std::string_view> kVerbs{
      "reify",         "as_body",       "code_named",   "plan_named",
      "symbol_named",  "head_of",       "test_of",      "body_of",
      "clauses_of",    "graft_where",   "graft_body",   "graft_plan",
      "graft_handler", "graft_method",  "learn_where",  "learn_body",
      "learn_plan",    "learn_handler", "learn_method", "unlearn"};
  if (!expr) return false;
  if (expr->kind == ExprKind::Call && !expr->children.empty() &&
      expr->children.front() && kVerbs.contains(expr->children.front()->text))
    return true;
  return std::ranges::any_of(expr->children,
                             [](const ExprPtr &child) {
                               return exprReadsTemplates(child.get());
                             }) ||
         exprReadsTemplates(expr->scope.get()) ||
         exprReadsTemplates(expr->recipients.get()) ||
         exprReadsTemplates(expr->deadline.get()) ||
         exprReadsTemplates(expr->guard.get()) ||
         exprReadsTemplates(expr->recovery.get());
}

bool declReadsTemplates(const Decl &decl) {
  return exprReadsTemplates(decl.body.get()) ||
         exprReadsTemplates(decl.guard.get()) ||
         exprReadsTemplates(decl.initializer.get()) ||
         exprReadsTemplates(decl.trigger.get()) ||
         exprReadsTemplates(decl.deadline.get()) ||
         std::ranges::any_of(decl.contracts,
                             [](const Contract &contract) {
                               return exprReadsTemplates(
                                   contract.condition.get());
                             }) ||
         std::ranges::any_of(decl.goalClauses,
                             [](const GoalClause &clause) {
                               return exprReadsTemplates(
                                   clause.condition.get());
                             }) ||
         std::ranges::any_of(decl.planArms,
                             [](const PlanArm &arm) {
                               return exprReadsTemplates(arm.guard.get()) ||
                                      exprReadsTemplates(arm.body.get());
                             }) ||
         std::ranges::any_of(decl.members, declReadsTemplates);
}

// A decl body is not a code"…" literal, so its head goes through
// compileFragment on a synthesized context: a FragmentKey forged from
// the decl's loc plus a per-head ordinal, a FragmentRecord owning a
// cloneExpr of the body, and a FragmentInfo carrying the declared
// signature. That is the *same* table contract expand+check produce
// for literals, so the emitted head is indistinguishable from a
// literal's — descriptor, refs and recipe included — which is what
// lets run/graft/reify treat image-original bodies uniformly.
struct Lowerer {
  zigzag::vortex::VortexCore &core;
  zigzag::vortex::VortexVM &vm;
  Compiler compiler;
  zigzag::ArenaManifold &arena;
  const Program &program;
  LoweredImage image;
  std::vector<Diagnostic> errors;

  // The synthesized fragment context — held for the whole walk so
  // context.emitted dedupes and the records outlive every call.
  FragmentTable fragments;
  std::map<FragmentKey, FragmentMeta> metas;
  FragmentInfoMap infos;
  CompilerBindings bindings;
  // §5.2's spine-let frame: the current spine body's accumulated
  // top-level `let` bindings (name → {cell,type}), cleared per emitSpine
  // and threaded through context.spineFrame into each scalar segment.
  CompilerBindings spineBindings;
  // Counter for the scrutinee-temporary names (`_match<N>`) the
  // unstable-subject match path mints — keeps two matches in one body
  // distinct; the collision loop still verifies against live bindings.
  std::size_t matchSeq{0};
  // Counter for the computed-field temporaries (`_emit<N>`) the
  // emit-field hoist mints — same discipline as `_match<N>`.
  std::size_t emitSeq{0};
  FragmentContext context;
  // §5.5's deferred-eval sink — `static` operands (and `var`
  // initializers that are `static`) record here and evaluate once
  // after the member walk, when every `def` head is linked.
  std::vector<PendingStatic> pendingStatics;
  std::vector<PendingDelay> pendingDelays;
  std::vector<PendingFunction> pendingFunctions;
  std::uint64_t ordinal{0};
  // Whether the program calls a verb that looks a declared head up or replays
  // one (readsTemplates): without it nothing reads a member `def`'s
  // `+d.recipe` replay template, so the head is emitted without one.
  bool readsTemplates_{false};
  // Import-qualifier → module-path table for `Alias.export(...)` callee
  // resolution — the checker's program_.imports logic mirrored for the
  // emitter, which sees only the callee Expr. Both the canonical `std:`
  // path and each `as` alias key to the path moduleCall looks up.
  std::map<std::string, std::string, std::less<>> moduleAliases_;

  // Name-keyed indexes gathered during the walk: module symbols (so a
  // plan/on host lookup is a find, not a rank scan) and the declared
  // parameter lists plans/handlers inherit their head signatures from.
  // `methods` is the member-`def` callsite table — heads mint in the
  // member pre-pass so a caller lowered before its callee binds the
  // callee's head directly.
  std::map<std::string, CellRef, std::less<>> symbols;
  std::map<std::string, std::vector<Parameter>, std::less<>> signatures;
  // Record/event parameter lists for positional constructor patterns
  // `S(p1,…,pn)` — pre-collected before the walk so a pattern may
  // destructure a declaration that appears later in program order.
  std::map<std::string, std::vector<Parameter>, std::less<>> ctorParams;
  std::map<std::string, MethodTarget, std::less<>> methods;
  /// The `def`s of every agent walked so far, by name, with their heads.
  std::vector<std::pair<std::string, CellRef>> exportedMethods;
  // The agent's `Field` member names — the only `:=` targets a
  // value-position spine call may bind through `member:call`'s
  // result/out channel. Scoped and cleared with `methods` per agent
  // walk so a same-named field on another agent can't admit a callsite.
  std::set<std::string, std::less<>> fields;
  std::map<CellRef, std::size_t> clauseCounts;
  // The module imports' exports by local name (OAF-23).
  std::map<std::string, zigzag::vortex::abi::ImportTarget, std::less<>> imports;

  Lowerer(zigzag::vortex::VortexCore &core_, zigzag::vortex::VortexVM &vm_,
          ScalarCompilerLimits limits, const Program &program_)
      : core(core_), vm(vm_), compiler(core, vm, std::move(limits)),
        arena(core.arena()), program(program_) {
    context.fragments        = &fragments;
    context.meta             = &metas;
    context.info             = &infos;
    context.bindings         = &bindings;
    context.pendingStatics   = &pendingStatics;
    context.pendingDelays    = &pendingDelays;
    context.pendingFunctions = &pendingFunctions;
    context.module           = program.module;
    context.imports          = &imports;
    context.linkSites        = &image.linkSites;
    context.moduleAliases    = &moduleAliases_;
    context.ctorParams       = &ctorParams;
    for (const auto &imported : program.imports) {
      moduleAliases_[imported.path] = imported.path;
      if (imported.alias) moduleAliases_[*imported.alias] = imported.path;
    }
    for (const auto &decl : program.declarations) {
      collectCtorParams(decl);
    }
  }

  // Records and events are the only declaration kinds a positional
  // constructor pattern may name — the checker's CtorPattern gate
  // admits exactly those, so this table mirrors it.
  void collectCtorParams(const Decl &decl) {
    if (decl.kind == DeclKind::Record || decl.kind == DeclKind::Event)
      ctorParams.emplace(decl.name, decl.parameters);
    for (const auto &member : decl.members) collectCtorParams(member);
  }

  [[nodiscard]] const auto &dims() const { return core.dims(); }

  void refuse(const Decl &decl, std::string_view what) {
    errors.push_back(Diagnostic{DiagnosticCode::InvalidDeclaration,
                                std::string{what}, decl.loc});
  }

  // A symbol cell on the declaration table's +d.decl rank. The module's
  // export table is the builder's (module.hpp); this rank is VAgent's own
  // vocabulary, which graft and learn rewrite in the instance image.
  CellRef mintSymbol(std::string_view name) {
    const auto sym  = arena.makeCell(std::string{name});
    const auto decl = declarationDim(core);
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, image.declarations, decl), decl,
                   DimVector::POS, sym));
    symbols.emplace(name, sym);
    image.symbols.push_back(sym);
    return sym;
  }

  // head +d.entry → op, +d.name → label, +d.values → descriptor. The
  // label is the declared body-head name §3.5's resume identity
  // records — "decl:" prefixed so reify:/src: labels never collide.
  std::expected<CellRef, Diagnostic>
  emitHead(const Decl &decl, const Expr &body,
           const std::vector<Parameter> &params, std::string_view label,
           Type result, bool condition = false,
           std::optional<CellRef> presetHead = std::nullopt) {
    Expr literal;
    literal.kind  = ExprKind::Unit;
    literal.loc   = decl.loc;
    literal.stamp = ScopeStamp{0, ordinal};
    // §5.8's owner convention: inside a skill or behavior's member
    // walk every emitted head declares a trailing `$owner` Cell
    // parameter — the dispatcher binds the runtime owner cell there,
    // and bare field names lower to #FIND/#FIELD_SET hops on it instead of
    // compile-time cells. The slot is unconditional so dispatch stays
    // uniform when the owner declares no fields.
    std::vector<Parameter> effective = params;
    if (!memberPrefix_.empty())
      effective.push_back(Parameter{.name = "$owner", .type = Type{"Cell"}});
    const FragmentKey key{decl.loc, ordinal++};
    fragments.emplace(
        key, FragmentRecord{.body     = CodeBody{std::string{label}, effective,
                                             cloneExpr(body)},
                            .closed   = true,
                            .stepwise = decl.kind == DeclKind::Plan});
    infos.emplace(key, FragmentInfo{.result     = std::move(result),
                                    .pure       = false,
                                    .closed     = true,
                                    .arity      = effective.size(),
                                    .condition  = condition,
                                    .replayable = readsTemplates_ ||
                                                  decl.kind != DeclKind::Method,
                                    .ownerFields = memberFields_});
    const auto object = compileFragment(literal, context, compiler, nullptr,
                                        nullptr, presetHead);
    if (!object) return std::unexpected(object.error());
    image.heads.push_back(object->head);
    return object->head;
  }

  /// @p error of the def that gives the fields their starting values, with the
  /// field whose value it is about.
  static Diagnostic fieldError(const Expr &steps, Diagnostic error) {
    for (const auto &step : steps.children)
      if (step && step->children.size() == 2 &&
          step->loc.offset == error.loc.offset)
        error.detail = std::format("the field '{}' cannot start with this: {}",
                                   step->children.front()->text, error.detail);
    return error;
  }

  // A head whose real body the scalar emitter refused gets the full
  // apparatus anyway — over a placeholder literal — so run/graft see
  // the same shape and only the graph is a stub (M2 replaces it).
  std::expected<CellRef, Diagnostic>
  emitDeclHead(const Decl &decl, const Expr &body,
               const std::vector<Parameter> &params, std::string_view label,
               Type result, std::optional<CellRef> presetHead = std::nullopt) {
    const auto head =
        emitHead(decl, body, params, label, Type{result}, false, presetHead);
    if (head) return head;
    // A pure body that refused emission is a gap, not the designed
    // spine-shadow — host-verb bodies stub by design (+d.step carries
    // them), so only the gap case joins the image's degraded audit.
    // A step inside an `if` or a `match` of a whole body is on its spine too.
    const bool onSpine = bodyHasHostVerb(body) ||
                         (&body == decl.body.get() && bodyNeedsSpine(body));
    if (!onSpine) image.stubbed.push_back(decl.name);
    // Only a clause has a spine to carry them.
    if (!onSpine || decl.kind == DeclKind::Method ||
        decl.kind == DeclKind::Answer)
      image.unlowered.push_back(
          {.in    = decl.kind,
           .why   = decl.name == kStartFields ? fieldError(body, head.error())
                                              : head.error(),
           .inDef = decl.kind == DeclKind::Method &&
                    (decl.name != kStartFields || defsStartFields_)});
    Expr stub;
    stub.kind = ExprKind::Unit;
    stub.loc  = decl.loc;
    return emitHead(decl, stub, params, label, std::move(result), false,
                    presetHead);
  }

  // The clause record graftPlan/graftHandler mint: +d.name → label,
  // +d.grab → test head, +d.spin → body head, appended on the host
  // symbol's +d.clause rank.
  CellRef mintClause(CellRef host, std::string_view name, CellRef testHead,
                     CellRef bodyHead,
                     const std::optional<std::int64_t> &priority) {
    const auto clause = arena.makeCell();
    zigzag::expectWritten(arena.link(clause, dims().name, DimVector::POS,
                                     arena.makeCell(std::string{name})));
    zigzag::expectWritten(
        arena.link(clause, dims().grab, DimVector::POS, testHead));
    zigzag::expectWritten(
        arena.link(clause, dims().spin, DimVector::POS, bodyHead));
    if (priority) {
      if (const auto rec = varsRecord(arena, core, clause, "priority", true))
        zigzag::expectWritten(arena.link(
            *rec, dims().values, DimVector::POS,
            arena.makeScalarCell(static_cast<std::int64_t>(*priority))));
    }
    // +d.holder marks the clause's owning agent — the same reference
    // cell mintHolder uses on symbols, but stamped per-clause: the
    // symbol's mark is first-writer-wins, so two agents' `on Relay` in
    // one module (or two modules' same-named events) need the owner on
    // the clause itself for dispatch to isolate each declarer.
    // A clause lowered outside any agent (a behavior body, say) has no
    // owner and carries no mark; readers then fall back to the host's.
    if (const auto owner = memberAgent().and_then(
            [&](CellRef agent) { return optionalRefCell(arena, agent); }))
      zigzag::expectWritten(
          arena.link(clause, holderDim(), DimVector::POS, *owner));
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, host, dims().clause), dims().clause,
                   DimVector::POS, clause));
    image.clauses.push_back(clause);
    return clause;
  }

  /// Whether @p expression calls anything but a `def` of @p methods that does
  /// not itself call out.
  static bool
  callsOut(const Expr &expression,
           const std::map<std::string, MethodTarget, std::less<>> &methods) {
    if (expression.kind == ExprKind::Call && !expression.children.empty()) {
      const auto method = methods.find(calleeName(expression));
      if (method == methods.end() || method->second.callsOut) return true;
    }
    const auto calls = [&](const auto &child) {
      return child && callsOut(*child, methods);
    };
    return std::ranges::any_of(expression.children, calls) ||
           calls(expression.recovery) || calls(expression.guard);
  }

  using MethodTable = std::map<std::string, MethodTarget, std::less<>>;

  /// Puts the name of each event that @p decl extends, and of each that one
  /// does, on the +d.extends rank of its symbol @p sym (§5.5).
  void mintSupertypes(const CellRef sym, const Decl &decl) {
    const auto extends            = core.findOrMintDimension("d.extends");
    std::vector<std::string> open = decl.names;
    std::set<std::string> done{decl.name};
    CellRef tail = sym;
    for (std::size_t i = 0; i < open.size(); ++i) {
      if (!done.insert(open[i]).second) continue;
      const auto base = arena.makeCell(open[i]);
      zigzag::expectWritten(arena.link(tail, extends, DimVector::POS, base));
      tail = base;
      for (const auto &other : program.declarations)
        if (other.kind == DeclKind::Event && other.name == open[i])
          open.insert(open.end(), other.names.begin(), other.names.end());
    }
  }

  /// Whether an event may have handlers on more than one rank: on its own and
  /// on one of an event that it extends.
  bool severalRanks() const {
    const auto handlesAny = [](const Decl &owner) {
      return std::ranges::any_of(owner.members, [](const auto &member) {
        return member.kind == DeclKind::Handler && member.name == "Event";
      });
    };
    return std::ranges::any_of(program.declarations, [&](const Decl &decl) {
      return (decl.kind == DeclKind::Event && !decl.names.empty()) ||
             handlesAny(decl);
    });
  }

  /// Each goal by its name, as it was declared first.
  std::map<std::string, const Decl *, std::less<>> goals_;

  /// Whether a goal declared as @p second is the one declared as @p first.
  static bool sameGoal(const Decl &first, const Decl &second) {
    return first.goalKind == second.goalKind && first.goalClauses.empty() &&
           second.goalClauses.empty() &&
           std::ranges::equal(first.parameters, second.parameters, {},
                              &Parameter::type, &Parameter::type);
  }

  /// A cell of the agent's that `install` writes under @p name: the skill's
  /// frame for a capacity, or the head of its method for `Capacity.method`.
  CellRef installSlot(const std::string &name) {
    if (const auto found = installSlots_.find(name);
        found != installSlots_.end())
      return found->second;
    const auto holder = arena.makeCell();
    marks().markVarSlot(arena, holder);
    zigzag::expectWritten(arena.setAbsent(holder));
    const auto rec =
        varsRecord(arena, core, image.declarations, kInstallSlots, true);
    auto list = arena.linked(*rec, dims().values, DimVector::POS);
    if (!list) {
      list = arena.makeCell();
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS, *list));
    }
    const auto entry = arena.makeCell(name);
    zigzag::expectWritten(
        arena.link(entry, dims().values, DimVector::POS, holder));
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, *list, dims().step), dims().step,
                   DimVector::POS, entry));
    installSlots_.emplace(name, holder);
    return holder;
  }
  std::map<std::string, CellRef, std::less<>> installSlots_;

  /// What the members of @p owner can call by name: its defs, and the methods
  /// of the capacities it uses, which a def of the name hides.
  MethodTable methodsOf(const Decl &owner) {
    MethodTable out;
    const bool owned = owner.kind != DeclKind::Agent;
    for (const auto &member : owner.members)
      if (member.kind == DeclKind::Method)
        out.emplace(member.name,
                    MethodTarget{.head   = arena.makeCell(),
                                 .result = member.result.value_or(Type{"()"}),
                                 .parameters = member.parameters,
                                 .owned      = owned});
    for (const auto &member : owner.members) {
      if (member.kind != DeclKind::Uses) continue;
      for (const auto &used : member.names)
        for (const auto *capacity : capacitiesOf(program, {used}))
          for (const auto &method : capacity->members) {
            if (method.kind != DeclKind::Method) continue;
            const auto name = used + "." + method.name;
            if (out.contains(name)) continue;
            MethodTarget target{.result = method.result.value_or(Type{"()"}),
                                .parameters = method.parameters};
            if (method.effect) {
              target.effectOf = used;
              effectSigs_.try_emplace(
                  name,
                  EffectSig{.preempts = method.preempts,
                            .turns = method.deadline && method.deadline->kind ==
                                                            ExprKind::Duration
                                         ? std::stoll(method.deadline->text)
                                         : 0});
            } else {
              target.head  = installSlot(name);
              target.frame = installSlot(used);
            }
            out.emplace(method.name, target);
            out.emplace(name, std::move(target));
          }
    }
    markSpines(owner, out);
    markCallsOut(owner.members, out);
    markChanges(owner.members, out);
    return out;
  }

  /// Sets MethodTarget::spine of each def of @p owner whose body holds a host
  /// verb, or calls a def that is one, whatever order they are declared in.
  void markSpines(const Decl &owner, MethodTable &out) {
    const auto *const outer = std::exchange(context.methods, &out);
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &member : owner.members) {
        if (member.kind != DeclKind::Method || !member.body) continue;
        auto &target = out.at(member.name);
        if (target.spine || !stmtHasSpineContent(*member.body)) continue;
        target.spine = true;
        changed      = true;
      }
    }
    context.methods = outer;
  }

  /// Sets MethodTarget::callsOut of every `def` among @p members.
  template <class Members>
  static void
  markCallsOut(const Members &members,
               std::map<std::string, MethodTarget, std::less<>> &methods) {
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &member : members) {
        if (member.kind != DeclKind::Method || !member.body) continue;
        auto &target = methods.at(member.name);
        if (target.callsOut || !callsOut(*member.body, methods)) continue;
        target.callsOut = true;
        changed         = true;
      }
    }
  }

  /// Notes each def of @p agent that calls a capacity's method, itself or
  /// through another def.
  void noteNeedsAgent(const Decl &agent) {
    // Each such def, with the method that it calls.
    std::map<std::string, std::string, std::less<>> found;
    const std::function<std::string(const Expr &)> called =
        [&](const Expr &expression) -> std::string {
      if (expression.kind == ExprKind::Identifier)
        if (const auto known = found.find(expression.text);
            known != found.end())
          return known->second;
      if (expression.kind == ExprKind::Call) {
        const auto name   = calleeName(expression);
        const auto method = methods.find(name);
        if (method != methods.end() &&
            (method->second.frame || !method->second.effectOf.empty()))
          return name;
      }
      std::string out;
      forEachPart(expression, [&](const Expr &part) {
        if (out.empty()) out = called(part);
      });
      return out;
    };
    for (bool more = true; more;) {
      more = false;
      for (const auto &member : agent.members) {
        if (member.kind != DeclKind::Method || !member.body ||
            found.contains(member.name))
          continue;
        auto method = called(*member.body);
        if (method.empty()) continue;
        found.emplace(member.name, std::move(method));
        more = true;
      }
    }
    for (auto &[name, method] : found)
      image.needAgent.push_back(
          {.name = name,
           .why  = std::format("it calls '{}' of a capacity, and only a "
                                "running agent has a skill installed for that",
                               method)});
  }

  /// Whether @p expression reads the name @p name.
  static bool reads(const Expr &expression, const std::string_view name) {
    if (expression.kind == ExprKind::Identifier && expression.text == name)
      return true;
    bool found = false;
    forEachPart(expression,
                [&](const Expr &part) { found = found || reads(part, name); });
    return found;
  }

  /// Calls @p visit with each expression directly inside @p expression.
  static void forEachPart(const Expr &expression, const auto &visit) {
    for (const auto &child : expression.children)
      if (child) visit(*child);
    for (const auto *part :
         {&expression.scope, &expression.recipients, &expression.deadline,
          &expression.guard, &expression.recovery})
      if (*part) visit(**part);
  }

  /// Adds the fields @p expression gives a value to @p out, with those of the
  /// `def`s it names; it may name a local too.
  static void
  changedIn(const Expr &expression,
            const std::map<std::string, MethodTarget, std::less<>> &methods,
            std::set<std::string, std::less<>> &out) {
    if (expression.kind == ExprKind::Binary &&
        (expression.text == ":=" || expression.text == "<-") &&
        !expression.children.empty() &&
        expression.children.front()->kind == ExprKind::Identifier)
      out.emplace(expression.children.front()->text);
    if (expression.kind == ExprKind::Identifier)
      if (const auto method = methods.find(expression.text);
          method != methods.end())
        out.insert(method->second.changes.begin(),
                   method->second.changes.end());
    forEachPart(expression,
                [&](const Expr &part) { changedIn(part, methods, out); });
  }

  /// Adds what the `def`s that @p expression names as values change to @p out.
  static void
  passedIn(const Expr &expression,
           const std::map<std::string, MethodTarget, std::less<>> &methods,
           std::set<std::string, std::less<>> &out) {
    const auto *callee =
        expression.kind == ExprKind::Call && !expression.children.empty()
            ? expression.children.front().get()
            : nullptr;
    if (expression.kind == ExprKind::Identifier)
      changedIn(expression, methods, out);
    forEachPart(expression, [&](const Expr &part) {
      if (&part != callee || part.kind != ExprKind::Identifier)
        passedIn(part, methods, out);
    });
  }

  static void
  passedIn(const Decl &decl,
           const std::map<std::string, MethodTarget, std::less<>> &methods,
           std::set<std::string, std::less<>> &out) {
    for (const auto *part :
         {&decl.body, &decl.guard, &decl.trigger, &decl.deadline})
      if (*part) passedIn(**part, methods, out);
    for (const auto &member : decl.members) passedIn(member, methods, out);
  }

  /// Sets MethodTarget::changes of every `def` among @p members.
  template <class Members>
  static void
  markChanges(const Members &members,
              std::map<std::string, MethodTarget, std::less<>> &methods) {
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &member : members) {
        if (member.kind != DeclKind::Method || !member.body) continue;
        auto &changes     = methods.at(member.name).changes;
        const auto before = changes.size();
        std::set<std::string, std::less<>> found;
        changedIn(*member.body, methods, found);
        changes.merge(found);
        changed = changed || changes.size() != before;
      }
    }
  }

  // -- §3.8 host steps: statement-position verbs lower as spine cells ---------

  // The kinds that become host steps in M2 — believe/forget/revise.
  // Everything else statement-side stays on the single-fragment path
  // (Emit/Tell/… need marshal machinery M4 brings, so a Block mixing
  // them still refuses through the stub-head fallback).
  static bool isHostVerb(ExprKind kind) {
    switch (kind) {
    case ExprKind::Believe:
    case ExprKind::Forget:
    case ExprKind::Revise:
    case ExprKind::Adopt:
    case ExprKind::Install:
    case ExprKind::Uninstall:
    case ExprKind::Mount:
    case ExprKind::Unmount:
      return true;
    case ExprKind::Emit:
    case ExprKind::AwaitEvent:
    case ExprKind::AwaitTerm:
    case ExprKind::Achieve:
    case ExprKind::Tell:
    case ExprKind::Untell:
    case ExprKind::Stop:
    case ExprKind::Ask:
    case ExprKind::Drop:
    case ExprKind::Spawn:
    case ExprKind::Consume:
      return true;
    default:
      return false;
    }
  }

  /// The effect that @p expr calls, if it calls one. An effect is a host verb:
  /// the turn asks for it and goes on when the answer is there.
  const MethodTarget *effectOf(const Expr &expr) const {
    if (expr.kind != ExprKind::Call || context.methods == nullptr)
      return nullptr;
    const auto found = context.methods->find(calleeName(expr));
    return found == context.methods->end() || found->second.effectOf.empty()
               ? nullptr
               : &found->second;
  }

  static bool isMetaVerb(std::string_view name) {
    static const std::unordered_set<std::string_view> kVerbs{
        "reify",
        "validate",
        "register",
        "register_all",
        "registration",
        "dim_named",
        "as_body",
        "head_of",
        "var_of",
        "module_named",
        "symbol_named",
        "clauses_of",
        "test_of",
        "body_of",
        "plan_named",
        "code_named",
        "label_of",
        "weight_of",
        "value_of",
        "next_rand",
        "graft_where",
        "graft_body",
        "graft_plan",
        "graft_handler",
        "graft_method",
        "prune",
        "learn_where",
        "learn_body",
        "learn_plan",
        "learn_handler",
        "learn_method",
        "unlearn",
        "set_weight",
        "sprout_synapse",
        "join_batch",
        "build_fragment",
        "compile_fragment",
        "boot_writer",
        "boot_linker",
        "make_cell",
        "program",
        "agent_cell",
        "none_cell",
        "str_to_double",
        "grab_of",
        "step_of",
        "values_of",
        "set_values",
        "set_var",
        "link_of",
        "link_or",
        "links_of",
        "set_link",
        "append_link",
        "mint_op",
        "op_bind_in",
        "op_bind_out",
    };
    return kVerbs.contains(name);
  }

  std::optional<std::string_view> metaVerbNameOf(const Expr &expr) const {
    if (expr.kind != ExprKind::Call || expr.children.empty())
      return std::nullopt;
    const auto &callee = *expr.children.front();
    if (callee.kind == ExprKind::Identifier) {
      if (isMetaVerb(callee.text)) return callee.text;
    } else if (callee.kind == ExprKind::Field && !callee.children.empty()) {
      // A module-qualified callee (`std:zigzag.make_cell`,
      // `std:hypertime.lca`, `std:map.get`) is a stdlib module call, not
      // a meta verb — the bare field name colliding with a meta verb
      // (`make_cell`, `program`, `head_of`, …) must not misclassify it.
      // Only an unqualified or non-module-qualified field reaches the
      // meta-verb table.
      // An `as` alias names its module too: `zz.set_link` is
      // std:zigzag's set_link, never the meta verb of that name.
      const auto &base   = *callee.children.front();
      const auto aliasOf = [&]() -> std::string_view {
        if (base.kind != ExprKind::Identifier) return {};
        const auto found = moduleAliases_.find(base.text);
        return found != moduleAliases_.end() ? std::string_view(found->second)
                                             : std::string_view{};
      };
      const auto aliased = aliasOf();
      const bool moduleQualified =
          base.kind == ExprKind::Identifier &&
          (base.text.find(':') != std::string::npos ||
           (!aliased.empty() && aliased != "std:meta"));
      if (!moduleQualified && isMetaVerb(callee.text)) return callee.text;
    }
    return std::nullopt;
  }

  bool isMetaCall(const Expr &expr) const {
    return metaVerbNameOf(expr).has_value();
  }

  // The value a std:meta verb produces, mirrored from the checker's
  // metaCallable table so a `let x := <meta-call>` can bind x at
  // lowering. nullopt for Unit returns and bare `Code` results —
  // neither can back a scalar binding, so the name stays unbound
  // exactly as before rather than gaining a misleading type.
  static std::optional<Type> metaVerbResultType(std::string_view name) {
    // A verb with no answer fails rather than producing an empty value,
    // and a verb that only acts succeeds with () or fails.
    const auto cell = [] { return Type{"Cell", {}}; };
    const auto code = [](Type t) { return Type{"Code", {std::move(t)}}; };
    const auto list = [](Type t) { return Type{"List", {std::move(t)}}; };
    const Type unit{"()", {}};
    if (name == "program" || name == "agent_cell" || name == "sprout_synapse" ||
        name == "head_of" || name == "make_cell" || name == "link_or")
      return cell();
    if (name == "next_rand" || name == "none_cell") return Type{"Int", {}};
    if (name == "str_to_double") return Type{"Float", {}};
    if (name == "registration") return Type{"Str", {}};
    if (name == "module_named" || name == "symbol_named" ||
        name == "plan_named" || name == "dim_named" || name == "var_of" ||
        name == "build_fragment" || name == "link_of" || name == "grab_of" ||
        name == "step_of" || name == "values_of" || name == "mint_op")
      return cell();
    if (name == "label_of") return Type{"Str", {}};
    if (name == "weight_of") return Type{"Float", {}};
    if (name == "value_of") return Type{"<any>", {}};
    if (name == "clauses_of" || name == "links_of") return list(cell());
    if (name == "register" || name == "test_of" || name == "body_of" ||
        name == "code_named" || name == "compile_fragment")
      return code(cell());
    if (name == "register_all") return list(code(cell()));
    if (name == "as_body") return code(unit);
    return std::nullopt;
  }

  // The host verb a statement lowers to — the statement itself, or
  // the verb hoisted out of `x := <verb>` / `let x := <verb>`. The
  // two callers (the spine gate and the emitter) must agree on this
  // or a bound verb lowers as dead scalar code.
  const Expr *hostVerbOf(const Expr &stmt) const {
    const auto isVerb = [&](const Expr &expr) {
      return isHostVerb(expr.kind) || effectOf(expr) != nullptr ||
             isMetaCall(expr);
    };
    if (isVerb(stmt)) return &stmt;
    if (stmt.kind == ExprKind::Binary && stmt.text == ":=" &&
        stmt.children.size() == 2 &&
        stmt.children[0]->kind == ExprKind::Identifier &&
        isVerb(*stmt.children[1]))
      return stmt.children[1].get();
    if (stmt.kind == ExprKind::Let && stmt.children.size() == 1 &&
        isVerb(*stmt.children.front()))
      return stmt.children.front().get();
    return nullptr;
  }

  // Any host-verb statement among the body's top level (a bare verb as
  // the whole body counts as a one-member spine).
  bool bodyHasHostVerb(const Expr &body) const {
    if (body.kind == ExprKind::Block) {
      for (const auto &child : body.children)
        if (hostVerbOf(*child)) return true;
      return false;
    }
    return hostVerbOf(body) != nullptr;
  }

  // A `+d.grab`-shaped term cell: functor name as content, args on
  // +d.step. V1 marshals ground terms only — LogicVariable patterns
  // (forget's `?x`) need unification, which is the fragment-position
  // clause-walk's job, not the host step's.
  std::expected<CellRef, Diagnostic>
  marshalTerm(const Expr &expr, const TermIdentResolver &resolveIdent = {}) {
    return marshalTermExpr(arena, core, expr, resolveIdent);
  }

  // §5.2: a bare identifier in a host-step term that names a spine-let
  // resolves to the shared cell the declaring segment wrote — factValue
  // and evalMetaArg read its runtime value like any marshaled literal.
  // Empty outside a spine body, so non-frame names keep refusing.
  TermIdentResolver spineIdentResolver() const {
    return [this](std::string_view name) -> std::optional<CellRef> {
      const auto it = spineBindings.find(name);
      // Only a real spine-let (spineLocal) marshals as its shared frame
      // cell. A `let x := <meta-call>` result rides the same map but is
      // durable agent state (stateSide, not spineLocal) — term args keep
      // the "ident" name-channel that resolves it through the vars record.
      return it == spineBindings.end() || !it->second.spineLocal
                 ? std::nullopt
                 : zigzag::present(it->second.cell);
    };
  }

  // Emit payloads carry values, not names: a field ident resolves to
  // the live cell holding its current value — a spine-let's frame slot,
  // a state-side binding's vars-record var.slot (meta-call lets,
  // member-call results), or an agent `var`'s holder. Goal args keep
  // spineIdentResolver's narrower spineLocal set because they marshal
  // the *name* for the callee's own vars-record resolution; an event
  // payload has no such reader — the receiver wants the value itself.
  TermIdentResolver emitIdentResolver() const {
    return [this](std::string_view name) -> std::optional<CellRef> {
      if (const auto it = spineBindings.find(name); it != spineBindings.end())
        return zigzag::present(it->second.cell);
      if (const auto it = bindings.find(name); it != bindings.end())
        return zigzag::present(it->second.cell);
      return std::nullopt;
    };
  }

  // marshalTerm's pattern form: LogicVariable arguments marshal as Vlog
  // variable cells — MetaRuntime::match unifies them. Used for
  // `believes`-shaped goal conditions, which the scalar emitter cannot lower
  // and emitDeclHead would otherwise stub to a vacuous success.
  std::expected<CellRef, Diagnostic>
  marshalPattern(const Expr &expr, const TermIdentResolver &resolveIdent = {}) {
    return marshalPatternExpr(arena, core, expr, resolveIdent);
  }

  // A goal-call argument: literals keep their type (marshalTerm's
  // text-cells convention would make "4" and 4 indistinguishable to a
  // bound param), a nested Call marshals functor + args like a Term —
  // the bound value is the term's ref. A bare identifier naming a
  // spine-frame local resolves to the shared value cell (§5.2) — the
  // `_emit<N>` temps the hoist mints land here. Anything else
  // (records, lists, operators) has no value the marshal can name and
  // refuses loudly; those kinds reach this only off the hoist path.
  std::expected<CellRef, Diagnostic>
  marshalArg(const Expr &expr, const TermIdentResolver &resolveIdent = {}) {
    if (expr.kind == ExprKind::Identifier && resolveIdent)
      if (const auto cell = resolveIdent(expr.text)) return *cell;
    switch (expr.kind) {
    case ExprKind::Integer:
    case ExprKind::Float:
      if (const auto number = literalNumber(expr))
        return zigzag::vortex::makeValueCell(arena, *number);
      return std::unexpected(notLiteral(expr));
    case ExprKind::String:
      return arena.makeCell(expr.text);
    case ExprKind::Term:
      return marshalTerm(expr, resolveIdent);
    case ExprKind::Call: {
      if (expr.children.empty() ||
          expr.children.front()->kind != ExprKind::Identifier)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "goal-call argument is not a named call", expr.loc});
      std::vector<CellRef> args;
      for (std::size_t i = 1; i < expr.children.size(); ++i) {
        auto arg = marshalArg(*expr.children[i], resolveIdent);
        if (!arg) return arg;
        args.push_back(*arg);
      }
      return core.vlog().makeTerm(expr.children.front()->text, args);
    }
    default:
      return std::unexpected(notLiteral(expr));
    }
  }

  // `verb G(a,…)` — the goal marshals as a term cell: functor name +
  // marshaled args on +d.step. textOf still reads the name; the args
  // ride the same cell so adopt and remote-achieve payloads carry the
  // same shape. The goal's declared signature bounds the arity here —
  // a mismatched call refuses before the runtime ever binds.
  std::expected<CellRef, Diagnostic>
  marshalGoalCall(const Expr &call,
                  const TermIdentResolver &resolveIdent = {}) {
    if (call.kind != ExprKind::Call || call.children.empty() ||
        call.children.front()->kind != ExprKind::Identifier)
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                        "goal operand is not a named call",
                                        call.loc});
    const auto &name  = call.children.front()->text;
    std::size_t arity = call.children.size() - 1;
    if (const auto it = signatures.find(std::string{name});
        it != signatures.end() && it->second.size() != arity)
      return std::unexpected(Diagnostic{
          DiagnosticCode::InvalidDeclaration,
          std::format("goal '{}' takes {} argument(s), call carries {}", name,
                      it->second.size(), arity),
          call.loc});
    std::vector<CellRef> args;
    for (std::size_t i = 1; i < call.children.size(); ++i) {
      auto arg = marshalArg(*call.children[i], resolveIdent);
      if (!arg) return std::unexpected(arg.error());
      args.push_back(*arg);
    }
    return core.vlog().makeTerm(name, args);
  }

  // The host-step cell: +d.verb names the MetaRuntime entry point, the
  // +d.vars record marshals the call's arguments under their parameter
  // names — for the belief verbs that is exactly `term`. Peer and
  // assertion turn are implicit, supplied by the executor at run time.
  // A suspension verb's `else` arm lowers to an ordinary head whose
  // extra param `cause` carries the expiry reason — the checker types
  // the recovery against the awaited value and names `cause: Str`
  // itself. The head is stored as a scalar ref: it is shared
  // program-image state a second run of the spine must not evict.
  std::expected<CellRef, Diagnostic>
  marshalElse(const Decl &decl, const std::vector<Parameter> &params,
              const Expr &recovery, std::string_view clauseName) {
    auto ps = params;
    ps.push_back(
        Parameter{.name = "cause", .type = Type{"Str"}, .loc = recovery.loc});
    return emitHead(decl, recovery, ps,
                    std::format("{}:else", label(clauseName)), Type{"<any>"});
  }

  // A named call `F(a1, a2)` → a term cell named F whose Vlog
  // arguments are the marshaled args — the payload shape the
  // install/mount verbs and creation members all marshal to.
  std::expected<CellRef, Diagnostic>
  marshalCallPayload(const Expr &call,
                     const TermIdentResolver &resolveIdent = {}) {
    if (call.children.empty() ||
        call.children.front()->kind != ExprKind::Identifier)
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                        "operand is not a named call",
                                        call.loc});
    std::vector<CellRef> args;
    for (std::size_t i = 1; i < call.children.size(); ++i) {
      auto arg = marshalArg(*call.children[i], resolveIdent);
      if (!arg) return std::unexpected(arg.error());
      args.push_back(*arg);
    }
    return core.vlog().makeTerm(call.children.front()->text, args);
  }

  std::expected<CellRef, Diagnostic>
  mintHostStep(const Expr &expr, const Decl &decl,
               const std::vector<Parameter> &params,
               std::string_view clauseName) {
    if (const auto metaVerb = metaVerbNameOf(expr)) {
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, HostVerb::Meta);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      field("verb", arena.makeCell(*metaVerb));
      // Behavior-member steps bind results on the descriptor's vars
      // record — memberAgent() is empty at lowering, so stateOwner()
      // minted the holder there. The descriptor rides a dedicated edge:
      // a vars record would sit among the step's positional arg records.
      if (behaviorDesc_)
        zigzag::expectWritten(
            arena.link(step, core.findOrMintDimension("d.stateagent"),
                       DimVector::POS, *behaviorDesc_));

      const auto payload = arena.makeCell(*metaVerb);
      // Payload args ride fresh "cellref" wrappers, never the arg cells
      // themselves: +d.step POS is functional, so chaining a *shared*
      // arg cell — a spine-let's holder, reused by every later verb
      // call — merges this payload's rank into the holder's, and the
      // next call's rankTail then rewrites an earlier payload's arg
      // edge. The wrapper keeps each payload's chain private, and the
      // arg rides its reference content rather than a +d.values edge:
      // +d.values is functional on *both* ends, so a second wrapper
      // naming the same shared arg would displace the first wrapper's
      // negward slot and clear its posward edge. evalMetaArg
      // dereferences kind=="cellref" through the wrapper's reference.
      const auto linkArg = [&](CellRef argCell) {
        if (!zigzag::present(argCell)) return;
        // The wrapper is a reference to the arg, so promotion carries it to
        // the arg's persistent twin as it does any other reference.
        const auto wrap = zigzag::vortex::makeReferenceCell(
            arena, zigzag::vortex::CellReference{argCell});
        if (const auto rec = varsRecord(arena, core, wrap, "kind", true))
          zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                           arena.makeCell("cellref")));
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, payload, dims().step),
                       dims().step, DimVector::POS, wrap));
      };
      for (std::size_t i = 1; i < expr.children.size(); ++i) {
        const auto &child = *expr.children[i];
        if (child.kind == ExprKind::Identifier) {
          // §5.2: a spine-let names a shared value cell, not a var record
          // — the "ident" name-channel would miss it and hand the verb
          // the bare name string. Marshal the cell itself so evalMetaArg's
          // plain path reads the runtime value, the same resolution
          // marshalTermExpr's spineIdentResolver gives term arguments.
          const auto spineLet = spineBindings.find(child.text);
          if (spineLet != spineBindings.end() && spineLet->second.spineLocal) {
            linkArg(spineLet->second.cell);
            continue;
          }
          const auto identCell = arena.makeCell(child.text);
          if (const auto rec = varsRecord(arena, core, identCell, "kind", true))
            zigzag::expectWritten(arena.link(
                *rec, dims().values, DimVector::POS, arena.makeCell("ident")));
          linkArg(identCell);
        } else if (child.kind == ExprKind::Code) {
          auto obj = compileFragment(child, context, compiler);
          if (!obj) return std::unexpected(obj.error());
          image.heads.push_back(obj->head);
          // A Code value is a reference to its head, the way the compiler's
          // own code literal is: a meta verb takes a cell, never a number.
          linkArg(zigzag::vortex::makeReferenceCell(
              arena, zigzag::vortex::CellReference{obj->head}));
        } else if (child.kind == ExprKind::List) {
          const auto listCell = arena.makeCell("List");
          if (const auto rec = varsRecord(arena, core, listCell, "kind", true))
            zigzag::expectWritten(arena.link(
                *rec, dims().values, DimVector::POS, arena.makeCell("list")));
          for (const auto &elem : child.children) {
            if (!elem) continue;
            if (elem->kind == ExprKind::Identifier) {
              // Same spine-let resolution as the positional args above:
              // the shared value cell, not the "ident" name-channel.
              const auto spineLet = spineBindings.find(elem->text);
              if (spineLet != spineBindings.end() &&
                  spineLet->second.spineLocal) {
                zigzag::expectWritten(arena.link(
                    zigzag::rankTail(arena, listCell, dims().step), dims().step,
                    DimVector::POS, spineLet->second.cell));
                continue;
              }
              const auto identCell = arena.makeCell(elem->text);
              if (const auto r =
                      varsRecord(arena, core, identCell, "kind", true))
                zigzag::expectWritten(arena.link(*r, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell("ident")));
              zigzag::expectWritten(
                  arena.link(zigzag::rankTail(arena, listCell, dims().step),
                             dims().step, DimVector::POS, identCell));
            } else {
              auto m = marshalArg(*elem);
              if (!m) return std::unexpected(m.error());
              zigzag::expectWritten(
                  arena.link(zigzag::rankTail(arena, listCell, dims().step),
                             dims().step, DimVector::POS, *m));
            }
          }
          linkArg(listCell);
        } else if (child.kind == ExprKind::String ||
                   child.kind == ExprKind::Integer ||
                   child.kind == ExprKind::Float) {
          auto marshaled = marshalArg(child);
          if (marshaled) {
            linkArg(*marshaled);
          } else {
            return std::unexpected(marshaled.error());
          }
        } else {
          // The arg subfragment reads the spine frame like a segment
          // head does — without it a compound arg over a spine-let or
          // state-side name (`t ++ "-done"`) compiles "unbound", the
          // step stubs, and the bound var silently stays empty.
          const auto *prevFrame = context.spineFrame;
          SpineFrame frame{.bindings = &spineBindings, .exportLets = false};
          context.spineFrame = &frame;
          auto head          = emitHead(decl, child, params,
                                        std::format("{}:meta_arg:{}:{}",
                                                    label(clauseName), metaArgSeq_++, i),
                                        Type{"<any>"});
          context.spineFrame = prevFrame;
          if (head) {
            const auto headCell = refCell(arena, core, *head);
            if (const auto rec =
                    varsRecord(arena, core, headCell, "kind", true))
              zigzag::expectWritten(arena.link(*rec, dims().values,
                                               DimVector::POS,
                                               arena.makeCell("subfrag")));
            linkArg(headCell);
          } else {
            auto marshaled = marshalArg(child);
            if (marshaled) {
              linkArg(*marshaled);
            } else {
              return std::unexpected(head.error());
            }
          }
        }
      }
      field("payload", payload);
      return step;
    }
    // An effect's call lowers before the verb switch — Call is not a
    // host-verb kind, the callee is what gave it away.
    if (const auto *effect = effectOf(expr)) {
      const auto &callee = *expr.children.front();
      const auto &sig    = effectSigs_.at(effect->effectOf + "." + callee.text);
      const auto step    = arena.makeCell();
      marks().markVerb(arena, step, HostVerb::EffectCall);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      field("capacity", arena.makeCell(effect->effectOf));
      field("method", arena.makeCell(callee.text));
      // Args marshal on a term cell named by the method — the
      // executor's argValuesOf reads its +d.step children like every
      // other staged payload.
      std::vector<CellRef> payloadArgs;
      for (std::size_t i = 1; i < expr.children.size(); ++i) {
        auto arg = marshalArg(*expr.children[i]);
        if (!arg) return std::unexpected(arg.error());
        payloadArgs.push_back(*arg);
      }
      field("payload", core.vlog().makeTerm(callee.text, payloadArgs));
      // V6: the signature's `within` is the park's deadline — the
      // binding's turn-clock is turns, like every other wait. `else`
      // lowers the same recovery head ask parks for its own ladder.
      field("deadline", arena.makeScalarCell(sig.turns));
      if (sig.preempts)
        field("preempts", arena.makeScalarCell(std::int64_t{1}));
      if (expr.recovery) {
        auto head = marshalElse(decl, params, *expr.recovery, clauseName);
        if (!head) return std::unexpected(head.error());
        field("else", refCell(arena, core, *head));
      }
      return step;
    }
    HostVerb verb{};
    switch (expr.kind) {
    case ExprKind::Believe:
      verb = HostVerb::Believe;
      break;
    case ExprKind::Forget:
      verb = HostVerb::Forget;
      break;
    case ExprKind::Revise:
      verb = HostVerb::Revise;
      break;
    case ExprKind::Adopt:
      verb = HostVerb::Adopt;
      break;
    case ExprKind::Install:
      verb = HostVerb::Install;
      break;
    case ExprKind::Uninstall:
      verb = HostVerb::Uninstall;
      break;
    case ExprKind::Mount:
      verb = HostVerb::Mount;
      break;
    case ExprKind::Unmount:
      verb = HostVerb::Unmount;
      break;
    case ExprKind::Emit:
      verb = HostVerb::Emit;
      break;
    case ExprKind::AwaitEvent:
    case ExprKind::AwaitTerm:
      verb = HostVerb::Await;
      break;
    case ExprKind::Achieve:
      verb = HostVerb::Achieve;
      break;
    case ExprKind::Tell:
      verb = HostVerb::Tell;
      break;
    case ExprKind::Untell:
      verb = HostVerb::Untell;
      break;
    case ExprKind::Stop:
      verb = HostVerb::Stop;
      break;
    case ExprKind::Ask:
      verb = HostVerb::Ask;
      break;
    case ExprKind::Drop:
      verb = HostVerb::Drop;
      break;
    case ExprKind::Spawn:
      verb = HostVerb::Spawn;
      break;
    case ExprKind::Consume:
      verb = HostVerb::Consume;
      break;
    default:
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                        "statement is not a host verb",
                                        expr.loc});
    }
    // consume carries no operands — the bare verb cell is the whole
    // signal; dispatch reads it as "stop iterating this event's
    // clause rank" once the handler that ran it completes.
    if (expr.kind == ExprKind::Consume) {
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      return step;
    }
    // tell/untell stage cross-agent assertions through the outbox:
    // peer by name, fact as a marshaled term. The receiver-side
    // assert is the adapter's delivery work — the turn just stages
    // the record like emit does. stop's operand is the same kind of
    // Agent-typed bare name (self/parent or a bound agent var).
    if (expr.kind == ExprKind::Tell || expr.kind == ExprKind::Untell ||
        expr.kind == ExprKind::Stop) {
      const bool stops = expr.kind == ExprKind::Stop;
      if (expr.children.size() < (stops ? 1 : 2) ||
          expr.children[0]->kind != ExprKind::Identifier)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "peer operand is not a name",
                                          expr.loc});
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      field("peer", peerCell(expr.children[0]->text));
      if (!stops) {
        // tell's payload resolves spine-frame idents (incl. `_emit<N>`
        // temps); untell's args are retraction patterns — names, not
        // value lookups — so it keeps the literal-term resolver.
        const auto resolve = expr.kind == ExprKind::Tell ? spineIdentResolver()
                                                         : TermIdentResolver{};
        auto term          = marshalTerm(*expr.children[1], resolve);
        if (!term) return std::unexpected(term.error());
        field("payload", *term);
      }
      return step;
    }

    // ask peer.q(args) within <dur> — suspension staged like the
    // other cross-agent verbs: the question rides the payload as a
    // marshaled term (functor + arg children), the peer by name, the
    // within bound as the turn-clock scalar. The `else` recovery
    // lowers to a `{cause: Str}`-param'd head the executor evaluates
    // on expiry — the fallback is an evaluated expression.
    if (expr.kind == ExprKind::Ask) {
      std::optional<CellRef> elseHead;
      if (expr.recovery) {
        auto head = marshalElse(decl, params, *expr.recovery, clauseName);
        if (!head) return std::unexpected(head.error());
        elseHead = *head;
      }
      if (!expr.deadline || expr.deadline->kind != ExprKind::Duration)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "ask's within deadline must be a duration", expr.loc});
      const auto &call   = *expr.children.front();
      const auto &callee = *call.children.front();
      if (callee.children.empty() ||
          callee.children.front()->kind != ExprKind::Identifier)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "ask's peer is not a name",
                                          expr.loc});
      std::vector<CellRef> payloadArgs;
      for (std::size_t i = 1; i < call.children.size(); ++i) {
        // Question args are ground values — spine-frame idents (incl.
        // `_emit<N>` temps the hoist minted) resolve to their cells.
        auto arg = marshalTerm(*call.children[i], spineIdentResolver());
        if (!arg) return std::unexpected(arg.error());
        payloadArgs.push_back(*arg);
      }
      const auto payload = core.vlog().makeTerm(callee.text, payloadArgs);
      const auto step    = arena.makeCell();
      marks().markVerb(arena, step, verb);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      field("peer", peerCell(callee.children.front()->text));
      field("payload", payload);
      field("deadline", arena.makeScalarCell(static_cast<std::int64_t>(
                            std::stoll(expr.deadline->text))));
      if (elseHead) field("else", refCell(arena, core, *elseHead));
      return step;
    }

    // drop's operand is the Intention handle a bound adopt wrote —
    // the vars record's name marshals; the runtime resolves it back
    // to the record's cell. Expressions refusing to be plain names
    // (drop <call>) don't lower.
    if (expr.kind == ExprKind::Drop) {
      if (expr.children.empty() ||
          expr.children.front()->kind != ExprKind::Identifier)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "drop's operand is not a handle name",
                                          expr.loc});
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      if (const auto rec = varsRecord(arena, core, step, "handle", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS,
                       arena.makeCell(expr.children.front()->text)));
      return step;
    }

    // spawn Name() [in <space>] — the child's declared name and the
    // scope name marshal; the result binding rides the hoist's
    // `result` field.
    if (expr.kind == ExprKind::Spawn) {
      const auto &call = *expr.children.front();
      if (call.children.empty() ||
          call.children.front()->kind != ExprKind::Identifier)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "spawn's operand is not an agent name", expr.loc});
      if (expr.scope && expr.scope->kind != ExprKind::Identifier)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "spawn's in-scope is not a name",
                                          expr.loc});
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      field("name", arena.makeCell(call.children.front()->text));
      if (expr.scope) field("scope", arena.makeCell(expr.scope->text));
      return step;
    }

    // install S(args) / mount B(args) — the call marshals as a
    // payload term exactly like achieve's: functor is the skill or
    // behavior name, +d.step children carry the arguments the runtime
    // binds to the declared parameters when it seeds the frame or
    // instance.
    if (expr.kind == ExprKind::Install || expr.kind == ExprKind::Mount) {
      // Statement-position install/mount run inside a spine body, so
      // payload args resolve spine-frame idents (incl. `_emit<N>`
      // temps) the same way goal calls do. The member-decl form lowers
      // outside emitSpine where spineBindings may be stale — it keeps
      // the empty resolver.
      const auto payload =
          marshalCallPayload(*expr.children.front(), spineIdentResolver());
      if (!payload) return std::unexpected(payload.error());
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      if (const auto rec = varsRecord(arena, core, step, "payload", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, *payload));
      return step;
    }

    // uninstall S / unmount B — the bare name is the whole operand;
    // the runtime finds the frame or instance by it.
    if (expr.kind == ExprKind::Uninstall || expr.kind == ExprKind::Unmount) {
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      if (const auto rec = varsRecord(arena, core, step, "name", true))
        zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                         arena.makeCell(expr.text)));
      return step;
    }

    // achieve shares adopt's goal-name marshal — the delegation the
    // runtime resolves on the parent intention. The grammar's only
    // deadline form is the remote one — `by <agent> within <dur>` —
    // which stages an outbox record and parks the parent on the
    // bound; `else` rides the same expiry-evaluation path as ask's.
    if (expr.kind == ExprKind::Achieve) {
      std::optional<CellRef> elseHead;
      if (expr.recovery) {
        auto head = marshalElse(decl, params, *expr.recovery, clauseName);
        if (!head) return std::unexpected(head.error());
        elseHead = *head;
      }
      if (expr.recipients && expr.recipients->kind != ExprKind::Identifier)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "achieve's by-target is not a name",
                                          expr.loc});
      if (expr.deadline && expr.deadline->kind != ExprKind::Duration)
        return std::unexpected(Diagnostic{
            DiagnosticCode::InvalidPosition,
            "achieve's within deadline must be a duration", expr.loc});
      if (expr.children.empty() || expr.children.front()->children.empty() ||
          expr.children.front()->children.front()->kind != ExprKind::Identifier)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "achieve's operand is not a goal name", expr.loc});
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      const auto goalTerm =
          marshalGoalCall(*expr.children.front(), spineIdentResolver());
      if (!goalTerm) return std::unexpected(goalTerm.error());
      field("goal", *goalTerm);
      if (expr.recipients) field("peer", peerCell(expr.recipients->text));
      if (expr.deadline)
        field("deadline", arena.makeScalarCell(static_cast<std::int64_t>(
                              std::stoll(expr.deadline->text))));
      if (elseHead) field("else", refCell(arena, core, *elseHead));
      return step;
    }

    // await marshals its own fields before the generic term path —
    // AwaitEvent carries no children at all (name in `text`, binding
    // in `binding`), and `within`'s deadline must be a literal so the
    // runtime can hold blocked_until as a plain scalar.
    if (expr.kind == ExprKind::AwaitEvent || expr.kind == ExprKind::AwaitTerm) {
      // The `[guard]` is a wake filter: it mints a test head whose
      // params are the clause's plus the `as` binding (a Cell ref-box
      // the runtime fills with the delivered payload term — `r.job`
      // reaches it through #FIND like an `on` alias). A guard-false
      // percept leaves the intention parked for the next match.
      std::optional<CellRef> guardHead;
      if (expr.guard) {
        auto ps = params;
        if (expr.binding)
          ps.push_back(Parameter{
              .name = *expr.binding, .type = Type{"Cell"}, .loc = expr.loc});
        if (reads(*expr.guard, kEventDetails))
          ps.push_back(Parameter{.name = std::string{kEventDetails},
                                 .type = Type{"Cell"},
                                 .loc  = expr.loc});
        auto head = emitHead(decl, *expr.guard, ps,
                             std::format("{}:await:guard", label(clauseName)),
                             Type{"()"}, true);
        if (!head) return std::unexpected(head.error());
        guardHead = *head;
      }
      std::optional<CellRef> elseHead;
      if (expr.recovery) {
        auto head = marshalElse(decl, params, *expr.recovery, clauseName);
        if (!head) return std::unexpected(head.error());
        elseHead = *head;
      }
      // The turn protocol's only clock is turn-indexed — `within`'s
      // Duration marshals as its magnitude and expires in *turns*.
      // Wall-clock deadlines are the adapter's Timer capacity
      // ({Duration, Event} → Timer), not a field the intention record
      // can compare; the approximation is honest because it is the
      // only clock this layer owns.
      if (!expr.deadline || expr.deadline->kind != ExprKind::Duration)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "await's within deadline must be a duration", expr.loc});
      const auto step = arena.makeCell();
      marks().markVerb(arena, step, verb);
      const auto field = [&](std::string_view name, CellRef value) {
        if (const auto rec = varsRecord(arena, core, step, name, true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, value));
      };
      if (expr.kind == ExprKind::AwaitEvent) {
        field("event", arena.makeCell(expr.text));
        if (expr.binding) field("binding", arena.makeCell(*expr.binding));
      } else {
        // A pattern, so a record inside the await term is open: it names the
        // fields it waits on, and the fact or percept may carry more. The
        // spine-frame idents (incl. the `_emit<N>` temps the hoist minted)
        // resolve to their cells.
        auto term =
            marshalPattern(*expr.children.front(), spineIdentResolver());
        if (!term) return std::unexpected(term.error());
        field("event", *term);
      }
      field("deadline", arena.makeScalarCell(static_cast<std::int64_t>(
                            std::stoll(expr.deadline->text))));
      if (guardHead) field("guard", refCell(arena, core, *guardHead));
      if (elseHead) field("else", refCell(arena, core, *elseHead));
      return step;
    }

    if (expr.children.empty())
      return std::unexpected(Diagnostic{
          DiagnosticCode::InvalidPosition,
          std::format("{} carries no term", hostVerbName(verb)), expr.loc});

    const auto step = arena.makeCell();
    marks().markVerb(arena, step, verb);

    if (expr.kind == ExprKind::Adopt) {
      // adopt's operand is a Call — the goal marshals as a term cell:
      // textOf reads the name, +d.step children carry the bound args
      // for the runtime's positional binding.
      const auto goalTerm =
          marshalGoalCall(*expr.children.front(), spineIdentResolver());
      if (!goalTerm) return std::unexpected(goalTerm.error());
      if (const auto rec = varsRecord(arena, core, step, "goal", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, *goalTerm));
      return step;
    }

    if (expr.kind == ExprKind::Emit) {
      // emit's operand is an event value — Identifier or Call naming a
      // declared event; the name marshals as payload and the §3.7
      // record's kind/target/id fill at run time. `in` names the
      // delivery scope and `for` the recipients — separate fields, so
      // `emit E{} in s for t` carries both; compound/computed target
      // expressions still refuse.
      const auto nameOf = [](const Expr &e) -> const std::string * {
        return e.kind == ExprKind::Identifier ? &e.text : nullptr;
      };
      const std::string *scope  = nullptr;
      const std::string *target = nullptr;
      if (expr.scope && !(scope = nameOf(*expr.scope)))
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "emit's in-scope is not a name",
                                          expr.loc});
      if (expr.recipients && !(target = nameOf(*expr.recipients)))
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "emit's for-target is not a name",
                                          expr.loc});
      const auto &operand          = *expr.children.front();
      const std::string *eventName = nullptr;
      const Expr *record           = nullptr;
      std::optional<CellRef> held;
      if (operand.kind == ExprKind::Identifier &&
          std::ranges::contains(params, operand.text, &Parameter::name)) {
        // The event a handler heard, sent on as it is.
        auto head =
            emitHead(decl, operand, params,
                     std::format("{}:emit", label(clauseName)), Type{"Cell"});
        if (!head) return std::unexpected(head.error());
        held = *head;
      } else if (operand.kind == ExprKind::Identifier) {
        if (!isEvent(operand.text))
          return std::unexpected(Diagnostic{
              DiagnosticCode::InvalidPosition,
              std::format("emit sends an event written out, or the one a "
                          "handler heard, and '{}' is neither",
                          operand.text),
              expr.loc});
        eventName = &operand.text;
      } else if (operand.kind == ExprKind::Record) {
        eventName = &operand.text;
        if (!operand.children.empty()) record = &operand;
      } else if (operand.kind == ExprKind::Call && !operand.children.empty() &&
                 operand.children.front()->kind == ExprKind::Identifier &&
                 operand.children.size() == 1)
        eventName = &operand.children.front()->text;
      if (!eventName && !held)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "emit's operand is not an event "
                                          "value",
                                          expr.loc});
      // Field-carrying payload: values marshal as Vlog arguments
      // (the term-cell convention), each labeled +d.name with its
      // record field name — textOf(payload) still reads the event
      // name for drain and await matching.
      CellRef payload{};
      if (record) {
        auto marshaled = marshalTerm(*record, emitIdentResolver());
        if (!marshaled) return std::unexpected(marshaled.error());
        payload = *marshaled;
      } else if (eventName) {
        payload = arena.makeCell(*eventName);
      }
      if (const auto rec =
              varsRecord(arena, core, step, held ? "value" : "payload", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS,
                       held ? refCell(arena, core, *held) : payload));
      if (scope)
        if (const auto rec = varsRecord(arena, core, step, "scope", true))
          zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                           arena.makeCell(*scope)));
      if (target)
        if (const auto rec = varsRecord(arena, core, step, "target", true))
          zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                           peerCell(*target)));
      return step;
    }

    // believe/revise ground terms resolve spine-frame idents (incl.
    // `_emit<N>` temps the hoist minted); the pattern-carrying verbs
    // sharing this tail — forget's `?x`, adopt's goal name — keep
    // literal names.
    const auto resolve =
        expr.kind == ExprKind::Believe || expr.kind == ExprKind::Revise
            ? spineIdentResolver()
            : TermIdentResolver{};
    auto term = marshalTerm(*expr.children.front(), resolve);
    if (!term) return term;
    if (const auto rec = varsRecord(arena, core, step, "term", true))
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS, *term));
    return step;
  }

  /// Whether @p name is that of an event: they are the names in capitals that
  /// a value can have (§6.1).
  static bool isEvent(const std::string_view name) {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
  }

  // The peer operand as the source spelled it, plus a d.parent-peer mark
  // when it is the reserved word `parent`. The keyword is read here, off the
  // AST, once; the executor then asks the mark and never compares the name.
  CellRef peerCell(std::string_view spelled) {
    const auto cell = arena.makeCell(std::string{spelled});
    if (spelled == "parent") marks().markParentPeer(arena, cell);
    return cell;
  }
  std::size_t metaArgSeq_{0};

  const StepMarks &marks() {
    if (!marks_) marks_ = StepMarks::resolve(core);
    return *marks_;
  }
  std::optional<StepMarks> marks_;

  // The owner prefix method/answer members qualify under — "S" while
  // a `skill S` or `behavior B` lowers its members, empty elsewhere.
  // behaviorDesc_ is the descriptor record member clauses and `uses`
  // file against while a behavior lowers; creationSteps_ collects the
  // install/mount host steps an agent's creation members marshal to,
  // in declaration order.
  std::string memberPrefix_;
  std::optional<CellRef> behaviorDesc_;
  std::optional<CellRef> usesTarget_;
  std::vector<CellRef> creationSteps_;
  // Whether a def of the agent reads a field with a computed starting value.
  bool defsStartFields_{false};
  // The agent whose member walk is active — set per `agent` decl so a
  // multi-agent program files each member's vars/clauses/holders under
  // its own cell rather than the shared primary `image.agentCell`.
  // Empty outside an agent walk; equals image.agentCell for the first
  // (primary) agent, so single-agent lowering is unchanged.
  std::optional<CellRef> currentAgent_;
  // The declaring owner's field set while a skill/behavior lowers its
  // members — emitHead stamps it onto each member head's info so the
  // emitter resolves the names on the runtime owner. Empty everywhere
  // else.
  OwnerFields memberFields_;
  // Collect the member walk's field set before the first member head
  // emits — init heads take it too (`var b := a + 1` reads a).
  OwnerFields memberFieldsOf(const Decl &owner) {
    OwnerFields fields;
    for (const auto &member : owner.members)
      if (member.kind == DeclKind::Field && member.result)
        fields.emplace(member.name, *placeType(member));
    return fields;
  }
  // V6's effect surface: a capacity's `effect` methods keyed
  // "Cap.method" — the signature's `within` is the call's deadline
  // (the checker refuses an effect without one) and `preempts` rides
  // the staged entry so the binding's scheduling rule is durable.
  struct EffectSig {
    bool preempts{false};
    std::int64_t turns{0};
  };
  std::map<std::string, EffectSig, std::less<>> effectSigs_;
  DimRef capacityDim() {
    if (!capacityDim_) capacityDim_ = core.findOrMintDimension("d.capacity");
    return *capacityDim_;
  }
  std::optional<DimRef> capacityDim_;
  DimRef usesDim() {
    if (!usesDim_) usesDim_ = core.findOrMintDimension("d.uses");
    return *usesDim_;
  }
  std::optional<DimRef> usesDim_;

  // §5.2 slice 1: a bare statement-position `Call` to a spine-bodied
  // member def — `helper(args)` discarding its result — lowers as a
  // `member:call` host step the executor runSpine's. Value-position
  // `x := helper()` is handled separately by valueSpineCallOf; other
  // hoisted forms stay scalar and keep the loud no-`+d.entry` refusal.
  const Expr *spineCallOf(const Expr &stmt) const {
    if (stmt.kind != ExprKind::Call || stmt.children.empty() ||
        stmt.children.front()->kind != ExprKind::Identifier)
      return nullptr;
    if (context.methods == nullptr) return nullptr;
    const auto it = context.methods->find(stmt.children.front()->text);
    if (it == context.methods->end() || !it->second.spine) return nullptr;
    return &stmt;
  }

  // Value-position spine call: `x := helper(args)` where `helper` is
  // spine-bodied and `x` names one of this agent's Field members — the
  // only `:=` target `member:call`'s result/out channel can reach,
  // since a host step binds agent vars, never a clause-local cell.
  // Agent context only (`memberPrefix_` empty): a skill/behavior
  // member's fields live on its own frame record, a binding member:call
  // doesn't carry yet. The field guard keeps a clause-local `let x`
  // from being silently rebound onto agent state the local shadows —
  // without it the call would compile but the write would be dead.
  const Expr *valueSpineCallOf(const Expr &stmt) const {
    if (!memberPrefix_.empty() || stmt.kind != ExprKind::Binary ||
        stmt.text != ":=" || stmt.children.size() != 2 ||
        stmt.children.front()->kind != ExprKind::Identifier ||
        !fields.contains(stmt.children.front()->text))
      return nullptr;
    return spineCallOf(*stmt.children[1]);
  }

  // §5.2 conditional steps, slice 2 — the spine-lowerable `match`
  // subset. Each arm's members carry guard heads exactly like an
  // `if` branch's: the arm's positive `subject == literal` test plus
  // the negation of every earlier literal test, so first-match-wins
  // holds even for duplicate literals and a trailing `_` fires only
  // when nothing earlier did. Two restrictions keep that sound:
  //
  // - The subject must evaluate to one value across every arm's guard
  //   eval — arm bodies run between one arm's guard and the next's, so
  //   the subject has to be pure and built only from names bound once:
  //   a *parameter*, or a spine `let` the frame resolves that no arm
  //   body assigns. `stableSubjectExpr` whitelists literals and
  //   arithmetic/comparison/logic over those names; calls, field/index
  //   reads, assignments and every other kind stay scalar.
  // - Every arm pattern must be a ground literal (Integer/Float/
  //   String/Boolean/None/MicroVersionLiteral) or a `_` wildcard in
  //   last position only. Variable and composite patterns need
  //   bindings the frame can't carry yet. A `where` guard is fine —
  //   literal/wildcard patterns bind nothing, so the guard sees only
  //   params and fields and lowers as one more Bool head ANDed in.
  //   Anything else stays scalar, where emitPatternTest lowers it.
  // `pendingRun`/`pendingExports` describe the scalar statements still
  // buffered ahead of this match: a `let name` among them exports to the
  // spine frame on the match's own flushRun, but only when the run is
  // unguarded — inside a branch its lets stay segment-private.

  // A spine `let` the match's guard heads can resolve — exported to
  // spineBindings already, or sitting in an unguarded pending run that
  // the match's own flushRun will export — and that no arm body assigns.
  // `let` is writable, so an arm's `name := …` would let a later arm's
  // guard re-read a new value and double-fire; params skip this check
  // because they are bound once and immutable.
  bool stableFrameLet(std::string_view name,
                      const std::vector<const Expr *> &pendingRun,
                      bool pendingExports, const Expr &match) const {
    const bool inFrame = spineBindings.find(name) != spineBindings.end();
    bool pendingLet    = false;
    if (pendingExports)
      for (const Expr *s : pendingRun)
        if (s->kind == ExprKind::Let && s->text == name) {
          pendingLet = true;
          break;
        }
    if (!(inFrame || pendingLet)) return false;
    for (std::size_t i = 1; i < match.children.size(); ++i)
      if (assignsName(*match.children[i], name)) return false;
    return true;
  }

  // A match subject is sound only if every arm guard re-evaluates it to
  // the same value — arm bodies run between one arm's guard eval and the
  // next's. That holds for a pure expression (literals, params, stable
  // spine lets, and arithmetic/comparison/logic over them) and nothing
  // else: calls, field/index reads and assignments can observe or cause
  // state an arm body rewrites. The op whitelist is deliberately narrow
  // — an unrecognized operator declines to scalar rather than risk an
  // impure read.
  bool stableSubjectExpr(const Expr &e, const std::vector<Parameter> &params,
                         const std::vector<const Expr *> &pendingRun,
                         bool pendingExports, const Expr &match) const {
    switch (e.kind) {
    case ExprKind::Identifier: {
      for (const auto &p : params)
        if (p.name == e.text) return true;
      return stableFrameLet(e.text, pendingRun, pendingExports, match);
    }
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::String:
    case ExprKind::None:
    case ExprKind::Unit:
    case ExprKind::MicroVersionLiteral:
      return true;
    case ExprKind::Unary:
      return e.children.size() == 1 &&
             stableSubjectExpr(*e.children[0], params, pendingRun,
                               pendingExports, match);
    case ExprKind::Binary: {
      static const std::unordered_set<std::string_view> kPure{
          "+", "-", "*", "/", "%", "==", "!=", "<", ">", "<=", ">=", "&"};
      if (!kPure.contains(e.text)) return false;
      for (const auto &c : e.children)
        if (!c ||
            !stableSubjectExpr(*c, params, pendingRun, pendingExports, match))
          return false;
      return true;
    }
    default:
      return false;
    }
  }

  bool literalMatchArms(const Expr &match, const std::vector<Parameter> &params,
                        const std::vector<const Expr *> &pendingRun,
                        bool pendingExports) const {
    if (match.children.size() < 2) return false;
    if (!stableSubjectExpr(*match.children.front(), params, pendingRun,
                           pendingExports, match))
      return false;
    return literalPatternsValid(match);
  }

  // The arm-pattern half of literalMatchArms, split out so the
  // scrutinee-temporary path can admit a match whose *subject* is
  // unstable (a field read, a scalar call) while its patterns are still
  // ground literals — the temp freezes the subject, so stability is no
  // longer the subject's burden.
  bool literalPatternsValid(const Expr &match) const {
    for (std::size_t i = 1; i < match.children.size(); ++i) {
      const auto &arm = *match.children[i];
      if (arm.kind != ExprKind::MatchArm || arm.children.size() < 2)
        return false;
      const auto &pattern = *arm.children.front();
      if (pattern.kind == ExprKind::WildcardPattern) {
        // A wildcard matches everything, so it can only be the last
        // arm — anything after it is unreachable and its guards
        // would wrongly omit the wildcard's match.
        if (i + 1 != match.children.size()) return false;
        continue;
      }
      switch (pattern.kind) {
      case ExprKind::Integer:
      case ExprKind::Float:
      case ExprKind::String:
      case ExprKind::None:
      case ExprKind::MicroVersionLiteral:
        break;
      default:
        return false;
      }
    }
    return true;
  }

  // Every name a spine segment resolves without a `let` of its own:
  // parameters, agent fields, and lets already exported to the spine
  // frame — plus call callees, which name defs resolved through the
  // method/stdlib tables rather than the let frame. A branch-nested
  // scrutinee emits its temp as a dedicated segment *after* the pending
  // run and any enclosing branch lets have been sealed into guarded,
  // non-exporting segments, so a subject naming one of those private
  // bindings would not resolve there and must stay scalar instead.
  bool spineFrameResolvable(const Expr &e,
                            const std::vector<Parameter> &params) const {
    const auto nameOk = [&](std::string_view n) {
      for (const auto &p : params)
        if (p.name == n) return true;
      return fields.contains(n) || spineBindings.contains(n);
    };
    const auto childrenOk = [&](std::size_t first) {
      for (std::size_t i = first; i < e.children.size(); ++i)
        if (e.children[i] && !spineFrameResolvable(*e.children[i], params))
          return false;
      return true;
    };
    switch (e.kind) {
    case ExprKind::Identifier:
      return nameOk(e.text);
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::String:
    case ExprKind::None:
    case ExprKind::Unit:
    case ExprKind::MicroVersionLiteral:
      return true;
    case ExprKind::Unary:
      return e.children.size() == 1 &&
             spineFrameResolvable(*e.children[0], params);
    case ExprKind::Binary:
      return childrenOk(0);
    case ExprKind::Index:
      return childrenOk(0);
    case ExprKind::Call:
      // children[0] is the callee: a bare Identifier names a def and is
      // resolved by the call tables, not the let frame; a computed
      // callee is itself a value expression. Arguments are values.
      if (e.children.empty()) return false;
      if (e.children.front()->kind != ExprKind::Identifier &&
          !spineFrameResolvable(*e.children.front(), params))
        return false;
      return childrenOk(1);
    default:
      return false;
    }
  }

  // Recursive spine-content scan: a compound's statement branches may
  // hold calls or verbs the flat top-level scan misses, so `if`/`while`/
  // `for` bodies count. Condition slots (child 0) are scalar expressions
  // and are skipped — they lower through emitHead, never the spine.
  bool stmtHasSpineContent(const Expr &e) const {
    if (spineCallOf(e) || valueSpineCallOf(e) || hostVerbOf(e)) return true;
    if (e.kind == ExprKind::Block) {
      for (const auto &c : e.children)
        if (stmtHasSpineContent(*c)) return true;
      return false;
    }
    if (e.kind == ExprKind::If || e.kind == ExprKind::While ||
        e.kind == ExprKind::For || e.kind == ExprKind::ForBelieves) {
      for (std::size_t i = 1; i < e.children.size(); ++i)
        if (stmtHasSpineContent(*e.children[i])) return true;
    }
    // A match's spine content lives in its arm *bodies* — child 1 of
    // each MatchArm (child 0 is the pattern, `guard` the where-clause;
    // both lower through emitHead/emitPatternTest, never the spine).
    // Without this a `def` whose only verb sits inside `match … =>`
    // would lower scalar and stub the whole body instead of degrading
    // just the match segment.
    if (e.kind == ExprKind::Match) {
      for (std::size_t i = 1; i < e.children.size(); ++i) {
        const auto &arm = *e.children[i];
        if (arm.kind == ExprKind::MatchArm && arm.children.size() >= 2 &&
            stmtHasSpineContent(*arm.children[1]))
          return true;
      }
    }
    return false;
  }

  // Deep scan for a `name := v` / `name <- v` reassignment anywhere in the
  // subtree — children and the `guard` slot alike. Conservative: a nested
  // `let name` that shadows the spine-let can false-positive, which only
  // declines the spine-match fast path, never accepts an unsafe subject.
  bool assignsName(const Expr &e, std::string_view name) const {
    if (e.kind == ExprKind::Binary && (e.text == ":=" || e.text == "<-") &&
        e.children.size() == 2 && e.children[0] &&
        e.children[0]->kind == ExprKind::Identifier &&
        e.children[0]->text == name)
      return true;
    if (e.guard && assignsName(*e.guard, name)) return true;
    for (const auto &c : e.children)
      if (c && assignsName(*c, name)) return true;
    return false;
  }

  // Any top-level statement in the body that is a spine-method call —
  // the same scan bodyHasHostVerb does for verbs. A body needing a
  // spine is one holding a host verb OR calling a spine-bodied method:
  // `def a() { b() }` must lower as a spine too, or its member:call
  // would ride a scalar RunCall into a spine root with no +d.entry.
  bool bodyCallsSpineMethod(const Expr &body) const {
    const auto needsSpine = [&](const Expr &stmt) {
      return spineCallOf(stmt) != nullptr || valueSpineCallOf(stmt) != nullptr;
    };
    if (body.kind == ExprKind::Block) {
      for (const auto &child : body.children)
        if (needsSpine(*child)) return true;
      return false;
    }
    return needsSpine(body);
  }

  bool bodyNeedsSpine(const Expr &body) const {
    // stmtHasSpineContent subsumes the flat verb/call scans and reaches
    // spine content nested in compound branches — a `def` whose only
    // host verb sits inside `if` still needs a spine for emitSpine to
    // lower it under a guard.
    return stmtHasSpineContent(body);
  }

  // The `member:call` host step: +d.verb names the executor verb,
  // `target` is the callee's symbol cell — resolved to its +d.step
  // spine root at run, so forward references work — and `payload`'s
  // +d.step children are one subfrag head per argument, each evaluated
  // under the caller's params via runFragment like mintHostStep's
  // meta:* args.
  std::expected<CellRef, Diagnostic>
  mintMemberCallStep(const Expr &call, const Decl &decl,
                     const std::vector<Parameter> &params,
                     std::string_view clauseName) {
    const auto &callee = *call.children.front();
    if (spineCallOf(call) == nullptr)
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                        "member call target is not a "
                                        "spine method",
                                        call.loc});
    const auto step = arena.makeCell();
    marks().markVerb(arena, step, HostVerb::MemberCall);
    const auto field = [&](std::string_view name, CellRef value) {
      if (const auto rec = varsRecord(arena, core, step, name, true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, value));
    };
    // A reference cell names the symbol, not a +d.values link: link() keeps a
    // single -d.values neighbor per cell, so two member:call steps targeting
    // the same method would displace and clear each other's forward edge. The
    // argument heads below are references for the same reason.
    const auto symName =
        memberPrefix_.empty() ? callee.text : memberPrefix_ + "." + callee.text;
    const auto symbol =
        symbols.contains(symName) ? symbols.at(symName) : mintSymbol(symName);
    const auto symRef = refCell(arena, core, symbol);
    field("target", symRef);
    if (behaviorDesc_)
      zigzag::expectWritten(arena.link(step,
                                       core.findOrMintDimension("d.stateagent"),
                                       DimVector::POS, *behaviorDesc_));
    const auto payload = arena.makeCell(callee.text);
    for (std::size_t i = 1; i < call.children.size(); ++i) {
      const auto &arg = *call.children[i];
      // A bare name bound state-side or in the spine frame can't compile
      // to a scalar subfragment — the fragment's scope holds params and
      // scalar lets only, so emitHead refuses it "unbound". Marshal the
      // stable slot instead: spineBindings/bindings .cell is the frame
      // slot or vars-record var.slot whose *contents* are the name's
      // current value, and evalMemberArg's "slot" arm reads it through
      // factValue at run — the same live-value channel emit fields use.
      if (arg.kind == ExprKind::Identifier) {
        std::optional<CellRef> slot;
        if (const auto it = spineBindings.find(arg.text);
            it != spineBindings.end())
          slot = zigzag::present(it->second.cell);
        else if (const auto it = bindings.find(arg.text); it != bindings.end())
          slot = zigzag::present(it->second.cell);
        if (slot) {
          const auto argCell = refCell(arena, core, *slot);
          if (const auto rec = varsRecord(arena, core, argCell, "kind", true))
            zigzag::expectWritten(arena.link(
                *rec, dims().values, DimVector::POS, arena.makeCell("slot")));
          zigzag::expectWritten(
              arena.link(zigzag::rankTail(arena, payload, dims().step),
                         dims().step, DimVector::POS, argCell));
          continue;
        }
      }
      // Compound args get the spine frame too — `transform(t ++ "!")`
      // resolves t through its slot cell the same way a meta-arg does.
      const auto *prevFrame = context.spineFrame;
      SpineFrame frame{.bindings = &spineBindings, .exportLets = false};
      context.spineFrame = &frame;
      auto head          = emitHead(decl, arg, params,
                                    std::format("{}:mcall_arg:{}:{}", label(clauseName),
                                                metaArgSeq_++, i),
                                    Type{"<any>"});
      context.spineFrame = prevFrame;
      if (head) {
        const auto headCell = refCell(arena, core, *head);
        if (const auto rec = varsRecord(arena, core, headCell, "kind", true))
          zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                           arena.makeCell("subfrag")));
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, payload, dims().step),
                       dims().step, DimVector::POS, headCell));
      } else {
        auto marshaled = marshalArg(arg);
        if (!marshaled) return std::unexpected(head.error());
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, payload, dims().step),
                       dims().step, DimVector::POS, *marshaled));
      }
    }
    field("payload", payload);
    return step;
  }

  // Split the body at host-verb statements: each run of ordinary
  // statements lowers to one fragment segment, each verb to a host
  // step, and the sequence lands on clause +d.step — the spine the
  // executor walks (§3.5's resumable-graph shape; the $step resume
  // index itself is M4's intention machinery). `+d.spin` keeps a
  // descriptor-bearing head on top for signatureOf.
  void emitSpine(const Decl &decl, CellRef clause,
                 const std::vector<Parameter> &params,
                 std::string_view clauseName) {
    // §5.2: each spine body is one lexical scope — its top-level `let`s
    // accumulate here across the scalar segments host steps split them
    // into, so a later segment resolves an earlier segment's binding.
    spineBindings.clear();
    std::vector<const Expr *> statements;
    if (decl.body->kind == ExprKind::Block)
      for (const auto &child : decl.body->children)
        statements.push_back(child.get());
    else
      statements.push_back(decl.body.get());

    std::size_t member    = 0;
    const auto linkMember = [&](CellRef cell) {
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, clause, dims().step), dims().step,
                     DimVector::POS, cell));
      ++member;
    };

    std::vector<const Expr *> run;
    // §5.2 conditional steps: a scalar run carries the guard set of the
    // statements it holds, so a runGuards change seals the pending run
    // before a differently-guarded statement joins it.
    std::vector<CellRef> runGuards;
    // A `guard` vars record on a spine member names a chain of head
    // refs — one per enclosing `if` — each of which runSpine evaluates
    // as a test and skips the member on any failure. Each is a reference
    // cell, as args and member:call targets are.
    const auto attachGuard = [&](CellRef cell, CellRef head) {
      const auto rec = varsRecord(arena, core, cell, "guard", true);
      if (!rec) return;
      auto chain = arena.linked(*rec, dims().values, DimVector::POS);
      if (!chain) {
        chain = arena.makeCell();
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, *chain));
      }
      const auto hv = refCell(arena, core, head);
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, *chain, dims().step), dims().step,
                     DimVector::POS, hv));
    };
    const auto attachGuards = [&](CellRef cell,
                                  const std::vector<CellRef> &guards) {
      for (const CellRef g : guards) attachGuard(cell, g);
    };
    // `segmentResult` is Unit for every segment but the spine's tail:
    // the trailing scalar run carries the body's return expression, so
    // it lowers with the decl's result type and its produced value is
    // what runSpine's tailOut hands a value-position member:call. An
    // intermediate segment producing a non-Unit value would leak a
    // result no caller reads.
    const auto flushRun = [&](Type segmentResult,
                              bool forceExportLets = false) {
      if (run.empty()) return;
      Expr segment;
      segment.kind = ExprKind::Block;
      segment.loc  = decl.loc;
      for (const auto *stmt : run) segment.children.push_back(cloneExpr(*stmt));
      run.clear();
      const auto guards = runGuards;
      runGuards.clear();
      // §5.2: the segment resolves the body's accumulated `let` bindings
      // and — only when unguarded, so its own lets bind unconditionally —
      // publishes them for later segments. The frame is a synchronous
      // local: compileFragment consumes it within this call.
      // forceExportLets is the branch-scrutinee exception: a `let _match<N>`
      // segment still executes under its branch guards but must publish its
      // temp so the match's guard heads can read it — safe because the name
      // is unique to that match and only its (equally guarded) heads resolve
      // it, so the export can never be observed outside the branch.
      SpineFrame frame{.bindings   = &spineBindings,
                       .exportLets = guards.empty() || forceExportLets};
      context.spineFrame = &frame;
      auto head =
          emitDeclHead(decl, segment, params,
                       std::format("{}:seg{}", label(clauseName), member),
                       std::move(segmentResult));
      context.spineFrame = nullptr;
      if (head) {
        attachGuards(*head, guards);
        linkMember(*head);
      } else {
        errors.push_back(head.error());
      }
    };

    // A spine `if` test lowered bare yields the comparison's right
    // operand, not a verdict. runSpine reads a guard head by success
    // alone, so the then-guard is `not not cond` and the else-guard is
    // `not cond`: each succeeds with () exactly when its branch runs.
    const auto boolify = [&](const Expr &cond, bool thenValue) {
      const auto negate = [&](ExprPtr inner) {
        auto out   = std::make_unique<Expr>();
        out->kind  = ExprKind::Unary;
        out->text  = "not";
        out->loc   = cond.loc;
        out->stamp = cond.stamp;
        out->children.push_back(std::move(inner));
        return out;
      };
      auto once = negate(cloneExpr(cond));
      return std::move(
          *(thenValue ? negate(std::move(once)) : std::move(once)));
    };

    // §5.2: a guard/condition head is a fragment too — give it the same
    // spine-frame read access a segment head gets so `if x > 0` or a
    // match `where` over a spine-let resolves x to its shared cell.
    // exportLets stays false: a guard reads the frame, it binds nothing.
    const auto emitGuardHead =
        [&](const Expr &body,
            std::string label) -> std::expected<CellRef, Diagnostic> {
      SpineFrame frame{.bindings = &spineBindings, .exportLets = false};
      context.spineFrame = &frame;
      auto head = emitHead(decl, body, params, label, Type{"()"}, true);
      context.spineFrame = nullptr;
      return head;
    };

    const std::function<void(const Expr &, const std::vector<CellRef> &)>
        emitOne = [&](const Expr &stmt, const std::vector<CellRef> &guards) {
          // §5.2 conditional steps, slice 1: `if cond then {…}` and its
          // `else` lower each branch's statements as ordinary spine
          // members carrying the branch's condition head as a `guard`.
          // Nested compounds recurse, appending their own head, so guards
          // AND. while/match stay scalar — re-evaluating them per member
          // is a later slice.
          if (stmt.kind == ExprKind::If && stmt.children.size() >= 2 &&
              (stmtHasSpineContent(*stmt.children[1]) ||
               (stmt.children.size() > 2 &&
                stmtHasSpineContent(*stmt.children[2])))) {
            flushRun(Type{"()"});
            auto thenBody = boolify(*stmt.children[0], true);
            auto condHead = emitGuardHead(
                thenBody, std::format("{}:if{}", label(clauseName), member));
            if (!condHead) {
              errors.push_back(condHead.error());
              return;
            }
            const auto emitBranch = [&](const Expr &branch, CellRef guardHead) {
              auto nested = guards;
              nested.push_back(guardHead);
              if (branch.kind == ExprKind::Block) {
                for (const auto &c : branch.children) emitOne(*c, nested);
              } else {
                emitOne(branch, nested);
              }
            };
            emitBranch(*stmt.children[1], *condHead);
            if (stmt.children.size() > 2) {
              auto elseBody = boolify(*stmt.children[0], false);
              auto elseHead = emitGuardHead(
                  elseBody,
                  std::format("{}:ifnot{}", label(clauseName), member));
              if (elseHead) {
                emitBranch(*stmt.children[2], *elseHead);
              } else {
                errors.push_back(elseHead.error());
              }
            }
            // Seal the branches' scalar runs as intermediate segments so a
            // trailing guarded run never masquerades as the body's return.
            flushRun(Type{"()"});
            return;
          }
          // §5.2 conditional steps, slice 2: a spine-lowerable `match`
          // (literalMatchArms) gives each arm's statements the same
          // guard-head treatment an `if` branch gets — the arm's
          // positive `subject == literal` test plus the negation of
          // every earlier literal test, all ANDed through the guards
          // vector so first-match-wins holds even for duplicate
          // literals. The subject is bound once so every guard head
          // reads one value — either stable (a param, or a pure expr
          // over spine lets no arm rewrites) or frozen into a scrutinee
          // `let _match<N>` first, for an unstable-but-scalar subject
          // (a field read, a scalar call) an arm body could rewrite.
          // A match outside that subset falls through to the scalar
          // run and stubs as before.
          const Expr *matchSubject = nullptr;
          Expr scrutineeLet;
          Expr scrutineeIdent;
          bool spineMatch = false;
          if (stmt.kind == ExprKind::Match) {
            matchSubject =
                stmt.children.empty() ? nullptr : stmt.children.front().get();
            spineMatch = literalMatchArms(stmt, params, run, runGuards.empty());
            // An unstable-but-scalar subject freezes into `let _match<N>`
            // so arm bodies rewriting the source can't reach the value
            // every guard head reads. Two emission paths, picked by
            // whether the match runs unconditionally:
            //  - top-level (guards and runGuards both empty): the temp
            //    rides the pending scalar run, whose unguarded flush
            //    exports it — and may reference the run's own lets,
            //    which land in the same segment ahead of it.
            //  - branch-nested: the temp gets a dedicated segment that
            //    executes under the branch guards yet force-exports the
            //    temp for the arm heads (safe: `_match<N>` is unique and
            //    only this match's equally-guarded heads resolve it).
            //    That segment can't see the pending run's or a branch's
            //    private lets, so the subject must be spine-frame
            //    resolvable — anything else stays scalar, where those
            //    lets are in scope.
            const bool topLevel = guards.empty() && runGuards.empty();
            if (!spineMatch && stmt.children.size() >= 2 &&
                literalPatternsValid(stmt) &&
                !stmtHasSpineContent(*stmt.children.front()) &&
                (topLevel ||
                 spineFrameResolvable(*stmt.children.front(), params))) {
              // The temp must be a snake_case scalar local — `$` names
              // are the expand stage's and fail the let's validName —
              // yet still unique: a same-segment `let` would be a
              // duplicate local, a param/field/spine-let clash would
              // shadow or be clobbered by the export.
              std::string tmp;
              for (;;) {
                tmp = std::format("_match{}", matchSeq++);
                if (spineBindings.contains(tmp) || fields.contains(tmp))
                  continue;
                bool clash = false;
                for (const auto &p : params)
                  if (p.name == tmp) {
                    clash = true;
                    break;
                  }
                if (!clash)
                  for (const Expr *s : run)
                    if (s->kind == ExprKind::Let && s->text == tmp) {
                      clash = true;
                      break;
                    }
                if (!clash) break;
              }
              scrutineeLet.kind = ExprKind::Let;
              scrutineeLet.text = tmp;
              scrutineeLet.loc  = stmt.children.front()->loc;
              scrutineeLet.children.push_back(
                  cloneExpr(*stmt.children.front()));
              scrutineeIdent.kind = ExprKind::Identifier;
              scrutineeIdent.text = tmp;
              scrutineeIdent.loc  = stmt.children.front()->loc;
              if (topLevel) {
                run.push_back(&scrutineeLet);
              } else {
                // Seal the pending run under its own guards first so a
                // branch-local `let` stays private, then emit the
                // scrutinee alone under the branch guards with export
                // forced — runGuards is what flushRun reads as the
                // segment's guard set.
                flushRun(Type{"()"});
                runGuards = guards;
                run.push_back(&scrutineeLet);
                flushRun(Type{"()"}, /*forceExportLets=*/true);
              }
              matchSubject = &scrutineeIdent;
              spineMatch   = true;
            }
          }
          if (stmt.kind == ExprKind::Match && spineMatch) {
            flushRun(Type{"()"});
            const auto &subject = *matchSubject;
            const auto testOf   = [&](const Expr &pattern) {
              Expr test;
              test.kind = ExprKind::Binary;
              test.text = "==";
              test.loc  = pattern.loc;
              test.children.push_back(cloneExpr(subject));
              test.children.push_back(cloneExpr(pattern));
              return test;
            };
            // pos[i]/neg[i] are the test heads for arm i's *whole*
            // match condition and its negation. The condition is the
            // literal test ANDed with the arm's `where` guard — an
            // earlier arm only excludes a later one when its entire
            // condition held, so `5 where c` falling through still
            // lets a plain `5` arm fire. A wildcard arm keeps no
            // neg head and is guarded by the earlier negations alone.
            std::vector<std::optional<CellRef>> pos(stmt.children.size());
            std::vector<std::optional<CellRef>> neg(stmt.children.size());
            // matchExprOf builds arm i's match test: the
            // `subject == literal` test joined by `&` with `where` when the
            // arm carries one. Literal/wildcard patterns bind nothing,
            // so the guard sees only params and fields.
            const auto matchExprOf = [&](const Expr &pattern,
                                         const Expr *where) {
              auto litBool = boolify(testOf(pattern), true);
              if (!where) return litBool;
              Expr out;
              out.kind = ExprKind::Binary;
              out.text = "&";
              out.loc  = pattern.loc;
              out.children.push_back(
                  std::make_unique<Expr>(std::move(litBool)));
              out.children.push_back(
                  std::make_unique<Expr>(boolify(*where, true)));
              return out;
            };
            bool headFailed = false;
            for (std::size_t i = 1; i < stmt.children.size() && !headFailed;
                 ++i) {
              const auto &arm     = *stmt.children[i];
              const auto &pattern = *arm.children.front();
              if (pattern.kind == ExprKind::WildcardPattern) {
                // A wildcard matches every subject, so its only
                // condition is the `where` guard — no literal test,
                // and being last it needs no negation of its own.
                if (arm.guard) {
                  const auto whereBody = boolify(*arm.guard, true);
                  auto whereHead       = emitGuardHead(
                      whereBody, std::format("{}:match{}:w{}",
                                                   label(clauseName), member, i));
                  if (!whereHead) {
                    errors.push_back(whereHead.error());
                    headFailed = true;
                    break;
                  }
                  pos[i] = *whereHead;
                }
                continue;
              }
              const auto matchExpr =
                  matchExprOf(pattern, arm.guard ? arm.guard.get() : nullptr);
              auto posHead = emitGuardHead(
                  matchExpr,
                  std::format("{}:match{}:p{}", label(clauseName), member, i));
              if (!posHead) {
                errors.push_back(posHead.error());
                headFailed = true;
                break;
              }
              const auto negBody = boolify(matchExpr, false);
              auto negHead       = emitGuardHead(
                  negBody,
                  std::format("{}:match{}:n{}", label(clauseName), member, i));
              if (!negHead) {
                errors.push_back(negHead.error());
                headFailed = true;
                break;
              }
              pos[i] = *posHead;
              neg[i] = *negHead;
            }
            if (headFailed) return;
            for (std::size_t i = 1; i < stmt.children.size(); ++i) {
              const auto &arm = *stmt.children[i];
              auto nested     = guards;
              // The arm runs only when its own match condition held
              // and no earlier arm's did — the accumulated negations
              // are the first-match-wins exclusion.
              if (pos[i]) nested.push_back(*pos[i]);
              for (std::size_t j = 1; j < i; ++j)
                if (neg[j]) nested.push_back(*neg[j]);
              const auto &body = *arm.children[1];
              if (body.kind == ExprKind::Block) {
                for (const auto &c : body.children) emitOne(*c, nested);
              } else {
                emitOne(body, nested);
              }
            }
            // Seal the last arm's scalar run as an intermediate segment,
            // same as the if-branches above.
            flushRun(Type{"()"});
            return;
          }
          // A bare `{ … }` block is transparent grouping — it adds no
          // condition, so its statements recurse under the same guard
          // set. Without this they would fall to the scalar run and any
          // verb/call inside would stub against a spine root.
          if (stmt.kind == ExprKind::Block) {
            for (const auto &c : stmt.children) emitOne(*c, guards);
            return;
          }
          // §5.2: a bare call to a spine-bodied member def mints a
          // member:call host step — the executor runSpine's the callee.
          // Checked before hostVerbOf: a member call is a plain Call, never
          // a host-verb kind, so the two never contest a statement.
          if (const auto *call = spineCallOf(stmt)) {
            flushRun(Type{"()"});
            auto step = mintMemberCallStep(*call, decl, params, clauseName);
            if (step) {
              attachGuards(*step, guards);
              linkMember(*step);
              return;
            }
            errors.push_back(step.error());
            return;
          }
          // Value-position: `x := helper(args)` binds the spine's scalar
          // tail to agent field x — the same result/out channel the
          // host-verb hoist below uses, minted as a member:call instead of
          // a meta host step. valueSpineCallOf admits only agent Field
          // targets in agent context; every other `:=` stays scalar and
          // keeps the loud no-`+d.entry` refusal.
          if (const auto *rhs = valueSpineCallOf(stmt)) {
            flushRun(Type{"()"});
            auto step = mintMemberCallStep(*rhs, decl, params, clauseName);
            if (step) {
              attachGuards(*step, guards);
              const auto bound = stmt.children.front()->text;
              if (const auto rec =
                      varsRecord(arena, core, *step, "result", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
              if (const auto rec = varsRecord(arena, core, *step, "out", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
              linkMember(*step);
              return;
            }
            errors.push_back(step.error());
            return;
          }
          // `let x := spineDef()` — the clause-local twin of
          // valueSpineCallOf: member:call's result/out channel names x,
          // and x binds stateSide through the agent vars record so a
          // later host-step term (an emit field) resolves the var.slot
          // the call writes. Without this the let falls to the scalar
          // run, where RunCall can't reach a +d.step callee and the
          // slot silently stays empty.
          if (stmt.kind == ExprKind::Let && stmt.children.size() == 1 &&
              stmt.children.front()->kind == ExprKind::Call &&
              spineCallOf(*stmt.children.front())) {
            flushRun(Type{"()"});
            auto step = mintMemberCallStep(*stmt.children.front(), decl, params,
                                           clauseName);
            if (step) {
              attachGuards(*step, guards);
              const auto bound = stmt.text;
              if (const auto rec =
                      varsRecord(arena, core, *step, "result", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
              if (const auto rec = varsRecord(arena, core, *step, "out", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
              if (!spineBindings.contains(bound) && !fields.contains(bound) &&
                  !bindings.contains(bound) &&
                  std::none_of(
                      params.begin(), params.end(),
                      [&](const Parameter &p) { return p.name == bound; })) {
                if (const auto rec =
                        varsRecord(arena, core, stateOwner(), bound, true)) {
                  const auto holder = arena.makeCell();
                  zigzag::expectWritten(
                      arena.link(*rec, dims().values, DimVector::POS, holder));
                  marks().markVarSlot(arena, holder);
                  const auto mt = methods.find(
                      stmt.children.front()->children.front()->text);
                  spineBindings[bound] = CompilerBinding{
                      holder,
                      mt != methods.end() ? mt->second.result : Type{"<any>"},
                      /*stateSide=*/true,
                      /*spineLocal=*/false};
                }
              }
              linkMember(*step);
              return;
            }
            errors.push_back(step.error());
            return;
          }
          // Expression-position verbs hoist: `x := adopt G()` and
          // `let x := ask ...` mint the verb's own host step plus a
          // `result` field naming the bound var — the value lands on the
          // agent's vars record at run time, durable like any other
          // agent state.
          const Expr *verbStmt = hostVerbOf(stmt);
          std::string bound;
          if (verbStmt != &stmt) {
            bound = stmt.kind == ExprKind::Binary ? stmt.children[0]->text
                                                  : stmt.text;
          }
          if (verbStmt) {
            // `let x := <meta-call>` declares a local, but the host
            // step's result/out writes the agent vars record — so x
            // needs a compile-time binding for later segments and
            // guard heads to resolve, the same state-side slot a
            // declared `var` mints. `x := <verb>` assigns an
            // already-declared field and needs none; a name already
            // bound (field, param, earlier let) keeps its binding.
            if (stmt.kind == ExprKind::Let && !bound.empty() &&
                !spineBindings.contains(bound) && !fields.contains(bound) &&
                !bindings.contains(bound) &&
                std::none_of(
                    params.begin(), params.end(),
                    [&](const Parameter &p) { return p.name == bound; })) {
              if (const auto verb = metaVerbNameOf(*verbStmt)) {
                if (const auto type = metaVerbResultType(*verb)) {
                  if (const auto rec =
                          varsRecord(arena, core, stateOwner(), bound, true)) {
                    const auto holder = arena.makeCell();
                    zigzag::expectWritten(arena.link(*rec, dims().values,
                                                     DimVector::POS, holder));
                    marks().markVarSlot(arena, holder);
                    spineBindings[bound] =
                        CompilerBinding{holder, *type,
                                        /*stateSide=*/true,
                                        /*spineLocal=*/false};
                  }
                }
              }
            }
            // §5.2 computed term args: a host verb's marshalTerm-bound
            // child that marshalTermExpr can't lower (anything but a
            // literal, ident, or record/term) freezes into `let _emit<N>`
            // — the match-scrutinee pattern — so the arg marshals as that
            // let's ident→cell once the temp exports. Which children carry
            // terms differs per verb: emit's event Record walks its field
            // values (the operand node is the event name and must
            // survive), tell's payload is children[1] (children[0] is the
            // peer name), and the believe-family generic tail marshals
            // children[0]. Record/Term arg nodes recurse so a computed
            // leaf nested inside one freezes too. Top-level temps ride
            // the shared scalar run; a guarded verb's temp gets match's
            // dedicated force-export segment, which can't see
            // branch-private lets — so every computed leaf must be
            // spine-frame resolvable or the verb stays stubbed.
            ExprPtr emitRewrite;
            std::deque<Expr> emitTemps;
            const auto marshalable = [](ExprKind k) {
              switch (k) {
              case ExprKind::Identifier:
              case ExprKind::Record:
              case ExprKind::Term:
              case ExprKind::String:
              case ExprKind::Integer:
              case ExprKind::Float:
                // LogicVariable is a pattern atom (`?x`), not a computed
                // expr — it must stay literal for the pattern marshaler
                // and is refused downstream by the ground one, never a
                // `let` RHS.
              case ExprKind::LogicVariable:
                return true;
              default:
                return false;
              }
            };
            const auto hoistsTerms = [](ExprKind k) {
              return k == ExprKind::Emit || k == ExprKind::Tell ||
                     k == ExprKind::Believe || k == ExprKind::Revise ||
                     k == ExprKind::Ask || k == ExprKind::AwaitTerm ||
                     k == ExprKind::Adopt || k == ExprKind::Achieve ||
                     k == ExprKind::Install || k == ExprKind::Mount;
            };
            if (hoistsTerms(verbStmt->kind) && !verbStmt->children.empty()) {
              emitRewrite = cloneExpr(*verbStmt);
              Expr &clone = *emitRewrite;
              // The marshalTerm-bound arg slots, as pointers into the
              // clone — emit contributes its Record operand's field
              // values, tell its payload child, believe its term child.
              std::vector<ExprPtr *> roots;
              const auto addRoot = [&](std::size_t i) {
                if (i < clone.children.size())
                  roots.push_back(&clone.children[i]);
              };
              switch (clone.kind) {
              case ExprKind::Emit:
                if (!clone.children.empty() &&
                    clone.children.front()->kind == ExprKind::Record)
                  for (auto &f : clone.children.front()->children)
                    roots.push_back(&f);
                break;
              case ExprKind::Tell:
                addRoot(1);
                break;
              case ExprKind::Believe:
              case ExprKind::Revise:
              case ExprKind::AwaitTerm:
                // await's awaited term is children[0]; AwaitEvent has no
                // children (name/binding ride `text`/`binding`) so it is
                // deliberately absent — there is no term to hoist.
                addRoot(0);
                break;
              case ExprKind::Ask:
              case ExprKind::Adopt:
              case ExprKind::Achieve:
              case ExprKind::Install:
              case ExprKind::Mount:
                // ask's payload is `peer.question(args)`, adopt /
                // achieve's operand is the goal call `G(args)`, and
                // install/mount's operand is the skill/behavior call
                // `S(args)` — in each the operand Call's [0] is the
                // callee (a Field for ask, the name Identifier for the
                // rest) and must survive; [1..] are the marshaled args.
                // These args bind positionally as scalar values, so a
                // computed or call arg freezes to a `_emit<N>` let the
                // same way a term arg does.
                if (!clone.children.empty() &&
                    clone.children.front()->kind == ExprKind::Call)
                  for (std::size_t i = 1;
                       i < clone.children.front()->children.size(); ++i)
                    roots.push_back(&clone.children.front()->children[i]);
                break;
              default:
                break;
              }
              std::vector<ExprPtr *> leaves;
              const std::function<void(ExprPtr &)> walk = [&](ExprPtr &s) {
                Expr &n = *s;
                if (n.kind == ExprKind::Record || n.kind == ExprKind::Term) {
                  for (auto &c : n.children) walk(c);
                } else if (!marshalable(n.kind)) {
                  leaves.push_back(&s);
                }
              };
              for (auto *r : roots) walk(*r);
              const bool emitTop = guards.empty() && runGuards.empty();
              bool hoistable     = !leaves.empty();
              if (hoistable && !emitTop)
                for (auto *s : leaves)
                  if (!spineFrameResolvable(**s, params)) {
                    hoistable = false;
                    break;
                  }
              if (hoistable) {
                for (auto *s : leaves) {
                  const Expr &field = **s;
                  std::string tmp;
                  for (;;) {
                    tmp = std::format("_emit{}", emitSeq++);
                    bool clash =
                        spineBindings.contains(tmp) || fields.contains(tmp);
                    if (!clash)
                      for (const Parameter &p : params)
                        if (p.name == tmp) {
                          clash = true;
                          break;
                        }
                    if (!clash)
                      for (const Expr *st : run)
                        if (st->kind == ExprKind::Let && st->text == tmp) {
                          clash = true;
                          break;
                        }
                    if (!clash) break;
                  }
                  Expr let;
                  let.kind = ExprKind::Let;
                  let.text = tmp;
                  let.loc  = field.loc;
                  let.children.push_back(cloneExpr(field));
                  emitTemps.push_back(std::move(let));
                  auto ident  = std::make_unique<Expr>();
                  ident->kind = ExprKind::Identifier;
                  ident->text = tmp;
                  ident->loc  = field.loc;
                  *s          = std::move(ident);
                }
                if (emitTop) {
                  for (auto &t : emitTemps) run.push_back(&t);
                } else {
                  // Seal the pending run under its own guards so a
                  // branch-local `let` stays private, then emit the
                  // temps alone under the branch guards with export
                  // forced — runGuards is what flushRun reads as the
                  // segment's guard set (the match-scrutinee path).
                  flushRun(Type{"()"});
                  runGuards = guards;
                  for (auto &t : emitTemps) run.push_back(&t);
                  flushRun(Type{"()"}, /*forceExportLets=*/true);
                }
                verbStmt = emitRewrite.get();
              }
            }
            flushRun(Type{"()"});
            auto step = mintHostStep(*verbStmt, decl, params, clauseName);
            if (step && !bound.empty()) {
              if (const auto rec =
                      varsRecord(arena, core, *step, "result", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
              if (const auto rec = varsRecord(arena, core, *step, "out", true))
                zigzag::expectWritten(arena.link(*rec, dims().values,
                                                 DimVector::POS,
                                                 arena.makeCell(bound)));
            }
            if (step) {
              attachGuards(*step, guards);
              linkMember(*step);
              return;
            }
            // A host verb whose args don't marshal (field-carrying emits,
            // variable-bearing terms) degrades to a stub segment — M0's
            // refused-body semantics at member granularity: the spine and
            // its named head land, only the graph is empty.
            Expr stub;
            stub.kind = ExprKind::Unit;
            stub.loc  = stmt.loc;
            auto head = emitDeclHead(
                decl, stub, params,
                std::format("{}:seg{}", label(clauseName), member), Type{"()"});
            if (head) {
              attachGuards(*head, guards);
              linkMember(*head);
              image.unlowered.push_back({decl.kind, step.error()});
            } else {
              errors.push_back(step.error());
            }
            return;
          }
          if (runGuards != guards) {
            flushRun(Type{"()"});
            runGuards = guards;
          }
          run.push_back(&stmt);
        };

    for (const auto *stmt : statements) emitOne(*stmt, {});
    // The trailing scalar run is the body's return position: lower it
    // with the decl's result type so a value-position member:call reads
    // a real tail. Clauses and Unit defs declare no result and keep
    // the Unit shape they always had.
    flushRun(decl.result.value_or(Type{"()"}));

    // §5.2 caller-save registry: a recursive spine def shares this one
    // spineBindings map across activations, so its let cells would
    // clobber — publish each exported spine-let cell so runSpine can
    // snapshot/restore them around a member:call. Reference cells name them
    // in a +d.values chain on the clause, as guard heads are, under a
    // field name +d.step never ranks.
    if (!spineBindings.empty()) {
      if (const auto rec = varsRecord(arena, core, clause, "lets", true)) {
        auto chain = arena.linked(*rec, dims().values, DimVector::POS);
        if (!chain) {
          chain = arena.makeCell();
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, *chain));
        }
        for (const auto &[name, binding] : spineBindings) {
          if (!binding.spineLocal) continue;
          const auto cv = refCell(arena, core, binding.cell);
          zigzag::expectWritten(
              arena.link(zigzag::rankTail(arena, *chain, dims().step),
                         dims().step, DimVector::POS, cv));
        }
      }
    }
  }

  // Rewrites one plan arm into a plain guard/body pair on @p out. The
  // arm's pattern tests join its `where` guard under `&`; a `?v` pattern
  // variable is substituted by the parameter it matched, because the
  // guard head runs before any binding exists. nullopt means success.
  std::optional<std::string> buildPlanArm(const PlanArm &arm,
                                          const std::vector<Parameter> &params,
                                          Decl &out) {
    std::vector<std::pair<std::string, std::string>> renames;
    std::vector<ExprPtr> tests;
    if (arm.pattern) {
      std::vector<const Expr *> elements;
      if (arm.pattern->kind == ExprKind::TuplePattern)
        for (const auto &child : arm.pattern->children)
          elements.push_back(child.get());
      else
        elements.push_back(arm.pattern.get());
      if (params.empty())
        return "a case pattern on a nullary goal; use where or default";
      if (elements.size() != params.size())
        return std::format("case pattern has {} elements for {} parameters",
                           elements.size(), params.size());
      for (std::size_t i = 0; i < elements.size(); ++i) {
        const auto &element = *elements[i];
        switch (element.kind) {
        case ExprKind::WildcardPattern:
          break;
        case ExprKind::LogicVariable:
          renames.emplace_back(element.text, params[i].name);
          break;
        case ExprKind::Integer:
        case ExprKind::Float:
        case ExprKind::String: {
          auto test     = std::make_unique<Expr>();
          test->kind    = ExprKind::Binary;
          test->text    = "==";
          test->loc     = element.loc;
          auto subject  = std::make_unique<Expr>();
          subject->kind = ExprKind::Identifier;
          subject->text = params[i].name;
          subject->loc  = element.loc;
          test->children.push_back(std::move(subject));
          test->children.push_back(cloneExpr(element));
          tests.push_back(std::move(test));
          break;
        }
        default:
          return "plan case patterns support literal, wildcard and variable "
                 "elements";
        }
      }
    }
    const std::function<void(Expr &)> rename = [&](Expr &expr) {
      if (expr.kind == ExprKind::Identifier)
        for (const auto &[from, to] : renames)
          if (expr.text == from) expr.text = to;
      for (auto &child : expr.children)
        if (child) rename(*child);
    };
    ExprPtr guard = arm.guard ? cloneExpr(arm.guard) : nullptr;
    if (guard) rename(*guard);
    for (auto &test : tests) {
      if (!guard) {
        guard = std::move(test);
        continue;
      }
      auto both  = std::make_unique<Expr>();
      both->kind = ExprKind::Binary;
      both->text = "&";
      both->loc  = guard->loc;
      both->children.push_back(std::move(test));
      both->children.push_back(std::move(guard));
      guard = std::move(both);
    }
    out.guard = std::move(guard);
    out.body  = cloneExpr(arm.body);
    if (out.body) rename(*out.body);
    return std::nullopt;
  }
  std::deque<Decl> synthesizedArms_;

  std::vector<Parameter> paramsOf(const Decl &decl, std::string_view host) {
    if (const auto it = signatures.find(std::string{host});
        it != signatures.end())
      return it->second;
    // planBindings carry names only — untyped Parameter entries keep
    // the arity right until M2's statement lowering needs more.
    std::vector<Parameter> params;
    if (decl.planBindings)
      for (const auto &name : *decl.planBindings)
        params.push_back(Parameter{.name = name});
    return params;
  }

  std::string label(std::string_view name) const {
    return std::format("decl:{}:{}", program.module.value_or(""), name);
  }

  // The agent cell member artifacts (vars, clauses, holders, let-bound
  // meta results) file under: the agent whose member walk is active,
  // or the primary agent for decls lowered outside any agent walk. For
  // a single-agent program this is always image.agentCell, so existing
  // lowering is unchanged.
  std::optional<CellRef> memberAgent() const {
    return currentAgent_ ? currentAgent_ : zigzag::present(image.agentCell);
  }

  // The record state-side `let` bindings and host-step results key on.
  // Agent members resolve to the agent cell — the same cell the
  // runtime's bindVal targets. Behavior members have no lowering-time
  // agent (the mount target is unknowable until install/mount), so
  // their state scopes to the behavior descriptor instead; host steps
  // lowered under behaviorDesc_ carry it on d.stateagent and bindVal
  // writes that record, keeping holder and writer on one vars record.
  CellRef stateOwner() const {
    return behaviorDesc_ ? *behaviorDesc_ : zigzag::toWire(memberAgent());
  }

  // +d.holder marks a symbol's owning agent — but as *content*, not a
  // live edge: one link per cell per dimension is the pairing the
  // arena maintains, so N symbols pointing +d.holder at one agent
  // would evict each other off the agent's single -d.holder slot. The
  // edge lands on a fresh reference cell naming the agent, which keeps
  // ownership symbol-side and single-edge-safe.
  void mintHolder(CellRef sym) {
    if (arena.linked(sym, holderDim(), Posward)) return;
    if (const auto owner = memberAgent().and_then(
            [&](CellRef agent) { return optionalRefCell(arena, agent); }))
      zigzag::expectWritten(
          arena.link(sym, holderDim(), DimVector::POS, *owner));
  }
  DimRef holderDim() {
    if (!holderDim_) holderDim_ = core.findOrMintDimension("d.holder");
    return *holderDim_;
  }
  std::optional<DimRef> holderDim_;

  void lowerDecl(const Decl &decl, bool insideAgent);
  /// Lowers the kind and the conditions of the goal @p decl onto its symbol.
  void lowerGoalTests(const Decl &decl, CellRef sym);
  void lowerGoalClauses(const Decl &decl, CellRef sym, const std::string &name);
  // The goals declared before the agent, whose conditions wait for it.
  std::vector<std::pair<const Decl *, CellRef>> waitingGoals_;
  void lowerWaitingGoals() {
    for (const auto &[goal, sym] : std::exchange(waitingGoals_, {}))
      lowerGoalTests(*goal, sym);
  }
  std::optional<CellRef> lowerClauseBody(const Decl &decl, CellRef host,
                                         const std::vector<Parameter> &params,
                                         std::string_view clauseName);
  void lowerFieldSlot(CellRef descriptor, const Decl &member,
                      const std::vector<Parameter> &ownerParams,
                      std::string_view ownerName);
  CellRef clauseTableChild(CellRef descriptor, std::string_view table,
                           std::string_view key);
};

// One clause = a guard head (+d.grab) plus a body head (+d.spin). A
// decl with no guard lowers `where ()` so the clause shape is
// uniform for clauseFormals/graft checks.
std::optional<CellRef>
Lowerer::lowerClauseBody(const Decl &decl, CellRef host,
                         const std::vector<Parameter> &params,
                         std::string_view clauseName) {
  Expr always;
  always.kind           = ExprKind::Unit;
  always.loc            = decl.loc;
  const Expr &guardExpr = decl.guard ? *decl.guard : always;

  // A test position must never take emitDeclHead's stub —
  // an unlowerable `where` is a refusal, not a vacuous success the
  // selector would silently pass.
  const auto test = emitHead(decl, guardExpr, params,
                             std::format("{}:guard", label(clauseName)),
                             Type{"()"}, decl.guard != nullptr);
  if (!test) {
    errors.push_back(test.error());
    return std::nullopt;
  }
  const auto body =
      emitDeclHead(decl, decl.body ? *decl.body : always, params,
                   std::format("{}:body", label(clauseName)), Type{"()"});
  if (!body) {
    errors.push_back(body.error());
    return std::nullopt;
  }
  const auto clause = mintClause(host, clauseName, *test, *body, decl.priority);
  if (decl.kind == DeclKind::Handler && severalRanks())
    if (const auto rec = varsRecord(arena, core, clause, kClausePosition, true))
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS,
                     arena.makeScalarCell(
                         static_cast<std::int64_t>(image.clauses.size()))));
  // A body with statement-position verbs — or a call to a
  // spine-bodied member def — gets the segment spine alongside its
  // spin head; the executor prefers +d.step when the rank is non-empty
  // (§3.8, §5.2).
  if (decl.body && bodyNeedsSpine(*decl.body))
    emitSpine(decl, clause, params, clauseName);
  return clause;
}

// A skill/behavior `var` member: a name cell on the descriptor's
// "fields" term, +d.values → an init head taking the owner's
// parameters — install/mount runs each against the call's arguments
// to seed the frame's or instance's vars records.
void Lowerer::lowerFieldSlot(CellRef descriptor, const Decl &member,
                             const std::vector<Parameter> &ownerParams,
                             std::string_view ownerName) {
  CellRef list{};
  if (const auto r = varsRecord(arena, core, descriptor, "fields", true)) {
    if (const auto v = arena.linked(*r, dims().values, DimVector::POS))
      list = *v;
    else {
      list = arena.makeCell("fields");
      zigzag::expectWritten(
          arena.link(*r, dims().values, DimVector::POS, list));
    }
  }
  const auto slot = arena.makeCell(member.name);
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, list, dims().step),
                                   dims().step, DimVector::POS, slot));
  if (member.initializer) {
    auto head =
        emitDeclHead(member, *member.initializer, ownerParams,
                     std::format("{}:field:{}", label(ownerName), member.name),
                     member.result.value_or(Type{"<any>"}));
    if (!head) {
      errors.push_back(head.error());
      return;
    }
    zigzag::expectWritten(
        arena.link(slot, dims().values, DimVector::POS, *head));
  }
}

// A behavior's per-event (handlers) or per-goal (plans) clause table:
// the descriptor's `table` vars record holds a term whose +d.step
// children are keyed cells, each heading the +d.clause rank dispatch
// merges for that trigger.
CellRef Lowerer::clauseTableChild(CellRef descriptor, std::string_view table,
                                  std::string_view key) {
  CellRef term{};
  if (const auto r = varsRecord(arena, core, descriptor, table, true)) {
    if (const auto v = arena.linked(*r, dims().values, DimVector::POS))
      term = *v;
    else {
      term = arena.makeCell(table);
      zigzag::expectWritten(
          arena.link(*r, dims().values, DimVector::POS, term));
    }
  }
  for (const CellRef child : zigzag::rankAfter(arena, term, dims().step))
    if (arena.textOf(child) == key) return child;
  const auto child = arena.makeCell(key);
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, term, dims().step),
                                   dims().step, DimVector::POS, child));
  return child;
}

// The goal's clauses lower to named condition heads keyed off its vars
// record — dropTest is §3.5's reconsideration boundary, succeedTest
// the achieve-goal completion check, holdsTest the maintain
// restorer's condition. goalKind rides alongside so the retire
// path knows which check applies.
void Lowerer::lowerGoalTests(const Decl &decl, const CellRef sym) {
  const auto &name              = decl.name;
  const auto *const prevMethods = context.methods;
  if (context.methods == nullptr) context.methods = &methods;
  lowerGoalClauses(decl, sym, name);
  context.methods = prevMethods;
}

void Lowerer::lowerGoalClauses(const Decl &decl, const CellRef sym,
                               const std::string &name) {
  const auto kindCode = decl.goalKind == GoalKind::Achieve    ? std::int64_t{1}
                        : decl.goalKind == GoalKind::Maintain ? std::int64_t{2}
                                                              : std::int64_t{0};
  if (const auto rec = varsRecord(arena, core, sym, "goalKind", true))
    zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                     arena.makeScalarCell(kindCode)));
  for (const auto &gc : decl.goalClauses) {
    if (!gc.condition) continue;
    const char *field = nullptr;
    if (gc.kind == GoalClause::Kind::Drop)
      field = "dropTest";
    else if (gc.kind == GoalClause::Kind::Succeed)
      field = "succeedTest";
    else if (gc.kind == GoalClause::Kind::Holds)
      field = "holdsTest";
    if (!field) continue;
    // `holds believes p(...) [from self]` is a bank query, not a
    // scalar condition — emitHead cannot lower it and the stub
    // fallback would mint a vacuous success. Top-level `&`
    // conjuncts split: belief conjuncts marshal as unification
    // patterns on a holdsBelief container's +d.step, the scalar
    // remainder lowers as holdsTest, and the monitor rung ANDs
    // the two under one substitution env. A `?name` the patterns
    // capture becomes a holdsTest parameter, so the remainder
    // reads the fact's bound value; a remainder name nothing
    // captures refuses through the scalar emitter's ordinary
    // path. A non-self scope names a remote bank the turn cannot
    // reach — refused, not silently held.
    const Expr *condition = gc.condition.get();
    if (gc.kind == GoalClause::Kind::Holds) {
      std::vector<const Expr *> beliefs;
      std::vector<const Expr *> scalars;
      const std::function<void(const Expr &)> peel = [&](const Expr &e) {
        if (e.kind == ExprKind::Believes) {
          beliefs.push_back(&e);
          return;
        }
        if (e.kind == ExprKind::Binary && e.text == "&") {
          for (const auto &c : e.children)
            if (c) peel(*c);
          return;
        }
        scalars.push_back(&e);
      };
      peel(*condition);
      if (!beliefs.empty()) {
        const auto container = arena.makeCell("holdsBeliefs");
        for (const Expr *bexpr : beliefs) {
          const auto &query = *bexpr;
          if (query.scope) {
            const bool local =
                query.scope->kind == ExprKind::Identifier &&
                (query.scope->text == "self" || query.scope->text == "0");
            if (!local) {
              errors.push_back(
                  Diagnostic{DiagnosticCode::InvalidDeclaration,
                             "holds believes ... from <peer> queries a remote "
                             "bank the turn cannot evaluate",
                             query.scope->loc});
              return;
            }
          }
          if (query.children.empty()) {
            errors.push_back(Diagnostic{DiagnosticCode::InvalidDeclaration,
                                        "holds believes carries no term",
                                        query.loc});
            return;
          }
          auto pattern = marshalPattern(*query.children.front());
          if (!pattern) {
            errors.push_back(pattern.error());
            return;
          }
          // +d.step is the membership dim. A pattern's own arguments
          // hang off its +d.grab, so +d.grab would splice them into
          // the container's rank as apparent sibling patterns.
          zigzag::expectWritten(
              arena.link(zigzag::rankTail(arena, container, dims().step),
                         dims().step, DimVector::POS, *pattern));
        }
        if (const auto rec = varsRecord(arena, core, sym, "holdsBelief", true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS, container));
      }
      if (scalars.empty()) continue;
      // A leftover scalar half is an ordinary holdsTest — the
      // peeled conjuncts re-join under `&` so emitHead sees one
      // expression. Names a `?var` captures ride as extra params
      // after the goal's own: the monitor rung's unification env
      // fills them positionally, so the scalar half sees the
      // fact's bound value, not just the belief's existence.
      auto hparams        = paramsOf(decl, name);
      const auto declared = [&](std::string_view want) {
        for (const auto &p : hparams)
          if (p.name == want) return true;
        return false;
      };
      // A `?name` argument's fragment type is the predicate's
      // declared type at that position — the same `expected` the
      // checker's term() binds the name at — looked up per
      // argument index as the pattern tree walks. A capture whose
      // type cannot be derived refuses the clause rather than
      // minting an untyped param the scalar lowerer rejects.
      const std::function<bool(const Expr &)> collect =
          [&](const Expr &term) -> bool {
        const auto sig = signatures.find(term.text);
        for (std::size_t i = 0; i < term.children.size(); ++i) {
          const auto &arg = *term.children[i];
          if (arg.kind == ExprKind::LogicVariable) {
            if (arg.text == "_") continue;
            if (declared(arg.text)) continue;
            Type type{};
            if (sig != signatures.end() && i < sig->second.size())
              type = sig->second[i].type;
            if (type.name.empty()) {
              errors.push_back(Diagnostic{
                  DiagnosticCode::InvalidDeclaration,
                  std::format("captured name '{}' has no declared predicate "
                              "argument type at {} position {}",
                              arg.text, term.text, i),
                  arg.loc});
              return false;
            }
            hparams.push_back(Parameter{.name = std::string{arg.text},
                                        .type = std::move(type),
                                        .loc  = arg.loc});
            continue;
          }
          if ((arg.kind == ExprKind::Term || arg.kind == ExprKind::Record) &&
              !collect(arg))
            return false;
        }
        return true;
      };
      for (const Expr *bexpr : beliefs)
        for (const auto &c : bexpr->children)
          if (c && (c->kind == ExprKind::Term || c->kind == ExprKind::Record) &&
              !collect(*c))
            return;
      const Expr *remainder = scalars.front();
      Expr rebuilt;
      if (scalars.size() > 1) {
        rebuilt.kind = ExprKind::Binary;
        rebuilt.text = "&";
        rebuilt.loc  = condition->loc;
        for (const Expr *s : scalars) rebuilt.children.push_back(cloneExpr(*s));
        remainder = &rebuilt;
      }
      auto head =
          emitHead(decl, *remainder, hparams,
                   std::format("{}:holdsTest", label(name)), Type{"()"}, true);
      if (!head) {
        errors.push_back(head.error());
        return;
      }
      if (const auto rec = varsRecord(arena, core, sym, "holdsTest", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, *head));
      continue;
    }
    // drop/succeed conditions are pure scalar tests — emitHead
    // direct so an unlowerable condition refuses instead of
    // stubbing `true`.
    auto head =
        emitHead(decl, *condition, paramsOf(decl, name),
                 std::format("{}:{}", label(name), field), Type{"()"}, true);
    if (!head) {
      errors.push_back(head.error());
      return;
    }
    if (const auto rec = varsRecord(arena, core, sym, field, true))
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS, *head));
  }
}

void Lowerer::lowerDecl(const Decl &decl, bool insideAgent) {
  const auto name = decl.name;
  switch (declDisposition(decl.kind)) {
  case DeclDisposition::Refuse:
    refuse(decl,
           std::format("declaration kind cannot be lowered in M0: '{}'", name));
    return;
  case DeclDisposition::Stub:
    image.stubbed.push_back(name);
    // Named decls mint their symbol — the module vocabulary is
    // complete even where the semantics are still deferred; the
    // Lifecycle member decl has no symbol shape to claim.
    switch (decl.kind) {
    case DeclKind::Behavior:
      if (!symbols.contains(name)) mintSymbol(name);
      signatures.emplace(name, decl.parameters);
      break;
    default:
      break;
    }
    for (const auto &member : decl.members) lowerDecl(member, insideAgent);
    return;
  case DeclDisposition::Lower:
    break;
  }

  switch (decl.kind) {
  case DeclKind::Agent: {
    // Multi-agent: every `agent` decl mints its own member cell. The first
    // declared agent is primary — image.agentCell stays it for
    // genesis/self and the external image.agentCell consumers; later
    // agents file their member walk under their own cell via
    // currentAgent_. The agents chain on +d.agents from the primary, so
    // when the runner links its directory to the primary (module.hpp's
    // registerAgentImage) the directory's rank is the whole declared set
    // in declaration order: agentCellOf indexes members[spawnSequence-1]
    // within that one directory. The directory itself is the runner's to
    // register, on an image of this module: a link from home here would
    // put home inside the module's closure. The declaration table names
    // the primary agent the way an owned symbol does.
    (void)core.findOrMintDimension("d.dirs");
    const auto agents = core.findOrMintDimension("d.agents");
    // Mint the holder dim up front so it files even for an agent whose
    // members declare no owned symbols.
    (void)holderDim();
    const auto agentCell = arena.makeCell();
    if (!zigzag::present(image.agentCell)) {
      image.agentCell = agentCell;
      mintHolder(image.declarations);
    } else {
      zigzag::expectWritten(
          arena.link(image.agents.back(), agents, DimVector::POS, agentCell));
    }
    image.agents.push_back(agentCell);
    zigzag::expectWritten(arena.link(agentCell, dims().name, DimVector::POS,
                                     arena.makeCell(name)));
    writeLineageShape(arena, core, agentCell);
    // $-reserved seeds — the names the turn runtime binds
    // ($turn/$step/$stats) are claimed in the image so user minting
    // collides at reservedName instead of at runtime.
    for (const auto seed : {"$turn", "$step", "$stats"}) {
      if (const auto rec = varsRecord(arena, core, agentCell, seed, true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS,
                       arena.makeScalarCell(std::int64_t{0})));
    }
    const auto prevAgent = currentAgent_;
    currentAgent_        = agentCell;
    // `def` symbols and heads mint before any body emits — a member
    // fragment's `probe()` callsite binds the method's head itself as
    // RunCall's operand, so the head cell must exist whatever order the
    // declarations list them in; the method's own walk later hangs its
    // entry and descriptor on that same cell. The table is scoped to the
    // agent's own member walk — a `probe()` anywhere else resolves to
    // nothing.
    const auto *const prevMethods = context.methods;
    context.methods               = &methods;
    // The flat-name table is scoped to this agent's own member walk —
    // clear it so a same-named or spine-bodied method from a previous
    // agent can't shadow or dispatch into this one's callsites. `fields`
    // scopes the same way: it names this agent's `:=`-assignable state
    // for value-position member calls. `bindings` scopes the same way —
    // it holds this agent's `var` holders, so a prior agent's fields
    // must not leak into this walk or collide on a shared name.
    methods.clear();
    fields.clear();
    bindings.clear();
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Field)
        fields.insert(member.name);
      else if (member.kind == DeclKind::Method &&
               !symbols.contains(member.name))
        mintSymbol(member.name);
    methods          = methodsOf(decl);
    defsStartFields_ = std::ranges::any_of(decl.members, [](const auto &def) {
      return def.kind == DeclKind::Method && def.body &&
             reads(*def.body, kStartFields);
    });
    // Var records mint before any body emits — a member fragment
    // binds `var` names through the bindings table at compile time,
    // whatever order the declarations list them in.
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Field) lowerDecl(member, true);
    lowerWaitingGoals();
    std::set<std::string, std::less<>> passed;
    passedIn(decl, methods, passed);
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Field && passed.contains(member.name))
        if (const auto held = bindings.find(member.name);
            held != bindings.end())
          context.kept.push_back({member.name, held->second.cell});
    for (const auto &member : decl.members)
      if (member.kind != DeclKind::Field) lowerDecl(member, true);
    noteNeedsAgent(decl);
    // Every agent's defs are exports of the module, not only the last
    // agent's: `methods` is rebuilt per agent, so the heads are kept here.
    // A name an earlier agent already exports stays that agent's.
    for (const auto &[name, target] : methods)
      if (!target.frame && target.effectOf.empty() && !name.starts_with('$') &&
          !target.spine &&
          std::ranges::none_of(exportedMethods, [&](const auto &have) {
            return have.first == name;
          }))
        exportedMethods.emplace_back(name, target.head);
    // A body that is a spine of steps has no head to call.
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Method && !member.name.starts_with('$'))
        if (const auto own = methods.find(member.name);
            own != methods.end() && own->second.spine)
          image.needAgent.push_back(
              {.name = member.name,
               .why = "it takes steps that only a turn of its agent can take"});
    // The fields have their values before any member form runs (§8.3).
    if (decl.initializer) {
      const auto name = std::format("{}:fields", label(decl.name));
      if (const auto head =
              spineCallOf(*decl.initializer)
                  ? mintMemberCallStep(*decl.initializer, decl, {}, name)
                  : emitHead(decl, *decl.initializer, {}, name, Type{"()"}))
        creationSteps_.insert(creationSteps_.begin(), *head);
      else
        errors.push_back(head.error());
    }
    context.methods = prevMethods;
    context.kept.clear();
    // §8.5's creation order materializes as a spine: the `install`/
    // `behavior` members' host steps sit on a $create clause the
    // executor runs inside the $initialized turn, before `on
    // Initialize` dispatches.
    if (!creationSteps_.empty()) {
      const auto clause = arena.makeCell("$create");
      for (const CellRef step : creationSteps_)
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, clause, dims().step),
                       dims().step, DimVector::POS, step));
      if (const auto rec = varsRecord(
              arena, core, zigzag::toWire(currentAgent_), "$create", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, clause));
      creationSteps_.clear();
    }
    currentAgent_ = prevAgent;
    return;
  }
  case DeclKind::Record: {
    // A record is a field schema, not a body — the symbol and the
    // signature are its whole image work (the checker types literals
    // against it; marshalTermExpr lays the values out). Nothing is
    // deferred left to stub.
    if (symbols.contains(name)) {
      refuse(decl, std::format("duplicate symbol '{}'", name));
      return;
    }
    (void)mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    return;
  }
  case DeclKind::Belief: {
    // `believe p(args)` as an agent member is a creation-order fact —
    // the spec asserts it before `on Initialize`, so it mints into the
    // bank while the image assembles. meta.believe hangs the clause
    // and its {peer, turn} source exactly as the runtime verb does;
    // peer=self and turn 0 mark "asserted at creation".
    if (!memberAgent()) {
      refuse(decl, "initial beliefs lower inside an agent");
      return;
    }
    auto term = marshalTerm(*decl.initializer);
    if (!term) {
      refuse(decl, term.error().detail);
      return;
    }
    std::size_t keys = 0;
    for (const auto &other : program.declarations)
      if (other.kind == DeclKind::Predicate && other.name == name)
        keys = static_cast<std::size_t>(
            std::ranges::count_if(other.parameters, &Parameter::key));
    MetaRuntime meta(core, vm, MetaBindSet{.agentCell = *memberAgent()});
    if (auto clause =
            meta.assertFact(name, *term, *memberAgent(), 0, keys, false);
        !clause)
      refuse(decl, clause.error());
    return;
  }
  case DeclKind::Event:
  case DeclKind::Goal:
  case DeclKind::Predicate: {
    if (symbols.contains(name)) {
      refuse(decl, std::format("duplicate symbol '{}'", name));
      return;
    }
    const auto sym = mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    if (decl.kind == DeclKind::Goal) goals_.emplace(name, &decl);
    if (decl.kind == DeclKind::Event) mintSupertypes(sym, decl);
    if (decl.kind == DeclKind::Predicate)
      if (const auto keys =
              std::ranges::count_if(decl.parameters, &Parameter::key);
          keys != 0)
        if (const auto rec = varsRecord(arena, core, sym, "keys", true))
          zigzag::expectWritten(
              arena.link(*rec, dims().values, DimVector::POS,
                         arena.makeScalarCell(std::int64_t{keys})));
    if (insideAgent && decl.kind != DeclKind::Predicate) mintHolder(sym);
    // `await ready(x)` on a predicate is the belief form — it tests
    // the bank rather than the journal. The grammar can't tell it
    // from an event term, so the marker rides the symbol.
    if (decl.kind == DeclKind::Predicate) marks().markPredicate(arena, sym);
    // A condition may call a def or read a field of the agent, so it waits
    // for them.
    if (decl.kind == DeclKind::Goal) {
      if (!insideAgent && !zigzag::present(image.agentCell))
        waitingGoals_.emplace_back(&decl, sym);
      else
        lowerGoalTests(decl, sym);
    }
    for (const auto &member : decl.members) lowerDecl(member, insideAgent);
    return;
  }
  case DeclKind::Method:
  case DeclKind::Answer: {
    if (!decl.body) {
      refuse(decl, std::format("'{}' declares no body", name));
      return;
    }
    // A method inside `skill S` or `behavior B` claims the qualified
    // `S.m`/`B.m` symbol — §5.3's dispatch resolves skill methods by
    // that name; an answer (never a skill member) keeps its flat name.
    const std::string symName =
        decl.kind == DeclKind::Method && !memberPrefix_.empty()
            ? memberPrefix_ + "." + name
            : std::string{name};
    // An answer legitimately shares its symbol — the matching
    // `question` decl minted it — while a `def` that lands on an
    // existing name is the collision the old check caught. The member
    // pre-pass already minted this method's symbol for the callsite
    // table — it carries no `+d.values` edge yet, so only an edged
    // symbol is a real duplicate.
    if (decl.kind == DeclKind::Method && symbols.contains(symName) &&
        arena.linked(symbols[symName], dims().values, DimVector::POS)) {
      refuse(decl, std::format("duplicate symbol '{}'", symName));
      return;
    }
    const auto sym =
        symbols.contains(symName) ? symbols[symName] : mintSymbol(symName);
    // §5.2: a member body needing a spine — a host verb or a call to a
    // spine-bodied method — lowers as a `+d.step` chain, not a
    // `+d.entry` fragment. emitSpine gives every scalar segment the
    // same params and runSpine feeds one shared args vector, so the
    // method's parameters bind uniformly for free. The symbol edge is
    // the runtime contract: statement-position calls dispatch through
    // runSpine via a `member:call` host step; a value-position `RunCall`
    // finds no `+d.entry` and refuses.
    //
    // `answer` lowers the same spine: ask-dispatch (`executor.cpp`
    // "ask") resolves `sym +d.values` and branches on the `+d.entry`
    // head discriminator — a spine root runs through runSpine, whose
    // scalar tail is the answer's return value, marshaled exactly as a
    // value-position member call binds a `def` result. Only a spine
    // body that clears the checker's read-only/purity gate reaches
    // here (a `std:meta` introspection call is the reachable shape);
    // verb- or impure-call answers still refuse upstream.
    if (bodyNeedsSpine(*decl.body)) {
      const auto methodCell = arena.makeCell();
      emitSpine(decl, methodCell, decl.parameters, symName);
      if (!memberPrefix_.empty())
        if (const auto rec =
                varsRecord(arena, core, methodCell, "needsOwner", true))
          zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                           arena.makeScalarCell(true)));
      zigzag::expectWritten(
          arena.link(sym, dims().values, DimVector::POS, methodCell));
      return;
    }
    // A `def`'s head was minted by the member pre-pass, which
    // callsites already bind; its walk fills that cell in.
    std::optional<CellRef> presetHead;
    if (decl.kind == DeclKind::Method && context.methods != nullptr)
      if (const auto target = context.methods->find(name);
          target != context.methods->end())
        presetHead = target->second.head;
    const auto head =
        emitDeclHead(decl, *decl.body, decl.parameters, label(symName),
                     decl.result.value_or(Type{"()"}), presetHead);
    if (!head) {
      errors.push_back(head.error());
      return;
    }
    zigzag::expectWritten(
        arena.link(sym, dims().values, DimVector::POS, *head));
    return;
  }
  case DeclKind::Question: {
    // A question's whole image is the askable symbol plus the
    // signature `ask` checks against — the runtime never runs it.
    if (!symbols.contains(name)) mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    return;
  }
  case DeclKind::Capacity: {
    // Signatures only — §5.3's instance capacity-name matching reads
    // the name off the skill's descriptor, not the capacity's image,
    // and its bodiless method signatures are the checker's surface.
    if (!symbols.contains(name)) mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    return;
  }
  case DeclKind::Uses: {
    // §5.3: the +d.uses rank records one cell per imported capacity —
    // on the agent for its own `uses`, on the descriptor while a
    // skill/behavior lowers. The checker did the resolution; the rank
    // is durable evidence of what the owner claimed to import.
    const auto owner = usesTarget_ ? usesTarget_ : memberAgent();
    if (!owner) {
      refuse(decl, "'uses' lowers inside an agent only");
      return;
    }
    for (const auto &used : decl.names)
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, *owner, usesDim()), usesDim(),
                     DimVector::POS, arena.makeCell(used)));
    return;
  }
  case DeclKind::Install:
  case DeclKind::BehaviorUse: {
    // §8.5's creation order: `install S(args)`/`behavior B(args)`
    // members marshal to the same host steps the action forms do and
    // collect on the agent's creation spine — the executor runs it
    // on the first turn, before `on Initialize`. `believe` members
    // still land at image time, so a `believe` declared after one of
    // these runs marginally earlier than strict declaration order.
    if (!memberAgent() || !decl.initializer) {
      refuse(decl, "creation members lower inside an agent");
      return;
    }
    const auto payload = marshalCallPayload(*decl.initializer);
    if (!payload) {
      errors.push_back(payload.error());
      return;
    }
    const auto step = arena.makeCell();
    marks().markVerb(arena, step,
                     decl.kind == DeclKind::Install ? HostVerb::Install
                                                    : HostVerb::Mount);
    if (const auto rec = varsRecord(arena, core, step, "payload", true))
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS, *payload));
    creationSteps_.push_back(step);
    return;
  }
  case DeclKind::Skill: {
    if (symbols.contains(name)) {
      refuse(decl, std::format("duplicate symbol '{}'", name));
      return;
    }
    const auto sym = mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    // The descriptor `install` resolves at run time, riding the
    // symbol's +d.values like a method head does: install params for
    // positional binding, the closed capacity set (§5.3 counts
    // capacities those extend as instances too) on +d.capacity, field
    // initializers as heads taking the skill's own parameters, the
    // native marker, and the on install/on uninstall bodies.
    const auto rec = arena.makeCell(name);
    zigzag::expectWritten(arena.link(sym, dims().values, DimVector::POS, rec));
    if (!decl.parameters.empty()) {
      const auto list = arena.makeCell("params");
      for (const auto &p : decl.parameters)
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, list, dims().step), dims().step,
                       DimVector::POS, arena.makeCell(p.name)));
      if (const auto r = varsRecord(arena, core, rec, "params", true))
        zigzag::expectWritten(
            arena.link(*r, dims().values, DimVector::POS, list));
    }
    std::set<std::string> caps(decl.names.begin(), decl.names.end());
    std::vector<std::string> work(decl.names.begin(), decl.names.end());
    while (!work.empty()) {
      const auto next = work.back();
      work.pop_back();
      for (const auto &d : program.declarations)
        if (d.kind == DeclKind::Capacity && d.name == next)
          for (const auto &base : d.names)
            if (caps.insert(base).second) work.push_back(base);
    }
    for (const auto &cap : caps)
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, rec, capacityDim()), capacityDim(),
                     DimVector::POS, arena.makeCell(cap)));
    if (decl.native)
      if (const auto r = varsRecord(arena, core, rec, "native", true))
        zigzag::expectWritten(
            arena.link(*r, dims().values, DimVector::POS,
                       arena.makeScalarCell(std::int64_t{1})));
    const std::string prevPrefix  = memberPrefix_;
    const auto prevUses           = usesTarget_;
    const OwnerFields prevFields  = memberFields_;
    const auto *const prevMethods = context.methods;
    memberPrefix_                 = name;
    usesTarget_                   = rec;
    memberFields_                 = memberFieldsOf(decl);
    // A skill's members call its own defs and what it uses, not the agent's.
    const auto ownMethods = methodsOf(decl);
    context.methods       = &ownMethods;
    for (const auto &member : decl.members) {
      if (member.kind == DeclKind::Field) {
        lowerFieldSlot(rec, member, decl.parameters, name);
        continue;
      }
      if (member.kind == DeclKind::Lifecycle) {
        if (!member.body) continue;
        // Same clause shape a handler carries — +d.grab/+d.spin heads
        // plus the +d.step spine when the body holds host verbs — so
        // install/uninstall replay it through the executor's ordinary
        // clause dispatch.
        Expr always;
        always.kind     = ExprKind::Unit;
        always.loc      = member.loc;
        const auto test = emitHead(
            member, always, decl.parameters,
            std::format("{}:{}:guard", label(name), member.name), Type{"()"});
        if (!test) {
          errors.push_back(test.error());
          continue;
        }
        const auto body = emitDeclHead(
            member, *member.body, decl.parameters,
            std::format("{}:{}:body", label(name), member.name), Type{"()"});
        if (!body) {
          errors.push_back(body.error());
          continue;
        }
        const auto clause = arena.makeCell();
        zigzag::expectWritten(arena.link(clause, dims().name, DimVector::POS,
                                         arena.makeCell(member.name)));
        zigzag::expectWritten(
            arena.link(clause, dims().grab, DimVector::POS, *test));
        zigzag::expectWritten(
            arena.link(clause, dims().spin, DimVector::POS, *body));
        if (bodyNeedsSpine(*member.body))
          emitSpine(member, clause, decl.parameters, member.name);
        if (const auto r = varsRecord(arena, core, rec, member.name, true))
          zigzag::expectWritten(
              arena.link(*r, dims().values, DimVector::POS, clause));
        continue;
      }
      // The calls of a capacity's method run the head that `install` finds, and
      // a body that is a spine has none.
      if (member.kind == DeclKind::Method && member.body &&
          bodyNeedsSpine(*member.body) &&
          std::ranges::any_of(capacitiesOf(program, decl.names),
                              [&](const Decl *capacity) {
                                return std::ranges::any_of(
                                    capacity->members, [&](const Decl &method) {
                                      return method.kind == DeclKind::Method &&
                                             method.name == member.name;
                                    });
                              }))
        image.unlowered.push_back(
            {member.kind,
             {DiagnosticCode::InvalidPosition,
              std::format("the skill's '{}' does what only a handler, a plan "
                          "or a def of the agent can do",
                          member.name),
              member.loc}});
      lowerDecl(member, insideAgent);
    }
    memberPrefix_   = prevPrefix;
    usesTarget_     = prevUses;
    memberFields_   = prevFields;
    context.methods = prevMethods;
    return;
  }
  case DeclKind::Behavior: {
    // §5.7: a behavior's program contributes its own ranks — its
    // handler clauses sit on a per-event table off the descriptor,
    // its plan clauses on a per-goal one, and dispatch merges them in
    // mount order rather than filing onto the shared symbols. The
    // descriptor mirrors the skill record's shape: params, fields as
    // init heads, qualified `B.m` methods.
    if (symbols.contains(name)) {
      refuse(decl, std::format("duplicate symbol '{}'", name));
      return;
    }
    const auto sym = mintSymbol(name);
    signatures.emplace(name, decl.parameters);
    const auto rec = arena.makeCell(name);
    zigzag::expectWritten(arena.link(sym, dims().values, DimVector::POS, rec));
    if (!decl.parameters.empty()) {
      const auto list = arena.makeCell("params");
      for (const auto &p : decl.parameters)
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, list, dims().step), dims().step,
                       DimVector::POS, arena.makeCell(p.name)));
      if (const auto r = varsRecord(arena, core, rec, "params", true))
        zigzag::expectWritten(
            arena.link(*r, dims().values, DimVector::POS, list));
    }
    const std::string prevPrefix  = memberPrefix_;
    const auto prevDesc           = behaviorDesc_;
    const auto prevUses           = usesTarget_;
    const OwnerFields prevFields  = memberFields_;
    const auto *const prevMethods = context.methods;
    memberPrefix_                 = name;
    behaviorDesc_                 = rec;
    usesTarget_                   = rec;
    memberFields_                 = memberFieldsOf(decl);
    // A behavior's members call its own defs and what it uses, not the
    // agent's.
    const auto ownMethods = methodsOf(decl);
    context.methods       = &ownMethods;
    for (const auto &member : decl.members) {
      if (member.kind == DeclKind::Field) {
        lowerFieldSlot(rec, member, decl.parameters, name);
        continue;
      }
      if (member.kind == DeclKind::Goal) {
        // §5.7's merge keys plan banks by goal name, so a behavior's
        // goal member declares the same shared symbol an agent goal
        // would. The tests are goal-owned like any other goal's: their
        // heads take the goal's own parameters, never the member walk's
        // `$owner`. One of the name that says the same needs no second
        // lowering, and one that says something else has no place to say it.
        if (const auto first = goals_.find(member.name);
            first != goals_.end() && !sameGoal(*first->second, member)) {
          refuse(member,
                 std::format("the goal '{}' is declared twice, with other "
                             "arguments, another kind or conditions of its "
                             "own; declare it once",
                             member.name));
          continue;
        }
        if (!symbols.contains(member.name)) {
          memberPrefix_ = {};
          memberFields_ = {};
          lowerDecl(member, insideAgent);
          memberPrefix_ = name;
          memberFields_ = memberFieldsOf(decl);
        }
        continue;
      }
      lowerDecl(member, insideAgent);
    }
    memberPrefix_   = prevPrefix;
    behaviorDesc_   = prevDesc;
    usesTarget_     = prevUses;
    memberFields_   = prevFields;
    context.methods = prevMethods;
    return;
  }
  case DeclKind::Plan: {
    if (!decl.target) {
      refuse(decl, std::format("plan '{}' names no goal", name));
      return;
    }
    if (!decl.body && decl.planArms.empty()) {
      refuse(decl, std::format("plan '{}' declares no body", name));
      return;
    }
    // A plan for an undeclared goal declares the goal implicitly —
    // clauseHost needs a symbol to hang the clause on either way.
    auto host = symbols.contains(*decl.target) ? symbols[*decl.target]
                                               : mintSymbol(*decl.target);
    // A behavior's plan files on its descriptor's per-goal table —
    // §5.7's mount-order merge — not the shared goal rank.
    if (behaviorDesc_)
      host = clauseTableChild(*behaviorDesc_, "plans", *decl.target);
    else if (insideAgent)
      mintHolder(host);
    const auto params = paramsOf(decl, *decl.target);
    // The header GoalPattern lowers to guard tests plus `?v`→parameter
    // renames: literals gate applicability as `param == lit` conjuncts,
    // `_` binds nothing, and complex patterns refuse until Track 4A's
    // full-pattern lowering lands. Renames apply after buildPlanArm so
    // an arm's own `?v` still shadows the header binding.
    std::vector<std::pair<std::string, std::string>> headerRenames;
    std::vector<ExprPtr> headerTests;
    if (decl.goalPattern && !decl.goalPattern->children.empty()) {
      const auto &args = decl.goalPattern->children;
      if (args.size() != params.size()) {
        refuse(decl,
               std::format("plan goal pattern has {} arguments for {} goal "
                           "parameters",
                           args.size(), params.size()));
        return;
      }
      bool badPattern = false;
      for (std::size_t i = 0; i < args.size(); ++i) {
        const auto &arg = *args[i];
        switch (arg.kind) {
        case ExprKind::LogicVariable:
          headerRenames.emplace_back(arg.text, params[i].name);
          break;
        // The parser reads a bare name in a goal pattern as a constructor
        // head. A lowercase one with no fields binds positionally, as `?v`
        // does: `plan p for Work(a, b, c)` names the goal's parameters.
        case ExprKind::CtorPattern:
          if (arg.children.empty() && !arg.text.empty() &&
              std::islower(static_cast<unsigned char>(arg.text.front()))) {
            headerRenames.emplace_back(arg.text, params[i].name);
            break;
          }
          badPattern = true;
          break;
        case ExprKind::WildcardPattern:
          break;
        case ExprKind::Integer:
        case ExprKind::Float:
        case ExprKind::String: {
          auto test     = std::make_unique<Expr>();
          test->kind    = ExprKind::Binary;
          test->text    = "==";
          test->loc     = arg.loc;
          auto subject  = std::make_unique<Expr>();
          subject->kind = ExprKind::Identifier;
          subject->text = params[i].name;
          subject->loc  = arg.loc;
          test->children.push_back(std::move(subject));
          test->children.push_back(cloneExpr(arg));
          headerTests.push_back(std::move(test));
          break;
        }
        default:
          badPattern = true;
          break;
        }
        if (badPattern) break;
      }
      if (badPattern) {
        refuse(decl, "plan goal patterns support variable, wildcard and "
                     "literal elements");
        return;
      }
    }
    const std::function<void(Expr &)> renameHeader = [&](Expr &expr) {
      if (expr.kind == ExprKind::Identifier)
        for (const auto &[from, to] : headerRenames)
          // One rewrite per identifier: without the break a rename
          // chain (?a→b, ?b→c on G(b,c)) would rewrite "a" twice.
          if (expr.text == from) {
            expr.text = to;
            break;
          }
      for (auto &child : expr.children)
        if (child) renameHeader(*child);
    };
    const auto headerGuard = [&]() {
      std::vector<ExprPtr> conjuncts;
      for (const auto &test : headerTests)
        conjuncts.push_back(cloneExpr(*test));
      ExprPtr out;
      for (auto &t : conjuncts) {
        if (!out) {
          out = std::move(t);
          continue;
        }
        auto both  = std::make_unique<Expr>();
        both->kind = ExprKind::Binary;
        both->text = "&";
        both->loc  = out->loc;
        both->children.push_back(std::move(out));
        both->children.push_back(std::move(t));
        out = std::move(both);
      }
      return out;
    };
    const auto withHeaderTests = [&](ExprPtr guard) {
      auto tests = headerGuard();
      if (!tests) return guard;
      if (!guard) return tests;
      auto both  = std::make_unique<Expr>();
      both->kind = ExprKind::Binary;
      both->text = "&";
      both->loc  = tests->loc;
      both->children.push_back(std::move(tests));
      both->children.push_back(std::move(guard));
      return both;
    };
    if (decl.planArms.empty()) {
      auto bodyDecl = cloneDecl(decl);
      if (bodyDecl.guard) renameHeader(*bodyDecl.guard);
      if (bodyDecl.body) renameHeader(*bodyDecl.body);
      bodyDecl.guard = withHeaderTests(std::move(bodyDecl.guard));
      lowerClauseBody(bodyDecl, host, params, name);
      return;
    }
    // A multi-arm plan is M sequential clauses on the goal's clause rank:
    // the first keeps the plan's own name (planNamed resolves it), the
    // rest are `Name$k`. Each arm's pattern and guard become the clause's
    // guard head so selection stays a pure Boolean test per clause.
    std::size_t ordinal = 0;
    for (const auto &arm : decl.planArms) {
      ++ordinal;
      auto &armDecl = synthesizedArms_.emplace_back(cloneDecl(decl));
      armDecl.planArms.clear();
      armDecl.guard = nullptr;
      armDecl.body  = nullptr;
      if (const auto problem = buildPlanArm(arm, params, armDecl)) {
        refuse(decl, *problem);
        continue;
      }
      if (armDecl.guard) renameHeader(*armDecl.guard);
      if (armDecl.body) renameHeader(*armDecl.body);
      armDecl.guard = withHeaderTests(std::move(armDecl.guard));
      lowerClauseBody(armDecl, host, params,
                      ordinal == 1 ? name
                                   : std::format("{}${}", name, ordinal));
    }
    return;
  }
  case DeclKind::Handler: {
    if (decl.trigger && decl.trigger->kind != ExprKind::Identifier) {
      // §belief triggers: 'on +p(...)'/'on -p(...)' fire when a fact
      // matching the trigger's term asserts/retracts. The clause
      // files on a "beliefHandlers" table keyed sign+predicate —
      // agent-level on the agent cell, instance-scoped on a behavior
      // descriptor — and the marshaled pattern rides the clause's
      // `pattern` field so believe/forget's stage walk unifies it
      // against each candidate fact.
      if (!decl.body) {
        refuse(decl, std::format("handler 'on {}' declares no body", name));
        return;
      }
      const auto &trigger = *decl.trigger;
      const auto key      = name + trigger.text;
      const auto host =
          behaviorDesc_
              ? clauseTableChild(*behaviorDesc_, "beliefHandlers", key)
              : clauseTableChild(zigzag::toWire(memberAgent()),
                                 "beliefHandlers", key);
      // The variable names are the handler's parameters in first-appearance
      // order — the stage walk's bindings append in the same walk, and
      // `?_` stays a wildcard, never a binding. Each parameter takes
      // the type the predicate (or a record field inside the pattern)
      // declares at its position — the head's params must stay inside
      // the fragment's scalar lowering subset.
      const auto *predicate = [&]() -> const Decl * {
        for (const auto &decl : program.declarations)
          if (decl.kind == DeclKind::Predicate && decl.name == trigger.text)
            return &decl;
        return nullptr;
      }();
      std::vector<Parameter> params;
      std::set<std::string> captured;
      const std::function<void(const Expr &, const Type &)> collect =
          [&](const Expr &expr, const Type &expected) {
            if (expr.kind == ExprKind::LogicVariable) {
              std::string var{expr.text};
              if (var != "_" && captured.insert(var).second)
                params.push_back(
                    Parameter{.name = std::move(var), .type = expected});
              return;
            }
            if (expr.kind == ExprKind::Record) {
              const auto *record = [&]() -> const Decl * {
                for (const auto &decl : program.declarations)
                  if (decl.kind == DeclKind::Record && decl.name == expr.text)
                    return &decl;
                return nullptr;
              }();
              for (std::size_t f = 0; f < expr.children.size(); ++f) {
                const Type *field = nullptr;
                if (record && f < expr.names.size())
                  for (const auto &param : record->parameters)
                    if (param.name == expr.names[f]) field = &param.type;
                if (field) collect(*expr.children[f], *field);
              }
            }
          };
      for (std::size_t i = 0; i < trigger.children.size(); ++i) {
        const auto *expected = predicate && i < predicate->parameters.size()
                                   ? &predicate->parameters[i].type
                                   : nullptr;
        if (expected) collect(*trigger.children[i], *expected);
      }
      const auto n = ++clauseCounts[host];
      const auto clauseName =
          n == 1 ? std::format("on:{}", key) : std::format("on:{}#{}", key, n);
      const auto clause = lowerClauseBody(decl, host, params, clauseName);
      if (!clause) return;
      auto pattern = marshalPattern(trigger);
      if (!pattern) {
        errors.push_back(pattern.error());
        return;
      }
      if (const auto rec = varsRecord(arena, core, *clause, "pattern", true))
        zigzag::expectWritten(arena.link(*rec, dims().values, DimVector::POS,
                                         refCell(arena, core, *pattern)));
      return;
    }
    if (!decl.body) {
      refuse(decl, std::format("handler 'on {}' declares no body", name));
      return;
    }
    // 'on Tick' declares Tick when no event decl did.
    auto host = symbols.contains(name) ? symbols[name] : mintSymbol(name);
    // The behavior's handler files on its descriptor's per-event
    // table — dispatch merges instance ranks at run time.
    if (behaviorDesc_)
      host = clauseTableChild(*behaviorDesc_, "handlers", name);
    else if (insideAgent)
      mintHolder(host);
    const auto n = ++clauseCounts[host];
    const auto clause =
        n == 1 ? std::format("on:{}", name) : std::format("on:{}#{}", name, n);
    auto params = paramsOf(decl, name);
    // The event term itself binds for field access: the checker scopes
    // `occurrence` (always) and the `as` alias under the event's type —
    // at descriptor level both are Cell ref-boxes dispatch fills with
    // int64(payload-term). The Cell type-text is eventArgs's cue to
    // bind the term rather than a missing payload field. A declared
    // field already carrying the name wins — the field param binds it.
    const auto named = [&](std::string_view want) {
      for (const auto &p : params)
        if (p.name == want) return true;
      return false;
    };
    if (!named("occurrence"))
      params.push_back(Parameter{.name = "occurrence", .type = Type{"Cell"}});
    if (decl.binding && !named(*decl.binding))
      params.push_back(Parameter{.name = *decl.binding, .type = Type{"Cell"}});
    if ((decl.guard && reads(*decl.guard, kEventDetails)) ||
        reads(*decl.body, kEventDetails))
      params.push_back(
          Parameter{.name = std::string{kEventDetails}, .type = Type{"Cell"}});
    lowerClauseBody(decl, host, params, clause);
    return;
  }
  case DeclKind::Field: {
    if (!insideAgent) {
      // Module-scope vars are a different bank — nothing mints for a
      // member-less field outside the agent.
      image.stubbed.push_back(name);
      image.unlowered.push_back(
          {decl.kind,
           {DiagnosticCode::InvalidDeclaration,
            std::format("the field '{}' is outside an agent", name),
            decl.loc}});
      return;
    }
    // The agent's state slot: a vars record whose +d.values child is
    // the value-holder the bindings table names state-side — a member
    // fragment's Value op reads and writes the holder's content at
    // run time, so `x :=` lands in the durable record, never a
    // compile-time snapshot. A computed starting value is not here: the
    // agent's creation, or the first def that reads it, writes it
    // (desugar's kStartFields).
    const auto rec =
        varsRecord(arena, core, zigzag::toWire(memberAgent()), name, true);
    if (!rec) {
      refuse(decl, std::format("var '{}' record could not mint", name));
      return;
    }
    const auto holder = arena.makeCell();
    zigzag::expectWritten(
        arena.link(*rec, dims().values, DimVector::POS, holder));
    // The d.var-slot mark says this is a declared slot rather than a
    // repointable value cell: the `x := verb` hoists write through a
    // marked holder instead of swapping the record's +d.values edge —
    // a repoint would orphan the cell the fragment bindings resolved.
    marks().markVarSlot(arena, holder);
    if (decl.initializer) {
      const auto &init = *decl.initializer;
      switch (init.kind) {
      case ExprKind::Integer:
      case ExprKind::Float:
      case ExprKind::Unary:
        if (const auto number = literalNumber(init))
          core.writeValue(holder, 0, std::nullopt, *number);
        break;
      case ExprKind::String:
        core.writeValue(holder, 0, std::nullopt, CellValue{init.text});
        break;
      case ExprKind::None:
        // The place starts empty: it holds the absence marker, which a
        // read tells with IsAbsent and fails on.
        core.writeValue(holder, 0, std::nullopt,
                        CellValue{zigzag::vortex::Absent{}});
        break;
      case ExprKind::Call:
        // agent_cell(), the one call that desugar leaves here.
        if (const auto agent = memberAgent())
          core.writeValue(holder, 0, std::nullopt,
                          CellValue{zigzag::vortex::CellReference{*agent}});
        break;
      case ExprKind::Static:
        // §5.5's staged seed: the operand defers to the member-walk
        // drain, so `var v := static(helper())` sees every `def`
        // head's linked symbol. The holder is the placeholder the
        // drain restates in place — the record's +d.values edge and
        // the binding already name it.
        pendingStatics.push_back(
            PendingStatic{.expr    = &init,
                          .target  = holder,
                          .type    = decl.result.value_or(Type{"<any>"}),
                          .methods = context.methods,
                          .closed  = {}});
        break;
      default:
        refuse(decl, std::format("the field '{}' has no starting value that "
                                 "can be kept",
                                 name));
        break;
      }
    }
    bindings.emplace(
        name, CompilerBinding{holder, placeType(decl).value_or(Type{"<any>"}),
                              /*stateSide=*/true});
    return;
  }
  default:
    refuse(decl, std::format("declaration kind unlowered: '{}'", name));
    return;
  }
}

/// The checker's catalogs, not modules: an import of one adds no callee.
bool isCatalogImport(const std::string_view path) {
  return path == "std:agent" || path == "std:goal" || path == "std:meta" ||
         path == "std:opcode";
}

/// What an agent takes an export that publishes no signature for: any values
/// in, and an Int or nothing back.
zigzag::vortex::abi::Signature intAnswer(const std::size_t arity) {
  using zigzag::vortex::abi::SignatureType;
  return {.parameters =
              std::vector<zigzag::vortex::abi::SignatureParameter>(arity),
          .answer = {.kind = SignatureType::Kind::Int, .name = {}, .parts = {}},
          .count  = zigzag::vortex::abi::AnswerCount::AtMostOne};
}

/// What the export @p target publishes. A predicate declares one arity's types,
/// so with several of its name a call goes by the arguments alone.
std::optional<zigzag::vortex::abi::Signature>
published(const zigzag::vortex::abi::ImportTarget &target) {
  return target.link.predicate()
             ? zigzag::vortex::abi::declaredSignature(target)
             : target.signature;
}

/// The callee of an imported name. A call takes one answer, typed: under the
/// signature the import wrote, or else the one the export publishes.
zigzag::vortex::abi::Result<zigzag::vortex::abi::BoundImport>
importTarget(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
             const std::string &path, zigzag::vortex::abi::ImportedName symbol,
             const std::string &caller) {
  if (symbol.signature.empty()) {
    const auto found = zigzag::vortex::abi::findImportTarget(
        vm, path, zigzag::vortex::abi::ExportKey{symbol.name}, caller);
    if (!found) return std::unexpected(found.error());
    const auto &link = found->link;
    if (callsLazily(core, *found)) {
      auto target = *found;
      target.signature.reset();
      return zigzag::vortex::abi::BoundImport{.target       = std::move(target),
                                              .instructions = {},
                                              .holder       = std::nullopt,
                                              .id           = {},
                                              .key          = {}};
    }
    if (const auto signature = published(*found))
      symbol.signature = zigzag::vortex::abi::signatureText(*signature);
    else if (!link.predicate() && !link.variadic &&
             link.minFormals == link.maxFormals)
      // The checker types such a call an Int, so an answer that is none stops
      // the turn and says so.
      symbol.signature =
          zigzag::vortex::abi::signatureText(intAnswer(link.maxFormals));
  }
  return zigzag::vortex::abi::bindImport(
      core, vm,
      {.path           = path,
       .imported       = std::move(symbol),
       .building       = true,
       .mode           = zigzag::vortex::abi::AnswerMode::Keep,
       .cellForOne     = true,
       .listForSeveral = true,
       .caller         = caller});
}

/// An export the checker types by @p signature.
ImportedExport signedExport(zigzag::vortex::abi::Signature signature,
                            const bool predicate, const bool pure) {
  return {.parameters =
              std::vector<Type>(signature.parameters.size(), Type{"Any", {}}),
          .result       = Type{"Any", {}},
          .pure         = pure,
          .predicate    = predicate,
          .otherArities = {},
          .signature    = std::move(signature)};
}

/// Whether the module current at @p path exports @p name as something nothing
/// calls.
bool exportsData(const zigzag::vortex::VortexVM &vm, const std::string &path,
                 const std::string &name) {
  namespace abi   = zigzag::vortex::abi;
  const auto dims = abi::findModuleDimensions(vm.core());
  const auto module =
      dims ? abi::findModuleByPath(vm.core(), path) : std::optional<CellRef>{};
  if (!module) return false;
  const auto info = abi::readModuleInfo(vm, *dims, *module);
  return info && std::ranges::any_of(info->exports, [&](const auto &each) {
           return each.key == abi::ExportKey{name} &&
                  each.kind == abi::SymbolKind::Data;
         });
}

} // namespace

zigzag::vortex::abi::Signature
publishedSignature(const std::span<const Type> parameters,
                   const std::optional<Type> &result) {
  zigzag::vortex::abi::Signature out;
  for (const auto &type : parameters)
    out.parameters.push_back({.type = publishedType(type), .several = false});
  if (!result) {
    out.count = zigzag::vortex::abi::AnswerCount::Any;
  } else {
    // A def's answer count is `One` unless it has no result, which is `Any`.
    // An empty-or-value answer is an emptiable place in VAgent, not an Opt
    // type: import signatures write that case with `?`, and no VAgent
    // declaration publishes one here.
    out.answer = publishedType(*result);
  }
  return out;
}

void finishImage(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
                 LoweredImage &image) {
  // The Initializer's graph (module.hpp): one status op and its Halt. An
  // agent's creation runs in its first turn, where the executor interprets
  // the $create steps the VM cannot run, so the ABI initializer only
  // reports that the image is whole.
  auto &arena       = core.arena();
  const auto truth  = arena.makeScalarCell(true);
  const auto status = arena.makeScalarCell(false);
  image.initializer = vm.mintOpcode(OpcodeKind::Eq, "vagent:init");
  core.bindInput(image.initializer, truth);
  core.bindInput(image.initializer, truth);
  core.bindOutput(image.initializer, status);
  const auto halt = vm.mintOpcode(OpcodeKind::Halt, "vagent:init-halt");
  zigzag::expectWritten(
      arena.link(image.initializer, core.dims().spin, DimVector::POS, halt));
  image.ops.push_back(image.initializer);
  image.ops.push_back(halt);
  // The op record genesis (b) re-registers from rides the declaration
  // table, so it is a module cell: an instance image carries its own
  // record, naming the image's ops (module.hpp). By reference: the
  // registration's home record links the image record directly, and a
  // cell has one -d.values end.
  image.imageRecord = writeProgramImage(core, image.ops);
  if (const auto rec =
          varsRecord(arena, core, image.declarations, "imageRecord", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     refCell(arena, core, image.imageRecord)));
}

ImportResolver moduleImports(const zigzag::vortex::VortexVM &vm) {
  return [&vm](const std::string_view path,
               const zigzag::vortex::abi::ImportedName &imported)
             -> std::expected<ImportedExport, std::string> {
    const auto &key = imported.name;
    auto shared     = sharedDeclarations(vm.core(), std::string{path}, key);
    if (!shared) return std::unexpected(shared.error());
    if (!shared->empty()) {
      if (imported.local != key || !imported.signature.empty())
        return std::unexpected(
            std::format("{} is a declaration, which keeps its name and its "
                        "types; import it as {} alone",
                        key, key));
      ImportedExport out;
      out.declarations = std::move(*shared);
      return out;
    }
    auto target = zigzag::vortex::abi::findImportTarget(
        vm, std::string{path}, zigzag::vortex::abi::ExportKey{key},
        "this agent");
    if (!target)
      return std::unexpected(
          exportsData(vm, std::string{path}, key)
              ? std::format("{} is no 'def'; of the other declarations, "
                            "events, records, predicates, questions and "
                            "capacities can be imported",
                            key)
              : target.error().message);
    if (!imported.signature.empty()) {
      auto signature = zigzag::vortex::abi::parseSignature(imported.signature);
      if (!signature) return std::unexpected(signature.error());
      // A predicate whose answer the signature leaves out is called as a
      // function.
      const auto count = signature->parameters.size();
      const bool predicate =
          target->link.predicate() &&
          target->forArguments(count).link.minFormals == count;
      return signedExport(*std::move(signature), predicate,
                          foreignSignature(vm.core(), *target).pure);
    }
    if (auto signature = published(*target);
        signature && !callsLazily(vm.core(), *target))
      return signedExport(*std::move(signature), false,
                          foreignSignature(vm.core(), *target).pure);
    const auto &link = target->link;
    if (link.variadic || link.minFormals != link.maxFormals)
      return std::unexpected(
          std::format("{} takes {} to {}{} arguments; an agent calls an "
                      "export of one arity",
                      key, link.minFormals, link.maxFormals,
                      link.variadic ? " or more" : ""));
    auto signature = foreignSignature(vm.core(), *target);
    ImportedExport exported{.parameters = std::move(signature.parameters),
                            .result     = std::move(signature.result),
                            .pure       = signature.pure,
                            .sameAs     = signature.sameAs,
                            .predicate  = link.predicate()};
    for (const auto &overload : target->overloads)
      exported.otherArities.push_back(overload.link.maxFormals);
    return exported;
  };
}

std::expected<LoweredImage, std::vector<Diagnostic>>
lowerProgram(const Program &source, zigzag::vortex::VortexCore &core,
             zigzag::vortex::VortexVM &vm, ScalarCompilerLimits limits,
             Expansion *expansion, const FragmentInfoMap *fragmentInfo) {
  const auto program = desugar(source);
  Lowerer lowerer{core, vm, std::move(limits), program};
  if (expansion) {
    // Expand's literal records and metas move into the synthesized
    // tables — records own their bodies, and the key spaces are
    // disjoint: a literal keys on its own loc + fragment ordinal, a
    // head keys on the decl's loc plus the lowering ordinal.
    // `captures` stays a read-only pointer for the whole walk.
    auto moveRange = [](auto &into, auto &from) {
      into.insert(std::make_move_iterator(from.begin()),
                  std::make_move_iterator(from.end()));
    };
    moveRange(lowerer.fragments, expansion->fragments);
    moveRange(lowerer.metas, expansion->fragmentMeta);
    lowerer.context.captures = &expansion->captures;
  }
  if (fragmentInfo)
    lowerer.infos.insert(fragmentInfo->begin(), fragmentInfo->end());
  lowerer.readsTemplates_ =
      std::ranges::any_of(
          program.imports,
          [](const Import &imported) { return imported.path == "std:meta"; }) &&
      (std::ranges::any_of(
           program.declarations,
           [](const Decl &decl) { return declReadsTemplates(decl); }) ||
       std::ranges::any_of(lowerer.fragments, [](const auto &entry) {
         return exprReadsTemplates(entry.second.body.body.get());
       }));
  lowerer.image.programRoot = core.home();
  lowerer.image.path = program.module.value_or(std::string{kUnnamedModulePath});
  lowerer.image.declarations = core.arena().makeCell(lowerer.image.path);
  lowerer.image.ownModule    = lowerer.image.declarations;
  (void)declarationDim(core);
  for (const auto &imported : program.imports) {
    lowerer.image.imports.push_back(imported.path);
    if (isCatalogImport(imported.path)) continue;
    // A module import (OAF-23): each name a callee on this core, linked to
    // the module's dependency when the image is built.
    for (const auto &symbol : imported.symbols) {
      const auto &key = symbol.local;
      auto target =
          importTarget(core, vm, imported.path, symbol, lowerer.image.path);
      if (!target) {
        lowerer.errors.push_back(
            Diagnostic{DiagnosticCode::InvalidDeclaration,
                       std::format("import of '{}' from '{}': {}", key,
                                   imported.path, target.error().message),
                       imported.loc});
        continue;
      }
      for (const CellRef op : target->instructions)
        lowerer.compiler.recordProgramOp(op);
      if (target->holder)
        lowerer.image.linkSites.push_back(
            {.holder = *target->holder, .id = target->id, .key = target->key});
      lowerer.imports.insert_or_assign(key, std::move(target->target));
    }
  }
  if (!lowerer.errors.empty())
    return std::unexpected(std::move(lowerer.errors));
  ensureR1AstVocabulary(core.arena(), core, lowerer.image.programRoot);
  if (auto boot = ensureBootstrapPair(core, vm, lowerer.image.programRoot);
      boot) {
    lowerer.image.heads.push_back(boot->writer);
    lowerer.image.heads.push_back(boot->linker);
  }
  for (const auto &decl : program.declarations) lowerer.lowerDecl(decl, false);
  lowerer.lowerWaitingGoals();
  // §5.5's deferred evals run once the walk ends: every member `def`
  // head carries its body by then, so `static` calls and
  // `var` seeds evaluate order-independently against the full image.
  // The body of each `lazy e` needs the whole program too: the cells of every
  // def it reaches are its frame's.
  if (lowerer.errors.empty())
    if (auto made = lowerer.compiler.finishFunctions(lowerer.pendingFunctions);
        !made)
      lowerer.errors.push_back(std::move(made.error()));
  if (lowerer.errors.empty())
    if (auto done = lowerer.compiler.finishDelays(lowerer.pendingDelays); !done)
      lowerer.errors.push_back(std::move(done.error()));
  if (lowerer.errors.empty())
    if (auto drained = lowerer.compiler.drainStatics(lowerer.context); !drained)
      lowerer.errors = std::move(drained.error());
  if (!lowerer.errors.empty())
    return std::unexpected(std::move(lowerer.errors));
  auto &image = lowerer.image;
  for (const auto &decl : source.declarations)
    if (isShared(decl.kind))
      if (const auto cells = declarationCells(core, decl))
        image.shared.emplace(decl.name, *cells);
  image.ops     = lowerer.compiler.programOps();
  image.methods = std::move(lowerer.exportedMethods);
  for (const auto &decl : program.declarations)
    for (const auto &member : decl.members)
      if (decl.kind == DeclKind::Agent && member.kind == DeclKind::Method)
        image.signatures.emplace(
            member.name,
            publishedSignature(member.parameters |
                                   std::views::transform(&Parameter::type) |
                                   std::ranges::to<std::vector>(),
                               member.result));
  finishImage(core, vm, image);
  return std::move(lowerer.image);
}

} // namespace xanadu::vagent
