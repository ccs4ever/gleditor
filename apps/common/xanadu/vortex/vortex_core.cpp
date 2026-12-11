#include "common/xanadu/vortex/vortex_core.hpp"

#include <bit>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>

#include <gleditor/logging.hpp>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/truthiness.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {

VortexCore::VortexCore(ArenaManifold &arena) : arena_(arena) { initGenesis(); }

CellRef VortexCore::mintNamedDimension(std::string_view name,
                                       CellRef &lastDimCell,
                                       const DimRef dimsDim) {
  if (const auto existing = baseDimensionNamed(name)) {
    lastDimCell = *existing;
    return *existing;
  }
  CellRef dimCell = arena_.makeCell(name);
  zigzag::expectWritten(
      arena_.link(lastDimCell, dimsDim, DimVector::POS, dimCell));
  lastDimCell = dimCell;
  return dimCell;
}

CellRef VortexCore::mintRole(const SystemRole role, const DimRef roleDim) {
  const CellRef cell = arena_.makeCell(roleName(role));
  zigzag::expectWritten(arena_.link(zigzag::rankTail(arena_, home_, roleDim),
                                    roleDim, Posward, cell));
  return cell;
}

void VortexCore::initGenesis() {
  const auto baseHome =
      arena_.base() ? arena_.base()->home() : std::optional<CellRef>{};
  if (baseHome) {
    home_ = *baseHome;
  } else {
    home_ = arena_.makeCell("home");
  }

  // Mint into locals, then construct the one required SystemDimensions. No
  // partially initialised dimension record is ever observable.
  const auto baseDims =
      arena_.base() ? arena_.base()->dimsDimension() : std::optional<DimRef>{};
  const DimRef dimsDim = [&] {
    if (baseDims) return *baseDims;
    const DimRef minted = arena_.makeCell("d.dims");
    zigzag::expectWritten(arena_.link(home_, minted, DimVector::POS, minted));
    return minted;
  }();

  CellRef lastDim = dimsDim;
  const auto mint = [&](const std::string_view name) {
    return mintNamedDimension(name, lastDim, dimsDim);
  };
  const DimRef grab           = mint("d.grab");
  const DimRef step           = mint("d.step");
  const DimRef spin           = mint("d.spin");
  const DimRef stack          = mint("d.stack");
  const DimRef contract       = mint("d.contract");
  const DimRef clone          = mint("d.clone");
  const DimRef cursors        = mint("d.cursors");
  const DimRef cache          = mint("d.cache");
  const DimRef vars           = mint("d.vars");
  const DimRef symbols        = mint("d.symbols");
  const DimRef values         = mint("d.values");
  const DimRef pinningCursors = mint("d.pinning-cursors");
  const DimRef name           = mint("d.name");
  const DimRef stdlib         = mint("d.stdlib");
  const DimRef clause         = mint("d.clause");
  // d.scan is the one dimension vicon adds: a scanning cursor is a cell on
  // it, so minting is the same MakeCell-plus-SetLink genesis every system
  // dimension gets -- data, not a name the core learns (spec section 8.1).
  const DimRef scan   = mint("d.scan");
  const DimRef stores = mint("d.stores");
  const DimRef role   = mint("d.role");
  // A stored cell that is absent is marked by a self-link along this one, so
  // the arena is told which dimension to read before any reload resolves a
  // value (section 28, G9 part 2).
  const DimRef absent = mint(zigzag::absentDimensionName);
  arena_.setAbsentDimension(absent);
  // The two dimensions Vlog's named and open terms need, minted with the rest
  // so every Vlog construction finds them rather than looking by name.
  const DimRef open    = mint("d.open");
  const DimRef varName = mint("d.var-name");
  // Fragment descriptor/image records are found by these dims, not by a
  // text key on d.vars (card FD).
  const DimRef fragmentResult   = mint("d.fragment-result");
  const DimRef fragmentProduced = mint("d.fragment-produced");
  const DimRef fragmentPure     = mint("d.fragment-pure");
  const DimRef fragmentClosed   = mint("d.fragment-closed");
  const DimRef fragmentArity    = mint("d.fragment-arity");
  const DimRef fragmentParam    = mint("d.fragment-param");
  const DimRef imageFloor       = mint("d.image-floor");
  const DimRef imageOps         = mint("d.image-ops");
  const DimRef runtimeObjectClaim =
      mint(zigzag::runtimeObjectClaimDimensionName);

  // Role cells hang off home along d.role like the stdlib modules off d.stdlib:
  // found by text only here, at genesis over a base that may already hold
  // them; everywhere else a role is its cell.
  for (const SystemRole systemRole : kSystemRoles) {
    const auto existing =
        zigzag::firstOf(zigzag::rankAfter(arena_, home_, role) |
                        std::views::filter([&](const CellRef cell) {
                          return arena_.textOf(cell) == roleName(systemRole);
                        }));
    const CellRef cell = existing ? *existing : mintRole(systemRole, role);
    roles_[static_cast<std::size_t>(systemRole)] = cell;
  }

  dims_.emplace(grab, step, spin, stack, contract, clone, cursors, cache, vars,
                symbols, values, pinningCursors, name, role, dimsDim, stdlib,
                clause, scan, stores, absent, open, varName, fragmentResult,
                fragmentProduced, fragmentPure, fragmentClosed, fragmentArity,
                fragmentParam, imageFloor, imageOps,
                std::optional<DimRef>{runtimeObjectClaim});
}

