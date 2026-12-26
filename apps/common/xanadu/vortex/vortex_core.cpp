#include "common/xanadu/vortex/vortex_core.hpp"

#include <bit>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>

#include <gleditor/logging.hpp>

#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/truthiness.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {

VortexCore::VortexCore(ArenaManifold &arena) : arena_(arena) { initGenesis(); }

CellRef VortexCore::mintNamedDimension(std::string_view name, CellRef &rankTail,
                                       const DimRef dimsDim) {
  // A dimension the base already names is reused where it sits, and the tail
  // stays where it was: chaining the next mint off a base dimension would
  // overwrite that dimension's own posward link and cut every base dimension
  // after it out of the rank.
  if (const auto existing = baseDimensionNamed(name)) return *existing;
  CellRef dimCell = arena_.makeCell(name);
  zigzag::expectWritten(
      arena_.link(rankTail, dimsDim, DimVector::POS, dimCell));
  rankTail = dimCell;
  for (KnownDimension *const known : {&thunk_, &origin_})
    if (name == known->name) remember(*known, dimCell);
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

  // New dimensions append after whatever the base's rank already holds.
  CellRef rankTail = zigzag::rankTail(arena_, dimsDim, dimsDim);
  const auto mint  = [&](const std::string_view name) {
    return mintNamedDimension(name, rankTail, dimsDim);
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
  const DimRef stores         = mint("d.stores");
  const DimRef role           = mint("d.role");
  // A stored cell that is absent is marked by a self-link along this one, so
  // the arena is told which dimension to read before any reload resolves a
  // value (section 28, G9 part 2).
  const DimRef absent = mint(zigzag::absentDimensionName);
  arena_.setAbsentDimension(absent);
  // The two dimensions Vlog's named and open terms need, minted with the rest
  // so every Vlog construction finds them rather than looking by name.
  const DimRef open    = mint("d.open");
  const DimRef varName = mint("d.var-name");
  // RunResume's dynamic-fragment result protocol. A frontend's other
  // fragment and image fields are its own dimensions, minted by the frontend.
  const DimRef fragmentResult   = mint("d.fragment-result");
  const DimRef fragmentProduced = mint("d.fragment-produced");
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
                clause, stores, absent, open, varName, fragmentResult,
                fragmentProduced, std::optional<DimRef>{runtimeObjectClaim});
  // A base, or the arena itself, may already hold lazy values and copies.
  for (KnownDimension *const known : {&thunk_, &origin_})
    if (const auto found = findDimension(known->name)) remember(*known, *found);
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

std::optional<DimRef> VortexCore::whereIs(KnownDimension &known) const {
  if (!known.cell) return std::nullopt;
  if (arena_.contains(*known.cell) &&
      arena_.epochOfCell(*known.cell) == known.epoch)
    return known.cell;
  // Released, or moved by a collection: look once more, and remember either
  // answer until the next one is minted.
  known.cell.reset();
  const auto found = findDimension(known.name);
  if (found) remember(known, *found);
  return found;
}

void VortexCore::remember(KnownDimension &known, const DimRef dim) const {
  known.cell  = dim;
  known.epoch = arena_.epochOfCell(dim);
}

std::optional<DimRef> VortexCore::thunkDimension() const {
  return whereIs(thunk_);
}

DimRef VortexCore::mintThunkDimension() {
  if (const auto known = thunkDimension()) return *known;
  const DimRef dim = findOrMintDimension(thunkDimensionName);
  remember(thunk_, dim);
  return dim;
}

std::optional<DimRef> VortexCore::originDimension() const {
  return whereIs(origin_);
}

std::optional<CellRef> VortexCore::originOf(const CellRef copy) const {
  const auto dim = originDimension();
  if (!dim) return std::nullopt;
  const auto edge = arena_.linked(masterOf(copy), *dim, DimVector::POS);
  if (!edge) return std::nullopt;
  const auto original = referenceTarget(*edge);
  if (!original || !arena_.contains(*original) ||
      render(*original) != render(copy))
    return std::nullopt;
  return original;
}

void VortexCore::setOrigin(const CellRef copy, const CellRef original) {
  const auto named = makeReference(originOf(original).value_or(original));
  if (!named) return;
  auto dim = whereIs(origin_);
  if (!dim) {
    dim = findOrMintDimension(originDimensionName);
    remember(origin_, *dim);
  }
  zigzag::expectWritten(
      arena_.link(masterOf(copy), *dim, DimVector::POS, *named));
}

std::optional<DimRef>
VortexCore::findDimension(const std::string_view name) const {
  if (const auto found = foundDimensions_.find(name);
      found != foundDimensions_.end()) {
    const auto [cell, epoch] = found->second;
    if (arena_.contains(cell) && arena_.witnessHolds(cell, epoch) &&
        (cell == dims().dims ||
         arena_.linked(cell, dims().dims, DimVector::NEG)) &&
        arena_.textOf(cell) == name)
      return cell;
    foundDimensions_.erase(found);
  }
  const auto found =
      zigzag::firstOf(zigzag::rank(arena_, dims().dims, dims().dims) |
                      std::views::filter([&](const DimRef dim) {
                        return arena_.textOf(dim) == name;
                      }));
  if (found)
    if (const auto epoch = arena_.epochOfCell(*found))
      foundDimensions_.insert_or_assign(std::string{name},
                                        FoundDimension{*found, *epoch});
  return found;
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
      {"d.stores", &SystemDimensions::stores},
      {zigzag::absentDimensionName, &SystemDimensions::absent},
      {"d.open", &SystemDimensions::open},
      {"d.var-name", &SystemDimensions::varName},
      {"d.fragment-result", &SystemDimensions::fragmentResult},
      {"d.fragment-produced", &SystemDimensions::fragmentProduced},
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
  // P15 (spec §6.5/M10): each live VM protects its own registered opcode
  // masters; a write is refused if any map claims this cell.
  const bool guarded =
      std::ranges::any_of(writeGuards_, [master](const auto &entry) {
        return entry.second(master);
      });
  if (guarded) {
    if (fault != nullptr) {
      *fault = WriteFault::OpcodeKind;
    }
    GLEDITOR_LOG_DEBUG("vortex.meta",
                       "P15: program-value write to opcode-kind cell {} "
                       "refused",
                       master);
    return std::nullopt;
  }
  if (const auto origin = originDimension();
      origin && arena_.linked(master, *origin, DimVector::POS))
    zigzag::expectWritten(arena_.unlink(master, *origin, DimVector::POS));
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

CellRef VortexCore::sentinel(std::optional<Sentinel> &slot,
                             const std::string_view content) {
  // Minted on first use, which may be inside a mark: if that mark is
  // released the number goes back to the arena and the next cell minted
  // takes it, so a held ref would silently name that cell. The epoch
  // witness catches it, and the sentinel is minted again.
  if (!slot || arena_.epochOfCell(slot->cell) != slot->epoch) {
    const CellRef cell = arena_.makeCell(content);
    slot =
        Sentinel{.cell = cell, .epoch = arena_.epochOfCell(cell).value_or(0)};
  }
  return slot->cell;
}

CellRef VortexCore::noneCell() {
  // The payload is the ref, not the content: the `#`-host ops' empty arm
  // carries `int64(noneCell())`, so the cell only needs a stable identity.
  // Naming it keeps a stray render legible in a dump.
  return sentinel(noneCell_, "none");
}

CellRef VortexCore::emptyListCell() {
  // Same contract as noneCell(): the payload is the ref identity, and
  // the cell must never gain links or content — rank ops treat it as
  // the empty sequence before any shape walk.
  return sentinel(emptyListCell_, "[]");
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

std::expected<std::vector<CellRef>, ScopedRefusal>
VortexCore::rawWingSlotsOf(CellRef opcode, DimVector side,
                           std::size_t maxSlots) const {
  std::vector<CellRef> slots;
  std::unordered_set<CellRef> seen;
  auto slot = arena_.linked(opcode, dims().grab, side);
  while (slot) {
    arena_.consumeWork();
    if (slots.size() >= maxSlots || !seen.insert(*slot).second)
      return std::unexpected(ScopedRefusal::InvalidOperands);
    slots.push_back(*slot);
    slot = arena_.linked(*slot, dims().step, DimVector::POS);
  }
  return slots;
}

std::vector<CellRef> VortexCore::inputsOf(CellRef opcode) const {
  return wingOf(opcode, DimVector::POS);
}

std::vector<CellRef> VortexCore::outputsOf(CellRef opcode) const {
  return wingOf(opcode, DimVector::NEG);
}

std::vector<CellRef> VortexCore::rawWingSlotsOf(CellRef opcode,
                                                bool rightWing) const {
  const auto side  = rightWing ? DimVector::NEG : DimVector::POS;
  const auto first = arena_.linked(opcode, dims().grab, side);
  if (!first) return {};
  return zigzag::rank(arena_, *first, dims().step) |
         std::ranges::to<std::vector>();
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
