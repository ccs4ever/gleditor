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
                                       CellRef &lastDimCell) {
  if (const auto existing = baseDimensionNamed(name)) {
    lastDimCell = *existing;
    return *existing;
  }
  CellRef dimCell = arena_.makeCell(name);
  zigzag::expectWritten(
      arena_.link(lastDimCell, dims_.dims, DimVector::POS, dimCell));
  lastDimCell = dimCell;
  return dimCell;
}

CellRef VortexCore::mintRole(const SystemRole role) {
  const CellRef cell = arena_.makeCell(roleName(role));
  zigzag::expectWritten(arena_.link(zigzag::rankTail(arena_, home_, dims_.role),
                                    dims_.role, Posward, cell));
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

  // System Dimension Genesis off home_
  const auto baseDims =
      arena_.base() ? arena_.base()->dimsDimension() : std::optional<DimRef>{};
  if (baseDims) {
    dims_.dims = *baseDims;
  } else {
    dims_.dims = arena_.makeCell("d.dims");
    zigzag::expectWritten(
        arena_.link(home_, dims_.dims, DimVector::POS, dims_.dims));
  }

  CellRef lastDim      = dims_.dims;
  dims_.grab           = mintNamedDimension("d.grab", lastDim);
  dims_.step           = mintNamedDimension("d.step", lastDim);
  dims_.spin           = mintNamedDimension("d.spin", lastDim);
  dims_.stack          = mintNamedDimension("d.stack", lastDim);
  dims_.contract       = mintNamedDimension("d.contract", lastDim);
  dims_.clone          = mintNamedDimension("d.clone", lastDim);
  dims_.cursors        = mintNamedDimension("d.cursors", lastDim);
  dims_.cache          = mintNamedDimension("d.cache", lastDim);
  dims_.vars           = mintNamedDimension("d.vars", lastDim);
  dims_.symbols        = mintNamedDimension("d.symbols", lastDim);
  dims_.values         = mintNamedDimension("d.values", lastDim);
  dims_.pinningCursors = mintNamedDimension("d.pinning-cursors", lastDim);
  dims_.name           = mintNamedDimension("d.name", lastDim);
  dims_.stdlib         = mintNamedDimension("d.stdlib", lastDim);
  dims_.clause         = mintNamedDimension("d.clause", lastDim);
  // d.scan is the one dimension vicon adds: a scanning cursor is a cell on
  // it, so minting is the same MakeCell-plus-SetLink genesis every system
  // dimension gets -- data, not a name the core learns (spec section 8.1).
  dims_.scan   = mintNamedDimension("d.scan", lastDim);
  dims_.stores = mintNamedDimension("d.stores", lastDim);
  dims_.role   = mintNamedDimension("d.role", lastDim);
  // A stored cell that is absent is marked by a self-link along this one, so
  // the arena is told which dimension to read before any reload resolves a
  // value (section 28, G9 part 2).
  dims_.absent =
      mintNamedDimension(std::string{zigzag::absentDimensionName}, lastDim);
  arena_.setAbsentDimension(dims_.absent);
  // The two dimensions Vlog's named and open terms need, minted with the rest
  // so every Vlog construction finds them rather than looking by name.
  dims_.open    = mintNamedDimension("d.open", lastDim);
  dims_.varName = mintNamedDimension("d.var-name", lastDim);
  // Fragment descriptor/image records are found by these dims, not by a
  // text key on d.vars (card FD).
  dims_.fragmentResult   = mintNamedDimension("d.fragment-result", lastDim);
  dims_.fragmentProduced = mintNamedDimension("d.fragment-produced", lastDim);
  dims_.fragmentPure     = mintNamedDimension("d.fragment-pure", lastDim);
  dims_.fragmentClosed   = mintNamedDimension("d.fragment-closed", lastDim);
  dims_.fragmentArity    = mintNamedDimension("d.fragment-arity", lastDim);
  dims_.fragmentParam    = mintNamedDimension("d.fragment-param", lastDim);
  dims_.imageFloor       = mintNamedDimension("d.image-floor", lastDim);
  dims_.imageOps         = mintNamedDimension("d.image-ops", lastDim);
  dims_.runtimeObjectClaim =
      mintNamedDimension(zigzag::runtimeObjectClaimDimensionName, lastDim);

  // Role cells hang off home along d.role like the stdlib modules off d.stdlib:
  // found by text only here, at genesis over a base that may already hold
  // them; everywhere else a role is its cell.
  for (const SystemRole role : kSystemRoles) {
    const auto existing =
        zigzag::firstOf(zigzag::rankAfter(arena_, home_, dims_.role) |
                        std::views::filter([&](const CellRef cell) {
                          return arena_.textOf(cell) == roleName(role);
                        }));
    const CellRef cell = existing ? *existing : mintRole(role);
    roles_[static_cast<std::size_t>(role)] = cell;
  }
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
  CellRef tail = zigzag::rankTail(arena_, dims_.dims, dims_.dims);
  return mintNamedDimension(name, tail);
}

std::optional<DimRef>
VortexCore::findDimension(const std::string_view name) const {
  return zigzag::firstOf(zigzag::rank(arena_, dims_.dims, dims_.dims) |
                         std::views::filter([&](const DimRef dim) {
                           return arena_.textOf(dim) == name;
                         }));
}

DimRef VortexCore::findOrMintDimension(const std::string_view name) {
  const auto minted = findDimension(name);
  return minted ? *minted : mintDimension(name);
}

std::optional<CellRef>
VortexCore::findModule(const std::string_view modulePath) const {
  return zigzag::firstOf(zigzag::rankAfter(arena_, home_, dims_.stdlib) |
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
      arena_.link(zigzag::rankTail(arena_, home_, dims_.stdlib), dims_.stdlib,
                  Posward, modCell));
  return modCell;
}