CellRef VortexCore::mintDimension(std::string_view name) {
  if (const auto existing = baseDimensionNamed(name)) {
    return *existing;
  }
  if (const auto found = findDimension(name)) {
    return *found;
  }
  // Projection can detach home's connector without deleting the directory.
  // Mint through the same stable rank root that name lookup uses.
  CellRef tail = zigzag::rankTail(arena_, dims().dims, dims().dims);
  return mintNamedDimension(name, tail, dims().dims);
}

std::optional<DimRef>
VortexCore::findDimension(const std::string_view name) const {
  return zigzag::firstOf(zigzag::rank(arena_, dims().dims, dims().dims) |
                         std::views::filter([&](const DimRef dim) {
                           return arena_.textOf(dim) == name;
                         }));
}

DimRef VortexCore::resolveDimension(const std::string_view name) {
  using DimensionMember = DimRef SystemDimensions::*;
  static constexpr std::pair<std::string_view, DimensionMember> kFixed[] = {
      {"d.grab", &SystemDimensions::grab},
      {"d.step", &SystemDimensions::step},
      {"d.spin", &SystemDimensions::spin},
      {"d.stack", &SystemDimensions::stack},
      {"d.contract", &SystemDimensions::contract},
      {"d.clone", &SystemDimensions::clone},
      {"d.cursors", &SystemDimensions::cursors},
      {"d.cache", &SystemDimensions::cache},
      {"d.vars", &SystemDimensions::vars},
      {"d.symbols", &SystemDimensions::symbols},
      {"d.values", &SystemDimensions::values},
      {"d.pinning-cursors", &SystemDimensions::pinningCursors},
      {"d.name", &SystemDimensions::name},
      {"d.role", &SystemDimensions::role},
      {"d.dims", &SystemDimensions::dims},
      {"d.stdlib", &SystemDimensions::stdlib},
      {"d.clause", &SystemDimensions::clause},
      {"d.scan", &SystemDimensions::scan},
      {"d.stores", &SystemDimensions::stores},
      {zigzag::absentDimensionName, &SystemDimensions::absent},
      {"d.open", &SystemDimensions::open},
      {"d.var-name", &SystemDimensions::varName},
      {"d.fragment-result", &SystemDimensions::fragmentResult},
      {"d.fragment-produced", &SystemDimensions::fragmentProduced},
      {"d.fragment-pure", &SystemDimensions::fragmentPure},
      {"d.fragment-closed", &SystemDimensions::fragmentClosed},
      {"d.fragment-arity", &SystemDimensions::fragmentArity},
      {"d.fragment-param", &SystemDimensions::fragmentParam},
      {"d.image-floor", &SystemDimensions::imageFloor},
      {"d.image-ops", &SystemDimensions::imageOps},
  };
  for (const auto &[fixedName, member] : kFixed) {
    if (name == fixedName) return dims().*member;
  }
  return findOrMintDimension(name);
}

DimRef VortexCore::findOrMintDimension(const std::string_view name) {
  const auto minted = findDimension(name);
  return minted ? *minted : mintDimension(name);
}

