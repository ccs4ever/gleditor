#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/foreign_types.hpp"

#include <bit>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <string_view>
#include <utility>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vagent/ast_clone.hpp"
#include "common/xanadu/vagent/desugar.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/marshal.hpp"
#include "common/xanadu/vagent/meta.hpp"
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
using zigzag::noCell;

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
  FragmentContext context;
  // §5.5's deferred-eval sink — `static` operands (and `var`
  // initializers that are `static`) record here and evaluate once
  // after the member walk, when every `def` head is linked.
  std::vector<PendingStatic> pendingStatics;
  std::vector<PendingDelay> pendingDelays;
  std::vector<PendingFunction> pendingFunctions;
  std::uint64_t ordinal{0};

  // Name-keyed indexes gathered during the walk: module symbols (so a
  // plan/on host lookup is a find, not a rank scan) and the declared
  // parameter lists plans/handlers inherit their head signatures from.
  // `methods` is the member-`def` callsite table — heads mint in the
  // member pre-pass so a caller lowered before its callee binds the
  // callee's head directly.
  std::map<std::string, CellRef, std::less<>> symbols;
  std::map<std::string, std::vector<Parameter>, std::less<>> signatures;
  std::map<std::string, MethodTarget, std::less<>> methods;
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
           Type result, std::optional<CellRef> presetHead = std::nullopt) {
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
    infos.emplace(key, FragmentInfo{.result      = std::move(result),
                                    .pure        = false,
                                    .closed      = true,
                                    .arity       = effective.size(),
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
               Type result, bool stubIsBoolean,
               std::optional<CellRef> presetHead = std::nullopt) {
    const auto head =
        emitHead(decl, body, params, label, Type{result}, presetHead);
    if (head) return head;
    // A pure body that refused emission is a gap, not the designed
    // spine-shadow — host-verb bodies stub by design (+d.step carries
    // them), so only the gap case joins the image's degraded audit.
    if (!bodyHasHostVerb(body)) image.stubbed.push_back(decl.name);
    // Only a clause has a spine to carry them.
    if (!bodyHasHostVerb(body) || decl.kind == DeclKind::Method ||
        decl.kind == DeclKind::Answer)
      image.unlowered.push_back(
          {.in    = decl.kind,
           .why   = decl.name == kStartFields ? fieldError(body, head.error())
                                              : head.error(),
           .inDef = decl.kind == DeclKind::Method &&
                    (decl.name != kStartFields || defsStartFields_)});
    Expr stub;
    stub.kind = stubIsBoolean ? ExprKind::Boolean : ExprKind::Unit;
    stub.text = stubIsBoolean ? "true" : "";
    stub.loc  = decl.loc;
    return emitHead(decl, stub, params, label, std::move(result), presetHead);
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
            MethodTarget target{.head   = noCell,
                                .result = method.result.value_or(Type{"()"}),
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
    markCallsOut(owner.members, out);
    markChanges(owner.members, out);
    return out;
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
        if (method != methods.end() && (method->second.frame != noCell ||
                                        !method->second.effectOf.empty()))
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

  // The host verb a statement lowers to — the statement itself, or
  // the verb hoisted out of `x := <verb>` / `let x := <verb>`. The
  // two callers (the spine gate and the emitter) must agree on this
  // or a bound verb lowers as dead scalar code.
  const Expr *hostVerbOf(const Expr &stmt) const {
    const auto isVerb = [&](const Expr &expr) {
      return isHostVerb(expr.kind) || effectOf(expr) != nullptr;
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
  std::expected<CellRef, Diagnostic> marshalTerm(const Expr &expr) {
    return marshalTermExpr(arena, core, expr);
  }

  // marshalTerm's pattern form: LogicVariable arguments marshal as Vlog
  // variable cells — MetaRuntime::match unifies them. Used for
  // `believes`-shaped goal conditions, which the scalar emitter cannot lower
  // and emitDeclHead would otherwise stub to a vacuous `true`.
  std::expected<CellRef, Diagnostic> marshalPattern(const Expr &expr) {
    return marshalPatternExpr(arena, core, expr);
  }

  // A goal-call argument: literals keep their type (marshalTerm's
  // text-cells convention would make "4" and 4 indistinguishable to a
  // bound param), a nested Call marshals functor + args like a Term —
  // the bound value is the term's ref. Anything else (identifiers,
  // operators) has no value the marshal can name and refuses loudly.
  std::expected<CellRef, Diagnostic> marshalArg(const Expr &expr) {
    switch (expr.kind) {
    case ExprKind::Integer:
    case ExprKind::Float:
      if (const auto number = literalNumber(expr))
        return zigzag::vortex::makeValueCell(arena, *number);
      return std::unexpected(notLiteral(expr));
    case ExprKind::Boolean:
      return arena.makeScalarCell(expr.text == "true");
    case ExprKind::String:
      return arena.makeCell(expr.text);
    case ExprKind::Term:
      return marshalTerm(expr);
    case ExprKind::Call: {
      if (expr.children.empty() ||
          expr.children.front()->kind != ExprKind::Identifier)
        return std::unexpected(
            Diagnostic{DiagnosticCode::InvalidPosition,
                       "goal-call argument is not a named call", expr.loc});
      std::vector<CellRef> args;
      for (std::size_t i = 1; i < expr.children.size(); ++i) {
        auto arg = marshalArg(*expr.children[i]);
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
  std::expected<CellRef, Diagnostic> marshalGoalCall(const Expr &call) {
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
      auto arg = marshalArg(*call.children[i]);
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
  std::expected<CellRef, Diagnostic> marshalCallPayload(const Expr &call) {
    if (call.children.empty() ||
        call.children.front()->kind != ExprKind::Identifier)
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                        "operand is not a named call",
                                        call.loc});
    std::vector<CellRef> args;
    for (std::size_t i = 1; i < call.children.size(); ++i) {
      auto arg = marshalArg(*call.children[i]);
      if (!arg) return std::unexpected(arg.error());
      args.push_back(*arg);
    }
    return core.vlog().makeTerm(call.children.front()->text, args);
  }

  std::expected<CellRef, Diagnostic>
  mintHostStep(const Expr &expr, const Decl &decl,
               const std::vector<Parameter> &params,
               std::string_view clauseName) {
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
        auto term = marshalTerm(*expr.children[1]);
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
      CellRef elseHead = noCell;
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
        auto arg = marshalTerm(*call.children[i]);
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
      if (elseHead != noCell) field("else", refCell(arena, core, elseHead));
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
      const auto payload = marshalCallPayload(*expr.children.front());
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
      CellRef elseHead = noCell;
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
      const auto goalTerm = marshalGoalCall(*expr.children.front());
      if (!goalTerm) return std::unexpected(goalTerm.error());
      field("goal", *goalTerm);
      if (expr.recipients) field("peer", peerCell(expr.recipients->text));
      if (expr.deadline)
        field("deadline", arena.makeScalarCell(static_cast<std::int64_t>(
                              std::stoll(expr.deadline->text))));
      if (elseHead != noCell) field("else", refCell(arena, core, elseHead));
      return step;
    }

    // await marshals its own fields before the generic term path —
    // AwaitEvent carries no children at all (name in `text`, binding
    // in `binding`), and `within`'s deadline must be a literal so the
    // runtime can hold blocked_until as a plain scalar.
    if (expr.kind == ExprKind::AwaitEvent || expr.kind == ExprKind::AwaitTerm) {
      // The `[guard]` is a wake filter: it mints a Bool head whose
      // params are the clause's plus the `as` binding (a Cell ref-box
      // the runtime fills with the delivered payload term — `r.job`
      // reaches it through #FIND like an `on` alias). A guard-false
      // percept leaves the intention parked for the next match.
      CellRef guardHead = noCell;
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
                             Type{"Bool"});
        if (!head) return std::unexpected(head.error());
        guardHead = *head;
      }
      CellRef elseHead = noCell;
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
        // fields it waits on, and the fact or percept may carry more.
        auto term = marshalPattern(*expr.children.front());
        if (!term) return std::unexpected(term.error());
        field("event", *term);
      }
      field("deadline", arena.makeScalarCell(static_cast<std::int64_t>(
                            std::stoll(expr.deadline->text))));
      if (guardHead != noCell) field("guard", refCell(arena, core, guardHead));
      if (elseHead != noCell) field("else", refCell(arena, core, elseHead));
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
      const auto goalTerm = marshalGoalCall(*expr.children.front());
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
      CellRef held{noCell};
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
      if (!eventName && held == noCell)
        return std::unexpected(Diagnostic{DiagnosticCode::InvalidPosition,
                                          "emit's operand is not an event "
                                          "value",
                                          expr.loc});
      // Field-carrying payload: values marshal as Vlog arguments
      // (the term-cell convention), each labeled +d.name with its
      // record field name — textOf(payload) still reads the event
      // name for drain and await matching.
      CellRef payload = noCell;
      if (record) {
        auto marshaled = marshalTerm(*record);
        if (!marshaled) return std::unexpected(marshaled.error());
        payload = *marshaled;
      } else if (eventName) {
        payload = arena.makeCell(*eventName);
      }
      if (const auto rec = varsRecord(
              arena, core, step, held != noCell ? "value" : "payload", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS,
                       held != noCell ? refCell(arena, core, held) : payload));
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

    auto term = marshalTerm(*expr.children.front());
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
  CellRef behaviorDesc_{noCell};
  CellRef usesTarget_{noCell};
  std::vector<CellRef> creationSteps_;
  // Whether a def of the agent reads a field with a computed starting value.
  bool defsStartFields_{false};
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
        fields.emplace(member.name, *member.result);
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
    if (capacityDim_ == zigzag::noCell)
      capacityDim_ = core.findOrMintDimension("d.capacity");
    return capacityDim_;
  }
  DimRef capacityDim_{zigzag::noCell};
  DimRef usesDim() {
    if (usesDim_ == zigzag::noCell)
      usesDim_ = core.findOrMintDimension("d.uses");
    return usesDim_;
  }
  DimRef usesDim_{zigzag::noCell};

  // Split the body at host-verb statements: each run of ordinary
  // statements lowers to one fragment segment, each verb to a host
  // step, and the sequence lands on clause +d.step — the spine the
  // executor walks (§3.5's resumable-graph shape; the $step resume
  // index itself is M4's intention machinery). `+d.spin` keeps a
  // descriptor-bearing head on top for signatureOf.
  void emitSpine(const Decl &decl, CellRef clause,
                 const std::vector<Parameter> &params,
                 std::string_view clauseName) {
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
    const auto flushRun = [&]() {
      if (run.empty()) return;
      Expr segment;
      segment.kind = ExprKind::Block;
      segment.loc  = decl.loc;
      for (const auto *stmt : run) segment.children.push_back(cloneExpr(*stmt));
      run.clear();
      auto head =
          emitDeclHead(decl, segment, params,
                       std::format("{}:seg{}", label(clauseName), member),
                       Type{"()"}, false);
      if (head) {
        linkMember(*head);
      } else {
        errors.push_back(head.error());
      }
    };

    for (const auto *stmt : statements) {
      // Expression-position verbs hoist: `x := adopt G()` and
      // `let x := ask ...` mint the verb's own host step plus a
      // `result` field naming the bound var — the value lands on the
      // agent's vars record at run time, durable like any other
      // agent state.
      const Expr *verbStmt = hostVerbOf(*stmt);
      std::string bound;
      if (verbStmt != stmt) {
        bound = stmt->kind == ExprKind::Binary ? stmt->children[0]->text
                                               : stmt->text;
      }
      if (verbStmt) {
        flushRun();
        auto step = mintHostStep(*verbStmt, decl, params, clauseName);
        if (step && !bound.empty())
          if (const auto rec = varsRecord(arena, core, *step, "result", true))
            zigzag::expectWritten(arena.link(
                *rec, dims().values, DimVector::POS, arena.makeCell(bound)));
        if (step) {
          linkMember(*step);
          continue;
        }
        // A host verb whose args don't marshal (field-carrying emits,
        // variable-bearing terms) degrades to a stub segment — M0's
        // refused-body semantics at member granularity: the spine and
        // its named head land, only the graph is empty.
        Expr stub;
        stub.kind = ExprKind::Unit;
        stub.loc  = stmt->loc;
        auto head =
            emitDeclHead(decl, stub, params,
                         std::format("{}:seg{}", label(clauseName), member),
                         Type{"()"}, false);
        if (head) {
          linkMember(*head);
          image.unlowered.push_back({decl.kind, step.error()});
        } else {
          errors.push_back(step.error());
        }
      } else {
        run.push_back(stmt);
      }
    }
    flushRun();
  }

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

  // +d.holder marks a symbol's owning agent — but as *content*, not a
  // live edge: one link per cell per dimension is the pairing the
  // arena maintains, so N symbols pointing +d.holder at one agent
  // would evict each other off the agent's single -d.holder slot. The
  // edge lands on a fresh reference cell naming the agent, which keeps
  // ownership symbol-side and single-edge-safe.
  void mintHolder(CellRef sym) {
    if (arena.linked(sym, holderDim(), Posward)) return;
    zigzag::expectWritten(arena.link(sym, holderDim(), DimVector::POS,
                                     refCell(arena, core, image.agentCell)));
  }
  DimRef holderDim() {
    if (holderDim_ == zigzag::noCell)
      holderDim_ = core.findOrMintDimension("d.holder");
    return holderDim_;
  }
  DimRef holderDim_{zigzag::noCell};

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
  CellRef lowerClauseBody(const Decl &decl, CellRef host,
                          const std::vector<Parameter> &params,
                          std::string_view clauseName);
  void lowerFieldSlot(CellRef descriptor, const Decl &member,
                      const std::vector<Parameter> &ownerParams,
                      std::string_view ownerName);
  CellRef clauseTableChild(CellRef descriptor, std::string_view table,
                           std::string_view key);
};

// One clause = a guard head (+d.grab) plus a body head (+d.spin). A
// decl with no guard lowers `where true` so the clause shape is
// uniform for clauseFormals/graft checks.
CellRef Lowerer::lowerClauseBody(const Decl &decl, CellRef host,
                                 const std::vector<Parameter> &params,
                                 std::string_view clauseName) {
  Expr trueGuard;
  trueGuard.kind        = ExprKind::Boolean;
  trueGuard.text        = "true";
  trueGuard.loc         = decl.loc;
  const Expr &guardExpr = decl.guard ? *decl.guard : trueGuard;

  // A Boolean test position must never take emitDeclHead's stub —
  // an unlowerable `where` is a refusal, not a vacuous `true` the
  // selector would silently pass.
  const auto test =
      emitHead(decl, guardExpr, params,
               std::format("{}:guard", label(clauseName)), Type{"Bool"});
  if (!test) {
    errors.push_back(test.error());
    return noCell;
  }
  const auto body = emitDeclHead(
      decl, decl.body ? *decl.body : trueGuard, params,
      std::format("{}:body", label(clauseName)), Type{"()"}, false);
  if (!body) {
    errors.push_back(body.error());
    return noCell;
  }
  const auto clause = mintClause(host, clauseName, *test, *body, decl.priority);
  if (decl.kind == DeclKind::Handler && severalRanks())
    if (const auto rec = varsRecord(arena, core, clause, kClausePosition, true))
      zigzag::expectWritten(
          arena.link(*rec, dims().values, DimVector::POS,
                     arena.makeScalarCell(
                         static_cast<std::int64_t>(image.clauses.size()))));
  // A body with statement-position verbs gets the segment spine
  // alongside its spin head — the executor prefers +d.step when the
  // rank is non-empty (§3.8).
  if (decl.body && bodyHasHostVerb(*decl.body))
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
  CellRef list = noCell;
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
                     member.result.value_or(Type{"<any>"}), false);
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
  CellRef term = noCell;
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

// The goal's clauses lower to named Bool heads keyed off its vars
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
    // fallback would mint a vacuous `true`. Top-level `&`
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
                   std::format("{}:holdsTest", label(name)), Type{"Bool"});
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
                 std::format("{}:{}", label(name), field), Type{"Bool"});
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
    if (image.agentCell != noCell) {
      refuse(decl, "a program lowers at most one agent declaration");
      return;
    }
    image.agentCell = arena.makeCell();
    zigzag::expectWritten(arena.link(image.agentCell, dims().name,
                                     DimVector::POS, arena.makeCell(name)));
    // The directory the executor finds the agent through is the runner's
    // to register (module.hpp), on an image of this module: a link from
    // home here would put home inside the module's closure. The
    // declaration table names its agent the way an owned symbol does.
    (void)core.findOrMintDimension("d.dirs");
    (void)core.findOrMintDimension("d.agents");
    mintHolder(image.declarations);
    writeLineageShape(arena, core, image.agentCell);
    // $-reserved seeds — the names the turn runtime binds
    // ($turn/$step/$stats) are claimed in the image so user minting
    // collides at reservedName instead of at runtime.
    for (const auto seed : {"$turn", "$step", "$stats"}) {
      if (const auto rec = varsRecord(arena, core, image.agentCell, seed, true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS,
                       arena.makeScalarCell(std::int64_t{0})));
    }
    // `def` symbols and heads mint before any body emits — a member
    // fragment's `probe()` callsite binds the method's head itself as
    // RunCall's operand, so the head cell must exist whatever order the
    // declarations list them in; the method's own walk later hangs its
    // entry and descriptor on that same cell. The table is scoped to the
    // agent's own member walk — a `probe()` anywhere else resolves to
    // nothing.
    const auto *const prevMethods = context.methods;
    context.methods               = &methods;
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Method && !symbols.contains(member.name))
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
    // The fields have their values before any member form runs (§8.3).
    if (decl.initializer) {
      if (const auto head =
              emitHead(decl, *decl.initializer, {},
                       std::format("{}:fields", label(decl.name)), Type{"()"}))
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
      if (const auto rec =
              varsRecord(arena, core, image.agentCell, "$create", true))
        zigzag::expectWritten(
            arena.link(*rec, dims().values, DimVector::POS, clause));
      creationSteps_.clear();
    }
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
    if (image.agentCell == noCell) {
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
    MetaRuntime meta(core, vm, MetaBindSet{.agentCell = image.agentCell});
    if (auto clause =
            meta.assertFact(name, *term, image.agentCell, 0, keys, false);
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
      if (!insideAgent && image.agentCell == noCell)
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
    // A `def`'s head was minted by the member pre-pass, which
    // callsites already bind; its walk fills that cell in.
    std::optional<CellRef> presetHead;
    if (decl.kind == DeclKind::Method && context.methods != nullptr)
      if (const auto target = context.methods->find(name);
          target != context.methods->end())
        presetHead = target->second.head;
    const auto head =
        emitDeclHead(decl, *decl.body, decl.parameters, label(symName),
                     decl.result.value_or(Type{"()"}), false, presetHead);
    if (!head) {
      errors.push_back(head.error());
      return;
    }
    const auto sym =
        symbols.contains(symName) ? symbols[symName] : mintSymbol(symName);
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
    const auto owner = usesTarget_ != noCell ? usesTarget_ : image.agentCell;
    if (owner == noCell) {
      refuse(decl, "'uses' lowers inside an agent only");
      return;
    }
    for (const auto &used : decl.names)
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, owner, usesDim()), usesDim(),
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
    if (image.agentCell == noCell || !decl.initializer) {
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
    const CellRef prevUses        = usesTarget_;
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
        Expr trueGuard;
        trueGuard.kind  = ExprKind::Boolean;
        trueGuard.text  = "true";
        trueGuard.loc   = member.loc;
        const auto test = emitHead(
            member, trueGuard, decl.parameters,
            std::format("{}:{}:guard", label(name), member.name), Type{"Bool"});
        if (!test) {
          errors.push_back(test.error());
          continue;
        }
        const auto body =
            emitDeclHead(member, *member.body, decl.parameters,
                         std::format("{}:{}:body", label(name), member.name),
                         Type{"()"}, false);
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
        if (bodyHasHostVerb(*member.body))
          emitSpine(member, clause, decl.parameters, member.name);
        if (const auto r = varsRecord(arena, core, rec, member.name, true))
          zigzag::expectWritten(
              arena.link(*r, dims().values, DimVector::POS, clause));
        continue;
      }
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
    const CellRef prevDesc        = behaviorDesc_;
    const CellRef prevUses        = usesTarget_;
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
    if (!decl.body) {
      refuse(decl, std::format("plan '{}' declares no body", name));
      return;
    }
    // A plan for an undeclared goal declares the goal implicitly —
    // clauseHost needs a symbol to hang the clause on either way.
    auto host = symbols.contains(*decl.target) ? symbols[*decl.target]
                                               : mintSymbol(*decl.target);
    // A behavior's plan files on its descriptor's per-goal table —
    // §5.7's mount-order merge — not the shared goal rank.
    if (behaviorDesc_ != noCell)
      host = clauseTableChild(behaviorDesc_, "plans", *decl.target);
    else if (insideAgent)
      mintHolder(host);
    lowerClauseBody(decl, host, paramsOf(decl, *decl.target), name);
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
          behaviorDesc_ != noCell
              ? clauseTableChild(behaviorDesc_, "beliefHandlers", key)
              : clauseTableChild(image.agentCell, "beliefHandlers", key);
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
      if (clause == noCell) return;
      auto pattern = marshalPattern(trigger);
      if (!pattern) {
        errors.push_back(pattern.error());
        return;
      }
      if (const auto rec = varsRecord(arena, core, clause, "pattern", true))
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
    if (behaviorDesc_ != noCell)
      host = clauseTableChild(behaviorDesc_, "handlers", name);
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
    const auto rec = varsRecord(arena, core, image.agentCell, name, true);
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
      case ExprKind::Boolean:
        core.writeValue(holder, 0, std::nullopt,
                        CellValue{init.text == "true"});
        break;
      case ExprKind::String:
        core.writeValue(holder, 0, std::nullopt, CellValue{init.text});
        break;
      case ExprKind::None:
        // An empty cell would read as an empty text.
        zigzag::expectWritten(arena.setAbsent(holder));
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
    bindings.emplace(name, CompilerBinding{holder,
                                           decl.result.value_or(Type{"<any>"}),
                                           /*stateSide=*/true});
    return;
  }
  default:
    refuse(decl, std::format("declaration kind unlowered: '{}'", name));
    return;
  }
}

