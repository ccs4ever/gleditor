// §6.1's fragment-object emission (design/vagent-metaprogramming-
// implementation.md:224-321): compileFragment wraps a checked code"…"
// body — emitted through Compiler::compileFragmentBody — in its
// arena-resident object: head + descriptor + the +d.refs marking
// inventory + the +d.recipe replay template meta.cpp's reify replays
// verbatim. The record taxonomy is the sibling's: literal members,
// four-member link tuples whose `dim` field is name-keyed, and
// +d.refFor ref-capture members (+d.name for dim referents, +d.values
// marking cap$N capture slots — the binding rides the slot's int64).
#include "common/xanadu/vagent/fragment.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent {
namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::VortexCore;

[[noreturn]] void refuse(const Expr &literal, DiagnosticCode code,
                         std::string detail) {
  throw Diagnostic{code, std::move(detail), literal.loc};
}

// A descriptor/image field record: an empty cell whose +d.values edge is
// the value, appended to the owner's rank along the field's own dimension.
// The dimension is the field's identity, so nothing reads a key back and
// the record is not on the d.vars variable rank.
CellRef recordOn(zigzag::ArenaManifold &arena, CellRef owner, DimRef fieldDim,
                 zigzag::DimRef valuesDim, CellRef value) {
  const auto record = arena.makeCell();
  zigzag::expectWritten(
      arena.link(record, valuesDim, zigzag::DimVector::POS, value));
  const auto tail = zigzag::rankTail(arena, owner, fieldDim);
  zigzag::expectWritten(
      arena.link(tail, fieldDim, zigzag::DimVector::POS, record));
  return record;
}

struct Chain {
  zigzag::ArenaManifold *arena;
  std::optional<CellRef> first;
  CellRef tail{};
  void push(CellRef host, DimRef firstDim, DimRef stepDim, CellRef cell) {
    if (!first)
      zigzag::expectWritten(
          arena->link(host, firstDim, zigzag::DimVector::POS, cell));
    else
      zigzag::expectWritten(
          arena->link(tail, stepDim, zigzag::DimVector::POS, cell));
    if (!first) first = cell;
    tail = cell;
  }
};

// What one fragment's records need in scope: the arena, the dims the
// records link on, and the set of cells the recipe covers — every
// minted literal cell, every ref'd slot and every capture slot. A
// link tuple records only when *both* endpoints are covered cells:
// an outside endpoint would twin a state-side cell into the copy
// (the recipe's coverage set IS the internal/external split the
// replay's map-membership test reads).
struct RecordEmitter {
  zigzag::ArenaManifold &arena;
  const FragmentDims &fdims;
  const zigzag::vortex::SystemDimensions &core;
  std::unordered_set<CellRef> internal;
  Chain refs;
  Chain recipe;
  CellRef head{};

  // A NAME-record in +d.refs: +d.name→name, +d.grab→role. A nameless ref is
  // a reference cell, which promote relocates by what it names, so it takes
  // no record and no marker.
  void refsRecord(CellRef marked, const std::string &name,
                  const std::string &role) {
    const auto record = arena.makeCell();
    zigzag::expectWritten(
        arena.link(record, fdims.ref, DimVector::POS, marked));
    zigzag::expectWritten(
        arena.link(record, core.name, DimVector::POS, arena.makeCell(name)));
    zigzag::expectWritten(
        arena.link(record, core.grab, DimVector::POS, arena.makeCell(role)));
    refs.push(head, fdims.refs, core.step, record);
  }
  void recipeMember(CellRef member) {
    recipe.push(head, fdims.recipe, core.step, member);
  }
  // A recipe member naming a cell is a reference cell, so promote relocates it
  // by what it names and it needs no marker or inventory record.
  CellRef member(CellRef target) {
    return zigzag::vortex::makeSlot(arena, target);
  }
  // A member that is a number, not a reference: a link tuple's direction. A
  // tuple's dimension anchor is a reference cell naming the dimension, with its
  // name beside it; reify still re-resolves the dimension by that name.
  CellRef number(std::int64_t value) { return arena.makeScalarCell(value); }
};

} // namespace

FragmentDims mintFragmentDims(VortexCore &core) {
  FragmentDims dims;
  dims.entry   = core.findOrMintDimension("d.entry");
  dims.refs    = core.findOrMintDimension("d.refs");
  dims.ref     = core.findOrMintDimension("d.ref");
  dims.recipe  = core.findOrMintDimension("d.recipe");
  dims.refFor  = core.findOrMintDimension("d.refFor");
  dims.records = fragmentRecordDims(core);
  return dims;
}