void VortexCore::exportSymbol(const CellRef moduleCell,
                              const std::string_view symbolName,
                              const CellRef entryOp) {
  const CellRef symCell = arena_.makeCell(symbolName);
  zigzag::expectWritten(arena_.link(symCell, dims_.values, Posward, entryOp));
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, moduleCell, dims_.symbols),
                  dims_.symbols, Posward, symCell));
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
        arena_.link(zigzag::rankTail(arena_, source, dims_.clone), dims_.clone,
                    DimVector::POS, fresh));
    return fresh;
  };
}

CellRef VortexCore::masterOf(const CellRef cell) const noexcept {
  return arena_.cloneMaster(cell, dims_.clone).value_or(cell);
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
  return zigzag::rank(arena_, arena_.linked(opcode, dims_.grab, side),
                      std::optional<DimRef>{dims_.step});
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
  const auto first = arena_.linked(opcode, dims_.grab, DimVector::POS);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims_.grab, DimVector::POS, slot));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims_.step), dims_.step,
                  DimVector::POS, slot));
}

void VortexCore::bindOutput(CellRef opcode, CellRef target) {
  if (!arena_.contains(opcode) || !arena_.contains(target)) {
    return;
  }
  const CellRef slot = makeSlot(arena_, target);

  // Link slot into opcode's output wing (-d.grab, then chain on +d.step)
  const auto first = arena_.linked(opcode, dims_.grab, DimVector::NEG);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims_.grab, DimVector::NEG, slot));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims_.step), dims_.step,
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
  if (arena_.linked(paramCell, dims_.spin, DimVector::NEG)) {
    return false;
  }
  return arena_.linked(paramCell, dims_.spin, DimVector::POS).has_value();
}

std::optional<CellRef> VortexCore::getPipelineHead(CellRef paramCell) const {
  if (paramCell == home_ || paramCell == noCell) {
    return std::nullopt;
  }
  if (arena_.linked(paramCell, dims_.spin, DimVector::NEG)) {
    return std::nullopt;
  }
  return arena_.linked(paramCell, dims_.spin, DimVector::POS);
}

void VortexCore::attachPipeline(CellRef paramCell, CellRef firstOp) {
  zigzag::expectWritten(
      arena_.link(paramCell, dims_.spin, DimVector::POS, firstOp));
}

std::vector<CellRef> VortexCore::contractOf(const CellRef opcode,
                                            const DimVector side) const {
  const auto first = arena_.linked(opcode, dims_.contract, side);
  if (!first) return {};
  return zigzag::rank(arena_, *first, dims_.step) |
         std::ranges::to<std::vector>();
}

void VortexCore::attachContract(const CellRef opcode, const DimVector side,
                                const CellRef conditionOp) {
  const auto first = arena_.linked(opcode, dims_.contract, side);
  if (!first) {
    zigzag::expectWritten(
        arena_.link(opcode, dims_.contract, side, conditionOp));
    return;
  }
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, *first, dims_.step), dims_.step,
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
      arena_.link(pinCursor, dims_.name, DimVector::POS, nameCell));
  if (targetNode) {
    zigzag::expectWritten(
        arena_.link(pinCursor, dims_.cache, DimVector::POS, *targetNode));
  }

  // Onto the tail of home_'s +d.pinning-cursors rank.
  zigzag::expectWritten(
      arena_.link(zigzag::rankTail(arena_, home_, dims_.pinningCursors),
                  dims_.pinningCursors, DimVector::POS, pinCursor));
  return pinCursor;
}

std::optional<CellRef> VortexCore::findPin(std::string_view name) const {
  const auto named = [&](const CellRef pin) {
    return zigzag::step(arena_, pin, dims_.name)
        .transform(
            [&](const CellRef label) { return arena_.textOf(label) == name; })
        .value_or(false);
  };
  return zigzag::firstOf(
      zigzag::rankAfter(arena_, home_, dims_.pinningCursors) |
      std::views::filter(named));
}

bool VortexCore::flushPin(std::string_view name) {
  auto pinOpt = findPin(name);
  if (!pinOpt) {
    return false;
  }
  zigzag::expectWritten(
      arena_.link(*pinOpt, dims_.cache, DimVector::POS, std::nullopt));
  return true;
}

bool VortexCore::retirePin(std::string_view name) {
  const auto pin = findPin(name);
  if (!pin) {
    return false;
  }
  // A link keeps both of its ends (ArenaManifold::link), so the pin's negward
  // neighbour is the cell that points at it -- home_ for the first pin.
  const auto prev = arena_.linked(*pin, dims_.pinningCursors, Negward);
  const auto next = arena_.linked(*pin, dims_.pinningCursors, Posward);
  if (!prev) return false;
  zigzag::expectWritten(
      arena_.link(*prev, dims_.pinningCursors, Posward, next));
  zigzag::expectWritten(
      arena_.link(*pin, dims_.pinningCursors, Posward, std::nullopt));
  zigzag::expectWritten(arena_.link(*pin, dims_.cache, Posward, std::nullopt));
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
  return zigzag::firstOf(zigzag::rankAfter(arena_, memoPin, dims_.cache) |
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
  const auto oldHead = arena_.linked(memoPin, dims_.cache, DimVector::POS);
  zigzag::expectWritten(
      arena_.link(memoPin, dims_.cache, DimVector::POS, entry));
  if (oldHead) {
    zigzag::expectWritten(
        arena_.link(entry, dims_.cache, DimVector::POS, *oldHead));
  }
}

bool VortexCore::flushMemo(std::string_view opName) { return flushPin(opName); }

bool VortexCore::retireMemo(std::string_view opName) {
  return retirePin(opName);
}

} // namespace zigzag::vortex