std::optional<CellRef>
VortexCore::findModule(const std::string_view modulePath) const {
  return zigzag::firstOf(zigzag::rankAfter(arena_, home_, dims().stdlib) |
                         std::views::filter([&](const CellRef mod) {
                           return arena_.textOf(mod) == modulePath;
                         }));
}

CellRef VortexCore::getOrCreateModule(const std::string_view modulePath) {
  if (const auto existing = findModule(modulePath)) {
    return *existing;
  }
  const CellRef modCell = arena_.makeCell(modulePath);
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, home_, dims().stdlib), dims().stdlib,
                  Posward, modCell));
  return modCell;
}

void VortexCore::exportSymbol(const CellRef moduleCell,
                              const std::string_view symbolName,
                              const CellRef entryOp) {
  const CellRef symCell = arena_.makeCell(symbolName);
  zigzag::expectWritten(arena_.link(symCell, dims().values, Posward, entryOp));
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, moduleCell, dims().symbols),
                  dims().symbols, Posward, symCell));
}

std::optional<CellRef> VortexCore::readLink(const CellRef cell,
                                            const DimRef dim,
                                            const DimVector dir) const {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  return zigzag::step(arena_, cell, dim, dir);
}

std::optional<CellRef> VortexCore::setLink(const CellRef cell, const DimRef dim,
                                           const DimVector dir,
                                           const CellRef target) {
  if (!arena_.contains(cell) || target == noCell || !arena_.contains(target)) {
    return std::nullopt;
  }
  zigzag::expectWritten(arena_.link(cell, dim, dir, target));
  return target;
}

std::optional<CellRef> VortexCore::allocateLink(const CellRef cell,
                                                const DimRef dim,
                                                const DimVector dir) {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  const CellRef created = arena_.makeCell();
  zigzag::expectWritten(arena_.link(cell, dim, dir, created));
  return created;
}

std::optional<CellRef> VortexCore::isolateLink(const CellRef cell,
                                               const DimRef dim,
                                               const DimVector dir) {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  const auto old = readLink(cell, dim, dir);
  if (!old) {
    return std::nullopt;
  }
  zigzag::expectWritten(arena_.link(cell, dim, dir, std::nullopt));
  return old;
}

std::optional<CellRef>
VortexCore::readValue(CellRef cell, const std::int64_t offset,
                      const std::optional<std::int64_t> length) {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }

  // All reads and writes resolve through the clone master
  const CellRef master = masterOf(cell);

  if (!length && offset == 0) {
    return cell;
  }

  // Read Slice (ephemeral transclusion)
  std::string current      = arena_.textOf(master);
  const auto [from, count] = resolve_range(current.size(), offset, length);
  std::string sliceText    = current.substr(from, count);
  CellRef sliceCell        = arena_.makeCell(sliceText);
  return sliceCell;
}