/// The signature a `def` publishes: every one is typed.
zigzag::vortex::abi::Signature signatureOf(const Decl &method) {
  zigzag::vortex::abi::Signature out;
  for (const auto &parameter : method.parameters)
    out.parameters.push_back(
        {.type = publishedType(parameter.type), .several = false});
  if (!method.result) {
    out.count = zigzag::vortex::abi::AnswerCount::Any;
  } else if (method.result->name == "Opt" &&
             method.result->arguments.size() == 1) {
    out.answer = publishedType(method.result->arguments.front());
    out.count  = zigzag::vortex::abi::AnswerCount::AtMostOne;
  } else {
    out.answer = publishedType(*method.result);
  }
  return out;
}

/// The checker's catalogs, not modules: an import of one adds no callee.
bool isCatalogImport(const std::string_view path) {
  return path == "std:agent" || path == "std:goal" || path == "std:meta";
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
  lowerer.image.programRoot = core.home();
  lowerer.image.path = program.module.value_or(std::string{kUnnamedModulePath});
  lowerer.image.declarations = core.arena().makeCell(lowerer.image.path);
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
  image.ops = lowerer.compiler.programOps();
  for (const auto &[name, target] : lowerer.methods)
    if (target.frame == noCell && target.effectOf.empty() &&
        !name.starts_with('$'))
      image.methods.emplace_back(name, target.head);
  for (const auto &decl : program.declarations)
    for (const auto &member : decl.members)
      if (decl.kind == DeclKind::Agent && member.kind == DeclKind::Method)
        image.signatures.emplace(member.name, signatureOf(member));
  // The Initializer's graph (module.hpp): one status op and its Halt. An
  // agent's creation runs in its first turn, where the executor interprets
  // the $create steps the VM cannot run, so the ABI initializer only
  // reports that the image is whole.
  {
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
  }
  // The op record genesis (b) re-registers from rides the declaration
  // table, so it is a module cell: an instance image carries its own
  // record, naming the image's ops (module.hpp). By reference: the
  // registration's home record links the image record directly, and a
  // cell has one -d.values end.
  image.imageRecord =
      writeProgramImage(core, image.ops, lowerer.compiler.imageFloor());
  if (const auto rec = varsRecord(core.arena(), core, image.declarations,
                                  "imageRecord", true))
    zigzag::expectWritten(
        core.arena().link(*rec, core.dims().values, DimVector::POS,
                          refCell(core.arena(), core, image.imageRecord)));
  return std::move(lowerer.image);
}

} // namespace xanadu::vagent