std::expected<FragmentObject, Diagnostic>
compileFragment(const Expr &literal, const FragmentContext &context,
                Compiler &compiler, const CompilerBindings *frameLocals,
                const OwnerFields *memberFields,
                const std::optional<CellRef> presetHead) {
  try {
    auto &arena    = compiler.core().arena();
    const auto key = fragmentKeyOf(literal);
    if (const auto cached = context.emitted.find(key);
        cached != context.emitted.end())
      return cached->second;

    if (!context.fragments)
      refuse(literal, DiagnosticCode::InvalidDeclaration,
             "code\"…\" literal has no fragment table — the expand "
             "stage must run before compile");
    const auto record = context.fragments->find(key);
    if (record == context.fragments->end() || !record->second.body.body)
      refuse(literal, DiagnosticCode::InvalidDeclaration,
             "code\"…\" literal has no fragment-table record; the "
             "expand stage must run before compile");
    if (context.meta) {
      const auto meta = context.meta->find(key);
      if (meta != context.meta->end() && meta->second.spliceOnly)
        refuse(literal, DiagnosticCode::InvalidDeclaration,
               "a splice-only fragment (parameterized by a Code "
               "parameter) emits no head and no descriptor — it may "
               "appear only as a splice or template actual");
    }
    if (!context.info)
      refuse(literal, DiagnosticCode::InvalidDeclaration,
             "code\"…\" literal has no checked fragment info; the "
             "check stage must run before compile");
    const auto info = context.info->find(key);
    if (info == context.info->end())
      refuse(literal, DiagnosticCode::InvalidDeclaration,
             "code\"…\" literal has no checked fragment info; the "
             "check stage must run before compile");

    // §5.3's env join — each cap$N alias this literal captured names
    // an outside binding; the alias resolves to that binding's own
    // cell through the shared table. The cells"…" anchor spelling
    // (cap_0 for cap$0) joins too, carrying the capture's stable bit —
    // the stable-anchor gate reads it as the discriminator. Enclosing
    // frame locals join through `frameLocals` — a `let` at the
    // literal's position has no decl-level binding, its cell is the
    // caller's frame slot — and shadows a same-named `var` exactly as
    // the source scope did. A captured name neither table knows (an
    // owner-relative field, which resolves through the runtime owner
    // hop rather than a cell) stays unbound and refuses below rather
    // than silently binding.
    std::optional<CompilerBindings> joined;
    if (!record->second.env.empty() && (context.bindings || frameLocals)) {
      CompilerBindings merged =
          context.bindings ? *context.bindings : CompilerBindings{};
      if (frameLocals)
        for (const auto &[name, binding] : *frameLocals)
          merged.insert_or_assign(name, binding);
      for (const auto &[alias, captured] : record->second.env) {
        const auto found = merged.find(captured);
        if (found == merged.end()) continue;
        merged.emplace(alias,
                       CompilerBinding{found->second.cell, found->second.type,
                                       found->second.stateSide});
        if (context.captures)
          if (const auto rec = context.captures->find(alias);
              rec != context.captures->end() &&
              !rec->second.anchorAlias.empty())
            merged.emplace(rec->second.anchorAlias,
                           CompilerBinding{found->second.cell,
                                           found->second.type,
                                           rec->second.stable});
      }
      joined = std::move(merged);
    }

    // §5.8's member convention for owner-field captures: when the
    // enclosing member declares fields, the literal carries the
    // trailing `$owner` Cell parameter every member head does — the
    // dispatcher binds the runtime owner ref there, and a cap$N whose
    // captured name is a field resolves owner-relative through
    // capFieldNames (alias → field). The checker's own ownerFields
    // (never set for literals) yields to the enclosing member's set.
    std::vector<Parameter> effectiveParams = record->second.body.parameters;
    std::map<std::string, std::string, std::less<>> capFieldNames;
    const OwnerFields *fields =
        memberFields && !memberFields->empty()
            ? memberFields
            : (info->second.ownerFields.empty() ? nullptr
                                                : &info->second.ownerFields);
    if (fields) {
      if (effectiveParams.empty() || effectiveParams.back().name != "$owner")
        effectiveParams.push_back(
            Parameter{.name = "$owner", .type = Type{"Cell"}});
      for (const auto &[alias, captured] : record->second.env)
        if (fields->contains(captured)) capFieldNames[alias] = captured;
    }
    // A member head's trailing `$owner` (emitHead in decls.cpp or the
    // literal's own, above) is the §5.8 owner slot.
    const bool ownerSlot =
        !effectiveParams.empty() && effectiveParams.back().name == "$owner";

    // §5.2's spine-let frame: a +d.step scalar segment resolves the
    // body's accumulated top-level `let` bindings through the same
    // bindings table — merged last so a spine-let shadows any same-named
    // decl-level binding exactly as the source scope did.
    std::optional<CompilerBindings> spineMerged;
    if (context.spineFrame && context.spineFrame->bindings) {
      spineMerged =
          joined ? *joined
                 : (context.bindings ? *context.bindings : CompilerBindings{});
      for (const auto &[name, binding] : *context.spineFrame->bindings)
        spineMerged->insert_or_assign(name, binding);
    }

    // Emit the body through the scalar Emitter — parameters seeded as
    // name-keyed frame-bound locals, the Return tail and published
    // result/produced cells inside the usual choice wrapper.
    FragmentBodyRequest request{
        .body          = record->second.body.body.get(),
        .parameters    = effectiveParams,
        .bindings      = spineMerged ? &*spineMerged
                                     : (joined ? &*joined : context.bindings),
        .fragments     = &context,
        .use           = ResultUse::Value,
        .ownerFields   = fields,
        .capFieldNames = capFieldNames.empty() ? nullptr : &capFieldNames,
        .spine         = context.spineFrame,
        .stepwise      = record->second.stepwise,
    };
    auto body = compiler.compileFragmentBody(request);
    if (!body) return std::unexpected(body.error());

    const auto fdims = mintFragmentDims(compiler.core());
    const auto &dims = compiler.core().dims();

    // ---- Head ------------------------------------------------------------
    const auto head = presetHead ? *presetHead : arena.makeCell();
    const auto label =
        fragmentLabelOf(key, record->second.body.label, context.module);
    zigzag::expectWritten(
        arena.link(head, fdims.entry, DimVector::POS, body->entry));
    zigzag::expectWritten(
        arena.link(head, dims.name, DimVector::POS, arena.makeCell(label)));

    // ---- Descriptor --------------------------------------------------------
    // head +d.values → descriptor. Each field hangs off the descriptor
    // along its own dimension as an empty record cell with a +d.values
    // value (the result record also carries +d.name → result type). The
    // dimension says what the field is; no key is read back. Every
    // apparatus cell and link lands in `apparatusCells`/`apparatusLinks`
    // so the recipe below twins the descriptor on reified copies — a
    // copy must be runnable, so its head needs its own +d.values
    // descriptor, not a delegation.
    std::vector<CellRef> apparatusCells;
    struct ApparatusLink {
      CellRef from;
      DimRef dim;
      bool neg;
      CellRef to;
      std::string_view dimName;
    };
    std::vector<ApparatusLink> apparatusLinks;
    const auto aCell = [&](CellRef cell) {
      apparatusCells.push_back(cell);
      return cell;
    };
    const auto aLink = [&](CellRef from, DimRef dim, CellRef to,
                           std::string_view dimName) {
      zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
      apparatusLinks.push_back({from, dim, false, to, dimName});
    };

    const auto descriptor = aCell(arena.makeCell());
    aLink(head, dims.values, descriptor, "d.values");
    const auto field = [&](DimRef fieldDim, CellRef value,
                           std::string_view dimName) {
      const auto rec = aCell(arena.makeCell());
      aLink(rec, dims.values, value, "d.values");
      // One posward edge per dim, so a field's records chain
      // tail-to-tail on that dim; rankTail appends at the end.
      aLink(zigzag::rankTail(arena, descriptor, fieldDim), fieldDim, rec,
            dimName);
      return rec;
    };
    const auto resultRecord =
        field(dims.fragmentResult, body->result, "d.fragment-result");
    const auto resultType =
        aCell(arena.makeCell(typeName(info->second.result)));
    aLink(resultRecord, dims.name, resultType, "d.name");
    field(dims.fragmentProduced, body->produced, "d.fragment-produced");
    field(fdims.records.pure, aCell(arena.makeScalarCell(info->second.pure)),
          fragmentPureDimensionName);
    field(fdims.records.closed,
          aCell(arena.makeScalarCell(info->second.closed)),
          fragmentClosedDimensionName);
    field(fdims.records.arity,
          aCell(arena.makeScalarCell(
              static_cast<std::int64_t>(effectiveParams.size()))),
          fragmentArityDimensionName);
    for (const auto &parameter : effectiveParams) {
      // The parameter's name is a cell on the record's +d.name; the
      // record's +d.values is the type name. The dim says "parameter
      // type", the name cell says which one.
      const auto rec = field(fdims.records.param,
                             aCell(arena.makeCell(typeName(parameter.type))),
                             fragmentParamDimensionName);
      aLink(rec, dims.name, aCell(arena.makeCell(parameter.name)), "d.name");
    }

    // What the body reads after a call, for RunCall to keep.
    for (CellRef last = descriptor; const auto local : body->locals) {
      aLink(last, fdims.records.locals, local,
            zigzag::vortex::bodyLocalsDimensionName);
      last = local;
    }

    // The caller-bindable signature on the descriptor's +d.grab →
    // +d.step chain, each +d.name→name and +d.values→type, which RunCall
    // binds in full. §5.8's trailing `$owner` is not the caller's: the
    // callee's #RESOLVE prologue finds the caller's own binding on the
    // shared vars rank, so it stays off this chain and only the
    // d.fragment-param records above (VAgent's full signature) carry it.
    const auto callerBindable = std::span{effectiveParams}.first(
        effectiveParams.size() - (ownerSlot ? 1 : 0));
    std::optional<CellRef> paramTail;
    for (const auto &parameter : callerBindable) {
      const auto cell = aCell(arena.makeCell());
      aLink(cell, dims.name, aCell(arena.makeCell(parameter.name)), "d.name");
      aLink(cell, dims.values, aCell(arena.makeCell(typeName(parameter.type))),
            "d.values");
      if (!paramTail)
        aLink(descriptor, dims.grab, cell, "d.grab");
      else
        aLink(*paramTail, dims.step, cell, "d.step");
      paramTail = cell;
    }

    // ---- Coverage set ------------------------------------------------------
    // Every cell the emission minted: body literals carry every temp,
    // scalar and op; refs the int64 slots; captures the cap$N slots;
    // apparatus the head/descriptor/param apparatus cells. The union
    // is the recipe's internal set — anything else named by content
    // is external and rebinds verbatim.
    RecordEmitter records{.arena  = arena,
                          .fdims  = fdims,
                          .core   = dims,
                          .refs   = {.arena = &arena},
                          .recipe = {.arena = &arena},
                          .head   = head};
    records.internal.insert(head);
    for (const auto &entry : body->literals)
      records.internal.insert(entry.cell);
    for (const auto &entry : body->refs) records.internal.insert(entry.cell);
    for (const auto &entry : body->captures)
      records.internal.insert(entry.slot);
    for (const auto cell : apparatusCells) records.internal.insert(cell);

    // ---- Recipe members, replay order -------------------------------------
    // Literals and link tuples first — the ref-capture arm's
    // mapped() rebind needs every internal referent already twinned
    // when its member replays.
    const auto pushMember = [&](CellRef member) {
      records.recipeMember(member);
    };
    // A head that is not replayable (checker.hpp: FragmentInfo::replayable)
    // keeps only the members genesis reads: the refs inventory and the
    // dimension-bearing ref-capture members.
    const bool replayable = info->second.replayable;
    if (replayable) {
      for (const auto &entry : body->literals)
        pushMember(records.member(entry.cell));
      for (const auto cell : apparatusCells) pushMember(records.member(cell));
    }
    const auto linkTuple = [&](CellRef from, DimRef dim, bool neg, CellRef to,
                               std::string_view dimName) {
      // Reify resolves tuple dims by name only — a name-less link
      // cannot record (the dim identity must survive genesis' name
      // re-resolution, never ride a raw position).
      if (dimName.empty())
        refuse(literal, DiagnosticCode::InvalidDeclaration,
               "fragment emission linked on an unnamed dimension — the "
               "+d.recipe tuple records dims by name");
      pushMember(records.member(from));
      const auto anchor = records.member(dim);
      zigzag::expectWritten(arena.link(anchor, dims.name, DimVector::POS,
                                       arena.makeCell(dimName)));
      pushMember(anchor);
      pushMember(records.number(neg ? std::int64_t{-1} : std::int64_t{1}));
      pushMember(records.member(to));
    };
    for (const auto &link : body->links) {
      if (!replayable) break;
      // An uncovered endpoint is an external/state-side cell — the
      // tuple would twin it, so the link does not record (the clone-
      // rank append of a capture slot rides the capture record
      // instead).
      if (!records.internal.contains(link.from) ||
          !records.internal.contains(link.to))
        continue;
      linkTuple(link.from, link.dim, link.neg, link.to, link.dimName);
    }
    if (replayable)
      for (const auto &link : apparatusLinks)
        linkTuple(link.from, link.dim, link.neg, link.to, link.dimName);
    // The head's own entry edge: reify maps the head to the copy's
    // head, so the tuple replays as newHead +d.entry → the entry twin —
    // a self-contained graph, never a delegation. head +d.name and the
    // +d.refs/+d.recipe chains are excluded on purpose: reify owns the
    // copy's label and regenerates both chains from its map.
    if (replayable) linkTuple(head, fdims.entry, false, body->entry, "d.entry");

    // Ref-capture members — every EmissionRef's slot rebinds its
    // int64 referent through the old→new map (internal → twin,
    // external → verbatim, dim → name re-resolution), and every one
    // joins the refs inventory (name-records carrying +d.name and the
    // callsite role under +d.grab).
    for (const auto &entry : body->refs) {
      if (!replayable && entry.dimName.empty()) {
        if (!entry.slot && entry.name)
          records.refsRecord(entry.cell, *entry.name, entry.role);
        continue;
      }
      const auto m = records.member(entry.cell);
      zigzag::expectWritten(
          arena.link(m, fdims.refFor, DimVector::POS, entry.cell));
      if (!entry.dimName.empty())
        zigzag::expectWritten(arena.link(m, dims.name, DimVector::POS,
                                         arena.makeCell(entry.dimName)));
      pushMember(m);
      if (!entry.slot && entry.name)
        records.refsRecord(entry.cell, *entry.name, entry.role);
    }
    // cap$N capture slots — the +d.values edge marks the member as a
    // capture (reify re-appends the slot twin onto the binding's
    // +d.clone tail; a captured cell is shared, never copied). The edge
    // points at the *slot*, never the binding: the slot's int64 already
    // names the binding position, while a live edge onto a state-side
    // holder would evict its only -d.values — the var record's own.
    for (const auto &entry : body->captures) {
      const auto m = records.member(entry.slot);
      zigzag::expectWritten(
          arena.link(m, fdims.refFor, DimVector::POS, entry.slot));
      zigzag::expectWritten(
          arena.link(m, dims.values, DimVector::POS, entry.slot));
      pushMember(m);
    }

    const FragmentObject object{head, body->entry, body->result,
                                body->produced};
    context.emitted.emplace(key, object);
    return object;
  } catch (const Diagnostic &diagnostic) {
    return std::unexpected(diagnostic);
  }
}

CellRef writeProgramImage(VortexCore &core, std::span<const CellRef> ops,
                          const std::size_t floor) {
  auto &arena       = core.arena();
  const auto &dims  = core.dims();
  const auto fields = fragmentRecordDims(core);
  const auto image  = arena.makeCell();
  recordOn(arena, image, fields.imageFloor, dims.values,
           arena.makeScalarCell(static_cast<std::int64_t>(floor)));
  const auto opsHead = arena.makeCell();
  std::optional<CellRef> tail;
  for (const auto op : ops) {
    const auto cell = zigzag::vortex::makeReferenceCell(
        arena, zigzag::vortex::CellReference{op});
    if (!tail)
      zigzag::expectWritten(
          arena.link(opsHead, dims.step, DimVector::POS, cell));
    else
      zigzag::expectWritten(arena.link(*tail, dims.step, DimVector::POS, cell));
    tail = cell;
  }
  recordOn(arena, image, fields.imageOps, dims.values, opsHead);
  return image;
}

std::optional<CellRef> finalizeProgramImage(const Compiler &compiler) {
  if (compiler.programOps().empty()) return std::nullopt;
  return writeProgramImage(compiler.core(), compiler.programOps(),
                           compiler.imageFloor());
}

} // namespace xanadu::vagent