std::optional<CellRef>
VortexCore::writeValue(CellRef cell, const std::int64_t offset,
                       const std::optional<std::int64_t> length,
                       const CellValue &replacement, WriteFault *fault) {
  if (fault != nullptr) {
    *fault = WriteFault::None;
  }
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  const CellRef master = masterOf(cell);
  // P15 (spec §6.5/M10): kind immutability. The VM-installed predicate
  // tests opcodeMap_ membership of the resolved master — a clone of a
  // registered op is unregistered but writes the registered master's
  // bits, so the master is the cell to test. Restating a registered
  // cell's content would desync the map's recorded kind, and the map
  // is VM-private — no trail can undo it. A write to an unregistered
  // cell stays free: its content is its kind, which is exactly how
  // New+Value mints runtime ops.
  if (writeGuard_ && writeGuard_(master)) {
    if (fault != nullptr) {
      *fault = WriteFault::OpcodeKind;
    }
    GLEDITOR_LOG_DEBUG("vortex.meta",
                       "P15: program-value write to opcode-kind cell {} "
                       "refused",
                       master);
    return std::nullopt;
  }
  if (std::holds_alternative<Absent>(replacement)) {
    zigzag::expectWritten(arena_.setAbsent(master));
  } else if (std::holds_alternative<double>(replacement)) {
    zigzag::expectWritten(arena_.setValueBits(
        master, xanadu::ValueKind::Double,
        xanadu::canonicalDoubleBits(std::get<double>(replacement))));
    zigzag::expectWritten(arena_.setContent(master, {}));
  } else if (std::holds_alternative<std::int64_t>(replacement)) {
    zigzag::expectWritten(arena_.setValueBits(
        master, xanadu::ValueKind::Int64,
        std::bit_cast<std::uint64_t>(std::get<std::int64_t>(replacement))));
    zigzag::expectWritten(arena_.setContent(master, {}));
  } else if (std::holds_alternative<bool>(replacement)) {
    zigzag::expectWritten(arena_.setValueBits(
        master, xanadu::ValueKind::Bool, std::get<bool>(replacement) ? 1 : 0));
    zigzag::expectWritten(arena_.setContent(master, {}));
  } else if (const auto *const reference =
                 std::get_if<CellReference>(&replacement)) {
    // A reference to a cell the arena does not hold is no reference: the write
    // is refused rather than stored as a number that names nothing.
    if (!arena_.contains(reference->cell)) return std::nullopt;
    zigzag::expectWritten(
        arena_.setValueBits(master, xanadu::ValueKind::OpHandle,
                            static_cast<std::uint64_t>(reference->cell)));
    zigzag::expectWritten(arena_.setContent(master, {}));
  } else {
    const auto &replStr      = std::get<std::string>(replacement);
    std::string current      = arena_.textOf(master);
    const auto [from, count] = resolve_range(current.size(), offset, length);
    current.replace(from, count, replStr);
    const auto span = arena_.intern(current);
    zigzag::expectWritten(
        arena_.setValueBits(master, xanadu::ValueKind::None, 0));
    zigzag::expectWritten(arena_.setContent(
        master, std::span<const xanadu::PrimediaSpan>{&span, 1}));
  }
  return cell;
}

std::optional<CellRef> VortexCore::newCell(CellRef cell, DimRef dim,
                                           DimVector dir) {
  return allocateLink(cell, dim, dir);
}

std::optional<CellRef> VortexCore::newCell(CellRef cell, DimRef dim,
                                           DimVector dir,
                                           const CellValue &val) {
  auto created = newCell(cell, dim, dir);
  if (created) {
    writeValue(*created, 0, std::nullopt, val);
  }
  return created;
}

std::optional<CellRef> VortexCore::breakLink(CellRef cell, DimRef dim,
                                             DimVector dir) {
  return isolateLink(cell, dim, dir);
}

std::optional<CellRef> VortexCore::splice(CellRef cell, std::int64_t offset,
                                          std::int64_t length,
                                          const CellValue &val,
                                          WriteFault *fault) {
  return writeValue(cell, offset, length, val, fault);
}

std::optional<CellRef> VortexCore::insert(CellRef cell, std::int64_t offset,
                                          const CellValue &val,
                                          WriteFault *fault) {
  return writeValue(cell, offset, 0, val, fault);
}

std::optional<CellRef> VortexCore::append(CellRef cell, const CellValue &val,
                                          WriteFault *fault) {
  const auto cur = render(cell);
  if (!cur) {
    return std::nullopt;
  }
  std::int64_t end = 0;
  if (std::holds_alternative<std::string>(*cur)) {
    end = static_cast<std::int64_t>(std::get<std::string>(*cur).size());
  }
  return writeValue(cell, end, 0, val, fault);
}

std::optional<CellRef> VortexCore::erase(CellRef cell, std::int64_t offset,
                                         std::int64_t length,
                                         WriteFault *fault) {
  return writeValue(cell, offset, length, CellValue(std::string{}), fault);
}

std::optional<CellValue> VortexCore::get(CellRef cell, std::int64_t offset,
                                         std::optional<std::int64_t> length) {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  if (offset == 0 && !length) {
    return render(cell);
  }
  const auto slice = readValue(cell, offset, length);
  if (!slice) {
    return std::nullopt;
  }
  return render(*slice);
}

