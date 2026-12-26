// The `#`-labelled host operations the vagent compiler emits inline
// (maps, ranks, ranges, Opt, Bool, hypertime, zigzag cell access, env, io),
// serviced through VortexVM's host-op handler. Native routines a module
// exports run through dispatchRoutine, the same body runHostRoutine uses.
//
// A cell operand arrives as a CellReference. The metacircular frontend still
// passes some cells as their numbers, so cellArg also accepts an integer that
// names a live cell until those call sites move to references. A cell result
// leaves as a CellReference.

#include "common/xanadu/vortex/vortex_stdlib.hpp"

#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex {

namespace {

std::int64_t toInt64(const CellValue &v) {
  if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
  if (const auto *d = std::get_if<double>(&v))
    return static_cast<std::int64_t>(*d);
  if (const auto *b = std::get_if<bool>(&v)) return *b ? 1 : 0;
  if (const auto *s = std::get_if<std::string>(&v)) {
    try {
      return std::stoll(*s);
    } catch (...) {
      return 0;
    }
  }
  return 0;
}

} // namespace

std::vector<CellValue>
VortexStdLib::serviceHostOp(CellRef fnOp, const std::vector<CellValue> &args) {
  if (fnOp == noCell || !core_.arena().contains(fnOp)) return {};
  // A host-op re-entry for a routine entry currently mid-run is the entry
  // Nop's own step, not a nested call.
  if (std::ranges::find(suppressedHostOps_, fnOp) != suppressedHostOps_.end())
    return {};
  if (const auto routine = routineOf(fnOp)) {
    noteRanInPlace();
    return dispatchRoutine(*routine, args);
  }
  // The unary math primitives take exactly one operand.
  if (const auto kind = vm_.getOpcodeKind(fnOp);
      (kind == OpcodeKind::Exp || kind == OpcodeKind::Ln ||
       kind == OpcodeKind::Sqrt) &&
      args.size() != 1) {
    return {};
  }

  const auto cellArg = [this](const std::vector<CellValue> &values,
                              const std::size_t i) -> CellRef {
    if (i >= values.size()) return noCell;
    if (const auto *reference = std::get_if<CellReference>(&values[i]))
      return reference->cell;
    if (const auto *number = std::get_if<std::int64_t>(&values[i])) {
      const auto cell = static_cast<CellRef>(*number);
      return *number > 0 && core_.arena().contains(cell) ? cell : noCell;
    }
    return noCell;
  };
  const auto cellOut = [](const std::optional<CellRef> cell) -> CellValue {
    return CellValue{CellReference{cell.value_or(noCell)}};
  };
  const auto noneValue = [this]() -> CellValue {
    return CellValue{CellReference{core_.noneCell()}};
  };
  const auto isNone = [this](const CellValue &value) {
    if (const auto *reference = std::get_if<CellReference>(&value))
      return reference->cell == core_.noneCell() || reference->cell == noCell;
    if (const auto *number = std::get_if<std::int64_t>(&value))
      return *number == static_cast<std::int64_t>(core_.noneCell());
    return false;
  };

  const std::string opName{core_.arena().textOf(fnOp)};
  if (opName.starts_with("#ZZ_")) {
    if (opName == "#ZZ_STEP") {
      std::optional<CellRef> cursor;
      if (!args.empty()) {
        const auto value = cellArg(args, 0);
        if (value != noCell) cursor = value;
      }
      DimRef dim    = args.size() > 1 ? cellArg(args, 1) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      const auto next = zzStep(cursor, dim, dir);
      return {cellOut(next)};
    }
    if (opName == "#ZZ_INSERT") {
      CellRef cursor = args.empty() ? noCell : cellArg(args, 0);
      DimRef dim     = args.size() > 1 ? cellArg(args, 1) : noCell;
      DimVector dir  = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      std::string text =
          args.size() > 3 && std::holds_alternative<std::string>(args[3])
              ? std::get<std::string>(args[3])
              : "";
      return {cellOut(zzInsert(cursor, dim, dir, text).value_or(noCell))};
    }
    if (opName == "#ZZ_UNLINK") {
      CellRef cursor = args.empty() ? noCell : cellArg(args, 0);
      DimRef dim     = args.size() > 1 ? cellArg(args, 1) : noCell;
      DimVector dir  = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      return {cellOut(zzUnlink(cursor, dim, dir).value_or(noCell))};
    }
    if (opName == "#ZZ_LINK") {
      CellRef cellA = args.empty() ? noCell : cellArg(args, 0);
      CellRef cellB = args.size() > 1 ? cellArg(args, 1) : noCell;
      DimRef dim    = args.size() > 2 ? cellArg(args, 2) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 3 && toInt64(args[3]) < 0) {
        dir = DimVector::NEG;
      }
      return {cellOut(zzLink(cellA, cellB, dim, dir).value_or(noCell))};
    }
    if (opName == "#ZZ_DELETE") {
      CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      return {cellOut(zzDelete(cell).value_or(noCell))};
    }
    if (opName == "#ZZ_CLONE_CHAIN") {
      CellRef sym = args.empty() ? noCell : cellArg(args, 0);
      CellRef tgt = args.size() > 1 ? cellArg(args, 1) : noCell;
      return {cellOut(zzCloneToChain(sym, tgt))};
    }
    if (opName == "#ZZ_DUPLICATE") {
      CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      return {cellOut(zzDuplicate(cell).value_or(noCell))};
    }
    if (opName == "#ZZ_MAKE_CELL") {
      std::string text =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      const auto made = zzMakeCell(text).value_or(noCell);
      return {cellOut(made)};
    }
    if (opName == "#ZZ_TEXT_OF") {
      CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      // text_of is Str-typed: a cell that is not there has no text, which
      // reads as the empty string rather than the Opt-none an untyped
      // host op answers, so a Str slot never receives a reference.
      return {zzTextOf(cell).value_or(std::string{})};
    }
    if (opName == "#ZZ_SET_TEXT") {
      CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      std::string text =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      return {zzSetText(cell, text)};
    }
    if (opName == "#ZZ_SET_VALUE") {
      CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      CellValue val =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      return {zzSetValue(cell, val)};
    }
    if (opName == "#ZZ_RESOLVE_DIM") {
      std::string name =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      return {cellOut(zzResolveDim(name).value_or(noCell))};
    }
    if (opName == "#ZZ_PROMOTE") {
      CellRef root = args.empty() ? noCell : cellArg(args, 0);
      std::optional<std::size_t> maxOps;
      // A budget of 0 or less is unbounded. A noneCell ref from older
      // callers is a mint-order-dependent arena index that must read as
      // unbounded too, not as a small or large op count.
      if (args.size() > 1 && toInt64(args[1]) > 0 && !isNone(args[1])) {
        maxOps = static_cast<std::size_t>(toInt64(args[1]));
      }
      auto ver = zzPromote(root, maxOps);
      if (ver) return {*ver};
      return {noneValue()};
    }
    if (opName == "#ZZ_FOLLOW") {
      // `zz.follow(cell, "d.name")` — the .vagent-facing single-link read.
      // #ZZ_STEP returns int64(noCell) for an absent link, which the
      // Opt contract cannot distinguish from an engaged cellref; this op
      // resolves the dim name and encodes the Posward link as Opt<Cell>
      // (engaged → cellref, absent → noneCell) so `??`, `?`, `!` and
      // `!= none` compose in expression position — the reach the
      // top-level-only std:meta grab_of/step_of/link_of verbs lack.
      const CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      const std::string dimName =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      if (cell == noCell || !core_.arena().contains(cell)) {
        return {noneValue()};
      }
      const auto dim = zzResolveDim(dimName);
      if (!dim) return {noneValue()};
      const auto target = core_.readLink(cell, *dim, DimVector::POS);
      return {CellValue{CellReference{target.value_or(core_.noneCell())}}};
    }
    if (opName == "#ZZ_SET_LINK") {
      // `zz.set_link(cell, "d.step", target)` — the .vagent-facing
      // name-keyed Posward link write, the write-side counterpart of
      // zz.follow. The raw #ZZ_LINK op takes a DimRef int64 and a dir
      // int that .vagent source cannot produce; this resolves the dim
      // name and always links Posward, returning Bool success. Single
      // Posward links only — rank appends (vars records) still go
      // through the meta verbs' rankTail path.
      const CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      const std::string dimName =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      const CellRef target = args.size() > 2 ? cellArg(args, 2) : noCell;
      const auto dim       = zzResolveDim(dimName);
      if (!dim || cell == noCell || target == noCell ||
          !core_.arena().contains(cell) || !core_.arena().contains(target)) {
        return {false};
      }
      return {core_.setLink(cell, *dim, DimVector::POS, target).has_value()};
    }
    if (opName == "#ZZ_INT_OF") {
      // `zz.int_of(cell)` — read an int64 scalar cell as Opt<Int>. R1 vars
      // records store line/col/priority/native/effect/planBindings as
      // makeScalarCell int64s that zz.text_of renders ""; this is the typed
      // read the .vagent reader needs for full field parity. Engaged → the
      // int64 payload, absent/non-scalar → noneCell, matching the Opt
      // contract #OPT_* ops compare against.
      const CellRef cell = args.empty() ? noCell : cellArg(args, 0);
      if (cell == noCell || !core_.arena().contains(cell)) {
        return {noneValue()};
      }
      const auto value = core_.arena().asInt64(cell);
      return {value ? CellValue{*value} : noneValue()};
    }
  }
  if (opName.starts_with("#ENV_")) {
    if (opName == "#ENV_ARGS") {
      return {cellOut(envArgs())};
    }
    if (opName == "#ENV_GET_VAR") {
      std::string key =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      auto val = envGetVar(key);
      if (val) return {*val};
      return {};
    }
  }
  if (opName.starts_with("#IO_")) {
    if (opName == "#IO_READ_FILE") {
      std::string path =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      auto content = ioReadFile(path);
      if (content) return {*content};
      return {};
    }
    if (opName == "#IO_READ_STDIN") {
      auto content = ioReadStdin();
      if (content) return {*content};
      return {};
    }
    if (opName == "#IO_PRINT") {
      std::string text =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      ioPrint(text);
      return {};
    }
    if (opName == "#IO_EPRINT") {
      std::string text =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      ioEprint(text);
      return {};
    }
  }
  if (opName.starts_with("#MAP_")) {
    if (opName == "#MAP_CREATE") {
      return {CellValue{CellReference{createMap()}}};
    }
    if (opName == "#MAP_SET") {
      CellRef mapRoot = args.empty() ? noCell : cellArg(args, 0);
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      CellValue val =
          args.size() > 2 ? args[2] : CellValue(static_cast<std::int64_t>(0));
      const std::int64_t marks =
          args.size() > 3 ? toInt64(args[3]) : std::int64_t{0};
      mapSet(mapRoot, key, val, marks);
      return {CellValue{CellReference{mapRoot}}};
    }
    if (opName == "#MAP_GET") {
      CellRef mapRoot = args.empty() ? noCell : cellArg(args, 0);
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      auto val = mapGet(mapRoot, key);
      if (val) return {*val};
      return {};
    }
    if (opName == "#MAP_HAS") {
      CellRef mapRoot = args.empty() ? noCell : cellArg(args, 0);
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      return {mapHas(mapRoot, key)};
    }
    if (opName == "#MAP_KEYS") {
      CellRef mapRoot = args.empty() ? noCell : cellArg(args, 0);
      auto keys       = mapKeys(mapRoot);
      return {cellOut(createTermList(keys))};
    }
    if (opName == "#MAP_LEN") {
      CellRef mapRoot = args.empty() ? noCell : cellArg(args, 0);
      return {static_cast<std::int64_t>(mapLen(mapRoot))};
    }
  }
  // `bool_not(b)` — Bool-valued negation shared across vortex. Strict
  // domain: only int64{0,1} or bool{true,false} flip; every other
  // payload (including numeric strings that toInt64 would coerce to 0)
  // refuses with an empty result rather than silently coercing.
  if (opName == "#BOOL_NOT") {
    if (args.empty()) return {};
    const auto &arg = args[0];
    std::int64_t value;
    if (std::holds_alternative<bool>(arg))
      value = std::get<bool>(arg) ? 1 : 0;
    else if (std::holds_alternative<std::int64_t>(arg))
      value = std::get<std::int64_t>(arg);
    else
      return {};
    if (value != 0 && value != 1) return {};
    return {value == 0};
  }
  // `bool_and`/`bool_or` — the value-level Bool operators shared across
  // vortex (spec §8.4 levels 6–7). Same strict domain as #BOOL_NOT:
  // int64{0,1} or bool payloads only; anything else refuses empty.
  if (opName == "#BOOL_AND" || opName == "#BOOL_OR") {
    if (args.size() < 2) return {};
    const auto strictBool = [](const CellValue &v) -> std::optional<bool> {
      if (std::holds_alternative<bool>(v)) return std::get<bool>(v);
      if (std::holds_alternative<std::int64_t>(v)) {
        const auto i = std::get<std::int64_t>(v);
        if (i == 0) return false;
        if (i == 1) return true;
      }
      return std::nullopt;
    };
    const auto a = strictBool(args[0]);
    const auto b = strictBool(args[1]);
    if (!a || !b) return {};
    return {opName == "#BOOL_AND" ? (*a && *b) : (*a || *b)};
  }
  // Track 4C's `Opt` ops. `none` is the canonical `core_.noneCell()` ref
  // carried as an int64 payload — the same identity the VM's empty-host-
  // result arm and the compiler's `none` literal emit.
  if (opName == "#OPT_IS_SOME" || opName == "#OPT_UNWRAP" ||
      opName == "#OPT_UNWRAP_SOFT" || opName == "#OPT_UNWRAP_HARD" ||
      opName == "#OPT_COALESCE") {
    const auto isNoneAt = [&](std::size_t i) {
      return i < args.size() && isNone(args[i]);
    };
    if (opName == "#OPT_IS_SOME") {
      return {!isNoneAt(0)};
    }
    if (opName == "#OPT_UNWRAP" || opName == "#OPT_UNWRAP_SOFT" ||
        opName == "#OPT_UNWRAP_HARD") {
      // `x?` soft unwrap: some → the payload, none → none (never traps).
      // `x!` hard unwrap is meant to fault on none; the host-op ABI has
      // no trap channel yet, so it degrades to the same none payload —
      // the checker's static unwrap is the guard that matters today.
      return {isNoneAt(0) ? noneValue() : args[0]};
    }
    // `x ?? d`: some → payload, none → the default operand.
    return {isNoneAt(0) && args.size() > 1 ? args[1] : args[0]};
  }
  // The list ops read any list shape (rankElements): a cons term, which is how
  // VAgent holds a list and what every op here that gives a list gives, a
  // stdlib rank or a container head. `#RANK_AT`, `#RANK_SIZE`, `#RANK_TAIL` and
  // `#RANK_SLICE` count from 1, as a tuple's positions and a string's do;
  // `#LIST_AT` and `#LIST_SLICE` count from 0, as VAgent's own lists do.
  if (opName == "#RANK_AT" || opName == "#LIST_AT") {
    // `list[i]`: a positional read; a position outside the list is the
    // canonical none, which fails the read.
    const bool fromZero = opName == "#LIST_AT";
    const CellRef head  = args.empty() ? noCell : cellArg(args, 0);
    const std::int64_t index =
        (args.size() > 1 ? toInt64(args[1]) : std::int64_t{0}) +
        (fromZero ? 1 : 0);
    if (head == noCell || isEmptyList(head) || index < 1) {
      return {noneValue()};
    }
    const auto items = rankElements(head);
    const auto pos   = static_cast<std::size_t>(index - 1);
    if (pos >= items.size()) {
      return {noneValue()};
    }
    return {items[pos]};
  }
  if (opName == "#RANK_TAIL") {
    // `[p…, ...rest]` — the tail is a fresh list of the elements after
    // position `skip` (0-based). Rebuilt through createTermList so the tail
    // never aliases the subject's spine — push/pop mutate links in
    // place, and a shared tail would corrupt the parent list. An
    // exhausted tail is the canonical empty-list cell.
    const CellRef head = args.empty() ? noCell : cellArg(args, 0);
    const std::int64_t skip =
        args.size() > 1 ? toInt64(args[1]) : std::int64_t{0};
    if (head == noCell || isEmptyList(head) || skip <= 0) {
      return {CellValue{CellReference{
          head == noCell || isEmptyList(head) ? core_.emptyListCell() : head}}};
    }
    const auto items = rankElements(head);
    if (static_cast<std::size_t>(skip) >= items.size()) {
      return {CellValue{CellReference{core_.emptyListCell()}}};
    }
    return {CellValue{CellReference{createTermList(
        std::vector<CellValue>(items.begin() + skip, items.end()))}}};
  }
  if (opName == "#RANK_SLICE" || opName == "#LIST_SLICE") {
    // `list[start..end]`: the list analogue of StrSlice. `#RANK_SLICE` is a
    // 1-based inclusive interval with the same negative from-end wrap (N+1+k)
    // and the same empty (`end == start-1`) vs out-of-bounds split.
    // `#LIST_SLICE` is VAgent's: counted from 0, inclusive, with no wrap, so a
    // negative index is out of bounds. Rebuilt through createTermList so the
    // slice never aliases the subject's spine, matching #RANK_TAIL's copy
    // discipline. An out-of-bounds slice names noneCell, the same failure
    // channel #RANK_AT uses for an out-of-range position.
    const bool fromZero      = opName == "#LIST_SLICE";
    const CellRef head       = args.empty() ? noCell : cellArg(args, 0);
    const std::int64_t rawLo = args.size() > 1 ? toInt64(args[1]) : 0;
    const std::int64_t rawHi = args.size() > 2 ? toInt64(args[2]) : 0;
    const auto items         = head == noCell || isEmptyList(head)
                                   ? std::vector<CellValue>{}
                                   : rankElements(head);
    const auto sz            = static_cast<std::int64_t>(items.size());
    std::int64_t lo          = rawLo;
    std::int64_t hi          = rawHi;
    if (fromZero) {
      ++lo;
      ++hi;
    } else {
      if (lo < 0) lo = sz + 1 + lo;
      if (hi < 0) hi = sz + 1 + hi;
    }
    if (hi == lo - 1 && (!fromZero || (lo >= 1 && lo <= sz + 1))) {
      return {CellValue{CellReference{core_.emptyListCell()}}};
    }
    if (head == noCell || isEmptyList(head)) {
      return fromZero ? std::vector<CellValue>{noneValue()}
                      : std::vector<CellValue>{
                            CellValue{CellReference{core_.emptyListCell()}}};
    }
    if (lo < 1 || hi > sz || hi < lo - 1) {
      return {noneValue()};
    }
    return {CellValue{CellReference{createTermList(std::vector<CellValue>(
        items.begin() + (lo - 1), items.begin() + hi))}}};
  }
  if (opName == "#RANGE_LIST") {
    // `a..b [by c]` materialized to List<Int> — the inclusive Int sequence
    // a range value denotes. The `step > 0 ? cur <= hi : cur >= hi` bound
    // is the for-loop's `(hi - cur) * step >= 0 && step != 0` predicate
    // rewritten without the multiply, so value and iteration agree and a
    // huge bound can't overflow the product. A zero step (or an
    // unreachable direction) yields the canonical empty list, matching
    // the loop's zero-iteration case.
    const std::int64_t lo   = args.empty() ? 0 : toInt64(args[0]);
    const std::int64_t hi   = args.size() > 1 ? toInt64(args[1]) : 0;
    const std::int64_t step = args.size() > 2 ? toInt64(args[2]) : 1;
    std::vector<CellValue> items;
    if (step != 0) {
      for (std::int64_t cur = lo; step > 0 ? cur <= hi : cur >= hi;
           cur += step) {
        items.emplace_back(cur);
      }
    }
    return {cellOut(createTermList(items))};
  }
  if (opName == "#RANK_SIZE") {
    // Length probe for any list shape: a cons term or a rank, counted on the
    // links alone, without rendering every element of a rank.
    const CellRef head = args.empty() ? noCell : cellArg(args, 0);
    if (head == noCell || isEmptyList(head)) {
      return {std::int64_t{0}};
    }
    if (const auto terms = termElements(head))
      return {static_cast<std::int64_t>(terms->size())};
    const auto grabbed = rank(core_.arena(), head, core_.dims().grab) |
                         std::views::drop(1) | std::ranges::to<std::vector>();
    std::size_t size = 0;
    if (!grabbed.empty()) {
      size = 1 + static_cast<std::size_t>(std::ranges::distance(rankAfter(
                     core_.arena(), grabbed.front(), core_.dims().step)));
    } else {
      // stdlib shape: the head IS element 0, so the rank count is the
      // length. A bare unlinked head (never produced by `[]` now that
      // it names emptyListCell) still counts as 1, matching #RANK_AT's
      // lone-head normalization.
      size = static_cast<std::size_t>(
          std::ranges::distance(rank(core_.arena(), head, core_.dims().step)));
    }
    return {static_cast<std::int64_t>(size)};
  }
  if (opName.starts_with("#HYPER_")) {
    const auto strArg = [&args](std::size_t i) -> std::string {
      if (i >= args.size()) return "";
      return std::holds_alternative<std::string>(args[i])
                 ? std::get<std::string>(args[i])
                 : std::to_string(toInt64(args[i]));
    };
    if (opName == "#HYPER_LCA") {
      auto res = hyperLca(strArg(0), strArg(1));
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_PATH") {
      auto p = hyperPath(strArg(0));
      std::vector<CellValue> items;
      items.reserve(p.size());
      for (auto &s : p) items.emplace_back(std::move(s));
      return {cellOut(createTermList(items))};
    }
    if (opName == "#HYPER_IS_ANCESTOR_OF") {
      return {hyperIsAncestorOf(strArg(0), strArg(1))};
    }
    if (opName == "#HYPER_DEPTH") {
      auto d = hyperDepth(strArg(0));
      if (d) return {*d};
      return {};
    }
    if (opName == "#HYPER_JUMP_ANCESTOR") {
      std::int64_t steps = args.size() > 1 ? toInt64(args[1]) : 0;
      auto res           = hyperJumpAncestor(strArg(0), steps);
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_PARENT") {
      auto res = hyperParent(strArg(0));
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_NEXT") {
      auto res = hyperNext(strArg(0));
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_CHILDREN") {
      const auto kids = hyperChildren(strArg(0));
      if (!kids) return {};
      std::vector<CellValue> items;
      items.reserve(kids->size());
      for (auto &s : *kids) items.emplace_back(std::move(s));
      return {cellOut(createTermList(items))};
    }
    if (opName == "#HYPER_BRANCH") {
      std::int64_t ord = args.size() > 1 ? toInt64(args[1]) : 1;
      auto res         = hyperBranch(strArg(0), ord);
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_BRANCH_LETTERS") {
      std::int64_t ord = args.empty() ? 1 : toInt64(args[0]);
      return {hyperBranchLetters(ord)};
    }
    if (opName == "#HYPER_LATEST") {
      auto res = hyperLatest();
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_HEAD") {
      auto res = hyperHead();
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_HEADS") {
      auto heads = hyperHeads();
      std::vector<CellValue> items;
      items.reserve(heads.size());
      for (auto &s : heads) items.emplace_back(std::move(s));
      return {cellOut(createTermList(items))};
    }
    if (opName == "#HYPER_REPOINT_HEAD") {
      return {hyperRepointHead(strArg(0))};
    }
    if (opName == "#HYPER_TO_STR") {
      auto res = hyperToStr(strArg(0));
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_PARSE") {
      auto res = hyperParse(strArg(0));
      if (res) return {*res};
      return {};
    }
    if (opName == "#HYPER_CMP") {
      // MicroVersion ordering for the compiler's Bool-valued comparisons:
      // the operator<=> sign as an Int the caller compares against 0.
      auto c = hyperCmp(strArg(0), strArg(1));
      if (c) return {*c};
      return {};
    }
  }
  // A `#`-labelled Nop no dispatch above recognised is an inert marker.
  if (opName.starts_with("#")) return {};

  // A wing routine: write the actuals to its inputs, run it, read its results.
  const auto it = routineBindings_.find(fnOp);
  if (it == routineBindings_.end()) return {};
  const auto &bindings = it->second;
  for (std::size_t i = 0;
       i < std::min(args.size(), bindings.inputParams.size()); ++i)
    std::ignore =
        core_.writeValue(bindings.inputParams[i], 0, std::nullopt, args[i]);
  const CellRef cursor = vm_.spawnCursor(fnOp, "call");
  HostOpSuppression suppress{*this, fnOp};
  if (!vm_.run(cursor, 100).success) return {};
  std::vector<CellValue> results;
  results.reserve(bindings.outputParams.size());
  for (const CellRef outCell : bindings.outputParams)
    if (auto value = core_.render(outCell))
      results.push_back(std::move(*value));
  return results;
}

} // namespace zigzag::vortex