std::optional<CellValue> VortexCore::render(CellRef cell) const {
  if (!arena_.contains(cell)) {
    return std::nullopt;
  }
  const CellRef master = masterOf(cell);
  const auto kind      = arena_.valueKindOf(master);
  if (arena_.holdsAbsent(master)) {
    return absentAnswer();
  } else if (kind == xanadu::ValueKind::Double) {
    auto d = arena_.asDouble(master);
    if (d) return *d;
  } else if (kind == xanadu::ValueKind::Int64) {
    auto i = arena_.asInt64(master);
    if (i) return *i;
  } else if (kind == xanadu::ValueKind::Bool) {
    auto b = arena_.asBool(master);
    if (b) return *b;
  } else if (kind == xanadu::ValueKind::OpHandle) {
    // The arena is the render's own to extend: a stored reference read through
    // a loaded store names a proxy that may not exist yet.
    if (const auto target = arena_.handleTargetMinting(master))
      return CellReference{*target};
  }
  return arena_.textOf(master);
}

std::optional<bool> VortexCore::isTruthy(CellRef cell) const {
  const auto value = render(cell);
  if (!value) {
    return std::nullopt;
  }
  return evaluateTruthiness(*value);
}

bool VortexCore::evaluateTruthiness(const CellValue &val) {
  if (std::holds_alternative<bool>(val)) {
    return std::get<bool>(val);
  }
  if (std::holds_alternative<double>(val)) {
    return std::get<double>(val) != 0.0;
  }
  if (std::holds_alternative<std::int64_t>(val)) {
    return std::get<std::int64_t>(val) != 0;
  }
  // A reference names a cell that exists, the way a non-empty value does.
  if (std::holds_alternative<CellReference>(val)) return true;
  if (std::holds_alternative<Absent>(val)) return false;
  return xanadu::evaluateStringTruthiness(std::get<std::string>(val));
}

std::function<CellRef()> VortexCore::cloneGenerator(CellRef source) {
  return [this, source]() -> CellRef {
    const CellRef fresh = arena_.makeCell();
    zigzag::expectWritten(
        arena_.link(zigzag::rankTail(arena_, source, dims().clone),
                    dims().clone, DimVector::POS, fresh));
    return fresh;
  };
}

CellRef VortexCore::masterOf(const CellRef cell) const noexcept {
  return arena_.cloneMaster(cell, dims().clone).value_or(cell);
}

std::optional<DimRef>
VortexCore::baseDimensionNamed(const std::string_view name) const {
  return nullptr == arena_.base() ? std::nullopt
                                  : arena_.base()->dimensionNamed(name);
}

std::optional<CellRef> slotTarget(const ArenaManifold &arena,
                                  const CellRef slot) noexcept {
  return arena.handleTarget(slot);
}

CellRef makeSlot(ArenaManifold &arena, const CellRef target) {
  const auto slot = arena.makeReference(target);
  if (!slot)
    throw std::invalid_argument("operand slot names cell " +
                                std::to_string(target) +
                                ", which the arena does not hold");
  return *slot;
}

std::optional<CellRef> cellNumber(const ArenaManifold &arena,
                                  const CellRef cell) noexcept {
  const auto number = arena.asInt64(cell);
  if (!number || *number < 0 ||
      static_cast<std::uint64_t>(*number) > std::numeric_limits<CellRef>::max())
    return std::nullopt;
  return static_cast<CellRef>(*number);
}

std::vector<CellRef> referenceHandles(const ArenaManifold &arena) {
  std::vector<CellRef> handles;
  for (const auto &cell : arena.cells())
    if (static_cast<xanadu::ValueKind>(cell.valueKind) ==
            xanadu::ValueKind::OpHandle &&
        arena.handleTarget(cell.birthOp).transform([&](const CellRef named) {
          return arena.contains(named);
        }) == std::optional{true})
      handles.push_back(cell.birthOp);
  return handles;
}

zigzag::RankView<ArenaManifold>
VortexCore::wingSlots(const CellRef opcode,
                      const DimVector side) const noexcept {
  return zigzag::rank(arena_, arena_.linked(opcode, dims().grab, side),
                      std::optional<DimRef>{dims().step});
}

std::vector<CellRef> VortexCore::wingOf(const CellRef opcode,
                                        const DimVector side) const {
  const auto operand = [this, opcode](const CellRef slot) {
    const auto target = slotTarget(arena_, slot);
    if (!target || !arena_.contains(*target))
      throw std::runtime_error("operand slot " + std::to_string(slot) +
                               " of opcode " + std::to_string(opcode) +
                               (target ? " names a cell the arena does not hold"
                                       : " is not a reference cell"));
    return *target;
  };
  return wingSlots(opcode, side) | std::views::transform(operand) |
         std::ranges::to<std::vector>();
}

std::vector<CellRef> VortexCore::inputsOf(CellRef opcode) const {
  return wingOf(opcode, DimVector::POS);
}

std::vector<CellRef> VortexCore::outputsOf(CellRef opcode) const {
  return wingOf(opcode, DimVector::NEG);
}

void VortexCore::bindInput(CellRef opcode, CellRef operand) {
  if (!arena_.contains(opcode) || !arena_.contains(operand)) {
    return;
  }
  const CellRef slot = makeSlot(arena_, operand);

  // Link slot into opcode's input wing (+d.grab, then chain on +d.step)
  const auto first = arena_.linked(opcode, dims().grab, DimVector::POS);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims().grab, DimVector::POS, slot));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims().step), dims().step,
                  DimVector::POS, slot));
}

void VortexCore::bindOutput(CellRef opcode, CellRef target) {
  if (!arena_.contains(opcode) || !arena_.contains(target)) {
    return;
  }
  const CellRef slot = makeSlot(arena_, target);

  // Link slot into opcode's output wing (-d.grab, then chain on +d.step)
  const auto first = arena_.linked(opcode, dims().grab, DimVector::NEG);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims().grab, DimVector::NEG, slot));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims().step), dims().step,
                  DimVector::POS, slot));
}

std::optional<CellRef> VortexCore::makeReference(const CellRef target) {
  return arena_.makeReference(target);
}

bool VortexCore::setReference(const CellRef holder, const CellRef target) {
  if (!arena_.contains(holder) || !arena_.contains(target)) return false;
  return arena_
      .setValueBits(holder, xanadu::ValueKind::OpHandle,
                    static_cast<std::uint64_t>(target))
      .has_value();
}

std::optional<CellRef> VortexCore::referenceTarget(const CellRef holder) const {
  return arena_.handleTarget(holder);
}

bool VortexCore::hasPipeline(CellRef paramCell) const {
  if (paramCell == home_ || paramCell == noCell) {
    return false;
  }
  // A cell inside an instruction stream has a predecessor along -d.spin;
  // a parameter cell heading a pipeline has only an outgoing +d.spin.
  if (arena_.linked(paramCell, dims().spin, DimVector::NEG)) {
    return false;
  }
  return arena_.linked(paramCell, dims().spin, DimVector::POS).has_value();
}

std::optional<CellRef> VortexCore::getPipelineHead(CellRef paramCell) const {
  if (paramCell == home_ || paramCell == noCell) {
    return std::nullopt;
  }
  if (arena_.linked(paramCell, dims().spin, DimVector::NEG)) {
    return std::nullopt;
  }
  return arena_.linked(paramCell, dims().spin, DimVector::POS);
}

void VortexCore::attachPipeline(CellRef paramCell, CellRef firstOp) {
  zigzag::expectWritten(
      arena_.link(paramCell, dims().spin, DimVector::POS, firstOp));
}

std::vector<CellRef> VortexCore::contractOf(const CellRef opcode,
                                            const DimVector side) const {
  const auto first = arena_.linked(opcode, dims().contract, side);
  if (!first) return {};
  return zigzag::rank(arena_, *first, dims().step) |
         std::ranges::to<std::vector>();
}

void VortexCore::attachContract(const CellRef opcode, const DimVector side,
                                const CellRef conditionOp) {
  const auto first = arena_.linked(opcode, dims().contract, side);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims().contract, side, conditionOp));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims().step), dims().step,
                  DimVector::POS, conditionOp));
}

std::vector<CellRef> VortexCore::preconditionsOf(CellRef opcode) const {
  return contractOf(opcode, DimVector::NEG);
}

std::vector<CellRef> VortexCore::postconditionsOf(CellRef opcode) const {
  return contractOf(opcode, DimVector::POS);
}

void VortexCore::attachPrecondition(CellRef opcode, CellRef conditionOp) {
  attachContract(opcode, DimVector::NEG, conditionOp);
}

void VortexCore::attachPostcondition(CellRef opcode, CellRef conditionOp) {
  attachContract(opcode, DimVector::POS, conditionOp);
}

CellRef VortexCore::pin(std::string_view name,
                        std::optional<CellRef> targetNode) {
  CellRef pinCursor = arena_.makeCell();
  CellRef nameCell  = arena_.makeCell(name);
  zigzag::expectWritten(
      arena_.link(pinCursor, dims().name, DimVector::POS, nameCell));
  if (targetNode) {
    zigzag::expectWritten(
        arena_.link(pinCursor, dims().cache, DimVector::POS, *targetNode));
  }

  // Onto the tail of home_'s +d.pinning-cursors rank.
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, home_, dims().pinningCursors),
                  dims().pinningCursors, DimVector::POS, pinCursor));
  return pinCursor;
}

std::optional<CellRef> VortexCore::findPin(std::string_view name) const {
  const auto named = [&](const CellRef pin) {
    return zigzag::step(arena_, pin, dims().name)
        .transform(
            [&](const CellRef label) { return arena_.textOf(label) == name; })
        .value_or(false);
  };
  return zigzag::firstOf(
      zigzag::rankAfter(arena_, home_, dims().pinningCursors) |
      std::views::filter(named));
}

bool VortexCore::flushPin(std::string_view name) {
  auto pinOpt = findPin(name);
  if (!pinOpt) {
    return false;
  }
  zigzag::expectWritten(
      arena_.link(*pinOpt, dims().cache, DimVector::POS, std::nullopt));
  return true;
}

bool VortexCore::retirePin(std::string_view name) {
  const auto pin = findPin(name);
  if (!pin) {
    return false;
  }
  // A link keeps both of its ends (ArenaManifold::link), so the pin's negward
  // neighbour is the cell that points at it -- home_ for the first pin.
  const auto prev = arena_.linked(*pin, dims().pinningCursors, Negward);
  const auto next = arena_.linked(*pin, dims().pinningCursors, Posward);
  if (!prev) return false;
  zigzag::expectWritten(
      arena_.link(*prev, dims().pinningCursors, Posward, next));
  zigzag::expectWritten(
      arena_.link(*pin, dims().pinningCursors, Posward, std::nullopt));
  zigzag::expectWritten(arena_.link(*pin, dims().cache, Posward, std::nullopt));
  return true;
}

std::size_t VortexCore::collectGarbage() {
  std::size_t deadBefore = arena_.deadLinks();
  zigzag::expectWritten(arena_.compact());
  return deadBefore;
}

CellRef VortexCore::getOrCreateMemoPin(std::string_view opName) {
  auto pinOpt = findPin(opName);
  if (pinOpt) {
    return *pinOpt;
  }
  return pin(opName, std::nullopt);
}

std::optional<std::vector<CellValue>>
VortexCore::lookupMemo(CellRef memoPin, const std::vector<CellValue> &inputs) {
  const auto rendered = std::views::transform(
      [this](const CellRef cell) { return render(cell).value(); });
  const auto matches = [&](const CellRef entry) {
    return std::ranges::equal(inputsOf(entry) | rendered, inputs);
  };
  return zigzag::firstOf(zigzag::rankAfter(arena_, memoPin, dims().cache) |
                         std::views::filter(matches))
      .transform([&](const CellRef entry) {
        return outputsOf(entry) | rendered | std::ranges::to<std::vector>();
      });
}

void VortexCore::recordMemo(CellRef memoPin,
                            const std::vector<CellValue> &inputs,
                            const std::vector<CellValue> &outputs) {
  CellRef entry = arena_.makeCell();
  for (const auto &inVal : inputs) {
    CellRef inCell = arena_.makeCell();
    writeValue(inCell, 0, std::nullopt, inVal);
    bindInput(entry, inCell);
  }
  for (const auto &outVal : outputs) {
    CellRef outCell = arena_.makeCell();
    writeValue(outCell, 0, std::nullopt, outVal);
    bindOutput(entry, outCell);
  }

  // Insert entry at head of memoPin's +d.cache rank
  const auto oldHead = arena_.linked(memoPin, dims().cache, DimVector::POS);
  zigzag::expectWritten(
      arena_.link(memoPin, dims().cache, DimVector::POS, entry));
  if (oldHead) {
    zigzag::expectWritten(
        arena_.link(entry, dims().cache, DimVector::POS, *oldHead));
  }
}

bool VortexCore::flushMemo(std::string_view opName) { return flushPin(opName); }

bool VortexCore::retireMemo(std::string_view opName) {
  return retirePin(opName);
}

} // namespace zigzag::vortex
