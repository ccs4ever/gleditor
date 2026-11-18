/**
 * @file vortex_stdlib.cpp
 * @brief Implementation of Vortex Standard Library in Vortex.
 */
#include "common/xanadu/vortex/vortex_stdlib.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

#include <gleditor/logging.hpp>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/spool_write.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/stdlib_image.hpp"
#include "common/xanadu/vortex/stdlib_image_format.hpp"
#include "common/xanadu/vortex/vortex_worker_pool.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

using xanadu::MicroversionId;

namespace {

std::optional<CellRef> cellRefArgument(ArenaManifold &arena,
                                       const CellRef argument) {
  if (const auto value = arena.asInt64(argument)) {
    if (*value < 0 || static_cast<std::uint64_t>(*value) >
                          std::numeric_limits<CellRef>::max()) {
      return std::nullopt;
    }
    const auto cell = static_cast<CellRef>(*value);
    return arena.contains(cell) ? std::optional<CellRef>{cell} : std::nullopt;
  }
  return arena.contains(argument) ? std::optional<CellRef>{argument}
                                  : std::nullopt;
}

/// Link @p cells into one rank along @p dim and answer its optional head.
/// An empty vector is a valid empty collection, not an allocation failure.
std::optional<CellRef> chainCells(ArenaManifold &arena,
                                  const std::vector<CellRef> &cells,
                                  const DimRef dim) {
  for (const auto [from, to] : cells | std::views::adjacent<2>) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  }
  return cells.empty() ? std::nullopt : std::optional<CellRef>{cells.front()};
}

std::int64_t toInt64(const CellValue &v) {
  if (std::holds_alternative<std::int64_t>(v)) {
    return std::get<std::int64_t>(v);
  }
  if (std::holds_alternative<double>(v)) {
    return static_cast<std::int64_t>(std::get<double>(v));
  }
  if (std::holds_alternative<bool>(v)) {
    return std::get<bool>(v) ? 1 : 0;
  }
  try {
    return std::stoll(std::get<std::string>(v));
  } catch (...) {
    return 0;
  }
}

double toDoubleVal(const CellValue &v) {
  if (std::holds_alternative<double>(v)) {
    return std::get<double>(v);
  }
  if (std::holds_alternative<std::int64_t>(v)) {
    return static_cast<double>(std::get<std::int64_t>(v));
  }
  if (std::holds_alternative<bool>(v)) {
    return std::get<bool>(v) ? 1.0 : 0.0;
  }
  try {
    return std::stod(std::get<std::string>(v));
  } catch (...) {
    return 0.0;
  }
}

int compareCellValues(const CellValue &a, const CellValue &b) {
  const bool aNum = std::holds_alternative<std::int64_t>(a) ||
                    std::holds_alternative<double>(a);
  const bool bNum = std::holds_alternative<std::int64_t>(b) ||
                    std::holds_alternative<double>(b);
  if (aNum && bNum) {
    if (std::holds_alternative<std::int64_t>(a) &&
        std::holds_alternative<std::int64_t>(b)) {
      const auto va = std::get<std::int64_t>(a);
      const auto vb = std::get<std::int64_t>(b);
      return (va < vb) ? -1 : (va > vb ? 1 : 0);
    }
    if (std::holds_alternative<double>(a) &&
        std::holds_alternative<double>(b)) {
      const auto va = std::get<double>(a);
      const auto vb = std::get<double>(b);
      return (va < vb) ? -1 : (va > vb ? 1 : 0);
    }
    const double va = std::holds_alternative<double>(a)
                          ? std::get<double>(a)
                          : static_cast<double>(std::get<std::int64_t>(a));
    const double vb = std::holds_alternative<double>(b)
                          ? std::get<double>(b)
                          : static_cast<double>(std::get<std::int64_t>(b));
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
  }
  if (a.index() != b.index()) {
    return a.index() < b.index() ? -1 : 1;
  }
  if (std::holds_alternative<std::string>(a)) {
    const auto &sa = std::get<std::string>(a);
    const auto &sb = std::get<std::string>(b);
    return sa.compare(sb);
  }
  if (std::holds_alternative<bool>(a)) {
    const bool ba = std::get<bool>(a);
    const bool bb = std::get<bool>(b);
    return (ba < bb) ? -1 : (ba > bb ? 1 : 0);
  }
  return 0;
}

void collectVariablesHelper(const VortexStdLib &stdlib, CellRef term,
                            std::vector<CellRef> &vars,
                            std::unordered_set<CellRef> &seenVars,
                            std::unordered_set<CellRef> &visitedTerms) {
  const auto actual = stdlib.deref(term);
  if (!actual) return;
  if (stdlib.isVar(*actual)) {
    if (seenVars.insert(*actual).second) {
      vars.push_back(term);
    }
    return;
  }
  if (!visitedTerms.insert(*actual).second) {
    return;
  }
  auto args = stdlib.argumentsOf(*actual);
  for (CellRef arg : args) {
    collectVariablesHelper(stdlib, arg, vars, seenVars, visitedTerms);
  }
}

void collectVariables(const VortexStdLib &stdlib, CellRef term,
                      std::vector<CellRef> &vars,
                      std::unordered_set<CellRef> &seen) {
  std::unordered_set<CellRef> visitedTerms;
  collectVariablesHelper(stdlib, term, vars, seen, visitedTerms);
}

std::optional<CellRef>
freshenTerm(VortexStdLib &stdlib, VortexCore &core, CellRef term,
            std::unordered_map<CellRef, CellRef> &varMap,
            std::unordered_map<CellRef, CellRef> &visiting) {
  const auto actual = stdlib.deref(term);
  if (!actual) {
    return std::nullopt;
  }
  if (stdlib.isVar(*actual)) {
    auto it = varMap.find(*actual);
    if (it != varMap.end()) {
      CellRef master    = it->second;
      CellRef cloneCell = core.arena().makeCell();
      zigzag::Vlog vlog{.m     = core.arena(),
                        .clone = core.dims().clone,
                        .grab  = core.dims().grab,
                        .step  = core.dims().step,
                        .vars  = core.dims().vars};
      zigzag::expectWritten(
          core.arena().link(vlog.endOfRank(master, core.dims().clone, false),
                            core.dims().clone, false, cloneCell));
      return cloneCell;
    }
    CellRef fresh       = stdlib.makeVar();
    const auto nameCell = core.arena().linked(*actual, core.dims().name, false);
    if (nameCell && core.arena().contains(*nameCell)) {
      zigzag::expectWritten(
          core.arena().link(fresh, core.dims().name, false, *nameCell));
    }
    varMap[*actual] = fresh;
    return fresh;
  }

  auto args = stdlib.argumentsOf(*actual);
  if (args.empty()) {
    CellRef cloneCell = core.arena().makeCell();
    zigzag::Vlog vlog{.m     = core.arena(),
                      .clone = core.dims().clone,
                      .grab  = core.dims().grab,
                      .step  = core.dims().step,
                      .vars  = core.dims().vars};
    zigzag::expectWritten(
        core.arena().link(vlog.endOfRank(*actual, core.dims().clone, false),
                          core.dims().clone, false, cloneCell));
    return cloneCell;
  }

  auto vit = visiting.find(*actual);
  if (vit != visiting.end()) {
    return vit->second;
  }

  std::string fn    = core.arena().textOf(*actual);
  CellRef freshTerm = core.arena().makeCell(fn);
  visiting[*actual] = freshTerm;

  CellRef prev = noCell;
  for (CellRef arg : args) {
    auto freshArg = freshenTerm(stdlib, core, arg, varMap, visiting);
    if (!freshArg) {
      visiting.erase(*actual);
      return std::nullopt;
    }
    if (prev == noCell) {
      zigzag::expectWritten(
          core.arena().link(freshTerm, core.dims().grab, false, *freshArg));
    } else {
      zigzag::expectWritten(
          core.arena().link(prev, core.dims().step, false, *freshArg));
    }
    prev = *freshArg;
  }

  visiting.erase(*actual);
  return freshTerm;
}

bool evalArithmetic(const VortexStdLib &stdlib, const VortexCore &core,
                    CellRef term, double &outVal, bool &outIsInt) {
  const auto cur = stdlib.deref(term);
  if (!cur || stdlib.isVar(*cur)) {
    return false;
  }
  const auto kind = core.arena().valueKindOf(*cur);
  if (kind == xanadu::ValueKind::Int64) {
    if (auto v = core.arena().asInt64(*cur)) {
      outVal   = static_cast<double>(*v);
      outIsInt = true;
      return true;
    }
  } else if (kind == xanadu::ValueKind::Double) {
    if (auto v = core.arena().asDouble(*cur)) {
      outVal   = *v;
      outIsInt = false;
      return true;
    }
  }

  const auto fn = stdlib.functorOf(*cur);
  if (!fn) return false;
  auto args = stdlib.argumentsOf(*cur);

  if (*fn == "-" && args.size() == 1) {
    double v = 0.0;
    bool isI = false;
    if (evalArithmetic(stdlib, core, args[0], v, isI)) {
      outVal   = -v;
      outIsInt = isI;
      return true;
    }
    return false;
  }

  if (*fn == "+" && args.size() == 1) {
    return evalArithmetic(stdlib, core, args[0], outVal, outIsInt);
  }

  if (args.size() == 2) {
    double v1 = 0.0;
    double v2 = 0.0;
    bool isI1 = false;
    bool isI2 = false;
    if (!evalArithmetic(stdlib, core, args[0], v1, isI1) ||
        !evalArithmetic(stdlib, core, args[1], v2, isI2)) {
      return false;
    }
    if (*fn == "+") {
      outVal   = v1 + v2;
      outIsInt = isI1 && isI2;
      return true;
    }
    if (*fn == "-") {
      outVal   = v1 - v2;
      outIsInt = isI1 && isI2;
      return true;
    }
    if (*fn == "*") {
      outVal   = v1 * v2;
      outIsInt = isI1 && isI2;
      return true;
    }
    if (*fn == "/") {
      if (v2 == 0.0) return false;
      outVal   = v1 / v2;
      outIsInt = false;
      return true;
    }
    if (*fn == "//") {
      if (static_cast<std::int64_t>(v2) == 0) return false;
      // Deliberate floor division -- every numeric result here is stored as
      // a double regardless of semantic type, with outIsInt tracking whether
      // it should be read back as an integer.
      // NOLINTNEXTLINE(bugprone-integer-division)
      outVal   = static_cast<double>(static_cast<std::int64_t>(v1) /
                                     static_cast<std::int64_t>(v2));
      outIsInt = true;
      return true;
    }
    if (*fn == "mod") {
      if (static_cast<std::int64_t>(v2) == 0) return false;
      outVal   = static_cast<double>(static_cast<std::int64_t>(v1) %
                                     static_cast<std::int64_t>(v2));
      outIsInt = true;
      return true;
    }
  }

  std::string txt = core.arena().textOf(*cur);
  if (!txt.empty() &&
      (std::isdigit(txt[0]) ||
       (txt.size() > 1 && txt[0] == '-' && std::isdigit(txt[1])))) {
    try {
      if (txt.contains('.')) {
        outVal   = std::stod(txt);
        outIsInt = false;
      } else {
        outVal   = static_cast<double>(std::stoll(txt));
        outIsInt = true;
      }
      return true;
    } catch (...) {
      return false;
    }
  }

  return false;
}

struct ActiveGoal {
  CellRef term{noCell};
  std::size_t cutFrame{0};
};

bool solveQueryHelper(VortexStdLib &stdlib, VortexCore &core,
                      std::vector<ActiveGoal> goals,
                      std::span<const CellRef> candidatePreds,
                      const std::vector<CellRef> &queryVars,
                      std::function<bool(const LogicSolution &)> onSolution,
                      std::size_t &solutionsCount, std::size_t maxSolutions,
                      std::size_t depth, std::size_t &nextFrameId,
                      std::size_t &cutToFrame) {
  core.arena().consumeWork();
  if (core.arena().executionLimited() && depth >= 512)
    throw std::runtime_error("Prolog resolution nesting budget exhausted");
  if (solutionsCount >= maxSolutions || depth > 1000) {
    return false;
  }
  if (goals.empty()) {
    LogicSolution sol;
    for (CellRef v : queryVars) {
      core.arena().consumeWork();
      const auto val = stdlib.deref(v);
      if (!val) return false;
      sol.bindings.emplace_back(v, *val);
      sol.varMap[v] = *val;
      std::string varName;
      const auto nameCell =
          core.arena().linked(v, core.dims().name, DimVector::POS);
      if (nameCell && core.arena().contains(*nameCell)) {
        varName = core.arena().textOf(*nameCell);
      } else {
        varName = "_G" + std::to_string(v);
      }
      const auto rendered = stdlib.renderTerm(v);
      if (!rendered) return false;
      sol.formatted[varName] = *rendered;
    }
    solutionsCount++;
    if (onSolution) {
      return onSolution(sol);
    }
    return true;
  }

  ActiveGoal curGoal = goals[0];
  std::vector<ActiveGoal> restGoals(goals.begin() + 1, goals.end());

  const auto resolvedFunctor = stdlib.functorOf(curGoal.term);
  if (!resolvedFunctor) return true;
  const std::string &goalFunctor = *resolvedFunctor;
  std::vector<CellRef> goalArgs  = stdlib.argumentsOf(curGoal.term);

  // Optimization for length/2 when list is known
  if (goalFunctor == "length" && goalArgs.size() == 2) {
    const auto listArg = stdlib.deref(goalArgs[0]);
    const auto lenArg  = stdlib.deref(goalArgs[1]);
    if (listArg && lenArg && !stdlib.isVar(*listArg)) {
      std::int64_t count = 0;
      auto cur           = listArg;
      std::size_t limit  = core.arena().cellCount() + 1;
      while (cur && !stdlib.isVar(*cur) && limit-- > 0) {
        core.arena().consumeWork();
        cur = stdlib.deref(*cur);
        if (!cur) break;
        auto args             = stdlib.argumentsOf(*cur);
        const auto curFunctor = stdlib.functorOf(*cur);
        if (curFunctor && *curFunctor == "." && args.size() >= 2) {
          count++;
          cur = stdlib.deref(args[1]);
        } else {
          break;
        }
      }
      const auto tailFunctor = cur ? stdlib.functorOf(*cur) : std::nullopt;
      if (tailFunctor && *tailFunctor == "[]") {
        auto mark       = core.arena().mark();
        CellRef numCell = core.arena().makeScalarCell(count);
        if (stdlib.unify(*lenArg, numCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          return keepGoing;
        }
        core.arena().release(mark);
        return false;
      }
    }
  }

  // Built-in predicates: true/0, fail/0, !/0
  if (goalFunctor == "true" && goalArgs.empty()) {
    return solveQueryHelper(stdlib, core, restGoals, candidatePreds, queryVars,
                            onSolution, solutionsCount, maxSolutions, depth + 1,
                            nextFrameId, cutToFrame);
  }
  if (goalFunctor == "fail" && goalArgs.empty()) {
    return true;
  }
  if (goalFunctor == "!" && goalArgs.empty()) {
    bool keepGoing = solveQueryHelper(
        stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
        solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
    if (curGoal.cutFrame > 0) {
      cutToFrame = curGoal.cutFrame;
    }
    return keepGoing;
  }

  // Manifold stdlib introspection: vortex_module/1 or stdlib_module/1
  if ((goalFunctor == "vortex_module" || goalFunctor == "stdlib_module") &&
      goalArgs.size() == 1) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
      auto mark     = core.arena().mark();
      CellRef mCell = core.arena().makeCell(modName);
      if (stdlib.unify(goalArgs[0], mCell)) {
        bool keepGoing = solveQueryHelper(
            stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
        core.arena().release(mark);
        if (cutToFrame > 0) return false;
        if (!keepGoing && onSolution != nullptr) {
          return false;
        }
      } else {
        core.arena().release(mark);
      }
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_function/2 or stdlib_function/2
  if ((goalFunctor == "vortex_function" || goalFunctor == "stdlib_function") &&
      goalArgs.size() == 2) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        auto mark     = core.arena().mark();
        CellRef mCell = core.arena().makeCell(modName);
        CellRef fCell = core.arena().makeCell(symName);
        if (stdlib.unify(goalArgs[0], mCell) &&
            stdlib.unify(goalArgs[1], fCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) {
            return false;
          }
        } else {
          core.arena().release(mark);
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_function/3 or stdlib_function/3 (Mod,
  // Fn, Path)
  if ((goalFunctor == "vortex_function" || goalFunctor == "stdlib_function") &&
      goalArgs.size() == 3) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        auto mark            = core.arena().mark();
        CellRef mCell        = core.arena().makeCell(modName);
        CellRef fCell        = core.arena().makeCell(symName);
        std::string fullPath = modName;
        fullPath += "/";
        fullPath += symName;
        CellRef pCell = core.arena().makeCell(fullPath);
        if (stdlib.unify(goalArgs[0], mCell) &&
            stdlib.unify(goalArgs[1], fCell) &&
            stdlib.unify(goalArgs[2], pCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) {
            return false;
          }
        } else {
          core.arena().release(mark);
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_function/1 or stdlib_function/1
  if ((goalFunctor == "vortex_function" || goalFunctor == "stdlib_function") &&
      goalArgs.size() == 1) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        auto mark     = core.arena().mark();
        CellRef fCell = core.arena().makeCell(symName);
        if (stdlib.unify(goalArgs[0], fCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) {
            return false;
          }
        } else {
          core.arena().release(mark);
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_instruction(Path, StepIndex,
  // OpcodeLabel)
  if (goalFunctor == "vortex_instruction" && goalArgs.size() == 3) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        std::string fullPath = modName;
        fullPath += "/";
        fullPath += symName;
        const auto resolved = stdlib.resolve(fullPath);
        if (!resolved) continue;
        const CellRef entryOp = *resolved;

        std::optional<CellRef> curOp = entryOp;
        std::int64_t stepIdx         = 0;
        std::size_t limit            = core.arena().cellCount() + 1;
        while (curOp && limit-- > 0) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark         = core.arena().mark();
          CellRef pCell     = core.arena().makeCell(fullPath);
          CellRef idxCell   = core.arena().makeScalarCell(stepIdx);
          std::string label = core.arena().textOf(*curOp);
          CellRef lblCell   = core.arena().makeCell(label);

          if (stdlib.unify(goalArgs[0], pCell) &&
              stdlib.unify(goalArgs[1], idxCell) &&
              stdlib.unify(goalArgs[2], lblCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) {
              return false;
            }
          } else {
            core.arena().release(mark);
          }
          curOp = core.arena().linked(*curOp, core.dims().spin, DimVector::POS);
          stepIdx++;
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_contract(Path, Type, ContractLabel)
  if (goalFunctor == "vortex_contract" && goalArgs.size() == 3) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        std::string fullPath = modName;
        fullPath += "/";
        fullPath += symName;
        const auto resolved = stdlib.resolve(fullPath);
        if (!resolved) continue;
        const CellRef entryOp = *resolved;

        std::optional<CellRef> curOp = entryOp;
        std::size_t limit            = core.arena().cellCount() + 1;
        while (curOp && limit-- > 0) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          // Preconditions along -d.contract
          std::vector<CellRef> preconds = core.preconditionsOf(*curOp);
          for (CellRef p : preconds) {
            core.arena().consumeWork();
            if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
            auto mark         = core.arena().mark();
            CellRef pCell     = core.arena().makeCell(fullPath);
            CellRef typeCell  = core.arena().makeCell("precondition");
            std::string label = core.arena().textOf(p);
            CellRef lblCell   = core.arena().makeCell(label);
            if (stdlib.unify(goalArgs[0], pCell) &&
                stdlib.unify(goalArgs[1], typeCell) &&
                stdlib.unify(goalArgs[2], lblCell)) {
              bool keepGoing = solveQueryHelper(
                  stdlib, core, restGoals, candidatePreds, queryVars,
                  onSolution, solutionsCount, maxSolutions, depth + 1,
                  nextFrameId, cutToFrame);
              core.arena().release(mark);
              if (cutToFrame > 0) return false;
              if (!keepGoing && onSolution != nullptr) return false;
            } else {
              core.arena().release(mark);
            }
          }

          // Postconditions along +d.contract
          std::vector<CellRef> postconds = core.postconditionsOf(*curOp);
          for (CellRef p : postconds) {
            core.arena().consumeWork();
            if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
            auto mark         = core.arena().mark();
            CellRef pCell     = core.arena().makeCell(fullPath);
            CellRef typeCell  = core.arena().makeCell("postcondition");
            std::string label = core.arena().textOf(p);
            CellRef lblCell   = core.arena().makeCell(label);
            if (stdlib.unify(goalArgs[0], pCell) &&
                stdlib.unify(goalArgs[1], typeCell) &&
                stdlib.unify(goalArgs[2], lblCell)) {
              bool keepGoing = solveQueryHelper(
                  stdlib, core, restGoals, candidatePreds, queryVars,
                  onSolution, solutionsCount, maxSolutions, depth + 1,
                  nextFrameId, cutToFrame);
              core.arena().release(mark);
              if (cutToFrame > 0) return false;
              if (!keepGoing && onSolution != nullptr) return false;
            } else {
              core.arena().release(mark);
            }
          }

          curOp = core.arena().linked(*curOp, core.dims().spin, DimVector::POS);
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Manifold stdlib introspection: vortex_param(Path, Wing, SlotIndex, Target)
  if (goalFunctor == "vortex_param" && goalArgs.size() == 4) {
    for (const auto &modName : stdlib.modules()) {
      core.arena().consumeWork();
      for (const auto &symName : stdlib.symbolsInModule(modName)) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        std::string fullPath = modName;
        fullPath += "/";
        fullPath += symName;
        const auto resolved = stdlib.resolve(fullPath);
        if (!resolved) continue;
        const CellRef entryOp = *resolved;

        // Input wing
        std::vector<CellRef> inCells = core.inputsOf(entryOp);
        for (std::size_t i = 0; i < inCells.size(); ++i) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark     = core.arena().mark();
          CellRef pCell = core.arena().makeCell(fullPath);
          CellRef wCell = core.arena().makeCell("input");
          CellRef idxCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(i));
          CellRef slotCell = core.arena().makeScalarCell(
              static_cast<std::int64_t>(inCells[i]));
          if (stdlib.unify(goalArgs[0], pCell) &&
              stdlib.unify(goalArgs[1], wCell) &&
              stdlib.unify(goalArgs[2], idxCell) &&
              stdlib.unify(goalArgs[3], slotCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }

        // Output wing
        std::vector<CellRef> outCells = core.outputsOf(entryOp);
        for (std::size_t i = 0; i < outCells.size(); ++i) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark     = core.arena().mark();
          CellRef pCell = core.arena().makeCell(fullPath);
          CellRef wCell = core.arena().makeCell("output");
          CellRef idxCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(i));
          CellRef slotCell = core.arena().makeScalarCell(
              static_cast<std::int64_t>(outCells[i]));
          if (stdlib.unify(goalArgs[0], pCell) &&
              stdlib.unify(goalArgs[1], wCell) &&
              stdlib.unify(goalArgs[2], idxCell) &&
              stdlib.unify(goalArgs[3], slotCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
      }
      if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
    }
    return true;
  }

  // Arithmetic evaluation: is/2
  if (goalFunctor == "is" && goalArgs.size() == 2) {
    double evalResult = 0.0;
    bool isInt        = false;
    if (evalArithmetic(stdlib, core, goalArgs[1], evalResult, isInt)) {
      auto mark       = core.arena().mark();
      CellRef valCell = isInt ? core.arena().makeScalarCell(
                                    static_cast<std::int64_t>(evalResult))
                              : core.arena().makeScalarCell(evalResult);
      if (stdlib.unify(goalArgs[0], valCell)) {
        bool keepGoing = solveQueryHelper(
            stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
        core.arena().release(mark);
        return keepGoing;
      }
      core.arena().release(mark);
    }
    return true;
  }

  // Arithmetic comparisons: <, >, =<, >=, =:=, =\=
  if ((goalFunctor == "<" || goalFunctor == ">" || goalFunctor == "=<" ||
       goalFunctor == ">=" || goalFunctor == "=:=" || goalFunctor == "=\\=") &&
      goalArgs.size() == 2) {
    double v1 = 0.0;
    double v2 = 0.0;
    bool isI1 = false;
    bool isI2 = false;
    if (evalArithmetic(stdlib, core, goalArgs[0], v1, isI1) &&
        evalArithmetic(stdlib, core, goalArgs[1], v2, isI2)) {
      bool cond = false;
      if (goalFunctor == "<")
        cond = (v1 < v2);
      else if (goalFunctor == ">")
        cond = (v1 > v2);
      else if (goalFunctor == "=<")
        cond = (v1 <= v2);
      else if (goalFunctor == ">=")
        cond = (v1 >= v2);
      else if (goalFunctor == "=:=")
        cond = (v1 == v2);
      else if (goalFunctor == "=\\=")
        cond = (v1 != v2);

      if (cond) {
        return solveQueryHelper(
            stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
      }
    }
    return true;
  }

  // Negation as failure: \+ Goal
  if (goalFunctor == "\\+" && goalArgs.size() == 1) {
    auto mark                  = core.arena().mark();
    std::size_t subCount       = 0;
    bool hasSubSolution        = false;
    std::size_t subNextFrameId = nextFrameId;
    std::size_t subCutToFrame  = 0;
    ActiveGoal subGoal{.term = goalArgs[0], .cutFrame = subNextFrameId};
    solveQueryHelper(
        stdlib, core, {subGoal}, candidatePreds, {},
        [&](const LogicSolution &) {
          hasSubSolution = true;
          return false;
        },
        subCount, 1, depth + 1, subNextFrameId, subCutToFrame);
    core.arena().release(mark);
    if (!hasSubSolution) {
      return solveQueryHelper(stdlib, core, restGoals, candidatePreds,
                              queryVars, onSolution, solutionsCount,
                              maxSolutions, depth + 1, nextFrameId, cutToFrame);
    }
    return true;
  }

  // Non-unifiable: \=(A, B)
  if (goalFunctor == "\\=" && goalArgs.size() == 2) {
    auto mark          = core.arena().mark();
    const bool unifies = stdlib.unify(goalArgs[0], goalArgs[1]).has_value();
    core.arena().release(mark);
    if (!unifies) {
      return solveQueryHelper(stdlib, core, restGoals, candidatePreds,
                              queryVars, onSolution, solutionsCount,
                              maxSolutions, depth + 1, nextFrameId, cutToFrame);
    }
    return true;
  }

  // Setting introspection: setting(Name, Value)
  if (goalFunctor == "setting" && goalArgs.size() == 2) {
    auto evalSetting = [&](std::string_view sName,
                           const auto &makeValCell) -> bool {
      if (solutionsCount >= maxSolutions || cutToFrame > 0) return false;
      auto mark        = core.arena().mark();
      CellRef nameCell = core.arena().makeCell(sName);
      CellRef valCell  = makeValCell();
      if (stdlib.unify(goalArgs[0], nameCell) &&
          stdlib.unify(goalArgs[1], valCell)) {
        bool keepGoing = solveQueryHelper(
            stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
        core.arena().release(mark);
        if (cutToFrame > 0) return false;
        if (!keepGoing && onSolution != nullptr) return false;
      } else {
        core.arena().release(mark);
      }
      return true;
    };

    if (stdlib.boundStore() != nullptr) {
      const auto model =
          xanadu::SystemStoreModel::fromStore(*stdlib.boundStore());
      for (const auto &s : model.settings()) {
        core.arena().consumeWork();
        bool cont = evalSetting(s.name, [&]() -> CellRef {
          if (s.value.elements.empty()) {
            return core.arena().makeCell("");
          }
          if (s.value.elements.size() == 1) {
            const auto &el = s.value.elements[0];
            if (std::holds_alternative<double>(el)) {
              return core.arena().makeScalarCell(std::get<double>(el));
            }
            if (std::holds_alternative<std::int64_t>(el)) {
              return core.arena().makeScalarCell(std::get<std::int64_t>(el));
            }
            if (std::holds_alternative<bool>(el)) {
              return core.arena().makeScalarCell(std::get<bool>(el));
            }
            return core.arena().makeCell(std::get<std::string>(el));
          }
          std::vector<CellRef> elCells;
          for (const auto &el : s.value.elements) {
            core.arena().consumeWork();
            if (std::holds_alternative<double>(el)) {
              elCells.push_back(
                  core.arena().makeScalarCell(std::get<double>(el)));
            } else if (std::holds_alternative<std::int64_t>(el)) {
              elCells.push_back(
                  core.arena().makeScalarCell(std::get<std::int64_t>(el)));
            } else if (std::holds_alternative<bool>(el)) {
              elCells.push_back(
                  core.arena().makeScalarCell(std::get<bool>(el)));
            } else {
              elCells.push_back(
                  core.arena().makeCell(std::get<std::string>(el)));
            }
          }
          return stdlib.makeList(elCells);
        });
        if (!cont) break;
      }
    } else {
      DimRef varsDim = core.dims().vars;
      DimRef valsDim = core.dims().values;
      std::optional<CellRef> curVar =
          core.arena().linked(core.home(), varsDim, DimVector::POS);
      std::size_t limit = core.arena().cellCount() + 1;
      while (curVar && limit-- > 0) {
        core.arena().consumeWork();
        std::string sName = core.arena().textOf(*curVar);
        const auto curVal =
            core.arena().linked(*curVar, valsDim, DimVector::POS);
        bool cont = evalSetting(sName, [&]() -> CellRef {
          return curVal.value_or(core.arena().makeCell(""));
        });
        if (!cont) break;
        curVar = core.arena().linked(*curVar, varsDim, DimVector::POS);
      }
    }
    return true;
  }

  // Setting schema shape: setting_shape(Name, Shape)
  if (goalFunctor == "setting_shape" && goalArgs.size() == 2) {
    if (stdlib.boundStore() != nullptr) {
      const auto model =
          xanadu::SystemStoreModel::fromStore(*stdlib.boundStore());
      for (const auto &s : model.settings()) {
        core.arena().consumeWork();
        for (const auto &alt : s.schema.alternatives) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark        = core.arena().mark();
          CellRef nameCell = core.arena().makeCell(s.name);
          std::vector<CellRef> typeCells;
          typeCells.reserve(alt.expectedTypes.size());
          for (const auto &t : alt.expectedTypes) {
            core.arena().consumeWork();
            typeCells.push_back(core.arena().makeCell(t));
          }
          CellRef shapeCell = stdlib.makeList(typeCells);
          if (stdlib.unify(goalArgs[0], nameCell) &&
              stdlib.unify(goalArgs[1], shapeCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
      }
    }
    return true;
  }

  // Setting default values: setting_default(Name, Default)
  if (goalFunctor == "setting_default" && goalArgs.size() == 2) {
    if (stdlib.boundStore() != nullptr) {
      const auto model =
          xanadu::SystemStoreModel::fromStore(*stdlib.boundStore());
      for (const auto &s : model.settings()) {
        core.arena().consumeWork();
        for (const auto &alt : s.schema.alternatives) {
          core.arena().consumeWork();
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark        = core.arena().mark();
          CellRef nameCell = core.arena().makeCell(s.name);
          CellRef defCell  = noCell;
          if (alt.defaultValues.size() == 1) {
            const auto &el = alt.defaultValues[0];
            if (std::holds_alternative<double>(el)) {
              defCell = core.arena().makeScalarCell(std::get<double>(el));
            } else if (std::holds_alternative<std::int64_t>(el)) {
              defCell = core.arena().makeScalarCell(std::get<std::int64_t>(el));
            } else if (std::holds_alternative<bool>(el)) {
              defCell = core.arena().makeScalarCell(std::get<bool>(el));
            } else {
              defCell = core.arena().makeCell(std::get<std::string>(el));
            }
          } else {
            std::vector<CellRef> defCells;
            for (const auto &el : alt.defaultValues) {
              core.arena().consumeWork();
              if (std::holds_alternative<double>(el)) {
                defCells.push_back(
                    core.arena().makeScalarCell(std::get<double>(el)));
              } else if (std::holds_alternative<std::int64_t>(el)) {
                defCells.push_back(
                    core.arena().makeScalarCell(std::get<std::int64_t>(el)));
              } else if (std::holds_alternative<bool>(el)) {
                defCells.push_back(
                    core.arena().makeScalarCell(std::get<bool>(el)));
              } else {
                defCells.push_back(
                    core.arena().makeCell(std::get<std::string>(el)));
              }
            }
            defCell = stdlib.makeList(defCells);
          }
          if (stdlib.unify(goalArgs[0], nameCell) &&
              stdlib.unify(goalArgs[1], defCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
      }
    }
    return true;
  }

  // Cell value: cell_value(CellId, Value)
  if (goalFunctor == "cell_value" && goalArgs.size() == 2) {
    const auto dId = stdlib.deref(goalArgs[0]);
    if (dId && !stdlib.isVar(*dId)) {
      if (const auto target = cellRefArgument(core.arena(), *dId)) {
        auto mark       = core.arena().mark();
        CellRef valCell = noCell;
        if (auto d = core.arena().asDouble(*target); d.has_value()) {
          valCell = core.arena().makeScalarCell(*d);
        } else if (auto i = core.arena().asInt64(*target); i.has_value()) {
          valCell = core.arena().makeScalarCell(*i);
        } else if (auto b = core.arena().asBool(*target); b.has_value()) {
          valCell = core.arena().makeScalarCell(*b);
        } else {
          valCell = core.arena().makeCell(core.arena().textOf(*target));
        }
        if (stdlib.unify(goalArgs[1], valCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) return false;
        } else {
          core.arena().release(mark);
        }
      }
    } else if (dId && stdlib.isVar(*dId)) {
      std::size_t total = core.arena().cellCount();
      for (std::size_t c = 1; c < total; ++c) {
        core.arena().consumeWork();
        CellRef target =
            zigzag::ArenaManifold::refOf(static_cast<std::uint32_t>(c));
        if (!core.arena().contains(target)) continue;
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        auto mark = core.arena().mark();
        CellRef idCell =
            core.arena().makeScalarCell(static_cast<std::int64_t>(target));
        CellRef valCell = noCell;
        if (auto d = core.arena().asDouble(target); d.has_value()) {
          valCell = core.arena().makeScalarCell(*d);
        } else if (auto i = core.arena().asInt64(target); i.has_value()) {
          valCell = core.arena().makeScalarCell(*i);
        } else if (auto b = core.arena().asBool(target); b.has_value()) {
          valCell = core.arena().makeScalarCell(*b);
        } else {
          valCell = core.arena().makeCell(core.arena().textOf(target));
        }
        if (stdlib.unify(goalArgs[0], idCell) &&
            stdlib.unify(goalArgs[1], valCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) return false;
        } else {
          core.arena().release(mark);
        }
      }
    }
    return true;
  }

  // Cell link: cell_link(FromId, Dim, Dir, ToId)
  if (goalFunctor == "cell_link" && goalArgs.size() == 4) {
    auto tryUnifyLink = [&](CellRef fromCell, std::string_view dimName,
                            std::string_view dirStr, CellRef toCell) -> bool {
      if (solutionsCount >= maxSolutions || cutToFrame > 0) return false;
      auto mark = core.arena().mark();
      CellRef fromRefCell =
          core.arena().makeScalarCell(static_cast<std::int64_t>(fromCell));
      CellRef dimCell = core.arena().makeCell(dimName);
      CellRef dirCell = core.arena().makeCell(dirStr);
      CellRef toRefCell =
          core.arena().makeScalarCell(static_cast<std::int64_t>(toCell));

      if (stdlib.unify(goalArgs[0], fromRefCell) &&
          stdlib.unify(goalArgs[1], dimCell) &&
          stdlib.unify(goalArgs[2], dirCell) &&
          stdlib.unify(goalArgs[3], toRefCell)) {
        bool keepGoing = solveQueryHelper(
            stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
        core.arena().release(mark);
        if (cutToFrame > 0) return false;
        if (!keepGoing && onSolution != nullptr) return false;
      } else {
        core.arena().release(mark);
      }
      return true;
    };

    const auto dFrom = stdlib.deref(goalArgs[0]);
    if (dFrom && !stdlib.isVar(*dFrom)) {
      if (const auto fromCell = cellRefArgument(core.arena(), *dFrom)) {
        for (const auto &dl : core.arena().dimensionsOf(*fromCell)) {
          core.arena().consumeWork();
          std::string dimName = core.arena().textOf(dl.dim);
          if (dimName.empty()) {
            dimName = "d." + std::to_string(dl.dim);
          }
          if (dl.pos != noCell) {
            if (!tryUnifyLink(*fromCell, dimName, "pos", dl.pos)) break;
          }
          if (dl.neg != noCell) {
            if (!tryUnifyLink(*fromCell, dimName, "neg", dl.neg)) break;
          }
        }
      }
    } else if (dFrom && stdlib.isVar(*dFrom)) {
      std::size_t total = core.arena().cellCount();
      for (std::size_t c = 1; c < total; ++c) {
        core.arena().consumeWork();
        CellRef fromCell =
            zigzag::ArenaManifold::refOf(static_cast<std::uint32_t>(c));
        if (!core.arena().contains(fromCell)) continue;
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        for (const auto &dl : core.arena().dimensionsOf(fromCell)) {
          core.arena().consumeWork();
          std::string dimName = core.arena().textOf(dl.dim);
          if (dimName.empty()) {
            dimName = "d." + std::to_string(dl.dim);
          }
          if (dl.pos != noCell) {
            if (!tryUnifyLink(fromCell, dimName, "pos", dl.pos)) break;
          }
          if (dl.neg != noCell) {
            if (!tryUnifyLink(fromCell, dimName, "neg", dl.neg)) break;
          }
        }
      }
    }
    return true;
  }

  // Transclusion: transclude(OriginDoc, OriginSpan, TargetDoc)
  if (goalFunctor == "transclude" && goalArgs.size() == 3) {
    if (stdlib.boundStore() != nullptr) {
      const auto &store       = *stdlib.boundStore();
      const std::size_t count = store.opCount();
      for (std::size_t i = 0; i < count; ++i) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        const auto *cop = store.getCompactOp(static_cast<std::uint32_t>(i));
        if (cop != nullptr && cop->kind == xanadu::OpKind::Transclude) {
          auto mark           = core.arena().mark();
          CellRef oDocCell    = core.arena().makeCell("store");
          std::string spanStr = "[" + std::to_string(cop->spanStart) + "," +
                                std::to_string(cop->spanLength) + "]";
          CellRef spanCell    = core.arena().makeCell(spanStr);
          CellRef tDocCell    = core.arena().makeCell("active");
          if (stdlib.unify(goalArgs[0], oDocCell) &&
              stdlib.unify(goalArgs[1], spanCell) &&
              stdlib.unify(goalArgs[2], tDocCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
      }
    }
    return true;
  }

  // Xanalink: xanalink(FromSpan, LinkType, ToSpan)
  if (goalFunctor == "xanalink" && goalArgs.size() == 3) {
    if (stdlib.boundStore() != nullptr) {
      const auto &store = *stdlib.boundStore();
      for (const auto &link : store.linkView()) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
        auto mark = core.arena().mark();
        std::string leftStr =
            link.left.empty()
                ? "[]"
                : ("[" + std::to_string(link.left[0].start) + "," +
                   std::to_string(link.left[0].length) + "]");
        std::string rightStr =
            link.right.empty()
                ? "[]"
                : ("[" + std::to_string(link.right[0].start) + "," +
                   std::to_string(link.right[0].length) + "]");
        std::string typeStr = link.owner.empty()
                                  ? std::string(xanadu::linkTypeName(link.type))
                                  : link.owner;
        CellRef lCell       = core.arena().makeCell(leftStr);
        CellRef tCell       = core.arena().makeCell(typeStr);
        CellRef rCell       = core.arena().makeCell(rightStr);
        if (stdlib.unify(goalArgs[0], lCell) &&
            stdlib.unify(goalArgs[1], tCell) &&
            stdlib.unify(goalArgs[2], rCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) return false;
        } else {
          core.arena().release(mark);
        }
      }
    }
    return true;
  }

  // Cell span: cell_span(CellId, Span)
  if (goalFunctor == "cell_span" && goalArgs.size() == 2) {
    const auto dId      = stdlib.deref(goalArgs[0]);
    auto matchCellSpans = [&](CellRef c) -> bool {
      auto spans = core.arena().contentOf(c);
      for (const auto &sp : spans) {
        core.arena().consumeWork();
        if (solutionsCount >= maxSolutions || cutToFrame > 0) return false;
        auto mark = core.arena().mark();
        CellRef cCell =
            core.arena().makeScalarCell(static_cast<std::int64_t>(c));
        std::string spanStr = "[" + std::to_string(sp.start) + "," +
                              std::to_string(sp.length) + "]";
        CellRef spCell      = core.arena().makeCell(spanStr);
        if (stdlib.unify(goalArgs[0], cCell) &&
            stdlib.unify(goalArgs[1], spCell)) {
          bool keepGoing = solveQueryHelper(
              stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
              solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
          core.arena().release(mark);
          if (cutToFrame > 0) return false;
          if (!keepGoing && onSolution != nullptr) return false;
        } else {
          core.arena().release(mark);
        }
      }
      return true;
    };

    if (dId && !stdlib.isVar(*dId)) {
      if (const auto cell = cellRefArgument(core.arena(), *dId)) {
        matchCellSpans(*cell);
      }
    } else if (dId && stdlib.isVar(*dId)) {
      std::size_t total = core.arena().cellCount();
      for (std::size_t c = 1; c < total; ++c) {
        core.arena().consumeWork();
        CellRef target =
            zigzag::ArenaManifold::refOf(static_cast<std::uint32_t>(c));
        if (!core.arena().contains(target)) continue;
        if (!matchCellSpans(target)) break;
      }
    }
    return true;
  }

  // Bridge edge: bridge_edge(PresentationCell, DocumentCell) or bridge_edge(U,
  // Dim, V)
  if (goalFunctor == "bridge_edge" &&
      (goalArgs.size() == 2 || goalArgs.size() == 3)) {
    if (goalArgs.size() == 2) {
      DimRef cloneDim   = core.dims().clone;
      std::size_t total = core.arena().cellCount();
      for (std::size_t c = 1; c < total; ++c) {
        core.arena().consumeWork();
        CellRef presCell =
            zigzag::ArenaManifold::refOf(static_cast<std::uint32_t>(c));
        if (!core.arena().contains(presCell)) continue;
        const auto docCell =
            core.arena().linked(presCell, cloneDim, DimVector::POS);
        if (docCell) {
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          auto mark = core.arena().mark();
          CellRef pCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(presCell));
          CellRef dCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(*docCell));
          if (stdlib.unify(goalArgs[0], pCell) &&
              stdlib.unify(goalArgs[1], dCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
      }
    } else {
      const auto dDim = stdlib.deref(goalArgs[1]);
      std::string reqDimName;
      if (dDim && !stdlib.isVar(*dDim)) {
        reqDimName = core.arena().textOf(*dDim);
      }
      auto matchEdgesFrom = [&](CellRef fromCell) -> bool {
        if (!core.arena().contains(fromCell)) return true;
        for (const auto &dl : core.arena().dimensionsOf(fromCell)) {
          core.arena().consumeWork();
          if (dl.pos == noCell) continue;
          std::string dimName = core.arena().textOf(dl.dim);
          if (dimName.empty()) {
            dimName = "d." + std::to_string(dl.dim);
          }
          if (!reqDimName.empty() && dimName != reqDimName) continue;
          auto mark = core.arena().mark();
          CellRef uCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(fromCell));
          CellRef dCell = core.arena().makeCell(dimName);
          CellRef vCell =
              core.arena().makeScalarCell(static_cast<std::int64_t>(dl.pos));
          if (stdlib.unify(goalArgs[0], uCell) &&
              stdlib.unify(goalArgs[1], dCell) &&
              stdlib.unify(goalArgs[2], vCell)) {
            bool keepGoing = solveQueryHelper(
                stdlib, core, restGoals, candidatePreds, queryVars, onSolution,
                solutionsCount, maxSolutions, depth + 1, nextFrameId,
                cutToFrame);
            core.arena().release(mark);
            if (cutToFrame > 0) return false;
            if (!keepGoing && onSolution != nullptr) return false;
          } else {
            core.arena().release(mark);
          }
        }
        return true;
      };

      const auto dU = stdlib.deref(goalArgs[0]);
      if (dU && !stdlib.isVar(*dU)) {
        if (const auto from = cellRefArgument(core.arena(), *dU)) {
          matchEdgesFrom(*from);
        }
      } else if (dU && stdlib.isVar(*dU)) {
        std::size_t total = core.arena().cellCount();
        for (std::size_t c = 1; c < total; ++c) {
          core.arena().consumeWork();
          CellRef fromCell =
              zigzag::ArenaManifold::refOf(static_cast<std::uint32_t>(c));
          if (solutionsCount >= maxSolutions || cutToFrame > 0) break;
          if (!matchEdgesFrom(fromCell)) break;
        }
      }
    }
    return true;
  }

  // Iterate over matching predicates
  for (CellRef pred : candidatePreds) {
    core.arena().consumeWork();
    if (pred == noCell) continue;
    if (core.arena().textOf(pred) != goalFunctor) continue;

    const std::size_t frameId = nextFrameId++;
    std::optional<CellRef> clause =
        core.arena().linked(pred, core.dims().clause, DimVector::POS);
    std::size_t limit = core.arena().cellCount() + 1;
    while (clause && solutionsCount < maxSolutions && limit-- > 0) {
      core.arena().consumeWork();
      if (cutToFrame > 0 && cutToFrame <= frameId) break;
      auto mark = core.arena().mark();

      std::unordered_map<CellRef, CellRef> varMap;
      std::unordered_map<CellRef, CellRef> visited;
      const auto rawHead =
          core.arena().linked(*clause, core.dims().grab, DimVector::POS);
      if (!rawHead) {
        core.arena().release(mark);
        clause =
            core.arena().linked(*clause, core.dims().clause, DimVector::POS);
        continue;
      }
      CellRef head =
          freshenTerm(stdlib, core, *rawHead, varMap, visited).value();

      if (stdlib.unify(curGoal.term, head)) {
        std::vector<ActiveGoal> nextGoals;
        std::optional<CellRef> curBody =
            core.arena().linked(*clause, core.dims().spin, DimVector::POS);
        std::size_t bodyLimit = core.arena().cellCount() + 1;
        while (curBody && bodyLimit-- > 0) {
          core.arena().consumeWork();
          std::unordered_map<CellRef, CellRef> bodyVisited;
          CellRef bTerm =
              freshenTerm(stdlib, core, *curBody, varMap, bodyVisited).value();
          nextGoals.push_back(ActiveGoal{.term = bTerm, .cutFrame = frameId});
          curBody =
              core.arena().linked(*curBody, core.dims().spin, DimVector::POS);
        }
        nextGoals.insert(nextGoals.end(), restGoals.begin(), restGoals.end());

        bool keepGoing = solveQueryHelper(
            stdlib, core, nextGoals, candidatePreds, queryVars, onSolution,
            solutionsCount, maxSolutions, depth + 1, nextFrameId, cutToFrame);
        core.arena().release(mark);
        if (cutToFrame > 0 && cutToFrame <= frameId) break;
        if (!keepGoing && onSolution != nullptr) {
          return false;
        }
      } else {
        core.arena().release(mark);
      }

      clause = core.arena().linked(*clause, core.dims().clause, DimVector::POS);
    }
    if (cutToFrame == frameId) {
      cutToFrame = 0;
      break;
    }
    if (cutToFrame > 0 && cutToFrame < frameId) {
      break;
    }
  }
  return true;
}

} // namespace

VortexStdLib::VortexStdLib(VortexCore &core, VortexVM &vm,
                           const Bootstrap bootstrapMode)
    : core_(core), vm_(vm), bootstrapMode_(bootstrapMode) {
  if (bootstrapMode_ == Bootstrap::Automatic) ensureStdlib();
}

// The stdlib.image record carries positional references — the ops
// enumeration's opcode cells and each routine signature's in/out param
// cells — as Int64 arena positions. promote() copies scalar bits verbatim,
// so an unmarked member reaches the lineage fold still naming its
// pre-promotion index, and the next context's rebindInstance resolves a
// cell that is not there. The relocation mark is the mechanism
// seedProgramImage's restateRefSlots already honours:
// harvestRelocationTargets roots each referent and restateRefSlots rewrites
// the member to its persistent twin. Only ephemeral members are marked — a
// rebound library's members are already persistent fold cells, where a fresh
// mark would only shadow-dirty the arena — so this is safe to run after any
// successful ensure, and a no-op on the rebind path.
static void markImageRecordPositionRefs(VortexCore &core) {
  auto &arena      = core.arena();
  const auto &dims = core.dims();
  // Locate the record holder exactly as ensureStdlib's present() probe does.
  CellRef holder = noCell;
  for (const CellRef key : rankAfter(arena, core.home(), dims.vars)) {
    if (arena.textOf(key) != "stdlib.image") continue;
    if (const auto linked = arena.linked(key, dims.values, DimVector::POS)) {
      holder = *linked;
      break;
    }
  }
  if (holder == noCell || !arena.contains(holder)) return;

  std::vector<CellRef> members;
  const auto collect = [&](const CellRef head) {
    for (const CellRef member : rankAfter(arena, head, dims.step))
      members.push_back(member);
  };
  // The "ops" enumeration hangs off the holder's vars rank.
  for (const CellRef record : rankAfter(arena, holder, dims.vars)) {
    if (arena.textOf(record) != "ops") continue;
    if (const auto head = arena.linked(record, dims.values, DimVector::POS);
        head && arena.contains(*head))
      collect(*head);
  }
  // Each exported symbol's d.params signature carries "in"/"out" ranks of
  // the same positional members. Resolve the dimension through edge
  // evidence — the name-safe order rebindInstance uses — so a split registry
  // cannot make this scan miss the signatures it means to mark.
  DimRef paramsDim = noCell;
  for (const CellRef module : rankAfter(arena, core.home(), dims.stdlib)) {
    for (const CellRef symbol : rankAfter(arena, module, dims.vars)) {
      for (const DimLink &edge : arena.dimensionsOf(symbol)) {
        if (edge.pos != noCell && arena.textOf(edge.dim) == "d.params") {
          paramsDim = edge.dim;
          break;
        }
      }
      if (paramsDim != noCell) break;
    }
    if (paramsDim != noCell) break;
  }
  if (paramsDim != noCell) {
    for (const CellRef module : rankAfter(arena, core.home(), dims.stdlib)) {
      for (const CellRef symbol : rankAfter(arena, module, dims.vars)) {
        const auto signature = arena.linked(symbol, paramsDim, DimVector::POS);
        if (!signature || !arena.contains(*signature)) continue;
        for (const CellRef record : rankAfter(arena, *signature, dims.vars)) {
          const auto key = arena.textOf(record);
          if (key != "in" && key != "out") continue;
          if (const auto head =
                  arena.linked(record, dims.values, DimVector::POS);
              head && arena.contains(*head))
            collect(*head);
        }
      }
    }
  }

  // Resolve once up front: findOrMintDimension checks the base manifold and
  // the local d.dims rank before minting, so a split registry reuses the
  // dimension the marks already live under rather than twinning it.
  const auto relocDim = xanadu::findDimensionByName(
      arena, xanadu::cellRelocationDimension, &core);
  const DimRef relocDimRef =
      relocDim ? *relocDim
               : core.findOrMintDimension(xanadu::cellRelocationDimension);
  for (const CellRef member : members) {
    // Only Int64 cell references are positional; a record member of any
    // other shape is not one rebindInstance will dereference.
    if (!isEphemeral(member) ||
        arena.valueKindOf(member) != xanadu::ValueKind::Int64)
      continue;
    if (const auto marker = arena.linked(member, relocDimRef, DimVector::POS);
        marker && arena.textOf(*marker) == xanadu::cellRelocationMarker)
      continue;
    const auto marker = arena.makeCell(xanadu::cellRelocationMarker);
    // Best-effort: a member that refuses its mark still rebinds correctly in
    // this arena; it simply will not survive the next promote.
    (void)arena.link(member, relocDimRef, DimVector::POS, marker);
  }
}

void VortexStdLib::ensureStdlib() {
  if (bootstrapComplete_) return;
  auto &arena = core_.arena();
  // An arena that already carries the record has its library -- grafted by an
  // earlier instance or built by bootstrap(); this instance only rebinds.
  // The probe precedes every source path: falling back to bootstrap() on an
  // arena that already has the record would mint a duplicate manifest.
  const auto present = [&] {
    for (const CellRef key :
         rankAfter(arena, core_.home(), core_.dims().vars)) {
      // The record key always links its holder through d.values; a bare cell
      // squatting the reserved name must not read as a manifest, or every
      // later ensureStdlib on this arena would throw with no fallback.
      if (arena.textOf(key) == "stdlib.image" &&
          arena.linked(key, core_.dims().values, DimVector::POS))
        return true;
    }
    return false;
  };
  if (present()) {
    const auto rebound = rebindInstance();
    if (!rebound) throw std::runtime_error(rebound.error());
    return;
  }

  const auto policy = resolveStdlibPolicy();
  if (policy.mode == StdlibMode::Cpp) {
    bootstrap();
    markImageRecordPositionRefs(core_);
    return;
  }

  auto image = openStdlibImage(policy.imageDir);
  if (!image) {
    if (policy.mode == StdlibMode::Image) throw image.error();
    GLEDITOR_LOG_WARN("vortex.stdlib",
                      "stdlib image unavailable ({}); falling back to C++ "
                      "bootstrap",
                      image.error().what());
    bootstrap();
    markImageRecordPositionRefs(core_);
    return;
  }

  const auto grafted = graftImage(**image);
  if (grafted) {
    markImageRecordPositionRefs(core_);
    return;
  }

  // A graft that failed after its mark was discarded leaves the record
  // present; retry the rebind rather than bootstrapping a second library
  // over the grafted one.
  if (present()) {
    const auto rebound = rebindInstance();
    if (rebound) {
      markImageRecordPositionRefs(core_);
      return;
    }
    throw std::runtime_error(rebound.error());
  }
  if (policy.mode == StdlibMode::Image)
    throw std::runtime_error(grafted.error());
  GLEDITOR_LOG_WARN("vortex.stdlib",
                    "stdlib image graft refused ({}); falling back to C++ "
                    "bootstrap",
                    grafted.error());
  bootstrap();
  markImageRecordPositionRefs(core_);
}

CellRef VortexStdLib::getOrCreateModule(std::string_view modulePath) {
  return core_.getOrCreateModule(modulePath);
}

std::vector<std::string> VortexStdLib::namesAfter(const CellRef from,
                                                  const DimRef dim) const {
  return rankAfter(core_.arena(), from, dim) |
         std::views::transform([this](const CellRef cell) {
           return core_.arena().textOf(cell);
         }) |
         std::ranges::to<std::vector>();
}

void VortexStdLib::exportSymbol(CellRef moduleCell, std::string_view symbolName,
                                CellRef entryOp) {
  core_.exportSymbol(moduleCell, symbolName, entryOp);
}

std::span<const std::string_view>
VortexStdLib::canonicalModuleOrder() noexcept {
  static constexpr auto order = [] {
    std::array<std::string_view, moduleBuilders_.size()> names{};
    for (std::size_t i = 0; i < names.size(); ++i)
      names[i] = moduleBuilders_[i].name;
    return names;
  }();
  return order;
}

void VortexStdLib::bootstrap() {
  if (bootstrapComplete_) return;
  if (!beginImageOps()) {
    throw std::logic_error("VortexStdLib bootstrap could not begin image ops");
  }
  for (const auto module : canonicalModuleOrder()) {
    const auto built = buildModule(module);
    if (!built) throw std::runtime_error(built.error());
  }
  const auto ended = endImageManifest();
  if (!ended) throw std::runtime_error(ended.error());
  bootstrapComplete_ = true;
}

std::expected<VortexStdLib *, std::string> VortexStdLib::beginImageOps() {
  if (core_.arena().liveMarks() != 0) {
    return std::unexpected("beginImageOps: arena has live marks");
  }
  if (imageOpsBegun_ || imageManifestEnded_ || bootstrapComplete_) {
    return std::unexpected("beginImageOps: image construction already started");
  }
  imageOpsBegun_ = true;
  imageOpsHead_  = core_.arena().makeCell();
  imageOpsTail_  = imageOpsHead_;
  return this;
}

std::expected<CellRef, std::string>
VortexStdLib::buildModule(const std::string_view moduleName) {
  if (core_.arena().liveMarks() != 0) {
    return std::unexpected("buildModule: arena has live marks");
  }
  if (!imageOpsBegun_ || imageManifestEnded_) {
    return std::unexpected("buildModule: image ops are not open");
  }
  const auto builder =
      std::ranges::find(moduleBuilders_, moduleName, &ModuleBuilder::name);
  if (builder == moduleBuilders_.end()) {
    return std::unexpected("buildModule: unknown module '" +
                           std::string(moduleName) + "'");
  }
  if (builtModules_.contains(std::string(moduleName))) {
    return std::unexpected("buildModule: duplicate module '" +
                           std::string(moduleName) + "'");
  }
  if (moduleName == "std:goal" && !builtModules_.contains("std:logic")) {
    return std::unexpected(
        "buildModule: std:goal requires std:logic to be built first");
  }
  if (bootstrapMode_ == Bootstrap::Manual && core_.findModule(moduleName)) {
    return std::unexpected("buildModule: module already exists in the arena '" +
                           std::string(moduleName) + "'");
  }

  const CellRef module        = getOrCreateModule(moduleName);
  const std::size_t firstCell = core_.arena().cellCount();
  (this->*(builder->build))(module);

  if (const auto appended = appendModuleOpcodes(firstCell); !appended)
    return std::unexpected(appended.error());
  if (const auto persisted = persistModuleBindings(module); !persisted)
    return std::unexpected(persisted.error());
  builtModules_.insert(std::string(moduleName));
  return module;
}

std::expected<CellRef, std::string>
VortexStdLib::keyRecord(const CellRef owner, const std::string_view key,
                        const CellRef value) {
  auto &arena = core_.arena();
  if (!arena.contains(owner) || !arena.contains(value)) {
    return std::unexpected("keyRecord: owner or value is not in the arena");
  }
  const CellRef record = arena.makeCell(key);
  if (const auto linked =
          arena.link(record, core_.dims().values, DimVector::POS, value);
      !linked) {
    return std::unexpected("keyRecord: could not link value");
  }
  const CellRef tail = rankTail(arena, owner, core_.dims().vars);
  if (const auto linked =
          arena.link(tail, core_.dims().vars, DimVector::POS, record);
      !linked) {
    return std::unexpected("keyRecord: could not append key record");
  }
  return record;
}

std::expected<void, std::string>
VortexStdLib::appendModuleOpcodes(const std::size_t firstCell) {
  auto &arena      = core_.arena();
  const auto cells = arena.cells();
  std::vector<CellRef> opCells;
  for (std::size_t i = firstCell; i < cells.size(); ++i) {
    const CellRef opCell = cells[i].birthOp;
    if (vm_.hasOpcodeKind(opCell)) opCells.push_back(opCell);
  }
  for (const CellRef opCell : opCells) {
    const CellRef member =
        arena.makeScalarCell(static_cast<std::int64_t>(opCell));
    if (const auto linked = arena.link(imageOpsTail_, core_.dims().step,
                                       DimVector::POS, member);
        !linked) {
      return std::unexpected("appendModuleOpcodes: could not append op cell");
    }
    imageOpsTail_ = member;
  }
  return {};
}

std::expected<void, std::string>
VortexStdLib::persistRoutineBinding(const CellRef symbol,
                                    const CellRef entryOp) {
  auto &arena             = core_.arena();
  const auto paramsDim    = core_.findOrMintDimension("d.params");
  const CellRef signature = arena.makeCell();
  if (const auto linked =
          arena.link(symbol, paramsDim, DimVector::POS, signature);
      !linked) {
    return std::unexpected("persistRoutineBinding: could not attach signature");
  }

  const auto binding = routineBindings_.find(entryOp);
  const std::span<const CellRef> inputs =
      binding == routineBindings_.end()
          ? std::span<const CellRef>{}
          : std::span<const CellRef>{binding->second.inputParams};
  const std::span<const CellRef> outputs =
      binding == routineBindings_.end()
          ? std::span<const CellRef>{}
          : std::span<const CellRef>{binding->second.outputParams};
  const auto writeSide = [&](const std::string_view name,
                             const std::span<const CellRef> refs)
      -> std::expected<void, std::string> {
    const CellRef head = arena.makeCell();
    if (!keyRecord(signature, name, head))
      return std::unexpected("persistRoutineBinding: could not write '" +
                             std::string(name) + "' record");
    CellRef tail = head;
    for (const CellRef ref : refs) {
      if (!arena.contains(ref))
        return std::unexpected("persistRoutineBinding: parameter target is "
                               "not in the arena");
      const CellRef member =
          arena.makeScalarCell(static_cast<std::int64_t>(ref));
      if (const auto linked =
              arena.link(tail, core_.dims().step, DimVector::POS, member);
          !linked) {
        return std::unexpected(
            "persistRoutineBinding: could not append parameter member");
      }
      tail = member;
    }
    return {};
  };
  if (const auto result = writeSide("in", inputs); !result) return result;
  return writeSide("out", outputs);
}

std::expected<void, std::string>
VortexStdLib::persistModuleBindings(const CellRef moduleCell) {
  for (const CellRef symbol :
       rankAfter(core_.arena(), moduleCell, core_.dims().vars)) {
    const auto entry =
        core_.arena().linked(symbol, core_.dims().values, DimVector::POS);
    if (!entry || !core_.arena().contains(*entry)) {
      return std::unexpected(
          "persistModuleBindings: " + core_.arena().textOf(moduleCell) + "/" +
          core_.arena().textOf(symbol) + " has no entry cell");
    }
    if (const auto result = persistRoutineBinding(symbol, *entry); !result)
      return result;
  }
  return {};
}

std::expected<VortexStdLib *, std::string> VortexStdLib::endImageManifest() {
  if (core_.arena().liveMarks() != 0) {
    return std::unexpected("endImageManifest: arena has live marks");
  }
  if (!imageOpsBegun_ || imageManifestEnded_) {
    return std::unexpected("endImageManifest: image ops are not open");
  }
  auto &arena          = core_.arena();
  const CellRef holder = arena.makeCell();
  if (!keyRecord(core_.home(), "stdlib.image", holder)) {
    return std::unexpected("endImageManifest: could not attach image holder");
  }
  if (!keyRecord(holder, "ops", imageOpsHead_)) {
    return std::unexpected("endImageManifest: could not attach ops record");
  }
  const std::size_t opCellCount =
      static_cast<std::size_t>(std::ranges::distance(
          rankAfter(arena, imageOpsHead_, core_.dims().step)));
  // The generator later replaces these development-only release fields.
  const auto textField = [&](const std::string_view key,
                             const std::string_view value) {
    return keyRecord(holder, key, arena.makeCell(value));
  };
  const auto intField = [&](const std::string_view key,
                            const std::int64_t value) {
    return keyRecord(holder, key, arena.makeScalarCell(value));
  };
  if (!textField("imageEpoch", stdlibImageEpoch()) ||
      !intField("contentVersion", 0) || !textField("generatorHead", "cpp") ||
      !intField("expectedScrollBytes", 0) ||
      !intField("imageOpcodeCount",
                static_cast<std::int64_t>(stdlibImageOpcodeCount())) ||
      !intField("imageVerbCount",
                static_cast<std::int64_t>(stdlibImageVerbCount())) ||
      !intField("imageOpcodeCellCount",
                static_cast<std::int64_t>(opCellCount))) {
    return std::unexpected("endImageManifest: could not write manifest fields");
  }
  imageManifestEnded_ = true;
  bootstrapComplete_  = true;
  return this;
}

// The image's dimension registry names the system dimensions genesis
// minted. On arenas whose registry is split across a base manifold,
// findOrMintDimension's chain walk cannot reach dims genesis linked off
// base-owned cells, so it would mint a second "d.vars" and every grafted
// edge would land under a dimension rebind never reads. core_.dims() is
// the authoritative name->dim map; only names outside it fall through.
static DimRef graftDimension(VortexCore &core, const std::string_view name) {
  static constexpr std::pair<std::string_view, DimRef SystemDimensions::*>
      kSystemDims[]{
          {"d.dims", &SystemDimensions::dims},
          {"d.grab", &SystemDimensions::grab},
          {"d.step", &SystemDimensions::step},
          {"d.spin", &SystemDimensions::spin},
          {"d.stack", &SystemDimensions::stack},
          {"d.contract", &SystemDimensions::contract},
          {"d.clone", &SystemDimensions::clone},
          {"d.cursors", &SystemDimensions::cursors},
          {"d.cache", &SystemDimensions::cache},
          {"d.vars", &SystemDimensions::vars},
          {"d.values", &SystemDimensions::values},
          {"d.pinning-cursors", &SystemDimensions::pinningCursors},
          {"d.name", &SystemDimensions::name},
          {"d.role", &SystemDimensions::role},
          {"d.stdlib", &SystemDimensions::stdlib},
          {"d.clause", &SystemDimensions::clause},
          {"d.scan", &SystemDimensions::scan},
          {"d.stores", &SystemDimensions::stores},
          {"d.left", &SystemDimensions::left},
          {"d.right", &SystemDimensions::right},
          {"d.height", &SystemDimensions::height},
      };
  const auto &dims = core.dims();
  for (const auto &[dimName, member] : kSystemDims) {
    if (dimName == name) {
      const DimRef ref = dims.*member;
      if (ref != noCell) return ref;
    }
  }
  // Non-system registry members (d.params, d.mesh.relocation, ...) have no
  // SystemDimensions slot, but they can still pre-exist on a split
  // base/local registry where findOrMintDimension's chain walk cannot see
  // them. Resolve by the broadest name search first; only a truly absent
  // name may mint, or the graft would split that dim's ranks across two
  // identities.
  if (const auto found =
          xanadu::findDimensionByName(core.arena(), name, &core)) {
    return *found;
  }
  return core.findOrMintDimension(name);
}

std::expected<VortexStdLib *, std::string>
VortexStdLib::graftImage(const StdlibImage &image) {
  auto &arena     = core_.arena();
  const auto fail = [](const std::string &detail) {
    return std::expected<VortexStdLib *, std::string>(
        std::unexpected("graftImage: " + detail));
  };
  if (arena.liveMarks() != 0) return fail("arena has live marks");
  if (core_.home() == noCell) return fail("core has no home cell");
  if (bootstrapComplete_) return fail("stdlib already ensured");

  const auto &manifold = image.manifold;
  const auto &reader   = *image.store;
  const auto needDim   = [&](const std::string_view name) {
    return manifold.dimensionNamed(name, reader);
  };
  const auto varsDim   = needDim("d.vars");
  const auto valuesDim = needDim("d.values");
  const auto stdlibDim = needDim("d.stdlib");
  const auto stepDim   = needDim("d.step");
  const auto paramsDim = needDim("d.params");
  const auto relocDim  = needDim("d.mesh.relocation");
  if (!varsDim || !valuesDim || !stdlibDim || !stepDim || !paramsDim ||
      !relocDim || image.dimensionRegistry == noCell)
    return fail("image lacks a dimension the graft requires");

  // The record is emitted by both the image path and bootstrap(), so its
  // presence means this arena already has a library to rebind, not graft.
  // Like ensureStdlib's probe, require the d.values holder link so a stray
  // text-only cell cannot block the graft.
  for (const CellRef key : rankAfter(arena, core_.home(), core_.dims().vars)) {
    if (arena.textOf(key) == "stdlib.image" &&
        arena.linked(key, core_.dims().values, DimVector::POS))
      return fail("arena already carries a stdlib.image record");
  }

  const Mark mark = arena.mark();
  // release() rolls the arena back to the mark; discard() commits. An
  // exception mid-graft would otherwise leave a live mark that wedges every
  // later graft, bootstrap, compaction, and hydration, so the guard releases
  // unless the commit below dismisses it.
  struct MarkGuard {
    ArenaManifold &arena;
    Mark mark;
    bool armed = true;
    ~MarkGuard() {
      if (armed) arena.release(mark);
    }
  } guard{arena, mark};
  const auto bail = [&](const std::string &detail) { return fail(detail); };

  // image CellRef -> arena CellRef. preExisting holds image cells whose arena
  // counterpart was already live (home, registry dims, name-merged modules);
  // every other image cell is cloned below, so a map miss is always a refusal.
  std::unordered_map<CellRef, CellRef> map;
  std::unordered_set<CellRef> preExisting;
  std::unordered_set<CellRef> mergedModules;
  std::unordered_set<CellRef> registryDims;

  map.emplace(image.home, core_.home());
  preExisting.insert(image.home);

  for (const CellRef dimCell :
       rankAfter(manifold, image.home, image.dimensionRegistry)) {
    const auto name = manifold.textOf(dimCell, reader);
    if (name.size() < 2 || name[0] != 'd' || name[1] != '.')
      return bail("dimension registry member is not a d.* name");
    map.emplace(dimCell, graftDimension(core_, name));
    preExisting.insert(dimCell);
    registryDims.insert(dimCell);
  }

  for (const CellRef module : rankAfter(manifold, image.home, *stdlibDim)) {
    const auto name     = manifold.textOf(module, reader);
    const auto existing = resolve(name);
    if (existing && arena.textOf(*existing) == name) {
      map.emplace(module, *existing);
      preExisting.insert(module);
      mergedModules.insert(module);
    }
  }

  // Dimension cells resolve by name before any cloning: a dim outside the
  // registry closure would otherwise be minted as a plain cell, and filing
  // edges under a non-dimension cell corrupts the rank structure.
  for (const auto &slot : manifold.cells()) {
    const CellRef src = slot.birthOp;
    if (src == noCell) continue;
    for (const DimLink &edge : manifold.dimensionsOf(src)) {
      if (edge.dim == noCell || map.contains(edge.dim)) continue;
      const auto name = manifold.textOf(edge.dim, reader);
      if (!name.starts_with("d.")) continue;
      map.emplace(edge.dim, graftDimension(core_, name));
      preExisting.insert(edge.dim);
    }
  }

  for (const auto &slot : manifold.cells()) {
    const CellRef src = slot.birthOp;
    if (src == noCell || map.contains(src)) continue;
    const CellRef dst = manifold.contentOf(src).empty()
                            ? arena.makeCell()
                            : arena.makeCell(manifold.textOf(src, reader));
    if (slot.valueKind != 0) {
      if (const auto written = arena.setValueBits(
              dst, static_cast<xanadu::ValueKind>(slot.valueKind),
              slot.valueBits);
          !written)
        return bail("value copy refused: " +
                    std::string(toString(written.error())));
    }
    map.emplace(src, dst);
  }

  // Edges replay pos-side only: a pos edge and its neg twin are one logical
  // edge, and link() writes both ends, so each is applied exactly once.
  for (const auto &slot : manifold.cells()) {
    const CellRef src = slot.birthOp;
    if (src == noCell) continue;
    for (const DimLink &edge : manifold.dimensionsOf(src)) {
      const CellRef dst = edge.pos;
      if (dst == noCell) continue;

      const std::string dimText = manifold.textOf(edge.dim, reader);
      const auto dimIt          = map.find(edge.dim);
      // map[edge.dim] is always a graftDimension() result: the pre-pass above
      // resolves every d.* edge dim before cloning, so a hit can never be a
      // plain cell clone.
      if (dimIt == map.end() || !dimText.starts_with("d."))
        return bail("edge dimension is outside the grafted subgraph");
      const DimRef arenaDim = dimIt->second;

      const auto srcIt = map.find(src);
      const auto dstIt = map.find(dst);
      if (srcIt == map.end() || dstIt == map.end())
        return bail("edge endpoint is outside the grafted subgraph");

      // Relations wholly among live cells -- dim-registry adjacency, home's
      // own filings, merged modules -- are the arena's structure, already
      // correct by name in whatever order this arena minted it. The graft
      // attaches image cells; it never rewires the live cells' mutual edges.
      if (preExisting.contains(src) && preExisting.contains(dst)) continue;

      if (preExisting.contains(dst)) {
        // A grafted edge may only land on a rank the live cell already has;
        // anything else would rewire foreign structure.
        if (!rankContains(arena, srcIt->second, dstIt->second, arenaDim))
          return bail("edge would attach a live cell to a foreign rank (" +
                      dimText + " from '" + manifold.textOf(src, reader) +
                      "' to '" + manifold.textOf(dst, reader) + "')");
        continue;
      }
      if (preExisting.contains(src)) {
        // Shared anchors may gain grafted members only on their own ranks:
        // home's d.vars/d.stdlib and a name-merged module's d.vars.
        // A registry dim cell anchors its own member rank along its own
        // dimension (d.vars -d.vars-> ...); that rank is the dim's structure,
        // not a foreign one, so grafted members may append to it.
        const bool shared =
            (src == image.home &&
             (dimText == "d.vars" || dimText == "d.stdlib")) ||
            (mergedModules.contains(src) && dimText == "d.vars") ||
            (registryDims.contains(src) &&
             dimText == manifold.textOf(src, reader));
        if (!shared)
          return bail("graft would extend a rank on a live cell (" + dimText +
                      " from '" + manifold.textOf(src, reader) + "' to '" +
                      manifold.textOf(dst, reader) + "')");
        const CellRef tail = rankTail(arena, srcIt->second, arenaDim);
        if (const auto written =
                arena.link(tail, arenaDim, false, dstIt->second);
            !written)
          return bail("rank append refused: " +
                      std::string(toString(written.error())));
        continue;
      }
      if (const auto written =
              arena.link(srcIt->second, arenaDim, false, dstIt->second);
          !written)
        return bail("edge replay refused: " +
                    std::string(toString(written.error())));
    }
  }

  // Ref-valued cells still carry image-space targets; translate them through
  // the map. Marked cells are the relocation-marked legacy scalar refs;
  // OpHandle cells always carry a target; record members are the Int64 cells
  // in the "ops"/"in"/"out" step chains.
  const auto translate = [&](const CellRef imageRef) -> OptionalCell {
    const auto it = map.find(imageRef);
    return it == map.end() ? std::nullopt : OptionalCell{it->second};
  };
  const auto setRef = [&](const CellRef src, const CellRef imageTarget,
                          const xanadu::ValueKind kind) {
    const auto target = translate(imageTarget);
    if (!target) return false;
    const auto dst = map.find(src);
    if (dst == map.end()) return false;
    return static_cast<bool>(arena.setValueBits(dst->second, kind, *target));
  };

  for (const auto &slot : manifold.cells()) {
    const CellRef src = slot.birthOp;
    if (src == noCell) continue;
    const auto kind = manifold.valueKindOf(src);
    if (kind == xanadu::ValueKind::Int64) {
      bool marked = false;
      for (const DimLink &edge : manifold.dimensionsOf(src)) {
        if (edge.dim == *relocDim && edge.pos != noCell) {
          marked = true;
          break;
        }
      }
      if (!marked) continue;
      const auto ref = manifold.asInt64(src);
      if (!ref || *ref <= 0 || *ref > std::numeric_limits<CellRef>::max() ||
          !setRef(src, static_cast<CellRef>(*ref), kind))
        return bail("marked cell ref is outside the grafted subgraph");
    } else if (kind == xanadu::ValueKind::OpHandle) {
      const auto target = manifold.handleTarget(src);
      if (!target || !setRef(src, *target, kind))
        return bail("op handle target is outside the grafted subgraph");
    }
  }

  // Record members: Int64 cells hanging off the "ops" record's step chain and
  // each signature's "in"/"out" chains. Walked on the image side so the graft
  // translates exactly the cells the loader reads as references.
  std::unordered_set<CellRef> recordMembers;
  const auto harvest = [&](const CellRef record) {
    const auto head = manifold.linked(record, *valuesDim, DimVector::POS);
    if (!head) return;
    for (const CellRef member : rankAfter(manifold, *head, *stepDim)) {
      recordMembers.insert(member);
    }
  };
  for (const CellRef record :
       rankAfter(manifold, image.manifestHolder, *varsDim)) {
    if (manifold.textOf(record, reader) == "ops") harvest(record);
  }
  for (const auto &routine : image.routines) {
    const auto holder =
        manifold.linked(routine.symbol, *paramsDim, DimVector::POS);
    if (!holder) continue;
    for (const CellRef record : rankAfter(manifold, *holder, *varsDim)) {
      const auto name = manifold.textOf(record, reader);
      if (name == "in" || name == "out") harvest(record);
    }
  }
  for (const CellRef member : recordMembers) {
    const auto bits = manifold.asInt64(member);
    const auto dst  = map.find(member);
    if (!bits || *bits <= 0 || *bits > std::numeric_limits<CellRef>::max() ||
        dst == map.end())
      return bail("record member is outside the grafted subgraph");
    const auto target = translate(static_cast<CellRef>(*bits));
    if (!target)
      return bail("record member ref is outside the grafted subgraph");
    if (const auto written =
            arena.setValueBits(dst->second, xanadu::ValueKind::Int64, *target);
        !written)
      return bail("record member rewrite refused: " +
                  std::string(toString(written.error())));
  }

  arena.discard(mark);
  guard.armed        = false;
  const auto rebound = rebindInstance();
  if (!rebound) return fail(rebound.error());
  return this;
}

std::expected<VortexStdLib *, std::string> VortexStdLib::rebindInstance() {
  auto &arena = core_.arena();
  if (arena.liveMarks() != 0) {
    return std::unexpected(
        "rebindInstance: arena has outstanding marks; refusing unsafe rebind");
  }
  // d.params is minted lazily by persistRoutineBinding — never a genesis
  // dim — so an arena that carries the stdlib.image record through a
  // promote holds it only as an edge.dim orphan: the signature edges name
  // the cell, but promote writes no d.dims rank edge, so findDimension,
  // the dimension registry, and the graft's local edge scan all miss it,
  // and a naive mint twins it. The first exported symbol's signature edge
  // is the authoritative evidence — resolve the dimension it was written
  // under; only a record with no signatures at all falls through to the
  // graft name-safe order, which may mint for an arena that never had one.
  DimRef paramsDim = noCell;
  for (const CellRef module :
       rankAfter(arena, core_.home(), core_.dims().stdlib)) {
    for (const CellRef symbol : rankAfter(arena, module, core_.dims().vars)) {
      for (const DimLink &edge : arena.dimensionsOf(symbol)) {
        if (edge.pos != noCell && arena.textOf(edge.dim) == "d.params") {
          paramsDim = edge.dim;
          break;
        }
      }
      if (paramsDim != noCell) break;
    }
    if (paramsDim != noCell) break;
  }
  if (paramsDim == noCell) {
    paramsDim = graftDimension(core_, "d.params");
  }

  std::vector<std::vector<CellRef>> opEnumerations;
  const auto fail = [](const std::string_view detail) {
    return std::unexpected("rebindInstance: " + std::string(detail));
  };
  std::size_t imageRecords = 0;
  for (const CellRef imageKey :
       rankAfter(arena, core_.home(), core_.dims().vars)) {
    if (arena.textOf(imageKey) != "stdlib.image") continue;
    const auto holder =
        arena.linked(imageKey, core_.dims().values, DimVector::POS);
    // A text-only squatter is not a record; the probes in ensureStdlib and
    // graftImage apply the same d.values-link requirement.
    if (!holder) continue;
    // The image loader requires exactly one record on home +d.vars; merging
    // several here would make bindings order-dependent.
    if (++imageRecords > 1)
      return fail("home carries multiple stdlib.image records");
    if (!arena.contains(*holder))
      return fail("stdlib.image record has no holder target");

    std::unordered_map<std::string, CellRef> fields;
    for (const CellRef record : rankAfter(arena, *holder, core_.dims().vars)) {
      const std::string key = arena.textOf(record);
      if (fields.contains(key)) return fail("duplicate image field key");
      const auto value =
          arena.linked(record, core_.dims().values, DimVector::POS);
      if (!value || !arena.contains(*value))
        return fail("image field has no value target");
      fields.emplace(key, *value);
    }
    for (const std::string_view key :
         {"ops", "imageEpoch", "contentVersion", "generatorHead",
          "expectedScrollBytes", "imageOpcodeCount", "imageVerbCount",
          "imageOpcodeCellCount"}) {
      if (!fields.contains(std::string(key)))
        return fail("image holder is missing field '" + std::string(key) + "'");
    }
    // imageEpoch/generatorHead are text fields, but a store round-trip
    // scalar-decodes a content run that is itself a bare integer (the
    // generator head is a MicroversionId rendering), leaving valueKind
    // Int64 over the same text. The image loader reads these fields by
    // textOf alone for exactly that reason; rebind applies the same rule —
    // the content must still be there, whatever kind the fold assigned.
    const auto textFieldOk = [&](const std::string_view key) {
      const auto cell = fields.at(std::string(key));
      const auto kind = arena.valueKindOf(cell);
      return (kind == xanadu::ValueKind::None ||
              kind == xanadu::ValueKind::Int64) &&
             !arena.textOf(cell).empty();
    };
    if (!textFieldOk("imageEpoch") || !textFieldOk("generatorHead")) {
      return fail("text manifest field has an invalid value");
    }
    for (const std::string_view key :
         {"contentVersion", "expectedScrollBytes", "imageOpcodeCount",
          "imageVerbCount", "imageOpcodeCellCount"}) {
      if (arena.valueKindOf(fields.at(std::string(key))) !=
              xanadu::ValueKind::Int64 ||
          !arena.asInt64(fields.at(std::string(key)))) {
        return fail("integer manifest field has an invalid value");
      }
    }

    const CellRef opsHead = fields.at("ops");
    std::vector<CellRef> enumeration;
    std::unordered_set<CellRef> seen;
    for (const CellRef member : rankAfter(arena, opsHead, core_.dims().step)) {
      // A manifest member is a positional reference. Across a P16
      // checkpoint the window's re-kind leaves marked members
      // OpHandle-kind in the fold — the same encoding genesis's
      // ref-record arm resolves — so the read is polymorphic: Int64
      // names the position, OpHandle names the handle's target.
      // relocationTarget performs that decode and refuses a referent the
      // arena does not contain.
      const auto opCell = xanadu::relocationTarget(arena, member);
      if (!opCell) {
        return fail("ops member does not encode a cell reference");
      }
      const auto kindBits = arena.asInt64(*opCell);
      if (!kindBits || !isRegistrableOpcode(*kindBits) ||
          !seen.insert(*opCell).second) {
        return fail("ops member names a missing, invalid, or repeated opcode");
      }
      enumeration.push_back(*opCell);
    }
    const auto recordedCount = arena.asInt64(fields.at("imageOpcodeCount"));
    const auto recordedCells = arena.asInt64(fields.at("imageOpcodeCellCount"));
    if (!recordedCount ||
        *recordedCount != static_cast<std::int64_t>(stdlibImageOpcodeCount()) ||
        arena.asInt64(fields.at("imageVerbCount")) !=
            static_cast<std::int64_t>(stdlibImageVerbCount()) ||
        !recordedCells ||
        *recordedCells != static_cast<std::int64_t>(enumeration.size())) {
      return fail("image ABI counts or ops enumeration do not match the "
                  "manifest record");
    }
    opEnumerations.push_back(std::move(enumeration));
  }
  if (opEnumerations.empty()) return fail("home has no stdlib.image record");

  std::unordered_map<CellRef, RoutineBinding> rebuiltBindings;
  for (const CellRef module :
       rankAfter(arena, core_.home(), core_.dims().stdlib)) {
    for (const CellRef symbol : rankAfter(arena, module, core_.dims().vars)) {
      // A persisted routine binding is marked by its d.params signature —
      // persistRoutineBinding writes one for every exported stdlib symbol.
      // The stdlib rank is shared: a lowered program files its own modules
      // here too, and their vars members are program symbols and events,
      // not routines. Those carry no signature, so they are skipped rather
      // than mistaken for a binding with a missing entry.
      const auto signature = arena.linked(symbol, paramsDim, DimVector::POS);
      if (!signature || !arena.contains(*signature)) continue;
      const auto entry =
          arena.linked(symbol, core_.dims().values, DimVector::POS);
      if (!entry || !arena.contains(*entry))
        return fail("exported symbol has no entry target");

      std::optional<CellRef> inRecord;
      std::optional<CellRef> outRecord;
      for (const CellRef record :
           rankAfter(arena, *signature, core_.dims().vars)) {
        const auto value =
            arena.linked(record, core_.dims().values, DimVector::POS);
        if (!value || !arena.contains(*value))
          return fail("signature record has no rank head");
        const auto key = arena.textOf(record);
        if (key == "in" && !inRecord)
          inRecord = *value;
        else if (key == "out" && !outRecord)
          outRecord = *value;
        else
          return fail("signature holder has unknown or repeated records");
      }
      if (!inRecord || !outRecord)
        return fail("signature holder is missing in/out records");

      RoutineBinding binding;
      const auto readRefs =
          [&](const CellRef head,
              std::vector<CellRef> &refs) -> std::expected<void, std::string> {
        for (const CellRef member : rankAfter(arena, head, core_.dims().step)) {
          // Same positional-reference decode as the ops enumeration: a
          // P16 checkpoint can leave the member OpHandle-kind in the
          // fold, so Int64 and OpHandle spellings both resolve.
          const auto ref = xanadu::relocationTarget(arena, member);
          if (!ref)
            return std::unexpected("signature member is not a cell reference");
          refs.push_back(*ref);
        }
        return {};
      };
      if (const auto result = readRefs(*inRecord, binding.inputParams); !result)
        return fail(result.error());
      if (const auto result = readRefs(*outRecord, binding.outputParams);
          !result)
        return fail(result.error());
      // persistRoutineBinding writes empty in/out ranks for ops that never had
      // a routineBindings_ entry (contract/pipeline templates). Materializing
      // one here would divert call() onto the binding path, which writes no
      // arguments — bootstrap instead falls through to the operand wings.
      if (!binding.inputParams.empty() || !binding.outputParams.empty())
        rebuiltBindings.insert_or_assign(*entry, std::move(binding));
    }
  }

  const auto cached = [this](const std::string_view path) {
    return resolve(path).value_or(noCell);
  };
  const CellRef equal             = cached("std:logic/equal");
  const CellRef unify             = cached("std:logic/=");
  const CellRef member            = cached("std:logic/member");
  const CellRef append            = cached("std:logic/append");
  const CellRef length            = cached("std:logic/length");
  const CellRef vortexFunction    = cached("std:logic/vortex_function");
  const CellRef vortexModule      = cached("std:logic/vortex_module");
  const CellRef vortexInstruction = cached("std:logic/vortex_instruction");
  const CellRef vortexContract    = cached("std:logic/vortex_contract");
  const CellRef vortexParam       = cached("std:logic/vortex_param");
  const CellRef setting           = cached("std:logic/setting");
  const CellRef settingShape      = cached("std:logic/setting_shape");
  const CellRef settingDefault    = cached("std:logic/setting_default");
  const CellRef cellValue         = cached("std:logic/cell_value");
  const CellRef cellLink          = cached("std:logic/cell_link");
  const CellRef transclude        = cached("std:logic/transclude");
  const CellRef xanalink          = cached("std:logic/xanalink");
  const CellRef cellSpan          = cached("std:logic/cell_span");
  const CellRef bridgeEdge        = cached("std:logic/bridge_edge");
  const CellRef halt              = cached("std:goal/halt");
  const CellRef goalFail          = cached("std:goal/fail");
  const CellRef sentinel          = cached("std:goal/sentinel");

  for (const auto &enumeration : opEnumerations) {
    if (const auto registered = vm_.registerProgramOps(enumeration);
        !registered) {
      return fail(registered.error());
    }
  }
  routineBindings_       = std::move(rebuiltBindings);
  predEqual_             = equal;
  predUnify_             = unify;
  predMember_            = member;
  predAppend_            = append;
  predLength_            = length;
  predVortexFunction_    = vortexFunction;
  predVortexModule_      = vortexModule;
  predVortexInstruction_ = vortexInstruction;
  predVortexContract_    = vortexContract;
  predVortexParam_       = vortexParam;
  predSetting_           = setting;
  predSettingShape_      = settingShape;
  predSettingDefault_    = settingDefault;
  predCellValue_         = cellValue;
  predCellLink_          = cellLink;
  predTransclude_        = transclude;
  predXanalink_          = xanalink;
  predCellSpan_          = cellSpan;
  predBridgeEdge_        = bridgeEdge;
  goalHalt_              = halt;
  goalFail_              = goalFail;
  goalSentinel_          = sentinel;
  // A completed rebind validated the arena's manifest end to end, so the
  // manifest-ended fact holds for grafted and rebound libraries exactly as
  // it does for one this instance bootstrapped; exportImageToStore's
  // completeness gate reads it.
  imageManifestEnded_ = true;
  bootstrapComplete_  = true;
  return this;
}

void VortexStdLib::buildMathModule(CellRef mod) {
  // abs: #MATH_ABS in out (postcondition: out >= 0)
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Abs, "#MATH_ABS");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqNonNeg =
        vm_.mintOpcode(OpcodeKind::Gte, "#REQUIRE_NON_NEGATIVE");
    core_.bindInput(reqNonNeg, out);
    core_.bindInput(reqNonNeg, zero);
    core_.attachPostcondition(op, reqNonNeg);

    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "abs", op);
  }

  // min: #MATH_MIN in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Min, "#MATH_MIN");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "min", op);
  }

  // max: #MATH_MAX in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Max, "#MATH_MAX");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "max", op);
  }

  // clamp: #CLAMP_MAX in lo -> temp; #CLAMP_MIN temp hi -> out (contract: lo <=
  // hi)
  {
    CellRef in   = core_.arena().makeCell();
    CellRef lo   = core_.arena().makeCell();
    CellRef hi   = core_.arena().makeCell();
    CellRef temp = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();

    CellRef opMax = vm_.mintOpcode(OpcodeKind::Max, "#CLAMP_MAX");
    core_.bindInput(opMax, in);
    core_.bindInput(opMax, lo);
    core_.bindOutput(opMax, temp);

    CellRef reqRange = vm_.mintOpcode(OpcodeKind::Lte, "#REQUIRE_RANGE_VALID");
    core_.bindInput(reqRange, lo);
    core_.bindInput(reqRange, hi);
    core_.attachPrecondition(opMax, reqRange);

    CellRef opMin = vm_.mintOpcode(OpcodeKind::Min, "#CLAMP_MIN");
    core_.bindInput(opMin, temp);
    core_.bindInput(opMin, hi);
    core_.bindOutput(opMin, out);

    zigzag::expectWritten(
        core_.arena().link(opMax, core_.dims().spin, false, opMin));

    routineBindings_[opMax] = {.inputParams  = {in, lo, hi},
                               .outputParams = {out}};
    exportSymbol(mod, "clamp", opMax);
  }

  // add: #MATH_ADD in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Add, "#MATH_ADD");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "add", op);
  }

  // sub: #MATH_SUB in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Sub, "#MATH_SUB");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "sub", op);
  }

  // mul: #MATH_MUL in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Mul, "#MATH_MUL");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "mul", op);
  }

  // div: #MATH_DIV in0 in1 out (precondition: in1 != 0)
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Div, "#MATH_DIV");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqDiff = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_ZERO");
    core_.bindInput(reqDiff, in1);
    core_.bindInput(reqDiff, zero);
    core_.attachPrecondition(op, reqDiff);

    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "div", op);
  }

  // mod: #MATH_MOD in0 in1 out (precondition: in1 != 0)
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Mod, "#MATH_MOD");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqDiff = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_ZERO");
    core_.bindInput(reqDiff, in1);
    core_.bindInput(reqDiff, zero);
    core_.attachPrecondition(op, reqDiff);

    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "mod", op);
  }

  // neg: #MATH_NEG in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Neg, "#MATH_NEG");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "neg", op);
  }
}

void VortexStdLib::buildStringModule(CellRef mod) {
  // to_lower: #STR_TO_LOWER in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::ToLower, "#STR_TO_LOWER");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "to_lower", op);
  }

  // to_upper: #STR_TO_UPPER in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::ToUpper, "#STR_TO_UPPER");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "to_upper", op);
  }

  // trim: #STR_TRIM in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Trim, "#STR_TRIM");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "trim", op);
  }

  // clean: #STR_TRIM in -> temp; #STR_TO_LOWER temp -> out
  {
    CellRef in   = core_.arena().makeCell();
    CellRef temp = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();

    CellRef opTrim = vm_.mintOpcode(OpcodeKind::Trim, "#STR_TRIM");
    core_.bindInput(opTrim, in);
    core_.bindOutput(opTrim, temp);

    CellRef opLower = vm_.mintOpcode(OpcodeKind::ToLower, "#STR_TO_LOWER");
    core_.bindInput(opLower, temp);
    core_.bindOutput(opLower, out);

    zigzag::expectWritten(
        core_.arena().link(opTrim, core_.dims().spin, false, opLower));

    routineBindings_[opTrim] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "clean", opTrim);
  }
}

void VortexStdLib::buildContractModule(CellRef mod) {
  // Export templates as named symbols for lookup
  CellRef dummyIn = core_.arena().makeCell();
  exportSymbol(mod, "require_positive", createRequirePositive(dummyIn));
  exportSymbol(mod, "require_non_negative", createRequireNonNegative(dummyIn));
  exportSymbol(mod, "require_non_empty", createRequireNonEmpty(dummyIn));
}

void VortexStdLib::buildPipelineModule(CellRef mod) {
  exportSymbol(mod, "trim", createTrimPipeline());
  exportSymbol(mod, "to_lower", createToLowerPipeline());
  exportSymbol(mod, "to_upper", createToUpperPipeline());
}

void VortexStdLib::buildMemoizeModule(CellRef mod) {
  // memoize: targetOp, cacheKey, capacity
  {
    CellRef targetOp = core_.arena().makeCell();
    CellRef cacheKey = core_.arena().makeCell();
    CellRef capacity = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_WRAPPER");
    core_.bindInput(op, targetOp);
    core_.bindInput(op, cacheKey);
    core_.bindInput(op, capacity);
    routineBindings_[op] = {.inputParams  = {targetOp, cacheKey, capacity},
                            .outputParams = {}};
    exportSymbol(mod, "memoize", op);
  }

  // flush: cacheKey -> status
  {
    CellRef cacheKey = core_.arena().makeCell();
    CellRef status   = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_FLUSH");
    core_.bindInput(op, cacheKey);
    core_.bindOutput(op, status);
    routineBindings_[op] = {.inputParams  = {cacheKey},
                            .outputParams = {status}};
    exportSymbol(mod, "flush", op);
  }

  // retire: cacheKey -> status
  {
    CellRef cacheKey = core_.arena().makeCell();
    CellRef status   = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_RETIRE");
    core_.bindInput(op, cacheKey);
    core_.bindOutput(op, status);
    routineBindings_[op] = {.inputParams  = {cacheKey},
                            .outputParams = {status}};
    exportSymbol(mod, "retire", op);
  }
}

void VortexStdLib::buildFunctionalModule(CellRef mod) {
  // map: inHead, inDim, outDim, fnOp -> outHead
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef fnOp   = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_MAP");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, outDim);
    core_.bindInput(op, fnOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, outDim, fnOp},
                            .outputParams = {out}};
    exportSymbol(mod, "map", op);
  }

  // filter: inHead, inDim, outDim, predOp -> outHead
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef predOp = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_FILTER");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, outDim);
    core_.bindInput(op, predOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, outDim, predOp},
                            .outputParams = {out}};
    exportSymbol(mod, "filter", op);
  }

  // fold: inHead, inDim, initial, fnOp -> acc
  {
    CellRef inHead  = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef initial = core_.arena().makeCell();
    CellRef fnOp    = core_.arena().makeCell();
    CellRef out     = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_FOLD");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, initial);
    core_.bindInput(op, fnOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, initial, fnOp},
                            .outputParams = {out}};
    exportSymbol(mod, "fold", op);
  }

  // zip: headA, headB, dimA, dimB, outDim -> outHead
  {
    CellRef headA  = core_.arena().makeCell();
    CellRef headB  = core_.arena().makeCell();
    CellRef dimA   = core_.arena().makeCell();
    CellRef dimB   = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_ZIP");
    core_.bindInput(op, headA);
    core_.bindInput(op, headB);
    core_.bindInput(op, dimA);
    core_.bindInput(op, dimB);
    core_.bindInput(op, outDim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {headA, headB, dimA, dimB, outDim},
                            .outputParams = {out}};
    exportSymbol(mod, "zip", op);
  }
}

void VortexStdLib::buildCollectionsModule(CellRef mod) {
  // list: items, dim -> head
  {
    CellRef inItems = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_LIST");
    core_.bindInput(op, inItems);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inItems, inDim},
                            .outputParams = {outHead}};
    exportSymbol(mod, "list", op);
  }

  // map: entries -> head
  {
    CellRef inEntries = core_.arena().makeCell();
    CellRef outHead   = core_.arena().makeCell();
    CellRef op        = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_MAP");
    core_.bindInput(op, inEntries);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inEntries},
                            .outputParams = {outHead}};
    exportSymbol(mod, "map", op);
  }

  // grid: rows, cols -> head
  {
    CellRef inRows  = core_.arena().makeCell();
    CellRef inCols  = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_GRID");
    core_.bindInput(op, inRows);
    core_.bindInput(op, inCols);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inRows, inCols},
                            .outputParams = {outHead}};
    exportSymbol(mod, "grid", op);
  }

  // push_back: head, val, dim
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inVal  = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_PUSH_BACK");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inVal);
    core_.bindInput(op, inDim);
    routineBindings_[op] = {.inputParams  = {inHead, inVal, inDim},
                            .outputParams = {}};
    exportSymbol(mod, "push_back", op);
  }

  // push_front: head, val, dim -> outHead
  {
    CellRef inHead  = core_.arena().makeCell();
    CellRef inVal   = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_PUSH_FRONT");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inVal);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inHead, inVal, inDim},
                            .outputParams = {outHead}};
    exportSymbol(mod, "push_front", op);
  }

  // pop_back: head, dim -> outVal
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outVal = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_POP_BACK");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outVal);
    routineBindings_[op] = {.inputParams  = {inHead, inDim},
                            .outputParams = {outVal}};
    exportSymbol(mod, "pop_back", op);
  }
}

std::optional<CellRef> VortexStdLib::resolve(std::string_view path) const {
  const auto slashPos = path.find('/');
  const auto module   = core_.findModule(path.substr(0, slashPos));
  if (slashPos == std::string_view::npos) {
    return module;
  }
  // A symbol is a cell on its module's d.vars rank; its entry op hangs off it
  // on d.values.
  const auto symName = path.substr(slashPos + 1);
  return module
      .and_then([&](const CellRef mod) {
        return firstOf(rankAfter(core_.arena(), mod, core_.dims().vars) |
                       std::views::filter([&](const CellRef sym) {
                         return core_.arena().textOf(sym) == symName;
                       }));
      })
      .and_then(hop(core_.arena(), core_.dims().values));
}

bool VortexStdLib::has(std::string_view path) const {
  return resolve(path).has_value();
}

std::vector<std::string> VortexStdLib::modules() const {
  return namesAfter(core_.home(), core_.dims().stdlib);
}

std::vector<std::string>
VortexStdLib::symbolsInModule(std::string_view modulePath) const {
  return resolve(modulePath)
      .transform([this](const CellRef mod) {
        return namesAfter(mod, core_.dims().vars);
      })
      .value_or(std::vector<std::string>{});
}

std::vector<CellValue> VortexStdLib::call(std::string_view path,
                                          const std::vector<CellValue> &args) {
  const auto op = resolve(path);
  if (!op) {
    return {};
  }
  return call(*op, args);
}

std::vector<CellValue> VortexStdLib::call(CellRef fnOp,
                                          const std::vector<CellValue> &args) {
  if (fnOp == noCell) {
    return {};
  }
  // A host-op re-entry for a routine entry currently mid-run is the entry
  // Nop's own step, not a nested call: the outer run is already executing
  // it. Inert, so the cursor proceeds to the routine's wings.
  if (std::ranges::find(suppressedHostOps_, fnOp) != suppressedHostOps_.end()) {
    return {};
  }
  std::string opName = core_.arena().textOf(fnOp);
  if (opName.starts_with("#ARRAY_")) {
    if (opName == "#ARRAY_IOTA") {
      std::size_t n =
          args.empty() ? 0 : static_cast<std::size_t>(toInt64(args[0]));
      std::optional<DimRef> dim;
      if (args.size() > 1) dim = static_cast<DimRef>(toInt64(args[1]));
      const auto res = arrayIota(n, dim);
      return {static_cast<std::int64_t>(res.value_or(noCell))};
    }
    if (opName == "#ARRAY_TALLY") {
      if (args.size() < 2) {
        throw std::invalid_argument("array tally expects origin and dimension");
      }
      const CellRef origin = static_cast<CellRef>(toInt64(args[0]));
      const DimRef dim     = static_cast<DimRef>(toInt64(args[1]));
      // The scalar language uses noCell for an empty array, whose tally is 0.
      // Other invalid references remain errors instead of becoming zero.
      if (origin == noCell) return {static_cast<std::int64_t>(0)};
      const auto tally = arrayTally(origin, dim);
      if (!tally) {
        throw std::invalid_argument("array tally origin is not in the arena");
      }
      return {static_cast<std::int64_t>(*tally)};
    }
    if (opName == "#ARRAY_TAKE") {
      CellRef origin =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim = args.size() > 1 ? static_cast<DimRef>(toInt64(args[1]))
                                   : core_.dims().step;
      std::size_t count =
          args.size() > 2 ? static_cast<std::size_t>(toInt64(args[2])) : 0;
      const auto res = arrayTake(origin, dim, count);
      return {static_cast<std::int64_t>(res.value_or(noCell))};
    }
    if (opName == "#ARRAY_DROP") {
      CellRef origin =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim = args.size() > 1 ? static_cast<DimRef>(toInt64(args[1]))
                                   : core_.dims().step;
      std::size_t count =
          args.size() > 2 ? static_cast<std::size_t>(toInt64(args[2])) : 0;
      const auto res = arrayDrop(origin, dim, count);
      return {static_cast<std::int64_t>(res.value_or(noCell))};
    }
    if (opName == "#ARRAY_REVERSE") {
      CellRef origin =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim     = args.size() > 1 ? static_cast<DimRef>(toInt64(args[1]))
                                       : core_.dims().step;
      const auto res = arrayReverse(origin, dim);
      return {static_cast<std::int64_t>(res.value_or(noCell))};
    }
  }
  if (opName.starts_with("#ZZ_")) {
    if (opName == "#ZZ_STEP") {
      std::optional<CellRef> cursor;
      if (!args.empty()) {
        const auto value = static_cast<CellRef>(toInt64(args[0]));
        if (value != noCell) cursor = value;
      }
      DimRef dim =
          args.size() > 1 ? static_cast<DimRef>(toInt64(args[1])) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      const auto next = zzStep(cursor, dim, dir);
      return {static_cast<std::int64_t>(next.value_or(noCell))};
    }
    if (opName == "#ZZ_INSERT") {
      CellRef cursor =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim =
          args.size() > 1 ? static_cast<DimRef>(toInt64(args[1])) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      std::string text =
          args.size() > 3 && std::holds_alternative<std::string>(args[3])
              ? std::get<std::string>(args[3])
              : "";
      return {static_cast<std::int64_t>(
          zzInsert(cursor, dim, dir, text).value_or(noCell))};
    }
    if (opName == "#ZZ_UNLINK") {
      CellRef cursor =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim =
          args.size() > 1 ? static_cast<DimRef>(toInt64(args[1])) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 2 && toInt64(args[2]) < 0) {
        dir = DimVector::NEG;
      }
      return {static_cast<std::int64_t>(
          zzUnlink(cursor, dim, dir).value_or(noCell))};
    }
    if (opName == "#ZZ_LINK") {
      CellRef cellA =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellRef cellB =
          args.size() > 1 ? static_cast<CellRef>(toInt64(args[1])) : noCell;
      DimRef dim =
          args.size() > 2 ? static_cast<DimRef>(toInt64(args[2])) : noCell;
      DimVector dir = DimVector::POS;
      if (args.size() > 3 && toInt64(args[3]) < 0) {
        dir = DimVector::NEG;
      }
      return {static_cast<std::int64_t>(
          zzLink(cellA, cellB, dim, dir).value_or(noCell))};
    }
    if (opName == "#ZZ_DELETE") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      return {static_cast<std::int64_t>(zzDelete(cell).value_or(noCell))};
    }
    if (opName == "#ZZ_CLONE_CHAIN") {
      CellRef sym =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellRef tgt =
          args.size() > 1 ? static_cast<CellRef>(toInt64(args[1])) : noCell;
      return {
          static_cast<std::int64_t>(zzCloneToChain(sym, tgt).value_or(noCell))};
    }
    if (opName == "#ZZ_DUPLICATE") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      return {static_cast<std::int64_t>(zzDuplicate(cell).value_or(noCell))};
    }
    if (opName == "#ZZ_MAKE_CELL") {
      std::string text =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      return {static_cast<std::int64_t>(zzMakeCell(text).value_or(noCell))};
    }
    if (opName == "#ZZ_TEXT_OF") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      auto text = zzTextOf(cell);
      if (text) return {*text};
      return {};
    }
    if (opName == "#ZZ_SET_TEXT") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      std::string text =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      return {zzSetText(cell, text)};
    }
    if (opName == "#ZZ_SET_VALUE") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellValue val =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      return {zzSetValue(cell, val)};
    }
    if (opName == "#ZZ_RESOLVE_DIM") {
      std::string name =
          !args.empty() && std::holds_alternative<std::string>(args[0])
              ? std::get<std::string>(args[0])
              : "";
      return {static_cast<std::int64_t>(zzResolveDim(name).value_or(noCell))};
    }
    if (opName == "#ZZ_PROMOTE") {
      CellRef root =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      std::optional<std::size_t> maxOps;
      // The budget is Opt<Int>: `none` arrives as the noneCell ref, a
      // mint-order-dependent arena index that must read as unbounded, not
      // as a small or large op count.
      if (args.size() > 1 && toInt64(args[1]) > 0 &&
          toInt64(args[1]) != static_cast<std::int64_t>(core_.noneCell())) {
        maxOps = static_cast<std::size_t>(toInt64(args[1]));
      }
      auto ver = zzPromote(root, maxOps);
      if (ver) return {*ver};
      return {static_cast<std::int64_t>(core_.noneCell())};
    }
    if (opName == "#ZZ_FOLLOW") {
      // `zz.follow(cell, "d.name")` — the .vagent-facing single-link read.
      // #ZZ_STEP returns int64(noCell) for an absent link, which the
      // Opt contract cannot distinguish from an engaged cellref; this op
      // resolves the dim name and encodes the Posward link as Opt<Cell>
      // (engaged → cellref, absent → noneCell) so `??`, `?`, `!` and
      // `!= none` compose in expression position — the reach the
      // top-level-only std:meta grab_of/step_of/link_of verbs lack.
      const CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      const std::string dimName =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      if (cell == noCell || !core_.arena().contains(cell)) {
        return {static_cast<std::int64_t>(core_.noneCell())};
      }
      const auto dim = zzResolveDim(dimName);
      if (!dim) return {static_cast<std::int64_t>(core_.noneCell())};
      const auto target = core_.readLink(cell, *dim, DimVector::POS);
      return {static_cast<std::int64_t>(
          target.value_or(core_.noneCell()))};
    }
    if (opName == "#ZZ_SET_LINK") {
      // `zz.set_link(cell, "d.step", target)` — the .vagent-facing
      // name-keyed Posward link write, the write-side counterpart of
      // zz.follow. The raw #ZZ_LINK op takes a DimRef int64 and a dir
      // int that .vagent source cannot produce; this resolves the dim
      // name and always links Posward, returning Bool success. Single
      // Posward links only — rank appends (vars records) still go
      // through the meta verbs' rankTail path.
      const CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      const std::string dimName =
          args.size() > 1 && std::holds_alternative<std::string>(args[1])
              ? std::get<std::string>(args[1])
              : "";
      const CellRef target =
          args.size() > 2 ? static_cast<CellRef>(toInt64(args[2])) : noCell;
      const auto dim = zzResolveDim(dimName);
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
      const CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      if (cell == noCell || !core_.arena().contains(cell)) {
        return {static_cast<std::int64_t>(core_.noneCell())};
      }
      const auto value = core_.arena().asInt64(cell);
      return {value.value_or(static_cast<std::int64_t>(core_.noneCell()))};
    }
  }
  if (opName.starts_with("#ENV_")) {
    if (opName == "#ENV_ARGS") {
      return {static_cast<std::int64_t>(envArgs().value_or(noCell))};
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
      return {static_cast<std::int64_t>(createMap())};
    }
    if (opName == "#MAP_SET") {
      CellRef mapRoot =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      CellValue val =
          args.size() > 2 ? args[2] : CellValue(static_cast<std::int64_t>(0));
      const std::int64_t marks =
          args.size() > 3 ? toInt64(args[3]) : std::int64_t{0};
      mapSet(mapRoot, key, val, marks);
      return {static_cast<std::int64_t>(mapRoot)};
    }
    if (opName == "#MAP_GET") {
      CellRef mapRoot =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      auto val = mapGet(mapRoot, key);
      if (val) return {*val};
      return {};
    }
    if (opName == "#MAP_HAS") {
      CellRef mapRoot =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      CellValue key =
          args.size() > 1 ? args[1] : CellValue(static_cast<std::int64_t>(0));
      return {mapHas(mapRoot, key)};
    }
    if (opName == "#MAP_KEYS") {
      CellRef mapRoot =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      auto keys = mapKeys(mapRoot);
      return {static_cast<std::int64_t>(createList(keys).value_or(noCell))};
    }
    if (opName == "#MAP_LEN") {
      CellRef mapRoot =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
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
    const auto noneRef = static_cast<std::int64_t>(core_.noneCell());
    const auto isNone  = [&args, noneRef](std::size_t i) {
      return i < args.size() && std::holds_alternative<std::int64_t>(args[i]) &&
             std::get<std::int64_t>(args[i]) == noneRef;
    };
    if (opName == "#OPT_IS_SOME") {
      return {!isNone(0)};
    }
    if (opName == "#OPT_UNWRAP" || opName == "#OPT_UNWRAP_SOFT" ||
        opName == "#OPT_UNWRAP_HARD") {
      // `x?` soft unwrap: some → the payload, none → none (never traps).
      // `x!` hard unwrap is meant to fault on none; the host-op ABI has
      // no trap channel yet, so it degrades to the same none payload —
      // the checker's static unwrap is the guard that matters today.
      return {isNone(0) ? CellValue(noneRef) : args[0]};
    }
    // `x ?? d`: some → payload, none → the default operand.
    return {isNone(0) && args.size() > 1 ? args[1] : args[0]};
  }
  if (opName == "#RANK_AT") {
    // `list[i]` — 1-based positional read. Two rank shapes reach here:
    // the stdlib's own lists head the chain themselves (e0 -step→ e1…,
    // `createList`/`pushBack`), while the compiler's sequence literals
    // hang a container head off the first element — head -grab→ e0 then
    // e0 -step→ e1… (`materialize`). Normalize both to the element
    // vector before indexing.
    const CellRef head =
        args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
    const std::int64_t index =
        args.size() > 1 ? toInt64(args[1]) : std::int64_t{0};
    if (head == noCell || head == core_.emptyListCell() || index < 1) {
      return {static_cast<std::int64_t>(core_.noneCell())};
    }
    const auto items = rankElements(head);
    const auto pos   = static_cast<std::size_t>(index - 1);
    if (pos >= items.size()) {
      return {static_cast<std::int64_t>(core_.noneCell())};
    }
    return {items[pos]};
  }
  if (opName == "#RANK_TAIL") {
    // `[p…, ...rest]` — the tail is a fresh list of the elements after
    // position `skip` (0-based). Rebuilt through createList so the tail
    // never aliases the subject's spine — push/pop mutate links in
    // place, and a shared tail would corrupt the parent list. An
    // exhausted tail is the canonical empty-list cell.
    const CellRef head =
        args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
    const std::int64_t skip =
        args.size() > 1 ? toInt64(args[1]) : std::int64_t{0};
    if (head == noCell || head == core_.emptyListCell() || skip <= 0) {
      return {static_cast<std::int64_t>(head == noCell ||
                                                head == core_.emptyListCell()
                                            ? core_.emptyListCell()
                                            : head)};
    }
    const auto items = rankElements(head);
    if (static_cast<std::size_t>(skip) >= items.size()) {
      return {static_cast<std::int64_t>(core_.emptyListCell())};
    }
    const auto tail =
        createList(std::vector<CellValue>(items.begin() + skip, items.end()));
    return {static_cast<std::int64_t>(tail.value_or(core_.emptyListCell()))};
  }
  if (opName == "#RANK_SLICE") {
    // `list[start..end]` — the rank analogue of StrSlice: a 1-based
    // inclusive interval with the same negative from-end wrap (N+1+k)
    // and the same empty (`end == start-1`) vs out-of-bounds split.
    // Rebuilt through createList so the slice never aliases the
    // subject's spine, matching #RANK_TAIL's copy discipline. An
    // out-of-bounds slice names noneCell, the same failure channel
    // #RANK_AT uses for an out-of-range position.
    const CellRef head =
        args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
    const std::int64_t rawLo = args.size() > 1 ? toInt64(args[1]) : 0;
    const std::int64_t rawHi = args.size() > 2 ? toInt64(args[2]) : 0;
    if (head == noCell || head == core_.emptyListCell()) {
      return {static_cast<std::int64_t>(core_.emptyListCell())};
    }
    const auto items      = rankElements(head);
    const auto sz         = static_cast<std::int64_t>(items.size());
    const std::int64_t lo = rawLo < 0 ? sz + 1 + rawLo : rawLo;
    const std::int64_t hi = rawHi < 0 ? sz + 1 + rawHi : rawHi;
    if (hi == lo - 1) {
      return {static_cast<std::int64_t>(core_.emptyListCell())};
    }
    if (lo < 1 || hi > sz || hi < lo - 1) {
      return {static_cast<std::int64_t>(core_.noneCell())};
    }
    const auto slice = createList(
        std::vector<CellValue>(items.begin() + (lo - 1), items.begin() + hi));
    return {static_cast<std::int64_t>(slice.value_or(core_.emptyListCell()))};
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
    return {static_cast<std::int64_t>(
        createList(items).value_or(core_.emptyListCell()))};
  }
  if (opName == "#RANK_SIZE") {
    // Length probe for the same two rank shapes #RANK_AT normalizes —
    // counted on the links alone, without rendering every element.
    const CellRef head =
        args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
    if (head == noCell || head == core_.emptyListCell()) {
      return {std::int64_t{0}};
    }
    const auto grabbed = rank(core_.arena(), head, core_.dims().grab) |
                         std::views::drop(1) | std::ranges::to<std::vector>();
    std::size_t size   = 0;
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
      return {static_cast<std::int64_t>(createList(items).value_or(noCell))};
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
      return {static_cast<std::int64_t>(createList(items).value_or(noCell))};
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
      return {static_cast<std::int64_t>(createList(items).value_or(noCell))};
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
  if (opName.starts_with("#NAV_")) {
    if (opName == "#NAV_HOP_HEAD") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim =
          args.size() > 1 ? static_cast<DimRef>(toInt64(args[1])) : noCell;
      return {static_cast<std::int64_t>(hopHead(cell, dim).value_or(noCell))};
    }
    if (opName == "#NAV_HOP_TAIL") {
      CellRef cell =
          args.empty() ? noCell : static_cast<CellRef>(toInt64(args[0]));
      DimRef dim =
          args.size() > 1 ? static_cast<DimRef>(toInt64(args[1])) : noCell;
      return {static_cast<std::int64_t>(hopTail(cell, dim).value_or(noCell))};
    }
    if (opName == "#NAV_JUMP_HOME") {
      return {static_cast<std::int64_t>(jumpHome())};
    }
  }
  if (opName.starts_with("#UI_")) {
    return {static_cast<std::int64_t>(1)};
  }
  if (opName.starts_with("#BRIDGE_")) {
    return {static_cast<std::int64_t>(1)};
  }
  if (opName == "#GC_SWEEP") {
    return {static_cast<std::int64_t>(gcSweep())};
  }
  if (opName.starts_with("#GOAL_")) {
    // std:goal's host-driven routines: the synchronous forms of control
    // structures the vicon compiler emits inline. Args carry CellRefs as
    // integers, as the #ZZ_ routines take them.
    const auto refArg = [&args](const std::size_t i) -> CellRef {
      return i < args.size() ? static_cast<CellRef>(toInt64(args[i])) : noCell;
    };
    const auto optionalRefArg =
        [&args](const std::size_t i) -> std::optional<CellRef> {
      if (i >= args.size()) return std::nullopt;
      const auto ref = static_cast<CellRef>(toInt64(args[i]));
      return ref == noCell ? std::nullopt : std::optional<CellRef>{ref};
    };
    if (opName == "#GOAL_BANG") {
      // !x over a rank: every element's CellRef as a std:collections list,
      // eagerly. The lazy one-#Choice-per-step form is the inline emission.
      const CellRef head = refArg(0);
      const DimRef dim   = refArg(1) != noCell ? static_cast<DimRef>(refArg(1))
                                               : core_.dims().step;
      std::vector<CellValue> items;
      if (head != noCell && core_.arena().contains(head)) {
        for (const CellRef cell : zigzag::rank(core_.arena(), head, dim)) {
          items.push_back(static_cast<std::int64_t>(cell));
        }
      }
      return {static_cast<std::int64_t>(createList(items).value_or(noCell))};
    }
    if (opName == "#GOAL_EVERY") {
      const CellRef haltOp = refArg(2) != noCell ? refArg(2) : goalHalt_;
      const auto values    = goalResults(refArg(0), optionalRefArg(1), haltOp);
      return {static_cast<std::int64_t>(createList(values).value_or(noCell))};
    }
    if (opName == "#GOAL_IF") {
      const CellRef haltOp = refArg(6) != noCell ? refArg(6) : goalHalt_;
      if (goalBoundedFirst(refArg(0), optionalRefArg(1), haltOp).has_value()) {
        // The condition produced; the if's result is the then-arm's.
        if (auto v = goalBoundedFirst(refArg(2), optionalRefArg(3), haltOp)) {
          return {*v};
        }
        return {};
      }
      const CellRef elseEntry = refArg(4);
      if (elseEntry == noCell) {
        return {}; // no else arm: a failing condition fails the if
      }
      if (auto v = goalBoundedFirst(elseEntry, optionalRefArg(5), haltOp)) {
        return {*v};
      }
      return {};
    }
    if (opName == "#GOAL_WHILE" || opName == "#GOAL_UNTIL") {
      const CellRef condEntry = refArg(0);
      const auto condOut      = optionalRefArg(1);
      const CellRef bodyEntry = refArg(2);
      const auto bodyOut      = optionalRefArg(3);
      const CellRef haltOp    = refArg(4) != noCell ? refArg(4) : goalHalt_;
      const bool isWhile      = opName == "#GOAL_WHILE";
      std::int64_t iterations = 0;
      // The condition is re-entered each iteration under bounded evaluation
      // (section 5.1); the same run-cycle bound guards a `repeat` condition.
      while (iterations < 100000) {
        if (goalBoundedFirst(condEntry, condOut, haltOp).has_value() !=
            isWhile) {
          break;
        }
        std::ignore = goalBoundedFirst(bodyEntry, bodyOut, haltOp);
        ++iterations;
      }
      return {iterations};
    }
  }
  auto it = routineBindings_.find(fnOp);
  if (it != routineBindings_.end()) {
    const auto &bindings = it->second;
    for (std::size_t i = 0;
         i < std::min(args.size(), bindings.inputParams.size()); ++i) {
      core_.writeValue(bindings.inputParams[i], 0, std::nullopt, args[i]);
    }
    CellRef cursor = vm_.spawnCursor(fnOp, "call");
    HostOpSuppression suppress{*this, fnOp};
    auto execRes   = vm_.run(cursor, 100);
    if (!execRes.success) {
      return {};
    }
    std::vector<CellValue> results;
    results.reserve(bindings.outputParams.size());
    for (CellRef outCell : bindings.outputParams) {
      results.push_back(core_.render(outCell).value());
    }
    return results;
  }

  // A `#`-labelled Nop with no routine binding that survived every
  // host-op dispatch above is an inert marker: running it would only
  // re-step the same Nop through hostOp_.
  if (opName.starts_with("#") && vm_.getOpcodeKind(fnOp) ==
                                   std::optional<OpcodeKind>{OpcodeKind::Nop}) {
    return {};
  }

  // Fallback: Bind directly to opcode input wings
  std::vector<CellRef> inCells = core_.inputsOf(fnOp);
  for (std::size_t i = 0; i < std::min(args.size(), inCells.size()); ++i) {
    core_.writeValue(inCells[i], 0, std::nullopt, args[i]);
  }
  CellRef cursor = vm_.spawnCursor(fnOp, "call");
  HostOpSuppression suppress{*this, fnOp};
  auto execRes   = vm_.run(cursor, 100);
  if (!execRes.success) {
    return {};
  }
  std::vector<CellRef> outCells = core_.outputsOf(fnOp);
  std::vector<CellValue> results;
  results.reserve(outCells.size());
  for (CellRef outCell : outCells) {
    results.push_back(core_.render(outCell).value());
  }
  return results;
}

// -- Module 1: std:memoize ----------------------------------------------------
CellRef VortexStdLib::memoize(CellRef op, std::string_view cacheKey,
                              std::size_t /*capacity*/) {
  vm_.enableMemoization(op, cacheKey);
  return core_.getOrCreateMemoPin(cacheKey);
}

bool VortexStdLib::flushMemo(std::string_view cacheKey) {
  return core_.flushMemo(cacheKey);
}

bool VortexStdLib::retireMemo(std::string_view cacheKey) {
  return core_.retireMemo(cacheKey);
}

std::size_t VortexStdLib::memoEntryCount(std::string_view cacheKey) const {
  auto pinOpt = core_.findPin(cacheKey);
  if (!pinOpt) {
    return 0;
  }
  return static_cast<std::size_t>(std::ranges::distance(
      rankAfter(core_.arena(), *pinOpt, core_.dims().cache)));
}

// -- Module 2: std:contract ---------------------------------------------------
CellRef VortexStdLib::createRequirePositive(CellRef inParam) {
  CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
  CellRef req  = vm_.mintOpcode(OpcodeKind::Gt, "#REQUIRE_POSITIVE");
  core_.bindInput(req, inParam);
  core_.bindInput(req, zero);
  return req;
}

CellRef VortexStdLib::createRequireNonNegative(CellRef inParam) {
  CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
  CellRef req  = vm_.mintOpcode(OpcodeKind::Gte, "#REQUIRE_NON_NEGATIVE");
  core_.bindInput(req, inParam);
  core_.bindInput(req, zero);
  return req;
}

CellRef VortexStdLib::createRequireRange(CellRef inParam, double lo,
                                         double hi) {
  CellRef loCell = core_.arena().makeScalarCell(lo);
  CellRef hiCell = core_.arena().makeScalarCell(hi);
  CellRef gte    = vm_.mintOpcode(OpcodeKind::Gte, "#RANGE_LO");
  core_.bindInput(gte, inParam);
  core_.bindInput(gte, loCell);

  CellRef lte = vm_.mintOpcode(OpcodeKind::Lte, "#RANGE_HI");
  core_.bindInput(lte, inParam);
  core_.bindInput(lte, hiCell);

  CellRef andOp = vm_.mintOpcode(OpcodeKind::And, "#RANGE_AND");
  core_.bindInput(andOp, gte);
  core_.bindInput(andOp, lte);
  return andOp;
}

CellRef VortexStdLib::createRequireNonEmpty(CellRef inParam) {
  CellRef emptyStr = core_.arena().makeCell("");
  CellRef req      = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_EMPTY");
  core_.bindInput(req, inParam);
  core_.bindInput(req, emptyStr);
  return req;
}

CellRef VortexStdLib::createEnsureGrowth(CellRef outParam, CellRef inParam) {
  CellRef req = vm_.mintOpcode(OpcodeKind::Gte, "#ENSURE_GROWTH");
  core_.bindInput(req, outParam);
  core_.bindInput(req, inParam);
  return req;
}

// -- Module 3: std:pipeline ---------------------------------------------------
CellRef VortexStdLib::createTrimPipeline() {
  return vm_.mintOpcode(OpcodeKind::Trim, "#PIPE_TRIM");
}

CellRef VortexStdLib::createToLowerPipeline() {
  return vm_.mintOpcode(OpcodeKind::ToLower, "#PIPE_TO_LOWER");
}

CellRef VortexStdLib::createToUpperPipeline() {
  return vm_.mintOpcode(OpcodeKind::ToUpper, "#PIPE_TO_UPPER");
}

CellRef VortexStdLib::createClampPipeline(double lo, double hi) {
  CellRef op     = vm_.mintOpcode(OpcodeKind::Clamp, "#PIPE_CLAMP");
  CellRef loCell = core_.arena().makeScalarCell(lo);
  CellRef hiCell = core_.arena().makeScalarCell(hi);
  core_.bindInput(op, loCell);
  core_.bindInput(op, hiCell);
  return op;
}

CellRef VortexStdLib::createParseNumPipeline() {
  return vm_.mintOpcode(OpcodeKind::Add, "#PIPE_PARSE_NUM");
}

CellRef VortexStdLib::createFormatCurrencyPipeline() {
  return vm_.mintOpcode(OpcodeKind::Add, "#PIPE_FORMAT_CURRENCY");
}

// -- Module 4: std:functional -------------------------------------------------
std::optional<CellRef> VortexStdLib::map(
    CellRef head, DimRef inDim, DimRef outDim,
    gleditor::cpp26::function_ref<CellValue(const CellValue &)> fn) {
  // Pre-render inputs serially (one arena read pass, single-threaded), then
  // apply fn across workers over the pure value vector (no arena access during
  // the parallel phase), then mint outputs serially in index order. The result
  // is bit-identical to the serial path for any worker count, because fn is
  // applied to the same value at the same index regardless of which worker
  // runs it (vortex-multithreading-study.md §6.2). Arena mutation stays on the
  // calling thread, so the single-arena model is never touched concurrently.
  const auto inputs = rank(core_.arena(), head, inDim) |
                      std::views::transform([this](const CellRef cell) {
                        return core_.render(cell).value();
                      }) |
                      std::ranges::to<std::vector>();

  std::vector<CellValue> results(inputs.size());
  if (workerPool_ != nullptr && inputs.size() >= parallelThreshold_ &&
      workerPool_->parallelism() > 1) {
    const std::uint32_t chunks = workerPool_->parallelism();
    const std::size_t chunkSize =
        (inputs.size() + chunks - 1) / std::max<std::uint32_t>(chunks, 1);
    workerPool_->run(chunks, [&](std::uint32_t c) {
      const std::size_t begin = static_cast<std::size_t>(c) * chunkSize;
      const std::size_t end   = std::min(begin + chunkSize, inputs.size());
      for (std::size_t i = begin; i < end; ++i) {
        results[i] = fn(inputs[i]);
      }
    });
  } else {
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      results[i] = fn(inputs[i]);
    }
  }

  std::vector<CellRef> outCells;
  outCells.reserve(results.size());
  for (const auto &v : results) {
    outCells.push_back(valueCell(v));
  }
  return chainCells(core_.arena(), outCells, outDim);
}

std::optional<CellRef> VortexStdLib::map(CellRef head, DimRef inDim,
                                         DimRef outDim, CellRef fnOp) {
  return map(head, inDim, outDim, [this, fnOp](const CellValue &val) {
    auto res = call(fnOp, {val});
    return res.empty() ? val : res[0];
  });
}

std::optional<CellRef> VortexStdLib::filter(
    CellRef head, DimRef inDim, DimRef outDim,
    gleditor::cpp26::function_ref<bool(const CellValue &)> pred) {
  // Rendered once into values first: pred may be a Vortex call, and a filter
  // over a transform would render each kept cell twice. The predicate is then
  // applied across workers over the pure value vector; the kept cells are
  // minted serially in input order, so the result is bit-identical to serial
  // for any worker count (vortex-multithreading-study.md §6.2).
  const auto values = rank(core_.arena(), head, inDim) |
                      std::views::transform([this](const CellRef cell) {
                        return core_.render(cell).value();
                      }) |
                      std::ranges::to<std::vector>();

  std::vector<char> keep(values.size());
  if (workerPool_ != nullptr && values.size() >= parallelThreshold_ &&
      workerPool_->parallelism() > 1) {
    const std::uint32_t chunks = workerPool_->parallelism();
    const std::size_t chunkSize =
        (values.size() + chunks - 1) / std::max<std::uint32_t>(chunks, 1);
    workerPool_->run(chunks, [&](std::uint32_t c) {
      const std::size_t begin = static_cast<std::size_t>(c) * chunkSize;
      const std::size_t end   = std::min(begin + chunkSize, values.size());
      for (std::size_t i = begin; i < end; ++i) {
        keep[i] = pred(values[i]) ? char{1} : char{0};
      }
    });
  } else {
    for (std::size_t i = 0; i < values.size(); ++i) {
      keep[i] = pred(values[i]) ? char{1} : char{0};
    }
  }

  std::vector<CellRef> kept;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (keep[i] != 0) {
      kept.push_back(valueCell(values[i]));
    }
  }
  return chainCells(core_.arena(), kept, outDim);
}

std::optional<CellRef> VortexStdLib::filter(CellRef head, DimRef inDim,
                                            DimRef outDim, CellRef predOp) {
  return filter(head, inDim, outDim, [this, predOp](const CellValue &val) {
    auto res = call(predOp, {val});
    if (res.empty()) return false;
    return VortexCore::evaluateTruthiness(res[0]);
  });
}

CellValue
VortexStdLib::fold(CellRef head, DimRef inDim, CellValue initial,
                   gleditor::cpp26::function_ref<CellValue(const CellValue &,
                                                           const CellValue &)>
                       fn) {
  // A general left fold is inherently sequential: its accumulator may have a
  // different type than the elements (e.g. fold a list of ints into a string),
  // and fn is applied strictly left-to-right, so there is no safe way to split
  // it into independent per-chunk partials without assuming the combiner is a
  // homogeneous monoid. The data-parallel win in VPL is in map/filter (one
  // independent function per element); fold stays a serial left fold here, so
  // it is bit-identical for every combiner, commutative or not
  // (vortex-multithreading-study.md §6.2: the determinism guarantee is that a
  // non-commutative combiner matches the serial fold -- which a serial fold
  // satisfies by construction). The arena reads are the only part worth
  // parallelising, and they are unsafe to run concurrently on one arena, so
  // the render pass is serial too.
  return std::ranges::fold_left(
      rank(core_.arena(), head, inDim) |
          std::views::transform([this](const CellRef cell) {
            return core_.render(cell).value();
          }),
      std::move(initial), fn);
}

CellValue VortexStdLib::fold(CellRef head, DimRef inDim, CellValue initial,
                             CellRef fnOp) {
  return fold(head, inDim, std::move(initial),
              [this, fnOp](const CellValue &acc, const CellValue &item) {
                auto res = call(fnOp, {acc, item});
                return res.empty() ? acc : res[0];
              });
}

std::optional<CellRef> VortexStdLib::zip(CellRef headA, CellRef headB,
                                         DimRef dimA, DimRef dimB,
                                         DimRef outDim) {
  auto &arena = core_.arena();
  // In zzstructures, a pair cell can link its A cell negward on dimA, and its
  // B cell posward on dimB. Materialised before any pair is linked: linking a
  // pair onto dimA would otherwise put it on the rank still being walked.
  const auto pairs =
      std::views::zip(rank(arena, headA, dimA), rank(arena, headB, dimB)) |
      std::ranges::to<std::vector>();
  return chainCells(
      arena,
      pairs | std::views::transform([&](const auto &pair) {
        const auto [a, b]      = pair;
        const CellRef pairCell = arena.makeCell();
        zigzag::expectWritten(arena.link(pairCell, dimA, DimVector::NEG, a));
        zigzag::expectWritten(arena.link(pairCell, dimB, DimVector::POS, b));
        return pairCell;
      }) | std::ranges::to<std::vector>(),
      outDim);
}

// -- Module 5: std:collections ----------------------------------------------
std::optional<CellRef>
VortexStdLib::createList(const std::vector<CellValue> &items,
                         std::optional<DimRef> dim) {
  // Empty input names the canonical empty-list cell rather than
  // collapsing to noCell — every `List<T>` producer shares the one
  // identity the rank ops and `[]` literal already use.
  if (items.empty()) return core_.emptyListCell();
  return chainCells(core_.arena(),
                    items | std::views::transform([this](const CellValue &v) {
                      return valueCell(v);
                    }) | std::ranges::to<std::vector>(),
                    listDim(dim));
}

std::vector<CellValue>
VortexStdLib::rankElements(CellRef head, std::optional<DimRef> dim) const {
  // Two rank shapes reach the rank ops: the stdlib's own lists head the
  // chain themselves (e0 -step→ e1…, `createList`/`pushBack`), while the
  // compiler's sequence literals hang a container head off the first
  // element — head -grab→ e0 then e0 -step→ e1… (`materialize`).
  // Normalize both to the rendered element vector.
  if (head == core_.emptyListCell()) return {};
  std::vector<CellValue> items;
  const auto grabbed = rank(core_.arena(), head, core_.dims().grab) |
                       std::views::drop(1) | std::ranges::to<std::vector>();
  if (!grabbed.empty()) {
    const CellRef first = grabbed.front();
    items.push_back(core_.render(first).value_or(CellValue{}));
    for (const CellRef cell :
         rankAfter(core_.arena(), first, core_.dims().step))
      items.push_back(core_.render(cell).value_or(CellValue{}));
  } else {
    items = listToVector(head, dim);
  }
  return items;
}

std::vector<CellValue>
VortexStdLib::listToVector(CellRef head, std::optional<DimRef> dim) const {
  // The canonical empty cell has no rank — without this guard it would
  // read as a one-element list of its own "[]" text.
  if (head == core_.emptyListCell()) return {};
  return rank(core_.arena(), head, listDim(dim)) |
         std::views::transform([this](const CellRef cell) {
           return core_.render(cell).value();
         }) |
         std::ranges::to<std::vector>();
}

void VortexStdLib::pushBack(CellRef head, const CellValue &val,
                            std::optional<DimRef> dim) {
  // The canonical empty cell is immutable — appending to it awaits the
  // copy-on-write `++` lowering; mutating it would corrupt every `[]`.
  if (head == noCell || head == core_.emptyListCell()) return;
  const DimRef linkDim = listDim(dim);
  zigzag::expectWritten(
      core_.arena().link(rankTail(core_.arena(), head, linkDim), linkDim,
                         DimVector::POS, valueCell(val)));
}

CellRef VortexStdLib::pushFront(CellRef head, const CellValue &val,
                                std::optional<DimRef> dim) {
  const CellRef c = valueCell(val);
  if (head != noCell) {
    zigzag::expectWritten(
        core_.arena().link(c, listDim(dim), DimVector::POS, head));
  }
  return c;
}

std::optional<CellValue> VortexStdLib::popBack(CellRef head,
                                               std::optional<DimRef> dim) {
  if (head == noCell || head == core_.emptyListCell()) return std::nullopt;
  const DimRef linkDim = listDim(dim);
  // The last pair of the list is (the new tail, the cell popped). A list of
  // one has no pair, and popping it leaves the head where it is.
  const auto lastPair =
      lastOf(rank(core_.arena(), head, linkDim) | std::views::adjacent<2>);
  if (!lastPair) {
    return core_.render(head).value();
  }
  const auto [newTail, popped] = *lastPair;
  CellValue val                = core_.render(popped).value();
  core_.breakLink(newTail, linkDim, DimVector::POS);
  return val;
}

std::optional<CellRef> VortexStdLib::popFront(std::optional<CellRef> head,
                                              std::optional<DimRef> dim) {
  if (!head || *head == noCell || *head == core_.emptyListCell() ||
      !core_.arena().contains(*head)) {
    return std::nullopt;
  }
  const DimRef linkDim = listDim(dim);
  const auto next      = core_.arena().linked(*head, linkDim, DimVector::POS);
  core_.breakLink(*head, linkDim, DimVector::POS);
  return next;
}

std::size_t VortexStdLib::listLength(CellRef head,
                                     std::optional<DimRef> dim) const {
  if (head == core_.emptyListCell()) return 0;
  return static_cast<std::size_t>(
      std::ranges::distance(rank(core_.arena(), head, listDim(dim))));
}

CellRef VortexStdLib::createMap() { return core_.arena().makeCell("map"); }

// -- std:map AVL balancing (Track 1C) -----------------------------------------
//
// Node heights ride a +d.height link to an Int64 scalar — the same
// cell-graph encoding every other map payload uses, so promote/P39 treat
// them as ordinary cells. d.step is deliberately untouched by rotations:
// AVL preserves in-order, so the sorted rank mapKeys/mapLen enumerate never
// moves.

DimRef VortexStdLib::mapHeightDim() {
  if (core_.dims().height != noCell) {
    return core_.dims().height;
  }
  // Folds of pre-AVL stores never learned SystemDimensions::height, but the
  // name still resolves — or mints — on the arena's d.dims rank.
  return core_.findOrMintDimension("d.height");
}

std::optional<CellRef> VortexStdLib::mapChild(const CellRef node,
                                              const bool left) const {
  return step(core_.arena(), node,
              left ? core_.dims().left : core_.dims().right);
}

std::optional<std::int64_t>
VortexStdLib::mapStoredHeight(const CellRef node) const {
  DimRef hdim = core_.dims().height;
  if (hdim == noCell) {
    // Read-only resolution: the name may already be filed on a legacy fold's
    // d.dims rank even though SystemDimensions never learned the member.
    hdim = xanadu::findDimensionByName(core_.arena(), "d.height", &core_)
               .value_or(noCell);
  }
  if (hdim == noCell || node == noCell) {
    return std::nullopt;
  }
  const auto hc = step(core_.arena(), node, hdim);
  if (!hc) {
    return std::nullopt;
  }
  return core_.arena().asInt64(*hc);
}

void VortexStdLib::mapSetNodeHeight(const CellRef node,
                                    const std::int64_t height) {
  auto &arena       = core_.arena();
  const DimRef hdim = mapHeightDim();
  if (const auto hc = step(arena, node, hdim)) {
    zigzag::expectWritten(arena.setValueBits(
        *hc, xanadu::ValueKind::Int64, std::bit_cast<std::uint64_t>(height)));
    return;
  }
  zigzag::expectWritten(
      arena.link(node, hdim, DimVector::POS, arena.makeScalarCell(height)));
}

std::int64_t VortexStdLib::mapNodeHeight(const CellRef node) {
  if (node == noCell) {
    return 0;
  }
  if (const auto stored = mapStoredHeight(node)) {
    return *stored;
  }
  auto &arena = core_.arena();
  // Iterative post-order: only nodes still missing a height expand, so each
  // untouched subtree pays one walk — ever — instead of recursion as deep as
  // a pre-AVL degenerate map is tall.
  struct Frame {
    CellRef cell;
    bool expanded;
  };
  std::vector<Frame> work{{node, false}};
  while (!work.empty()) {
    const Frame frame = work.back();
    work.pop_back();
    if (!arena.contains(frame.cell) ||
        mapStoredHeight(frame.cell).has_value()) {
      continue;
    }
    if (!frame.expanded) {
      work.push_back({frame.cell, true});
      for (const bool left : {true, false}) {
        if (const auto child = mapChild(frame.cell, left);
            child && !mapStoredHeight(*child).has_value()) {
          work.push_back({*child, false});
        }
      }
      continue;
    }
    const auto childHeight = [&](const bool left) -> std::int64_t {
      return mapChild(frame.cell, left)
          .and_then([&](const CellRef c) { return mapStoredHeight(c); })
          .value_or(0);
    };
    mapSetNodeHeight(frame.cell,
                     1 + std::max(childHeight(true), childHeight(false)));
  }
  return mapStoredHeight(node).value_or(1);
}

void VortexStdLib::mapUpdateHeight(const CellRef node) {
  const auto childHeight = [&](const bool left) -> std::int64_t {
    return mapChild(node, left)
        .transform([&](const CellRef c) { return mapNodeHeight(c); })
        .value_or(0);
  };
  mapSetNodeHeight(node, 1 + std::max(childHeight(true), childHeight(false)));
}

CellRef VortexStdLib::mapRotateLeft(CellRef mapRoot, CellRef x, CellRef parent,
                                    DimRef parentDim) {
  auto &arena         = core_.arena();
  const DimRef dLeft  = core_.dims().left;
  const DimRef dRight = core_.dims().right;
  const auto rOpt     = step(arena, x, dRight);
  if (!rOpt) {
    return x;
  }
  const CellRef r = *rOpt;
  const CellRef b = step(arena, r, dLeft).value_or(noCell);
  // Detach x's parent edge first: link() clears displaced occupants as a
  // side effect, and a stale parent pointer still on x would be cleared as
  // one mid-rotation — taking the reciprocal we are about to write with it.
  if (parent != noCell) {
    zigzag::expectWritten(arena.unlink(parent, parentDim, DimVector::POS));
  }
  zigzag::expectWritten(arena.unlink(x, dRight, DimVector::POS));
  zigzag::expectWritten(arena.unlink(r, dLeft, DimVector::POS));
  zigzag::expectWritten(arena.link(r, dLeft, DimVector::POS, x));
  zigzag::expectWritten(
      arena.link(x, dRight, DimVector::POS, zigzag::present(b)));
  if (parent != noCell) {
    zigzag::expectWritten(arena.link(parent, parentDim, DimVector::POS, r));
  } else {
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, DimVector::POS, r));
  }
  mapUpdateHeight(x);
  mapUpdateHeight(r);
  return r;
}

CellRef VortexStdLib::mapRotateRight(CellRef mapRoot, CellRef x, CellRef parent,
                                     DimRef parentDim) {
  auto &arena         = core_.arena();
  const DimRef dLeft  = core_.dims().left;
  const DimRef dRight = core_.dims().right;
  const auto lOpt     = step(arena, x, dLeft);
  if (!lOpt) {
    return x;
  }
  const CellRef l  = *lOpt;
  const CellRef lr = step(arena, l, dRight).value_or(noCell);
  if (parent != noCell) {
    zigzag::expectWritten(arena.unlink(parent, parentDim, DimVector::POS));
  }
  zigzag::expectWritten(arena.unlink(x, dLeft, DimVector::POS));
  zigzag::expectWritten(arena.unlink(l, dRight, DimVector::POS));
  zigzag::expectWritten(arena.link(l, dRight, DimVector::POS, x));
  zigzag::expectWritten(
      arena.link(x, dLeft, DimVector::POS, zigzag::present(lr)));
  if (parent != noCell) {
    zigzag::expectWritten(arena.link(parent, parentDim, DimVector::POS, l));
  } else {
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, DimVector::POS, l));
  }
  mapUpdateHeight(x);
  mapUpdateHeight(l);
  return l;
}

std::optional<CellRef> VortexStdLib::mapKeyCell(CellRef mapRoot,
                                                const CellValue &key) const {
  if (mapRoot == noCell || !core_.arena().contains(mapRoot)) {
    return std::nullopt;
  }
  auto current = step(core_.arena(), mapRoot, core_.dims().grab);
  while (current) {
    core_.arena().consumeWork(1);
    const auto currentVal = core_.render(*current);
    if (!currentVal) break;
    const int cmp = compareCellValues(key, *currentVal);
    if (cmp == 0) {
      return current;
    }
    if (cmp < 0) {
      current = step(core_.arena(), *current, core_.dims().left);
    } else {
      current = step(core_.arena(), *current, core_.dims().right);
    }
  }
  return std::nullopt;
}

std::optional<CellRef> VortexStdLib::mapKeyCell(CellRef mapRoot,
                                                std::string_view key) const {
  return mapKeyCell(mapRoot, CellValue(std::string(key)));
}

bool VortexStdLib::mapSet(CellRef mapRoot, const CellValue &key,
                          const CellValue &val, std::int64_t marks) {
  if (mapRoot == noCell || !core_.arena().contains(mapRoot)) {
    return false;
  }
  auto &arena = core_.arena();
  // P39: `marks` licenses a relocation mark per stored payload — bit 0
  // the key cell, bit 1 the value cell — but cannot see ephemerality, so
  // each site decodes the stored bits and gates on the referent. A
  // payload that stops naming an ephemeral cell drops any stale mark, or
  // the harvest would read the plain integer as a position at the next
  // fold. `fresh` slots were just minted and cannot carry a mark, so
  // they skip the clear-side dimension lookup entirely.
  const auto syncMark = [&](const CellRef slot, const bool licensed,
                            const bool fresh) {
    const auto target = xanadu::relocationTarget(arena, slot);
    const bool mark   = licensed && target && zigzag::isEphemeral(*target);
    if (mark) {
      const auto reloc =
          core_.findOrMintDimension(xanadu::cellRelocationDimension);
      // markCellRelocation is not idempotent — a second marker would
      // orphan the live one, so the linked() guard decides the mint.
      if (!arena.linked(slot, reloc, zigzag::DimVector::POS))
        xanadu::markCellRelocation(arena, core_, slot);
      return;
    }
    if (fresh) return;
    if (const auto reloc = xanadu::findDimensionByName(
            arena, xanadu::cellRelocationDimension, &core_)) {
      if (const auto stale = arena.linked(slot, *reloc, zigzag::DimVector::POS))
        zigzag::expectWritten(
            arena.unlink(slot, *reloc, zigzag::DimVector::POS));
    }
  };
  const bool markKey   = (marks & xanadu::mapSetMarkKey) != 0;
  const bool markValue = (marks & xanadu::mapSetMarkValue) != 0;
  auto rootNode        = step(arena, mapRoot, core_.dims().grab);
  if (!rootNode) {
    core_.arena().consumeWork(1);
    const CellRef keyCell = std::visit(
        [&arena](const auto &v) -> CellRef {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, std::string>) {
            return arena.makeCell(v);
          } else {
            return arena.makeScalarCell(v);
          }
        },
        key);
    const CellRef valCell = valueCell(val);
    syncMark(keyCell, markKey, true);
    syncMark(valCell, markValue, true);
    zigzag::expectWritten(
        arena.link(keyCell, core_.dims().values, false, valCell));
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, false, keyCell));
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().step, false, keyCell));
    mapSetNodeHeight(keyCell, 1);
    return true;
  }

  CellRef current = *rootNode;
  // The descent path as (node, direction-taken) pairs so insertion can unwind
  // it for height refresh and AVL rotation. The last entry is the insert
  // parent; its flag names the edge the new node hangs from.
  std::vector<std::pair<CellRef, bool>> path;
  const auto mintPayload = [&]() -> CellRef {
    const CellRef keyCell = std::visit(
        [&arena](const auto &v) -> CellRef {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, std::string>) {
            return arena.makeCell(v);
          } else {
            return arena.makeScalarCell(v);
          }
        },
        key);
    const CellRef valCell = valueCell(val);
    syncMark(keyCell, markKey, true);
    syncMark(valCell, markValue, true);
    zigzag::expectWritten(
        arena.link(keyCell, core_.dims().values, false, valCell));
    return keyCell;
  };
  const auto finishInsert = [&](const CellRef keyCell, const bool wentLeft) {
    // Tree edge, then the d.step splice: a left insert lands between the
    // predecessor and current, a right insert between current and successor —
    // the same in-order slot the unbalanced tree always used.
    zigzag::expectWritten(
        arena.link(current, wentLeft ? core_.dims().left : core_.dims().right,
                   DimVector::POS, keyCell));
    if (wentLeft) {
      if (const auto pred =
              step(arena, current, core_.dims().step, DimVector::NEG)) {
        zigzag::expectWritten(
            arena.unlink(*pred, core_.dims().step, DimVector::POS));
        zigzag::expectWritten(
            arena.link(*pred, core_.dims().step, DimVector::POS, keyCell));
      }
      zigzag::expectWritten(
          arena.link(keyCell, core_.dims().step, DimVector::POS, current));
    } else {
      if (const auto succ =
              step(arena, current, core_.dims().step, DimVector::POS)) {
        zigzag::expectWritten(
            arena.unlink(current, core_.dims().step, DimVector::POS));
        zigzag::expectWritten(
            arena.link(keyCell, core_.dims().step, DimVector::POS, *succ));
      }
      zigzag::expectWritten(
          arena.link(current, core_.dims().step, DimVector::POS, keyCell));
    }
    mapSetNodeHeight(keyCell, 1);
    path.push_back({current, wentLeft});
    // Unwind: refresh heights and rotate wherever the balance factor leaves
    // [-1, 1]. d.step is never touched here — rotations preserve in-order.
    for (std::size_t i = path.size(); i-- > 0;) {
      const CellRef node = path[i].first;
      core_.arena().consumeWork(1);
      mapUpdateHeight(node);
      const auto nodeHeight = [&](const bool left) -> std::int64_t {
        return mapChild(node, left)
            .transform([&](const CellRef c) { return mapNodeHeight(c); })
            .value_or(0);
      };
      const std::int64_t bf = nodeHeight(false) - nodeHeight(true);
      if (bf > 1 || bf < -1) {
        const bool rightHeavy  = bf > 1;
        const CellRef heavy    = mapChild(node, !rightHeavy).value_or(noCell);
        const auto grandHeight = [&](const bool left) -> std::int64_t {
          return mapChild(heavy, left)
              .transform([&](const CellRef c) { return mapNodeHeight(c); })
              .value_or(0);
        };
        const CellRef parent = i > 0 ? path[i - 1].first : noCell;
        const DimRef parentDim =
            i > 0 ? (path[i - 1].second ? core_.dims().left
                                        : core_.dims().right)
                  : core_.dims().grab;
        if (rightHeavy) {
          // bf = right - left > 1: the right subtree is tall, so the
          // node rotates LEFT — its right child comes up. A left-leaning
          // right child rotates right first — the double rotation.
          if (grandHeight(true) > grandHeight(false)) {
            mapRotateRight(mapRoot, heavy, node, core_.dims().right);
          }
          mapRotateLeft(mapRoot, node, parent, parentDim);
        } else {
          // bf < -1 mirrors it: rotate RIGHT at the node, and a
          // right-leaning left child rotates left first.
          if (grandHeight(false) > grandHeight(true)) {
            mapRotateLeft(mapRoot, heavy, node, core_.dims().left);
          }
          mapRotateRight(mapRoot, node, parent, parentDim);
        }
      }
    }
  };
  while (true) {
    core_.arena().consumeWork(1);
    const auto currentVal = core_.render(current);
    if (!currentVal) return false;
    const int cmp = compareCellValues(key, *currentVal);
    if (cmp == 0) {
      const auto valCell = step(arena, current, core_.dims().values);
      if (valCell) {
        core_.writeValue(*valCell, 0, std::nullopt, val);
        // writeValue lands on the clone master — the mark must ride the
        // cell actually holding the payload.
        const CellRef payload =
            arena.cloneMaster(*valCell, core_.dims().clone).value_or(*valCell);
        syncMark(payload, markValue, false);
      } else {
        const CellRef fresh = valueCell(val);
        syncMark(fresh, markValue, true);
        zigzag::expectWritten(
            arena.link(current, core_.dims().values, false, fresh));
      }
      return true;
    }
    const bool wentLeft = cmp < 0;
    if (const auto child = mapChild(current, wentLeft)) {
      path.push_back({current, wentLeft});
      current = *child;
      continue;
    }
    finishInsert(mintPayload(), wentLeft);
    return true;
  }
}

void VortexStdLib::mapSet(CellRef mapRoot, std::string_view key,
                          const CellValue &val, std::int64_t marks) {
  mapSet(mapRoot, CellValue(std::string(key)), val, marks);
}

std::optional<CellValue> VortexStdLib::mapGet(CellRef mapRoot,
                                              const CellValue &key) const {
  if (mapRoot == noCell) return std::nullopt;
  return mapKeyCell(mapRoot, key)
      .and_then(hop(core_.arena(), core_.dims().values))
      .transform(
          [this](const CellRef cell) { return core_.render(cell).value(); });
}

std::optional<CellValue> VortexStdLib::mapGet(CellRef mapRoot,
                                              std::string_view key) const {
  return mapGet(mapRoot, CellValue(std::string(key)));
}

bool VortexStdLib::mapHas(CellRef mapRoot, const CellValue &key) const {
  return mapKeyCell(mapRoot, key).has_value();
}

bool VortexStdLib::mapHas(CellRef mapRoot, std::string_view key) const {
  return mapHas(mapRoot, CellValue(std::string(key)));
}

std::vector<CellValue> VortexStdLib::mapKeys(CellRef mapRoot) const {
  if (mapRoot == noCell || !core_.arena().contains(mapRoot)) {
    return {};
  }
  std::vector<CellValue> result;
  for (const CellRef cell :
       rankAfter(core_.arena(), mapRoot, core_.dims().step)) {
    if (const auto val = core_.render(cell)) {
      result.push_back(*val);
    }
  }
  return result;
}

std::size_t VortexStdLib::mapLen(CellRef mapRoot) const {
  if (mapRoot == noCell || !core_.arena().contains(mapRoot)) {
    return 0;
  }
  return static_cast<std::size_t>(std::ranges::distance(
      rankAfter(core_.arena(), mapRoot, core_.dims().step)));
}

GridResult VortexStdLib::createGrid(std::size_t rows, std::size_t cols,
                                    DimRef dRow, DimRef dCol,
                                    const CellValue &initVal) {
  if (rows == 0 || cols == 0) {
    return GridResult{.head = std::nullopt, .rows = rows, .cols = cols};
  }
  std::vector<std::vector<CellRef>> grid(rows,
                                         std::vector<CellRef>(cols, noCell));

  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t c = 0; c < cols; ++c) {
      grid[r][c] = core_.arena().makeCell();
      core_.writeValue(grid[r][c], 0, std::nullopt, initVal);
    }
  }

  // Link horizontally on dCol
  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t c = 0; c + 1 < cols; ++c) {
      zigzag::expectWritten(
          core_.arena().link(grid[r][c], dCol, DimVector::POS, grid[r][c + 1]));
    }
  }

  // Link vertically on dRow
  for (std::size_t r = 0; r + 1 < rows; ++r) {
    for (std::size_t c = 0; c < cols; ++c) {
      zigzag::expectWritten(
          core_.arena().link(grid[r][c], dRow, DimVector::POS, grid[r + 1][c]));
    }
  }

  return GridResult{.head = grid[0][0], .rows = rows, .cols = cols};
}

std::optional<CellValue> VortexStdLib::getGrid(CellRef gridRoot, std::size_t r,
                                               std::size_t c, DimRef dRow,
                                               DimRef dCol) const {
  return gridCell(gridRoot, r, c, dRow, dCol)
      .transform(
          [this](const CellRef cell) { return core_.render(cell).value(); });
}

void VortexStdLib::setGrid(CellRef gridRoot, std::size_t r, std::size_t c,
                           DimRef dRow, DimRef dCol, const CellValue &val) {
  if (const auto cell = gridCell(gridRoot, r, c, dRow, dCol)) {
    core_.writeValue(*cell, 0, std::nullopt, val);
  }
}

std::optional<CellRef> VortexStdLib::gridCell(const CellRef gridRoot,
                                              const std::size_t r,
                                              const std::size_t c,
                                              const DimRef dRow,
                                              const DimRef dCol) const {
  return hops(core_.arena(), gridRoot, dRow, r)
      .and_then(
          [&](const CellRef row) { return hops(core_.arena(), row, dCol, c); });
}

CellRef VortexStdLib::valueCell(const CellValue &val) {
  const CellRef cell = core_.arena().makeCell();
  core_.writeValue(cell, 0, std::nullopt, val);
  return cell;
}

CellRef VortexStdLib::copyValueCell(const CellRef source) {
  // Typed bits copy as bits (R6); anything else copies as its rendering.
  auto &arena = core_.arena();
  const auto scalar =
      arena.asDouble(source)
          .transform([&](const double d) { return arena.makeScalarCell(d); })
          .or_else([&] {
            return arena.asInt64(source).transform(
                [&](const std::int64_t n) { return arena.makeScalarCell(n); });
          })
          .or_else([&] {
            return arena.asBool(source).transform(
                [&](const bool b) { return arena.makeScalarCell(b); });
          });
  return scalar ? *scalar : valueCell(core_.render(source).value());
}

DimRef VortexStdLib::listDim(const std::optional<DimRef> dim) const noexcept {
  return dim.value_or(core_.dims().step);
}

// -- Module 6: std:math -------------------------------------------------------
CellValue VortexStdLib::mathAbs(const CellValue &x) {
  if (std::holds_alternative<double>(x)) {
    return std::abs(std::get<double>(x));
  }
  std::int64_t v = toInt64(x);
  return v < 0 ? -v : v;
}

CellValue VortexStdLib::mathMin(const CellValue &a, const CellValue &b) {
  if (std::holds_alternative<double>(a) || std::holds_alternative<double>(b)) {
    return std::min(toDoubleVal(a), toDoubleVal(b));
  }
  return std::min(toInt64(a), toInt64(b));
}

CellValue VortexStdLib::mathMax(const CellValue &a, const CellValue &b) {
  if (std::holds_alternative<double>(a) || std::holds_alternative<double>(b)) {
    return std::max(toDoubleVal(a), toDoubleVal(b));
  }
  return std::max(toInt64(a), toInt64(b));
}

CellValue VortexStdLib::mathClamp(const CellValue &x, const CellValue &lo,
                                  const CellValue &hi) {
  if (std::holds_alternative<double>(x) || std::holds_alternative<double>(lo) ||
      std::holds_alternative<double>(hi)) {
    return std::clamp(toDoubleVal(x), toDoubleVal(lo), toDoubleVal(hi));
  }
  return std::clamp(toInt64(x), toInt64(lo), toInt64(hi));
}

std::int64_t VortexStdLib::mathGcd(std::int64_t a, std::int64_t b) {
  return std::gcd(a, b);
}

std::int64_t VortexStdLib::mathLcm(std::int64_t a, std::int64_t b) {
  return std::lcm(a, b);
}

double VortexStdLib::mathPow(double base, double exp) {
  return std::pow(base, exp);
}

double VortexStdLib::mathSqrt(double x) { return std::sqrt(x); }

// -- Module 7: std:string -----------------------------------------------------
std::string VortexStdLib::strToUpper(std::string_view s) {
  std::string res(s);
  for (char &c : res) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return res;
}

std::string VortexStdLib::strToLower(std::string_view s) {
  std::string res(s);
  for (char &c : res) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return res;
}

bool VortexStdLib::strStartsWith(std::string_view s, std::string_view prefix) {
  return s.starts_with(prefix);
}

bool VortexStdLib::strEndsWith(std::string_view s, std::string_view suffix) {
  return s.ends_with(suffix);
}

std::vector<std::string> VortexStdLib::strSplit(std::string_view s,
                                                std::string_view delim) {
  std::vector<std::string> parts;
  if (delim.empty()) {
    parts.emplace_back(s);
    return parts;
  }
  std::size_t start = 0;
  while (start < s.size()) {
    auto pos = s.find(delim, start);
    if (pos == std::string_view::npos) {
      parts.emplace_back(s.substr(start));
      break;
    }
    parts.emplace_back(s.substr(start, pos - start));
    start = pos + delim.size();
  }
  return parts;
}

std::string VortexStdLib::strJoin(const std::vector<std::string> &parts,
                                  std::string_view delim) {
  std::string res;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) res += delim;
    res += parts[i];
  }
  return res;
}

std::string VortexStdLib::strTrim(std::string_view s) {
  auto start = s.find_first_not_of(" \t\n\r");
  if (start == std::string_view::npos) return "";
  auto end = s.find_last_not_of(" \t\n\r");
  return std::string(s.substr(start, end - start + 1));
}

void VortexStdLib::buildLogicModule(CellRef mod) {
  // unify: #UNIFY in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Unify, "#LOGIC_UNIFY");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, "unify", op);
  }

  // var: #MAKE_VAR out
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::MakeVar, "#LOGIC_MAKE_VAR");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "var", op);
  }

  // is_var: #IS_VAR in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::IsVar, "#LOGIC_IS_VAR");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "is_var", op);
  }

  // term: #MAKE_TERM in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::MakeTerm, "#LOGIC_MAKE_TERM");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "term", op);
  }

  // deref: #DEREF in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Deref, "#LOGIC_DEREF");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "deref", op);
  }

  // choice: #CHOICE in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Choice, "#LOGIC_CHOICE");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "choice", op);
  }

  // fail: #FAIL
  {
    CellRef op           = vm_.mintOpcode(OpcodeKind::Fail, "#LOGIC_FAIL");
    routineBindings_[op] = {.inputParams = {}, .outputParams = {}};
    exportSymbol(mod, "fail", op);
  }

  // cut: #CUT in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Cut, "#LOGIC_CUT");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "cut", op);
  }

  // bool_not: bool -> !bool (#BOOL_NOT) — strict {0,1} flip, shared
  // across vortex; the .vagent `bool_not` builtin emits the same op.
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#BOOL_NOT");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportSymbol(mod, "bool_not", op);
  }

  // bool_and/bool_or: (bool, bool) -> bool (#BOOL_AND/#BOOL_OR) — the
  // value-level companions to goal `&`/`|`; the .vagent `and`/`or`
  // operators emit the same ops, strict {0,1} domain shared with
  // bool_not.
  for (const auto &[name, label] :
       {std::pair{"bool_and", "#BOOL_AND"}, {"bool_or", "#BOOL_OR"}}) {
    CellRef in1 = core_.arena().makeCell();
    CellRef in2 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, label);
    core_.bindInput(op, in1);
    core_.bindInput(op, in2);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in1, in2}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }

  // Predicate: equal/2
  // equal(X, X).
  {
    predEqual_   = createPredicate("equal");
    CellRef x    = makeVar();
    CellRef head = makeTerm("equal", {x, x});
    addClause(predEqual_, head);
    exportSymbol(mod, "equal", predEqual_);
  }

  // Predicate: =/2
  // =(X, X).
  {
    predUnify_   = createPredicate("=");
    CellRef x    = makeVar();
    CellRef head = makeTerm("=", {x, x});
    addClause(predUnify_, head);
    exportSymbol(mod, "=", predUnify_);
  }

  // Predicate: member/2
  // member(X, [X | _]).
  // member(X, [_ | T]) :- member(X, T).
  {
    predMember_   = createPredicate("member");
    CellRef x1    = makeVar();
    CellRef wild1 = makeVar();
    CellRef head1 = makeTerm("member", {x1, makeCons(x1, wild1)});
    addClause(predMember_, head1);

    CellRef x2    = makeVar();
    CellRef wild2 = makeVar();
    CellRef t2    = makeVar();
    CellRef head2 = makeTerm("member", {x2, makeCons(wild2, t2)});
    CellRef body2 = makeTerm("member", {x2, t2});
    addClause(predMember_, head2, std::span<const CellRef>{&body2, 1});

    exportSymbol(mod, "member", predMember_);
  }

  // Predicate: append/3
  // append([], L, L).
  // append([H | T], L, [H | R]) :- append(T, L, R).
  {
    predAppend_       = createPredicate("append");
    CellRef emptyList = core_.arena().makeCell("[]");
    CellRef l1        = makeVar();
    CellRef head1     = makeTerm("append", {emptyList, l1, l1});
    addClause(predAppend_, head1);

    CellRef h     = makeVar();
    CellRef t     = makeVar();
    CellRef l2    = makeVar();
    CellRef r     = makeVar();
    CellRef head2 = makeTerm("append", {makeCons(h, t), l2, makeCons(h, r)});
    CellRef body2 = makeTerm("append", {t, l2, r});
    addClause(predAppend_, head2, std::span<const CellRef>{&body2, 1});

    exportSymbol(mod, "append", predAppend_);
  }

  // Predicate: length/2
  // length([], 0).
  {
    predLength_       = createPredicate("length");
    CellRef emptyList = core_.arena().makeCell("[]");
    CellRef zero  = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef head1 = makeTerm("length", {emptyList, zero});
    addClause(predLength_, head1);

    exportSymbol(mod, "length", predLength_);
  }

  // Predicate: vortex_function/2 and vortex_module/1 introspection
  {
    predVortexFunction_ = createPredicate("vortex_function");
    exportSymbol(mod, "vortex_function", predVortexFunction_);

    predVortexModule_ = createPredicate("vortex_module");
    exportSymbol(mod, "vortex_module", predVortexModule_);

    predVortexInstruction_ = createPredicate("vortex_instruction");
    exportSymbol(mod, "vortex_instruction", predVortexInstruction_);

    predVortexContract_ = createPredicate("vortex_contract");
    exportSymbol(mod, "vortex_contract", predVortexContract_);

    predVortexParam_ = createPredicate("vortex_param");
    exportSymbol(mod, "vortex_param", predVortexParam_);

    predSetting_ = createPredicate("setting");
    exportSymbol(mod, "setting", predSetting_);

    predSettingShape_ = createPredicate("setting_shape");
    exportSymbol(mod, "setting_shape", predSettingShape_);

    predSettingDefault_ = createPredicate("setting_default");
    exportSymbol(mod, "setting_default", predSettingDefault_);

    predCellValue_ = createPredicate("cell_value");
    exportSymbol(mod, "cell_value", predCellValue_);

    predCellLink_ = createPredicate("cell_link");
    exportSymbol(mod, "cell_link", predCellLink_);

    predTransclude_ = createPredicate("transclude");
    exportSymbol(mod, "transclude", predTransclude_);

    predXanalink_ = createPredicate("xanalink");
    exportSymbol(mod, "xanalink", predXanalink_);

    predCellSpan_ = createPredicate("cell_span");
    exportSymbol(mod, "cell_span", predCellSpan_);

    predBridgeEdge_ = createPredicate("bridge_edge");
    exportSymbol(mod, "bridge_edge", predBridgeEdge_);
  }
}

// -- Module 15: std:goal ------------------------------------------------------
//
// Icon's goal-directed evaluation over Vlog's choice-point frame
// (design/vicon-goal-directed-language.md section 7), assembled per the
// emission idioms pinned in design/vicon-implementation.md. Every export is
// an entry opcode whose operand cells take the cell-arg convention: the
// caller (call(), a test, or a compiled program's prologue) writes argument
// values -- and refs where an operand names an op -- spawns a cursor at the
// entry, and the graph obeys the shared suspension protocol:
//
//   produce: write the result into the `out` operand, Jump to the op the
//            `cont` operand names (prefilled with goalHalt_)
//   resume:  land the cursor on a #Fail op (goalFail_) -- backtrack pops the
//            generator's top ChoicePoint, releases its Mark, and continues
//            at the recorded altOp
//   exhaust: a #Fail finding no choice point -- the driver reads nullopt
//
// The vicon compiler emits the same graphs inline; these routines are the
// canonical forms the symbols resolve to for import()/reflection.
void VortexStdLib::buildGoalModule(CellRef mod) {
  goalHalt_     = vm_.mintOpcode(OpcodeKind::Halt, "#GOAL_HALT");
  goalFail_     = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_FAIL");
  goalSentinel_ = vm_.mintOpcode(OpcodeKind::Halt, "#GOAL_SENTINEL");

  const auto lit = [this](const std::int64_t v) {
    return core_.arena().makeScalarCell(v);
  };
  // A Jump/Branch/Choice target travels as an operand cell's *value*: the VM
  // renders the cell and takes the integer as the op to run -- the same
  // idiom vortex_logic_test.cpp drives #Choice with.
  const auto opref = [this](const CellRef target) {
    return xanadu::refCell(core_.arena(), core_, target);
  };
  const auto spin = [this](const CellRef a, const CellRef b) {
    zigzag::expectWritten(
        core_.arena().link(a, core_.dims().spin, DimVector::POS, b));
  };
  const auto operand = [this] { return core_.arena().makeCell(); };
  // A `cont` operand prefilled with the module's shared halt op keeps every
  // graph self-contained: produce suspends on it until a caller overwrites
  // the operand with its own continuation's ref.
  const auto contCell = [this] {
    return xanadu::refCell(core_.arena(), core_, goalHalt_);
  };

  const CellRef zero   = lit(0);
  const CellRef one    = lit(1);
  const CellRef negOne = lit(-1);

  // to: `i to j by k` -- the bounded retry-idiom generator.
  // in: lo, hi, step, out, cont.
  {
    CellRef lo     = operand();
    CellRef hi     = operand();
    CellRef stepIn = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();

    CellRef cur = operand(); // the live scalar, stepped per resume
    CellRef dir = operand(); // step >= 0
    CellRef t   = operand(); // exhausted flag
    CellRef ok  = operand(); // in-range flag

    CellRef entry   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_TO");
    CellRef init    = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_TO_INIT");
    CellRef prod    = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_TO_PRODUCE");
    CellRef susp    = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_TO_SUSPEND");
    CellRef next    = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_TO_STEP");
    CellRef dirTest = vm_.mintOpcode(OpcodeKind::Gte, "#GOAL_TO_DIR");
    CellRef dirBr   = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_TO_DIRBR");
    CellRef negTest = vm_.mintOpcode(OpcodeKind::Lt, "#GOAL_TO_NEG");
    CellRef joinJ   = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_TO_JOIN");
    CellRef posTest = vm_.mintOpcode(OpcodeKind::Lt, "#GOAL_TO_POS");
    CellRef test    = vm_.mintOpcode(OpcodeKind::Not, "#GOAL_TO_TEST");
    CellRef againBr = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_TO_AGAIN");
    CellRef fail    = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_TO_FAIL");
    CellRef again   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_TO_RECHOICE");
    CellRef prod2   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_TO_PRODUCE2");
    CellRef susp2   = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_TO_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, dirTest);
    spin(dirTest, dirBr);
    spin(dirBr, negTest);
    spin(negTest, joinJ);
    spin(joinJ, posTest);
    spin(posTest, test);
    spin(test, againBr);
    spin(againBr, fail);
    spin(fail, again);
    spin(again, prod2);
    spin(prod2, susp2);

    // entry: Choice NEXT -- the resume path steps and tests before produce.
    core_.bindInput(entry, opref(next));
    // cur := lo
    core_.bindInput(init, lo);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cur);
    // produce: out := cur, then suspend on `cont`.
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, cur);
    core_.bindInput(susp, cont);
    // next: cur += step.
    core_.bindInput(next, cur);
    core_.bindInput(next, stepIn);
    core_.bindOutput(next, cur);
    // dir := (step >= 0): the bound check differs per walking direction.
    core_.bindInput(dirTest, stepIn);
    core_.bindInput(dirTest, zero);
    core_.bindOutput(dirTest, dir);
    core_.bindInput(dirBr, dir);
    core_.bindInput(dirBr, opref(posTest));
    // Descending: exhausted once cur < hi.
    core_.bindInput(negTest, cur);
    core_.bindInput(negTest, hi);
    core_.bindOutput(negTest, t);
    core_.bindInput(joinJ, opref(test));
    // Ascending: exhausted once hi < cur.
    core_.bindInput(posTest, hi);
    core_.bindInput(posTest, cur);
    core_.bindOutput(posTest, t);
    core_.bindInput(test, t);
    core_.bindOutput(test, ok);
    core_.bindInput(againBr, ok);
    core_.bindInput(againBr, opref(again));
    // Re-push the identical frame, produce, suspend (the contract's retry
    // idiom: a resume consumes the frame and immediately replaces it).
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, cur);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {lo, hi, stepIn, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "to", entry);
  }

  // from: `i by k` forever -- the unbounded integer sequence; `seq` is the
  // same generator under the contract's other name for it.
  // in: lo, step, out, cont.
  {
    CellRef lo     = operand();
    CellRef stepIn = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();
    CellRef cur    = operand();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_FROM");
    CellRef init  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_FROM_INIT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_FROM_PRODUCE");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_FROM_SUSPEND");
    CellRef next  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_FROM_STEP");
    CellRef again = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_FROM_RECHOICE");
    CellRef prod2 = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_FROM_PRODUCE2");
    CellRef susp2 = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_FROM_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(next));
    core_.bindInput(init, lo);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cur);
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, cur);
    core_.bindInput(susp, cont);
    core_.bindInput(next, cur);
    core_.bindInput(next, stepIn);
    core_.bindOutput(next, cur);
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, cur);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {lo, stepIn, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "from", entry);
    // Two symbols cannot both occupy an entry's single -d.values slot.
    // The alias gets its own entry but runs the very same generator graph.
    const CellRef seq = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_FROM");
    core_.bindInput(seq, opref(entry));
    routineBindings_[seq] = routineBindings_.at(entry);
    exportSymbol(mod, "seq", seq);
  }

  // repeat: produce `in` forever -- the frame re-pushes itself as its own
  // altOp, so every resume republishes the same value.
  // in: in, out, cont.
  {
    CellRef in   = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_REPEAT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_REPEAT_PRODUCE");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_REPEAT_SUSPEND");
    CellRef again = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_REPEAT_RECHOICE");
    CellRef prod2 = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_REPEAT_PRODUCE2");
    CellRef susp2 = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_REPEAT_SUSPEND2");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(again));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, in);
    core_.bindInput(susp, cont);
    core_.bindInput(again, opref(again));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, in);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {in, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "repeat", entry);
  }

  // write: produce `in` once, then the sequence is dry -- Icon's write
  // returns its argument; printing happens at the driver's render boundary.
  // in: in, out, cont.
  {
    CellRef in   = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITE");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITE_PRODUCE");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_WRITE_SUSPEND");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_WRITE_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, in);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {in, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "write", entry);
  }

  // writeSeq: `!s` for a string subject -- every one-character quoting cell
  // value(subject, i, 1) for i in [1, len], each produce an ephemeral cell
  // ref (spec section 5.2). in: subject, len, out, cont.
  {
    CellRef subj = operand();
    CellRef len  = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef idx = operand();
    CellRef t   = operand();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITESEQ");
    CellRef init  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_WRITESEQ_INIT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITESEQ_PRODUCE");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_WRITESEQ_SUSPEND");
    CellRef next  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_WRITESEQ_STEP");
    CellRef test  = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_WRITESEQ_TEST");
    CellRef br    = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_WRITESEQ_BR");
    CellRef fail  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_WRITESEQ_FAIL");
    CellRef again =
        vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITESEQ_RECHOICE");
    CellRef prod2 =
        vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITESEQ_PRODUCE2");
    CellRef susp2 = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_WRITESEQ_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, test);
    spin(test, br);
    spin(br, fail);
    spin(fail, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(next));
    // &pos convention: positions are 1-based.
    core_.bindInput(init, one);
    core_.bindInput(init, zero);
    core_.bindOutput(init, idx);
    // #Value read form: out := the quoting cell for subject[idx:1].
    core_.bindInput(prod, subj);
    core_.bindInput(prod, idx);
    core_.bindInput(prod, one);
    core_.bindOutput(prod, out);
    core_.bindInput(susp, cont);
    core_.bindInput(next, idx);
    core_.bindInput(next, one);
    core_.bindOutput(next, idx);
    core_.bindInput(test, idx);
    core_.bindInput(test, len);
    core_.bindOutput(test, t);
    core_.bindInput(br, t);
    core_.bindInput(br, opref(again));
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, subj);
    core_.bindInput(prod2, idx);
    core_.bindInput(prod2, one);
    core_.bindOutput(prod2, out);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {subj, len, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "writeSeq", entry);
  }

  // limit: `e \ n` -- the kill-flag counter. A resume cannot be intercepted
  // once a choice point sits on the stack, so the inner generator's stale
  // frames are poisoned instead (vicon-implementation.md): `limit_gate` is
  // the produce continuation a compiled `e` jumps to after writing its
  // result into `limit_result`, and every resume path inside `e` branches
  // on `limit_killflag` toward `limit_killop`. When the counter hits zero
  // the flag stands and each live `e` frame pops exactly once, sees it, and
  // fails through -- O(live frames) cheap pops, so `\` on an infinite
  // generator still terminates. Those wiring cells ride along as extra
  // symbols because an opcode graph can only write cells bound at assembly
  // time: callers discover them with resolve(), not guesses.
  // in: eEntry, n, out, cont.
  {
    CellRef eEntry = operand();
    CellRef n      = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();

    CellRef cnt  = operand();
    CellRef kill = operand();
    CellRef eRes = operand(); // the shared result cell `e` produces into
    CellRef t    = operand();
    CellRef t0   = operand();

    CellRef entry   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_LIMIT");
    CellRef preTest = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_LIMIT_PRE");
    CellRef preBr   = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_LIMIT_PREBR");
    CellRef init    = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_LIMIT_INIT");
    CellRef initK   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_KILLCLR");
    CellRef goE     = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_LIMIT_GO");
    CellRef gate    = vm_.mintOpcode(OpcodeKind::Sub, "#GOAL_LIMIT_GATE");
    CellRef cntTest = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_LIMIT_CNT");
    CellRef killBr  = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_LIMIT_KILLBR");
    CellRef delivJ  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_LIMIT_DELIVJ");
    CellRef setKill = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_KILLSET");
    CellRef deliv   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_DELIVER");
    CellRef susp    = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_LIMIT_SUSPEND");
    CellRef killOp  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_LIMIT_KILL");
    CellRef exit    = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_LIMIT_EXIT");

    spin(entry, preTest);
    spin(preTest, preBr);
    spin(preBr, init);
    spin(init, initK);
    spin(initK, goE);
    spin(goE, gate);
    spin(gate, cntTest);
    spin(cntTest, killBr);
    spin(killBr, delivJ);
    spin(delivJ, setKill);
    spin(setKill, deliv);
    spin(deliv, susp);
    spin(susp, killOp);
    spin(killOp, exit);

    // The entry frame's altOp is the failure propagator: when `e` exhausts
    // naturally its #Fail lands here and the failure walks outward.
    core_.bindInput(entry, opref(exit));
    // e \ 0 fails before e is entered.
    core_.bindInput(preTest, n);
    core_.bindInput(preTest, zero);
    core_.bindOutput(preTest, t0);
    core_.bindInput(preBr, t0);
    core_.bindInput(preBr, opref(exit));
    // cnt := n; kill := 0.
    core_.bindInput(init, n);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cnt);
    core_.bindInput(initK, kill);
    core_.bindInput(initK, zero);
    core_.bindInput(initK, negOne);
    core_.bindInput(initK, zero);
    core_.bindInput(goE, eEntry);
    // gate: one produce survived; cnt -= 1 and arm the poison when it is
    // spent.
    core_.bindInput(gate, cnt);
    core_.bindInput(gate, one);
    core_.bindOutput(gate, cnt);
    core_.bindInput(cntTest, cnt);
    core_.bindInput(cntTest, zero);
    core_.bindOutput(cntTest, t);
    core_.bindInput(killBr, t);
    core_.bindInput(killBr, opref(setKill));
    core_.bindInput(delivJ, opref(deliv));
    core_.bindInput(setKill, kill);
    core_.bindInput(setKill, zero);
    core_.bindInput(setKill, negOne);
    core_.bindInput(setKill, one);
    // deliver: out := eResult, then the produce suspends on `cont`.
    core_.bindInput(deliv, out);
    core_.bindInput(deliv, zero);
    core_.bindInput(deliv, negOne);
    core_.bindInput(deliv, eRes);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {eEntry, n, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "limit", entry);
    exportSymbol(mod, "limit_gate", gate);
    exportSymbol(mod, "limit_killflag", kill);
    exportSymbol(mod, "limit_killop", killOp);
    exportSymbol(mod, "limit_result", eRes);
  }

  // cmp: the goal-directed comparison -- produces `right` when `left op
  // right` holds, else fails (spec section 2: a comparison is a generator
  // of its right operand). in: op, left, right, out, cont; `op` is the
  // selector string "<", "<=", "=", "~=", ">", ">=".
  {
    CellRef opSel = operand();
    CellRef left  = operand();
    CellRef right = operand();
    CellRef out   = operand();
    CellRef cont  = contCell();

    CellRef sel = operand(); // selector match flag
    CellRef t   = operand(); // comparison result

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_CMP");
    CellRef unkJ  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_CMP_UNKNOWN");
    CellRef test  = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_CMP_TEST");
    CellRef fail  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_CMP_FAIL");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_CMP_PRODUCE");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_CMP_SUSPEND");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_CMP_DEAD");
    core_.bindInput(entry, opref(dead));

    // One Eq/Branch pair per selector; a non-match falls through to the next
    // pair, and the cascade's tail Jump fails on an unknown selector. Each
    // comparison arm lives behind the cascade on the spin chain and lands on
    // `test` through its own Jump, so no arm is reachable by fall-through.
    constexpr std::string_view kSelectors[] = {"<", "<=", "=", "~=", ">", ">="};
    constexpr OpcodeKind kOps[]             = {OpcodeKind::Lt, OpcodeKind::Lte,
                                               OpcodeKind::Eq, OpcodeKind::Neq,
                                               OpcodeKind::Gt, OpcodeKind::Gte};
    std::vector<CellRef> arms;
    CellRef prev = entry;
    for (std::size_t i = 0; i < std::size(kSelectors); ++i) {
      CellRef selCell = core_.arena().makeCell(kSelectors[i]);
      CellRef eqOp    = vm_.mintOpcode(OpcodeKind::Eq, "#GOAL_CMP_SEL");
      CellRef brOp    = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_CMP_SELBR");
      CellRef doOp    = vm_.mintOpcode(kOps[i], "#GOAL_CMP_DO");
      CellRef join    = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_CMP_JOIN");
      spin(prev, eqOp);
      spin(eqOp, brOp);
      prev = brOp;
      core_.bindInput(eqOp, opSel);
      core_.bindInput(eqOp, selCell);
      core_.bindOutput(eqOp, sel);
      core_.bindInput(brOp, sel);
      core_.bindInput(brOp, opref(doOp));
      core_.bindInput(doOp, left);
      core_.bindInput(doOp, right);
      core_.bindOutput(doOp, t);
      core_.bindInput(join, opref(test));
      // Arm region: doOp -> join -> test. Chained only for introspection;
      // execution reaches doOp solely through its selector's Branch.
      arms.push_back(doOp);
      arms.push_back(join);
    }
    spin(prev, unkJ);
    for (const CellRef arm : arms) {
      spin(prev, arm);
      prev = arm;
    }
    spin(prev, test);
    spin(test, fail);
    spin(fail, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(unkJ, opref(dead));
    core_.bindInput(test, t);
    core_.bindInput(test, opref(prod));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, right);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {opSel, left, right, out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "cmp", entry);
  }

  // alt: `e1 | e2` -- the two-arm choice. Fall-through runs e1; when e1's
  // own frames are exhausted the #Fail pops this frame and lands on e2.
  // in: e1Entry, e2Entry.
  {
    CellRef e1Entry = operand();
    CellRef e2Entry = operand();

    CellRef entry  = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_ALT");
    CellRef goE1   = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_ALT_FIRST");
    CellRef altArm = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_ALT_SECOND");

    spin(entry, goE1);
    spin(goE1, altArm);

    core_.bindInput(entry, opref(altArm));
    core_.bindInput(goE1, e1Entry);
    core_.bindInput(altArm, e2Entry);

    routineBindings_[entry] = {.inputParams  = {e1Entry, e2Entry},
                               .outputParams = {}};
    exportSymbol(mod, "alt", entry);
  }

  // fail: #Fail alone -- the exhausted generator as a symbol.
  routineBindings_[goalHalt_] = {.inputParams = {}, .outputParams = {}};
  exportSymbol(mod, "halt", goalHalt_);
  routineBindings_[goalFail_] = {.inputParams = {}, .outputParams = {}};
  exportSymbol(mod, "fail", goalFail_);
  routineBindings_[goalSentinel_] = {.inputParams = {}, .outputParams = {}};
  exportSymbol(mod, "sentinel", goalSentinel_);

  // succeed: produce &null once -- the bare cell, an empty result.
  // in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SUCCEED");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SUCCEED_PROD");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_SUCCEED_SUSP");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SUCCEED_DEAD");
    CellRef nullV = core_.arena().makeCell("");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, nullV);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "succeed", entry);
  }

  // -- d.scan: the scanning environment ---------------------------------------
  // A scanning cursor is a cell on home's +d.scan rank whose content is &pos
  // (1-based) and whose +d.grab is the subject cell; the posward-most cursor
  // is current. The routine below keeps one fixed cursor cell because an
  // opcode stream cannot write through a runtime ref -- every produce target
  // must be a cell bound at assembly time. That cell predates any mark a
  // generator inside `e` takes, so its &pos writes are trailed and an inner
  // failure restores them for free (spec section 6.2); when `e` drains, the
  // #Fail that pops the scan frame releases its Mark and the whole push --
  // rank link, &pos, subject grab -- unwinds with it.
  CellRef scanCursorCell = operand();
  CellRef scanSubjCell   = operand();
  {
    CellRef subj   = operand();
    CellRef eEntry = operand();

    const CellRef scanDimCell =
        xanadu::refCell(core_.arena(), core_, core_.dims().scan);
    const CellRef grabDimCell =
        xanadu::refCell(core_.arena(), core_, core_.dims().grab);

    CellRef entry   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SCAN");
    CellRef push    = vm_.mintOpcode(OpcodeKind::New, "#GOAL_SCAN_PUSH");
    CellRef posSet  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SCAN_POS");
    CellRef recSub  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SCAN_SUBJ");
    CellRef linkSub = vm_.mintOpcode(OpcodeKind::Link, "#GOAL_SCAN_GRAB");
    CellRef goE     = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_SCAN_GO");
    CellRef exit    = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SCAN_EXIT");

    spin(entry, push);
    spin(push, posSet);
    spin(posSet, recSub);
    spin(recSub, linkSub);
    spin(linkSub, goE);
    spin(goE, exit);

    core_.bindInput(entry, opref(exit));
    // Push the cursor onto home's +d.scan rank (New links the bound output
    // cell posward of its anchor).
    core_.bindInput(push, core_.home());
    core_.bindInput(push, scanDimCell);
    core_.bindInput(push, one);
    core_.bindOutput(push, scanCursorCell);
    // &pos := 1 (Icon positions are 1-based).
    core_.bindInput(posSet, scanCursorCell);
    core_.bindInput(posSet, zero);
    core_.bindInput(posSet, negOne);
    core_.bindInput(posSet, one);
    // &subject bookkeeping for the subject routine: the cursor's +d.grab is
    // the subject operand cell; a content copy tracks it for producers.
    core_.bindInput(recSub, scanSubjCell);
    core_.bindInput(recSub, zero);
    core_.bindInput(recSub, negOne);
    core_.bindInput(recSub, subj);
    core_.bindInput(linkSub, scanCursorCell);
    core_.bindInput(linkSub, grabDimCell);
    core_.bindInput(linkSub, one);
    core_.bindInput(linkSub, subj);
    core_.bindInput(goE, eEntry);

    routineBindings_[entry] = {.inputParams  = {subj, eEntry},
                               .outputParams = {}};
    exportSymbol(mod, "scan", entry);
  }

  // subject: produce &subject once -- the subject content the open `scan`
  // recorded. in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SUBJECT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SUBJECT_PROD");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_SUBJECT_SUSP");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SUBJECT_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, scanSubjCell);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "subject", entry);
  }

  // pos: produce &pos once -- the open scan cursor's content.
  // in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_POS");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_POS_PROD");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_POS_SUSP");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_POS_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, scanCursorCell);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportSymbol(mod, "pos", entry);
  }

  // Host-driven routines: the synchronous forms of the control structures
  // the compiler emits inline, dispatched by label inside call() -- the
  // same style as #ZZ_/#ARRAY_. Their operand cells carry entry-op and
  // result-cell refs as integer values.
  const auto hostRoutine =
      [this, mod](std::string_view symbol, std::string_view label,
                  std::initializer_list<CellRef> ins, CellRef outCell) {
        CellRef op = vm_.mintOpcode(OpcodeKind::Nop, label);
        for (const CellRef in : ins) {
          core_.bindInput(op, in);
        }
        core_.bindOutput(op, outCell);
        routineBindings_[op] = {.inputParams  = std::vector<CellRef>(ins),
                                .outputParams = {outCell}};
        exportSymbol(mod, symbol, op);
      };

  // every: genEntry, genOut, halt -> list of every produce.
  hostRoutine("every", "#GOAL_EVERY", {operand(), operand(), operand()},
              operand());
  // bang: !x -- head, dim -> list of element refs (eager rank walk).
  hostRoutine("bang", "#GOAL_BANG", {operand(), operand()}, operand());
  // if: condEntry, condOut, thenEntry, thenOut, elseEntry, elseOut, halt.
  hostRoutine("if", "#GOAL_IF",
              {operand(), operand(), operand(), operand(), operand(), operand(),
               operand()},
              operand());
  // while/until: condEntry, condOut, bodyEntry, bodyOut, halt -> iteration
  // count.
  hostRoutine("while", "#GOAL_WHILE",
              {operand(), operand(), operand(), operand(), operand()},
              operand());
  hostRoutine("until", "#GOAL_UNTIL",
              {operand(), operand(), operand(), operand(), operand()},
              operand());

  GLEDITOR_LOG_DEBUG("vortex.stdlib",
                     "std:goal woven: generators, limit, cmp, scan plumbing");
}

std::optional<CellRef> VortexStdLib::goalProduce(const CellRef entryOp,
                                                 const CellRef haltOp,
                                                 const std::string_view name) {
  if (entryOp == noCell || haltOp == noCell ||
      !core_.arena().contains(entryOp)) {
    return std::nullopt;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, name);
  // The sentinel frame sits beneath the generator's own: when the sequence
  // runs dry the drain lands on it -- a Halt -- instead of consuming choice
  // points that are not this activation's.
  vm_.pushChoicePoint(cursor, goalSentinel_);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    return cursor;
  }
  // Failed activation: unwind what it left so the write trail replays and
  // the stack is back where the caller found it.
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  return std::nullopt;
}

std::optional<CellRef> VortexStdLib::goalResume(const CellRef cursor,
                                                const CellRef failOp,
                                                const CellRef haltOp) {
  if (cursor == noCell || failOp == noCell) {
    return std::nullopt;
  }
  // Landing on a #Fail is Icon's resumption: backtrack pops the top choice
  // point, releases its Mark, and continues at the recorded altOp.
  vm_.setCursorOpcode(cursor, failOp);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    return cursor;
  }
  return std::nullopt;
}

std::optional<CellValue>
VortexStdLib::goalBoundedFirst(const CellRef entryOp,
                               const std::optional<CellRef> outCell,
                               const CellRef haltOp) {
  if (entryOp == noCell || !core_.arena().contains(entryOp)) {
    return std::nullopt;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, "goal.bounded");
  vm_.pushChoicePoint(cursor, goalSentinel_);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    const CellValue v =
        outCell ? core_.render(*outCell).value() : CellValue{true};
    // Bounded evaluation commits its first result: the choice points are
    // discarded and the produce write stands (spec section 4.4).
    vm_.cut(base);
    return v;
  }
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  return std::nullopt;
}

std::vector<CellValue>
VortexStdLib::goalResults(const CellRef entryOp,
                          const std::optional<CellRef> outCell,
                          const CellRef haltOp) {
  std::vector<CellValue> results;
  if (entryOp == noCell || !core_.arena().contains(entryOp)) {
    return results;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, "goal.every");
  vm_.pushChoicePoint(cursor, goalSentinel_);
  for (;;) {
    const auto res = vm_.run(cursor);
    if (!res.success) {
      break;
    }
    const auto pc = vm_.getCursorOpcode(cursor);
    if (!pc || *pc == goalSentinel_ || *pc != haltOp) {
      break; // drained to the sentinel, or finished without producing
    }
    results.push_back(outCell ? core_.render(*outCell).value()
                              : CellValue{true});
    // Resume: land on the shared #Fail, which backtracks into the next
    // alternative -- or onto the sentinel when the generator is dry.
    vm_.setCursorOpcode(cursor, goalFail_);
  }
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  return results;
}

std::span<const CellRef>
VortexStdLib::routineInputs(const CellRef entryOp) const {
  const auto it = routineBindings_.find(entryOp);
  return it == routineBindings_.end()
             ? std::span<const CellRef>{}
             : std::span<const CellRef>{it->second.inputParams};
}

std::span<const CellRef>
VortexStdLib::routineOutputs(const CellRef entryOp) const {
  const auto it = routineBindings_.find(entryOp);
  return it == routineBindings_.end()
             ? std::span<const CellRef>{}
             : std::span<const CellRef>{it->second.outputParams};
}

std::optional<CellRef> VortexStdLib::scanPush(const CellRef subject) {
  if (!core_.arena().contains(subject)) {
    return std::nullopt;
  }
  // &pos is 1-based; appended at the tail, so the posward-most cursor is
  // the current one (spec section 6.1).
  const CellRef cursor =
      core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
  zigzag::expectWritten(core_.arena().link(
      zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan),
      core_.dims().scan, DimVector::POS, cursor));
  zigzag::expectWritten(
      core_.arena().link(cursor, core_.dims().grab, DimVector::POS, subject));
  return cursor;
}

void VortexStdLib::scanPop(const CellRef cursor) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return;
  }
  const auto prev =
      zigzag::step(core_.arena(), cursor, core_.dims().scan, DimVector::NEG);
  const auto next =
      zigzag::step(core_.arena(), cursor, core_.dims().scan, DimVector::POS);
  zigzag::expectWritten(
      core_.arena().unlink(cursor, core_.dims().scan, DimVector::NEG));
  zigzag::expectWritten(
      core_.arena().unlink(cursor, core_.dims().scan, DimVector::POS));
  // Heal the gap so the enclosing scan's cursor is reachable again.
  if (prev.has_value() && next.has_value()) {
    zigzag::expectWritten(
        core_.arena().link(*prev, core_.dims().scan, DimVector::POS, *next));
  }
}

std::optional<CellRef> VortexStdLib::scanCursor() const {
  const CellRef tail =
      zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
  return tail != core_.home() ? std::optional<CellRef>{tail} : std::nullopt;
}

std::optional<CellRef> VortexStdLib::scanSubject() const {
  return scanCursor().and_then(zigzag::hop(core_.arena(), core_.dims().grab));
}

std::optional<std::int64_t> VortexStdLib::scanPos() const {
  return scanCursor().and_then(
      [this](const CellRef cursor) { return core_.arena().asInt64(cursor); });
}

bool VortexStdLib::scanSetPos(const std::int64_t pos) {
  return scanCursor()
      .and_then([this, pos](const CellRef cursor) {
        // Trailed under any live mark taken inside the scan, so an
        // inner #Fail restores &pos for free (spec section 6.2).
        return core_.writeValue(cursor, 0, std::nullopt, pos);
      })
      .has_value();
}

std::optional<std::string> VortexStdLib::goalSubjectText() {
  const auto subj = scanSubject();
  if (!subj || !core_.arena().contains(*subj)) {
    return std::nullopt;
  }
  return core_.arena().textOf(*subj);
}

std::optional<std::int64_t>
VortexStdLib::goalPos(std::optional<std::int64_t> target) {
  if (!target.has_value()) {
    return scanPos();
  }
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  const std::int64_t len    = static_cast<std::int64_t>(subjText->size());
  const std::int64_t t      = *target <= 0 ? (len + 1 + *target) : *target;
  if (curPos == t) {
    return t;
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::goalTab(std::int64_t targetPos) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  const std::int64_t len    = static_cast<std::int64_t>(subjText->size());
  const std::int64_t target =
      targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
  if (target < 1 || target > len + 1) {
    return std::nullopt;
  }
  if (!scanSetPos(target)) {
    return std::nullopt;
  }
  const std::int64_t from = std::min(curPos, target);
  const std::int64_t to   = std::max(curPos, target);
  const std::size_t start = static_cast<std::size_t>(from - 1);
  const std::size_t count = static_cast<std::size_t>(to - from);
  return subjText->substr(start, count);
}

std::optional<std::string> VortexStdLib::goalMove(std::int64_t delta) {
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  return goalTab(*curPosOpt + delta);
}

std::optional<std::int64_t> VortexStdLib::goalMatch(std::string_view prefix) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  if (offset + prefix.size() <= subjText->size() &&
      std::string_view(*subjText).substr(offset, prefix.size()) == prefix) {
    return curPos + static_cast<std::int64_t>(prefix.size());
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalMany(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size())) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  std::size_t count        = 0;
  while (offset + count < subjText->size() &&
         charset.find((*subjText)[offset + count]) != std::string_view::npos) {
    ++count;
  }
  if (count > 0) {
    return curPos + static_cast<std::int64_t>(count);
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalUpto(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  const auto idx           = subjText->find_first_of(charset, offset);
  if (idx != std::string::npos) {
    return static_cast<std::int64_t>(idx + 1);
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalAny(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size())) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  if (charset.find((*subjText)[offset]) != std::string_view::npos) {
    return curPos + 1;
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalFind(std::string_view needle) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  const auto idx           = subjText->find(needle, offset);
  if (idx != std::string::npos) {
    return static_cast<std::int64_t>(idx + 1);
  }
  return std::nullopt;
}

void VortexStdLib::buildArrayModule(CellRef mod) {
  // iota: n, dim -> head
  {
    CellRef inN     = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_IOTA");
    core_.bindInput(op, inN);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inN, inDim},
                            .outputParams = {outHead}};
    exportSymbol(mod, "iota", op);
  }

  // shape: origin, dim -> shape
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outShape = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_SHAPE");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outShape);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outShape}};
    exportSymbol(mod, "shape", op);
  }

  // take: origin, dim, count -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef inCount  = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_TAKE");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindInput(op, inCount);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim, inCount},
                            .outputParams = {outHead}};
    exportSymbol(mod, "take", op);
  }

  // drop: origin, dim, count -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef inCount  = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_DROP");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindInput(op, inCount);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim, inCount},
                            .outputParams = {outHead}};
    exportSymbol(mod, "drop", op);
  }

  // reverse: origin, dim -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_REVERSE");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outHead}};
    exportSymbol(mod, "reverse", op);
  }

  // tally: origin, dim -> count
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outCount = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_TALLY");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outCount);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outCount}};
    exportSymbol(mod, "tally", op);
  }
}

CellRef VortexStdLib::makeVar(std::string_view name) {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  CellRef var = v.makeVar();
  if (!name.empty()) {
    CellRef nameCell = core_.arena().makeCell(name);
    zigzag::expectWritten(
        core_.arena().link(var, core_.dims().name, false, nameCell));
  }
  return var;
}

CellRef VortexStdLib::makeTerm(std::string_view functor,
                               std::initializer_list<CellRef> args) {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  return v.makeTerm(functor, args);
}

CellRef VortexStdLib::makeTerm(std::string_view functor,
                               std::span<const CellRef> args) {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  return v.makeTerm(functor, args);
}

CellRef VortexStdLib::makeCons(CellRef head, CellRef tail) {
  return makeTerm(".", {head, tail});
}

CellRef VortexStdLib::makeList(std::initializer_list<CellRef> elements) {
  return makeList(std::span<const CellRef>{elements.begin(), elements.end()});
}

CellRef VortexStdLib::makeList(std::span<const CellRef> elements) {
  CellRef tail = core_.arena().makeCell("[]");
  for (unsigned int element : std::views::reverse(elements)) {
    tail = makeCons(element, tail);
  }
  return tail;
}

bool VortexStdLib::isVar(CellRef cell) const {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  return v.isUnbound(cell);
}

std::optional<CellRef> VortexStdLib::deref(CellRef cell) const {
  if (!core_.arena().contains(cell)) return std::nullopt;
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  const CellRef resolved = v.deref(cell);
  if (!core_.arena().contains(resolved)) return std::nullopt;
  return resolved;
}

zigzag::UnifyResult VortexStdLib::unify(CellRef a, CellRef b) {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  return v.unify(a, b);
}

std::vector<CellRef> VortexStdLib::argumentsOf(CellRef term) const {
  zigzag::Vlog v{.m     = core_.arena(),
                 .clone = core_.dims().clone,
                 .grab  = core_.dims().grab,
                 .step  = core_.dims().step,
                 .vars  = core_.dims().vars};
  return v.argumentsOf(term);
}

std::optional<std::string> VortexStdLib::functorOf(CellRef term) const {
  const auto actual = deref(term);
  if (!actual) return std::nullopt;
  return core_.arena().textOf(*actual);
}

std::optional<std::string> VortexStdLib::renderTerm(CellRef term) const {
  const auto actual = deref(term);
  if (!actual) return std::nullopt;
  if (isVar(*actual)) {
    const auto nameCell =
        core_.arena().linked(*actual, core_.dims().name, false);
    if (nameCell && core_.arena().contains(*nameCell)) {
      std::string n = core_.arena().textOf(*nameCell);
      if (!n.empty()) return n;
    }
    return "_G" + std::to_string(*actual);
  }

  const auto kind = core_.arena().valueKindOf(*actual);
  if (kind == xanadu::ValueKind::Int64) {
    auto val = core_.arena().asInt64(*actual);
    if (val) return std::to_string(*val);
  } else if (kind == xanadu::ValueKind::Double) {
    auto val = core_.arena().asDouble(*actual);
    if (val) return std::to_string(*val);
  } else if (kind == xanadu::ValueKind::Bool) {
    auto val = core_.arena().asBool(*actual);
    if (val) return *val ? "true" : "false";
  }

  std::string fn = core_.arena().textOf(*actual);
  auto args      = argumentsOf(*actual);
  if (args.empty()) {
    return fn;
  }

  if (fn == "." && args.size() >= 2) {
    std::string s              = "[";
    std::optional<CellRef> cur = actual;
    bool first                 = true;
    std::size_t limit          = core_.arena().cellCount() + 1;
    while (cur && limit-- > 0) {
      cur = deref(*cur);
      if (!cur) return std::nullopt;
      if (isVar(*cur)) {
        const auto rendered = renderTerm(*cur);
        if (!rendered) return std::nullopt;
        s += "|" + *rendered;
        break;
      }
      const auto cfn = functorOf(*cur);
      if (!cfn) return std::nullopt;
      if (*cfn == "[]") {
        break;
      }
      if (*cfn == ".") {
        auto cArgs = argumentsOf(*cur);
        if (!first) s += ", ";
        first = false;
        if (!cArgs.empty()) {
          const auto rendered = renderTerm(cArgs[0]);
          if (!rendered) return std::nullopt;
          s += *rendered;
        }
        if (cArgs.size() < 2) return std::nullopt;
        cur = cArgs[1];
      } else {
        const auto rendered = renderTerm(*cur);
        if (!rendered) return std::nullopt;
        s += "|" + *rendered;
        break;
      }
    }
    s += "]";
    return s;
  }

  std::string s = fn + "(";
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (i > 0) s += ", ";
    const auto rendered = renderTerm(args[i]);
    if (!rendered) return std::nullopt;
    s += *rendered;
  }
  s += ")";
  return s;
}

CellRef VortexStdLib::createPredicate(std::string_view name) {
  return core_.arena().makeCell(name);
}

CellRef VortexStdLib::addClause(CellRef predCell, CellRef headTerm,
                                std::span<const CellRef> bodyGoals) {
  auto &arena              = core_.arena();
  const CellRef clauseCell = arena.makeCell();
  zigzag::expectWritten(
      arena.link(clauseCell, core_.dims().grab, false, headTerm));

  // The body hangs off the clause cell as one d.spin rank.
  std::vector<CellRef> spine{clauseCell};
  spine.insert(spine.end(), bodyGoals.begin(), bodyGoals.end());
  chainCells(arena, spine, core_.dims().spin);

  zigzag::expectWritten(
      arena.link(rankTail(arena, predCell, core_.dims().clause),
                 core_.dims().clause, false, clauseCell));
  return clauseCell;
}

bool VortexStdLib::solveOnce(CellRef goal,
                             std::span<const CellRef> customPredicates) {
  return solveOnce(std::span<const CellRef>{&goal, 1}, customPredicates);
}

bool VortexStdLib::solveOnce(std::span<const CellRef> goals,
                             std::span<const CellRef> customPredicates) {
  bool found = false;
  solve(
      goals,
      [&](const LogicSolution &) {
        found = true;
        return false;
      },
      customPredicates, 1);
  return found;
}

std::vector<LogicSolution>
VortexStdLib::solveQuery(CellRef goal,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  return solveQuery(std::span<const CellRef>{&goal, 1}, customPredicates,
                    maxSolutions);
}

std::vector<LogicSolution>
VortexStdLib::solveQuery(std::span<const CellRef> goals,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  std::vector<LogicSolution> solutions;
  solve(
      goals,
      [&](const LogicSolution &sol) {
        solutions.push_back(sol);
        return true;
      },
      customPredicates, maxSolutions);
  return solutions;
}

bool VortexStdLib::solve(CellRef goal,
                         std::function<bool(const LogicSolution &)> onSolution,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  return solve(std::span<const CellRef>{&goal, 1}, std::move(onSolution),
               customPredicates, maxSolutions);
}

bool VortexStdLib::solve(std::span<const CellRef> goals,
                         std::function<bool(const LogicSolution &)> onSolution,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  if (goals.empty()) return true;

  std::vector<CellRef> candidatePreds;
  candidatePreds.push_back(predEqual_);
  candidatePreds.push_back(predUnify_);
  candidatePreds.push_back(predMember_);
  candidatePreds.push_back(predAppend_);
  candidatePreds.push_back(predLength_);
  candidatePreds.push_back(predVortexFunction_);
  candidatePreds.push_back(predVortexModule_);
  candidatePreds.push_back(predVortexInstruction_);
  candidatePreds.push_back(predVortexContract_);
  candidatePreds.push_back(predVortexParam_);
  candidatePreds.push_back(predSetting_);
  candidatePreds.push_back(predSettingShape_);
  candidatePreds.push_back(predSettingDefault_);
  candidatePreds.push_back(predCellValue_);
  candidatePreds.push_back(predCellLink_);
  candidatePreds.push_back(predTransclude_);
  candidatePreds.push_back(predXanalink_);
  candidatePreds.push_back(predCellSpan_);
  candidatePreds.push_back(predBridgeEdge_);
  for (CellRef cp : customPredicates) {
    candidatePreds.push_back(cp);
  }

  std::vector<CellRef> queryVars;
  std::unordered_set<CellRef> seen;
  for (CellRef g : goals) {
    collectVariables(*this, g, queryVars, seen);
  }

  std::size_t solCount            = 0;
  const std::size_t topLevelFrame = 1;
  std::size_t nextFrameId         = 2;
  std::size_t cutToFrame          = 0;
  std::vector<ActiveGoal> activeGoals;
  activeGoals.reserve(goals.size());
  for (CellRef g : goals) {
    activeGoals.push_back(ActiveGoal{.term = g, .cutFrame = topLevelFrame});
  }
  return solveQueryHelper(*this, core_, std::move(activeGoals), candidatePreds,
                          queryVars, std::move(onSolution), solCount,
                          maxSolutions, 0, nextFrameId, cutToFrame);
}

// -- Module 9: sys:array ----------------------------------------------------
std::optional<CellRef> VortexStdLib::arrayIota(std::size_t n,
                                               std::optional<DimRef> dim,
                                               std::optional<CellRef> origin) {
  if (origin && !core_.arena().contains(*origin)) {
    throw std::invalid_argument("arrayIota origin is not in the arena");
  }
  if (n == 0) {
    return std::nullopt;
  }
  DimRef linkDim = dim.value_or(core_.dims().step);
  CellRef head{};
  if (origin) {
    head = *origin;
  } else {
    head = core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
  }
  CellRef prev = head;
  for (std::size_t i = 1; i < n; ++i) {
    CellRef next =
        core_.arena().makeScalarCell(static_cast<std::int64_t>(i + 1));
    zigzag::expectWritten(
        core_.arena().link(prev, linkDim, DimVector::POS, next));
    prev = next;
  }
  return head;
}

std::optional<std::vector<std::size_t>>
VortexStdLib::arrayShape(CellRef origin, std::span<const DimRef> dims) const {
  if (origin == noCell || !core_.arena().contains(origin)) {
    return std::nullopt;
  }
  if (dims.empty()) {
    const auto tally = arrayTally(origin, core_.dims().step);
    if (!tally) return std::nullopt;
    return std::vector<std::size_t>{*tally};
  }
  const auto held = [this](const CellRef cell) {
    return core_.arena().contains(cell);
  };
  return dims | std::views::transform([&](const DimRef d) {
           return static_cast<std::size_t>(std::ranges::distance(
               rank(core_.arena(), origin, d) | std::views::take_while(held)));
         }) |
         std::ranges::to<std::vector>();
}

std::optional<CellRef> VortexStdLib::arrayTake(CellRef origin, DimRef dim,
                                               std::size_t count) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayTake origin is not in the arena");
  }
  if (count == 0) {
    return std::nullopt;
  }
  const DimRef linkDim = listDim(dim);
  return chainCells(core_.arena(),
                    rank(core_.arena(), origin, linkDim) |
                        std::views::take(count) |
                        std::views::transform([this](const CellRef cell) {
                          return copyValueCell(cell);
                        }) |
                        std::ranges::to<std::vector>(),
                    linkDim);
}

std::optional<CellRef> VortexStdLib::arrayDrop(CellRef origin, DimRef dim,
                                               std::size_t count) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayDrop origin is not in the arena");
  }
  return hops(core_.arena(), origin, listDim(dim), count);
}

std::optional<CellRef> VortexStdLib::arrayReverse(CellRef origin, DimRef dim) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayReverse origin is not in the arena");
  }
  const DimRef linkDim = listDim(dim);
  // Collected first: a rank is a forward range, and reverse needs both ends.
  const auto cells =
      rank(core_.arena(), origin, linkDim) | std::ranges::to<std::vector>();
  return chainCells(core_.arena(),
                    cells | std::views::reverse |
                        std::views::transform([this](const CellRef cell) {
                          return copyValueCell(cell);
                        }) |
                        std::ranges::to<std::vector>(),
                    linkDim);
}

std::optional<std::size_t> VortexStdLib::arrayTally(CellRef origin,
                                                    DimRef dim) const {
  if (origin == noCell || !core_.arena().contains(origin)) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(
      std::ranges::distance(rank(core_.arena(), origin, listDim(dim))));
}

void VortexStdLib::buildZigzagModule(CellRef mod) {
  // step: cursor, dim, dir -> next
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_STEP");
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir},
                            .outputParams = {out}};
    exportSymbol(mod, "step", op);
  }

  // insert: cursor, dim, dir, text -> fresh
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef text   = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_INSERT");
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindInput(op, text);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir, text},
                            .outputParams = {out}};
    exportSymbol(mod, "insert", op);
  }

  // unlink: cursor, dim, dir -> old
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_UNLINK");
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir},
                            .outputParams = {out}};
    exportSymbol(mod, "unlink", op);
  }

  // link: cellA, cellB, dim, dir -> cellB
  {
    CellRef cellA = core_.arena().makeCell();
    CellRef cellB = core_.arena().makeCell();
    CellRef dim   = core_.arena().makeCell();
    CellRef dir   = core_.arena().makeCell();
    CellRef out   = core_.arena().makeCell();
    CellRef op    = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_LINK");
    core_.bindInput(op, cellA);
    core_.bindInput(op, cellB);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cellA, cellB, dim, dir},
                            .outputParams = {out}};
    exportSymbol(mod, "link", op);
  }

  // delete: cell -> cell
  {
    CellRef cell = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_DELETE");
    core_.bindInput(op, cell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell}, .outputParams = {out}};
    exportSymbol(mod, "delete", op);
  }

  // clone_to_chain: symbolOp, targetCell -> clone
  {
    CellRef sym = core_.arena().makeCell();
    CellRef tgt = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_CLONE_CHAIN");
    core_.bindInput(op, sym);
    core_.bindInput(op, tgt);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {sym, tgt}, .outputParams = {out}};
    exportSymbol(mod, "clone_to_chain", op);
  }

  // duplicate: cell -> clone (#ZZ_DUPLICATE)
  {
    CellRef cell = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_DUPLICATE");
    core_.bindInput(op, cell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell}, .outputParams = {out}};
    exportSymbol(mod, "duplicate", op);
  }

  // make_cell: text -> cell (#ZZ_MAKE_CELL)
  {
    CellRef text = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_MAKE_CELL");
    core_.bindInput(op, text);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {text}, .outputParams = {out}};
    exportSymbol(mod, "make_cell", op);
  }

  // text_of: cell -> text (#ZZ_TEXT_OF)
  {
    CellRef cell = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_TEXT_OF");
    core_.bindInput(op, cell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell}, .outputParams = {out}};
    exportSymbol(mod, "text_of", op);
  }

  // set_text: cell, text -> bool (#ZZ_SET_TEXT)
  {
    CellRef cell = core_.arena().makeCell();
    CellRef text = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_SET_TEXT");
    core_.bindInput(op, cell);
    core_.bindInput(op, text);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell, text}, .outputParams = {out}};
    exportSymbol(mod, "set_text", op);
  }

  // set_value: cell, val -> bool (#ZZ_SET_VALUE)
  {
    CellRef cell = core_.arena().makeCell();
    CellRef val  = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_SET_VALUE");
    core_.bindInput(op, cell);
    core_.bindInput(op, val);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell, val}, .outputParams = {out}};
    exportSymbol(mod, "set_value", op);
  }

  // resolve_dim: name -> dim (#ZZ_RESOLVE_DIM)
  {
    CellRef name = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_RESOLVE_DIM");
    core_.bindInput(op, name);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {name}, .outputParams = {out}};
    exportSymbol(mod, "resolve_dim", op);
  }

  // promote: root, maxOps -> ver (#ZZ_PROMOTE)
  {
    CellRef root   = core_.arena().makeCell();
    CellRef maxOps = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_PROMOTE");
    core_.bindInput(op, root);
    core_.bindInput(op, maxOps);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {root, maxOps},
                            .outputParams = {out}};
    exportSymbol(mod, "promote", op);
  }

  constexpr std::pair<std::string_view, std::string_view> kExtraZzActions[] = {
      {"rasterize_print", "#ZZ_RASTERIZE_PRINT"},
      {"export_link_package", "#ZZ_EXPORT_LINK_PACKAGE"},
      {"insert_cell_x_pos", "#ZZ_INSERT_CELL_X_POS"},
      {"insert_cell_x_neg", "#ZZ_INSERT_CELL_X_NEG"},
      {"insert_cell_y_pos", "#ZZ_INSERT_CELL_Y_POS"},
      {"insert_cell_y_neg", "#ZZ_INSERT_CELL_Y_NEG"},
      {"unlink_x_pos", "#ZZ_UNLINK_X_POS"},
      {"unlink_x_neg", "#ZZ_UNLINK_X_NEG"},
      {"delete_focus_cell", "#ZZ_DELETE_FOCUS_CELL"},
      {"delete_focus_cell_bksp", "#ZZ_DELETE_FOCUS_CELL_BKSP"},
      {"save_store", "#ZZ_SAVE_STORE"},
      {"zigzag_duplicate_cell", "#ZZ_ZZ_DUPLICATE_CELL"},
      {"zigzag_save_store", "#ZZ_ZZ_SAVE_STORE"},
  };
  for (const auto &[name, opcode] : kExtraZzActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }
}

void VortexStdLib::buildGCModule(CellRef mod) {
  // sweep: -> reclaimedCount
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#GC_SWEEP");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "sweep", op);
  }
}

void VortexStdLib::buildUiModule(CellRef mod) {
  // view: dimX, dimY, dimZ -> res (#UI_VIEW)
  {
    CellRef dimX = core_.arena().makeCell();
    CellRef dimY = core_.arena().makeCell();
    CellRef dimZ = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#UI_VIEW");
    core_.bindInput(op, dimX);
    core_.bindInput(op, dimY);
    core_.bindInput(op, dimZ);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {dimX, dimY, dimZ},
                            .outputParams = {out}};
    exportSymbol(mod, "view", op);
  }

  // swap_axes: #UI_SWAP_AXES
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_SWAP_AXES");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "swap_axes", op);
  }

  // cycle_dims_forward: #UI_CYCLE_DIMS_FORWARD
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_CYCLE_DIMS_FORWARD");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "cycle_dims_forward", op);
  }

  // cycle_dims_backward: #UI_CYCLE_DIMS_BACKWARD
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_CYCLE_DIMS_BACKWARD");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "cycle_dims_backward", op);
  }

  // bundle_execution: #UI_BUNDLE_EXECUTION
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_BUNDLE_EXECUTION");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "bundle_execution", op);
  }

  // bundle_scope: #UI_BUNDLE_SCOPE
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_BUNDLE_SCOPE");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "bundle_scope", op);
  }

  // bundle_contract: #UI_BUNDLE_CONTRACT
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_BUNDLE_CONTRACT");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "bundle_contract", op);
  }

  // bundle_logic: #UI_BUNDLE_LOGIC
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_BUNDLE_LOGIC");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "bundle_logic", op);
  }

  // bundle_stdlib: #UI_BUNDLE_STDLIB
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#UI_BUNDLE_STDLIB");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "bundle_stdlib", op);
  }

  constexpr std::pair<std::string_view, std::string_view> kExtraUiActions[] = {
      {"bundle_cycle", "#UI_BUNDLE_CYCLE"},
      {"swap_xy", "#UI_SWAP_XY"},
      {"toggle_palette", "#UI_TOGGLE_PALETTE"},
      {"vql_translate_attach", "#UI_VQL_TRANSLATE_ATTACH"},
      {"toggle_command_bar", "#UI_TOGGLE_COMMAND_BAR"},
      {"open_command_bar_slash", "#UI_OPEN_COMMAND_BAR_SLASH"},
      {"open_command_bar_colon", "#UI_OPEN_COMMAND_BAR_COLON"},
      {"confirm_action", "#UI_CONFIRM_ACTION"},
      {"dismiss_overlay", "#UI_DISMISS_OVERLAY"},
      {"view_mode_content_1", "#UI_VIEW_MODE_CONTENT_1"},
      {"view_mode_content_v", "#UI_VIEW_MODE_CONTENT_V"},
      {"view_mode_topology", "#UI_VIEW_MODE_TOPOLOGY"},
      {"view_mode_topology_t", "#UI_VIEW_MODE_TOPOLOGY_T"},
      {"zigzag_toggle_palette", "#UI_ZZ_TOGGLE_PALETTE"},
      {"zigzag_vql_translate_attach", "#UI_ZZ_VQL_TRANSLATE_ATTACH"},
      {"zigzag_toggle_command_bar", "#UI_ZZ_TOGGLE_COMMAND_BAR"},
      {"zigzag_open_command_bar_slash", "#UI_ZZ_OPEN_COMMAND_BAR_SLASH"},
      {"zigzag_open_command_bar_colon", "#UI_ZZ_OPEN_COMMAND_BAR_COLON"},
      {"zigzag_view_mode_content", "#UI_ZZ_VIEW_MODE_CONTENT"},
      {"zigzag_view_mode_topology", "#UI_ZZ_VIEW_MODE_TOPOLOGY"},
      {"zigzag_bundle_execution", "#UI_ZZ_BUNDLE_EXECUTION"},
      {"zigzag_bundle_scope", "#UI_ZZ_BUNDLE_SCOPE"},
      {"zigzag_bundle_contract", "#UI_ZZ_BUNDLE_CONTRACT"},
      {"zigzag_bundle_logic", "#UI_ZZ_BUNDLE_LOGIC"},
      {"zigzag_bundle_stdlib", "#UI_ZZ_BUNDLE_STDLIB"},
      {"zigzag_bundle_cycle", "#UI_ZZ_BUNDLE_CYCLE"},
      {"zigzag_swap_xy", "#UI_ZZ_SWAP_XY"},
      {"zigzag_cycle_dims_forward", "#UI_ZZ_CYCLE_DIMS_FORWARD"},
      {"zigzag_cycle_dims_backward", "#UI_ZZ_CYCLE_DIMS_BACKWARD"},
  };
  for (const auto &[name, opcode] : kExtraUiActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }
}

void VortexStdLib::buildNavModule(CellRef mod) {
  // hop_head: cursor, dim -> head (#NAV_HOP_HEAD)
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#NAV_HOP_HEAD");
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim},
                            .outputParams = {out}};
    exportSymbol(mod, "hop_head", op);
  }

  // hop_tail: cursor, dim -> tail (#NAV_HOP_TAIL)
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#NAV_HOP_TAIL");
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim},
                            .outputParams = {out}};
    exportSymbol(mod, "hop_tail", op);
  }

  // jump_home: -> home (#NAV_JUMP_HOME)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#NAV_JUMP_HOME");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "jump_home", op);
  }

  constexpr std::pair<std::string_view, std::string_view> kExtraNavActions[] = {
      {"step_x_pos", "#NAV_STEP_X_POS"},
      {"step_x_neg", "#NAV_STEP_X_NEG"},
      {"step_y_pos", "#NAV_STEP_Y_POS"},
      {"step_y_neg", "#NAV_STEP_Y_NEG"},
      {"step_z_pos", "#NAV_STEP_Z_POS"},
      {"step_z_neg", "#NAV_STEP_Z_NEG"},
      {"zigzag_jump_home", "#NAV_ZZ_JUMP_HOME"},
      {"zigzag_hop_head", "#NAV_ZZ_HOP_HEAD"},
      {"zigzag_hop_tail", "#NAV_ZZ_HOP_TAIL"},
      {"zigzag_step_x_pos", "#NAV_ZZ_STEP_X_POS"},
      {"zigzag_step_x_neg", "#NAV_ZZ_STEP_X_NEG"},
      {"zigzag_step_y_pos", "#NAV_ZZ_STEP_Y_POS"},
      {"zigzag_step_y_neg", "#NAV_ZZ_STEP_Y_NEG"},
      {"zigzag_step_z_pos", "#NAV_ZZ_STEP_Z_POS"},
      {"zigzag_step_z_neg", "#NAV_ZZ_STEP_Z_NEG"},
  };
  for (const auto &[name, opcode] : kExtraNavActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }
}

void VortexStdLib::buildBridgeModule(CellRef mod) {
  // doc_text: -> text (#BRIDGE_DOC_TEXT)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_DOC_TEXT");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "doc_text", op);
  }

  // store_version: -> ver (#BRIDGE_STORE_VERSION)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_STORE_VERSION");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "store_version", op);
  }

  // cell_to_doc: cell, offset -> status (#BRIDGE_CELL_TO_DOC)
  {
    CellRef inCell = core_.arena().makeCell();
    CellRef inOff  = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_CELL_TO_DOC");
    core_.bindInput(op, inCell);
    core_.bindInput(op, inOff);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inCell, inOff},
                            .outputParams = {out}};
    exportSymbol(mod, "cell_to_doc", op);
  }

  // doc_to_cell: offset, length -> cell (#BRIDGE_DOC_TO_CELL)
  {
    CellRef inOff = core_.arena().makeCell();
    CellRef inLen = core_.arena().makeCell();
    CellRef out   = core_.arena().makeCell();
    CellRef op    = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_DOC_TO_CELL");
    core_.bindInput(op, inOff);
    core_.bindInput(op, inLen);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inOff, inLen},
                            .outputParams = {out}};
    exportSymbol(mod, "doc_to_cell", op);
  }

  // cell_royalty: cell -> price (#BRIDGE_CELL_ROYALTY)
  {
    CellRef inCell = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_CELL_ROYALTY");
    core_.bindInput(op, inCell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {inCell}, .outputParams = {out}};
    exportSymbol(mod, "cell_royalty", op);
  }

  // cell_unlock: cell -> status (#BRIDGE_CELL_UNLOCK)
  {
    CellRef inCell = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#BRIDGE_CELL_UNLOCK");
    core_.bindInput(op, inCell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {inCell}, .outputParams = {out}};
    exportSymbol(mod, "cell_unlock", op);
  }
}

std::optional<CellRef> VortexStdLib::zzStep(std::optional<CellRef> cursor,
                                            DimRef dim, DimVector dir) {
  if (!cursor || *cursor == noCell || !core_.arena().contains(*cursor)) {
    return std::nullopt;
  }
  auto res = core_.readLink(*cursor, dim, dir);
  return res;
}

std::optional<CellRef> VortexStdLib::zzInsert(CellRef cursor, DimRef dim,
                                              DimVector dir,
                                              std::string_view text) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.newCell(cursor, dim, dir, std::string(text));
}

std::optional<CellRef> VortexStdLib::zzUnlink(CellRef cursor, DimRef dim,
                                              DimVector dir) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.breakLink(cursor, dim, dir);
}

std::optional<CellRef> VortexStdLib::zzLink(CellRef cellA, CellRef cellB,
                                            DimRef dim, DimVector dir) {
  if (cellA == noCell || !core_.arena().contains(cellA) || cellB == noCell ||
      !core_.arena().contains(cellB)) {
    return std::nullopt;
  }
  return core_.setLink(cellA, dim, dir, cellB);
}

std::optional<CellRef> VortexStdLib::zzDelete(CellRef cell) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return std::nullopt;
  }
  auto dims = core_.arena().dimensionsOf(cell);
  for (const auto &dLink : dims) {
    if (dLink.pos != noCell) {
      core_.breakLink(cell, dLink.dim, DimVector::POS);
    }
    if (dLink.neg != noCell) {
      core_.breakLink(cell, dLink.dim, DimVector::NEG);
    }
  }
  return cell;
}

std::optional<CellRef> VortexStdLib::zzCloneToChain(CellRef symbolOp,
                                                    CellRef targetCell) {
  if (symbolOp == noCell || !core_.arena().contains(symbolOp) ||
      targetCell == noCell || !core_.arena().contains(targetCell)) {
    return std::nullopt;
  }
  CellRef clone = core_.arena().makeCell();
  const CellRef symTail =
      zigzag::rankTail(core_.arena(), symbolOp, core_.dims().clone);
  zigzag::expectWritten(
      core_.arena().link(symTail, core_.dims().clone, DimVector::POS, clone));
  const CellRef tgtTail =
      zigzag::rankTail(core_.arena(), targetCell, core_.dims().spin);
  zigzag::expectWritten(
      core_.arena().link(tgtTail, core_.dims().spin, DimVector::POS, clone));
  return clone;
}

std::size_t VortexStdLib::gcSweep() { return core_.collectGarbage(); }

std::optional<CellRef> VortexStdLib::zzDuplicate(CellRef cell) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return std::nullopt;
  }
  std::string text = core_.arena().textOf(cell);
  CellRef dup      = core_.arena().makeCell(text);
  auto vk          = core_.arena().valueKindOf(cell);
  if (vk != xanadu::ValueKind::None) {
    if (auto d = core_.arena().asDouble(cell)) {
      zigzag::expectWritten(core_.arena().setValueBits(
          dup, vk, std::bit_cast<std::uint64_t>(*d)));
    } else if (auto i = core_.arena().asInt64(cell)) {
      zigzag::expectWritten(
          core_.arena().setValueBits(dup, vk, static_cast<std::uint64_t>(*i)));
    } else if (auto b = core_.arena().asBool(cell)) {
      zigzag::expectWritten(
          core_.arena().setValueBits(dup, vk, *b ? 1ULL : 0ULL));
    }
  }
  core_.setLink(cell, core_.dims().clone, DimVector::POS, dup);
  return dup;
}

void VortexStdLib::swapAxes(ViewAxisBinding &axes) {
  std::swap(axes.x_dimension, axes.y_dimension);
}

void VortexStdLib::cycleDims(ViewAxisBinding &axes, const bool forward) {
  if (forward) {
    const auto tmp   = axes.x_dimension;
    axes.x_dimension = axes.y_dimension;
    axes.y_dimension = axes.z_dimension;
    axes.z_dimension = tmp;
  } else {
    const auto tmp   = axes.z_dimension;
    axes.z_dimension = axes.y_dimension;
    axes.y_dimension = axes.x_dimension;
    axes.x_dimension = tmp;
  }
}

void VortexStdLib::applyBundle(ViewAxisBinding &axes, DimensionBundle bundle) {
  if (bundle != DimensionBundle::Custom) {
    axes = dimensionBundleAxes(bundle);
  }
}

void VortexStdLib::setView(ViewAxisBinding &axes, std::string_view dimX,
                           std::string_view dimY, std::string_view dimZ) {
  if (!dimX.empty()) {
    axes.x_dimension = std::string(dimX);
  }
  if (!dimY.empty()) {
    axes.y_dimension = std::string(dimY);
  }
  if (!dimZ.empty()) {
    axes.z_dimension = std::string(dimZ);
  }
}

std::optional<CellRef> VortexStdLib::hopHead(CellRef cursor, DimRef dim) {
  if (cursor == noCell || !core_.arena().contains(cursor) || dim == noCell) {
    return std::nullopt;
  }
  return rankTail(core_.arena(), cursor, dim, DimVector::NEG);
}

std::optional<CellRef> VortexStdLib::hopTail(CellRef cursor, DimRef dim) {
  if (cursor == noCell || !core_.arena().contains(cursor) || dim == noCell) {
    return std::nullopt;
  }
  return rankTail(core_.arena(), cursor, dim, DimVector::POS);
}

CellRef VortexStdLib::jumpHome() const noexcept { return core_.home(); }

bool VortexStdLib::exportModuleToStore(std::string_view modulePath,
                                       xanadu::Store &destStore) const {
  const auto resolved = resolve(modulePath);
  if (!resolved) {
    return false;
  }
  const CellRef mod = *resolved;
  auto parent       = destStore.allVersions().empty()
                          ? xanadu::MicroversionId{}
                          : destStore.primaryCurrentVersion();
  zigzag::PromotionBudget budget{.maxOps = 100000};
  auto promoted =
      zigzag::promote(destStore, parent, core_.arena(), mod, budget);
  if (!promoted) {
    return false;
  }
  destStore.repointCurrentVersion(promoted->version);
  return true;
}

std::expected<MicroversionId, std::string>
VortexStdLib::exportImageToStore(xanadu::Store &destStore,
                                 const std::int64_t contentVersion) const {
  const auto refuse =
      [](std::string message) -> std::expected<MicroversionId, std::string> {
    return std::unexpected(std::move(message));
  };
  const auto &arena = core_.arena();
  if (arena.base() != nullptr)
    return refuse("exportImageToStore: source arena has a base manifold");
  if (arena.liveMarks() != 0)
    return refuse("exportImageToStore: source arena has live marks");
  if (!imageManifestEnded_ || !bootstrapComplete_)
    return refuse("exportImageToStore: source image manifest is incomplete");
  if (contentVersion <= 0)
    return refuse("exportImageToStore: contentVersion must be positive");
  if (!destStore.allVersions().empty() || destStore.hasPendingMetadata())
    return refuse("exportImageToStore: destination store is not empty");
  if (arena.cellCount() >
      static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
    return refuse(
        "exportImageToStore: arena cell count exceeds promotion budget");

  const auto findRankMember =
      [&](const CellRef anchor, const DimRef dim,
          const std::string_view name) -> std::optional<CellRef> {
    std::optional<CellRef> found;
    for (const CellRef cell : zigzag::rankAfter(arena, anchor, dim)) {
      if (arena.textOf(cell) != name) continue;
      if (found) return std::nullopt;
      found = cell;
    }
    return found;
  };
  const auto requireLink =
      [&](const CellRef from, const DimRef dim,
          const std::string_view what) -> std::expected<CellRef, std::string> {
    const auto target = arena.linked(from, dim, DimVector::POS);
    if (!target || !arena.contains(*target))
      return std::unexpected("exportImageToStore: missing " +
                             std::string(what));
    return *target;
  };

  if (!arena.contains(core_.home()) || !arena.contains(core_.dims().dims) ||
      arena.textOf(core_.dims().dims) != "d.dims")
    return refuse("exportImageToStore: invalid home or d.dims genesis");
  std::vector<std::string> registryNames;
  std::unordered_set<std::string> uniqueDimensionNames;
  for (const CellRef dim :
       zigzag::rank(arena, core_.dims().dims, core_.dims().dims)) {
    const std::string name = arena.textOf(dim);
    if (name.empty() || !uniqueDimensionNames.insert(name).second)
      return refuse("exportImageToStore: malformed dimension registry");
    registryNames.push_back(name);
  }

  const auto imageKey =
      findRankMember(core_.home(), core_.dims().vars, "stdlib.image");
  if (!imageKey) {
    return refuse("exportImageToStore: missing or duplicate stdlib.image key");
  }
  const auto holderResult =
      requireLink(*imageKey, core_.dims().values, "manifest holder");
  if (!holderResult) return refuse(holderResult.error());
  const CellRef holder = *holderResult;

  static constexpr std::array<std::string_view, 8> fieldNames{
      "ops",
      "imageEpoch",
      "contentVersion",
      "generatorHead",
      "expectedScrollBytes",
      "imageOpcodeCount",
      "imageVerbCount",
      "imageOpcodeCellCount"};
  std::unordered_map<std::string, CellRef> fieldKeys;
  std::unordered_map<std::string, CellRef> fieldValues;
  for (const CellRef key :
       zigzag::rankAfter(arena, holder, core_.dims().vars)) {
    const std::string name = arena.textOf(key);
    if (fieldKeys.contains(name))
      return refuse("exportImageToStore: duplicate manifest field '" + name +
                    "'");
    fieldKeys.emplace(name, key);
    const auto value = requireLink(key, core_.dims().values, "manifest field");
    if (!value) return refuse(value.error());
    fieldValues.emplace(name, *value);
  }
  for (const std::string_view name : fieldNames) {
    if (!fieldKeys.contains(std::string(name)))
      return refuse("exportImageToStore: incomplete manifest field '" +
                    std::string(name) + "'");
  }
  if (arena.textOf(fieldValues.at("imageEpoch")) != stdlibImageEpoch() ||
      arena.valueKindOf(fieldValues.at("imageEpoch")) !=
          xanadu::ValueKind::None ||
      arena.valueKindOf(fieldValues.at("generatorHead")) !=
          xanadu::ValueKind::None ||
      arena.textOf(fieldValues.at("generatorHead")).empty())
    return refuse("exportImageToStore: invalid manifest text metadata");
  for (const std::string_view name :
       {"contentVersion", "expectedScrollBytes", "imageOpcodeCount",
        "imageVerbCount", "imageOpcodeCellCount"}) {
    if (arena.valueKindOf(fieldValues.at(std::string(name))) !=
            xanadu::ValueKind::Int64 ||
        !arena.asInt64(fieldValues.at(std::string(name))))
      return refuse("exportImageToStore: invalid integer manifest metadata");
  }
  if (arena.asInt64(fieldValues.at("imageOpcodeCount")) !=
          static_cast<std::int64_t>(stdlibImageOpcodeCount()) ||
      arena.asInt64(fieldValues.at("imageVerbCount")) !=
          static_cast<std::int64_t>(stdlibImageVerbCount()))
    return refuse("exportImageToStore: manifest ABI counts are stale");

  const auto paramsDim = core_.findDimension("d.params");
  const auto markDim   = core_.findDimension(xanadu::cellRelocationDimension);
  if (!paramsDim || !markDim)
    return refuse("exportImageToStore: missing params or relocation dimension");

  struct PositionalRef {
    CellRef member;
    CellRef target;
  };
  std::vector<PositionalRef> positionalRefs;
  std::vector<CellRef> extraRoots{core_.dims().dims, *imageKey, holder};
  for (const std::string_view name : fieldNames)
    extraRoots.push_back(fieldKeys.at(std::string(name)));
  const auto collectPositional =
      [&](const CellRef head,
          const std::string_view label) -> std::expected<void, std::string> {
    std::unordered_set<CellRef> seen;
    for (const CellRef member :
         zigzag::rankAfter(arena, head, core_.dims().step)) {
      const auto raw = arena.asInt64(member);
      if (!raw || *raw <= 0 ||
          static_cast<std::uint64_t>(*raw) >
              std::numeric_limits<CellRef>::max())
        return std::unexpected("exportImageToStore: truncated " +
                               std::string(label) + " Int64 reference");
      const CellRef target = static_cast<CellRef>(*raw);
      if (!arena.contains(member) || !arena.contains(target) ||
          !isEphemeral(target) || arena.isProxy(target))
        return std::unexpected("exportImageToStore: invalid or foreign " +
                               std::string(label) + " target");
      if (!seen.insert(member).second)
        return std::unexpected("exportImageToStore: cyclic " +
                               std::string(label) + " member rank");
      positionalRefs.push_back({.member = member, .target = target});
      extraRoots.push_back(member);
      extraRoots.push_back(target);
    }
    return {};
  };

  const CellRef opsHead = fieldValues.at("ops");
  if (const auto collected = collectPositional(opsHead, "ops"); !collected)
    return refuse(collected.error());
  // The ops rank is walked before the signature collects below append to
  // positionalRefs, so its size here is exactly the enumeration rebind sees.
  const std::size_t opsMemberCount = positionalRefs.size();
  std::unordered_set<CellRef> opcodeTargets;
  for (const auto &ref : positionalRefs) {
    if (!arena.contains(ref.target))
      return refuse("exportImageToStore: ops manifest target is missing");
    const auto kind = arena.asInt64(ref.target);
    if (!kind || !isRegistrableOpcode(*kind) ||
        !opcodeTargets.insert(ref.target).second)
      return refuse("exportImageToStore: ops manifest has an invalid or "
                    "repeated opcode target");
  }
  if (opcodeTargets.empty())
    return refuse("exportImageToStore: ops manifest is empty");
  std::unordered_set<CellRef> signatures;
  for (const CellRef module :
       zigzag::rankAfter(arena, core_.home(), core_.dims().stdlib)) {
    for (const CellRef symbol :
         zigzag::rankAfter(arena, module, core_.dims().vars)) {
      if (!requireLink(symbol, core_.dims().values, "routine entry"))
        return refuse("exportImageToStore: exported symbol has no entry");
      const auto signature = arena.linked(symbol, *paramsDim, DimVector::POS);
      if (!signature || !arena.contains(*signature) ||
          !signatures.insert(*signature).second)
        return refuse(
            "exportImageToStore: missing or aliased routine signature");
      std::unordered_map<std::string, CellRef> sides;
      for (const CellRef record :
           zigzag::rankAfter(arena, *signature, core_.dims().vars)) {
        const std::string side = arena.textOf(record);
        if ((side != "in" && side != "out") || sides.contains(side))
          return refuse("exportImageToStore: malformed routine signature");
        const auto head =
            requireLink(record, core_.dims().values, "signature member rank");
        if (!head) return refuse(head.error());
        sides.emplace(side, *head);
      }
      if (!sides.contains("in") || !sides.contains("out"))
        return refuse("exportImageToStore: incomplete routine signature");
      for (const std::string_view side : {"in", "out"}) {
        if (const auto collected =
                collectPositional(sides.at(std::string(side)), side);
            !collected)
          return refuse(collected.error());
      }
    }
  }

  struct MarkedInt64 {
    CellRef slot;
    CellRef target;
  };
  std::vector<MarkedInt64> markedInt64;
  const auto marked = xanadu::markedRelocationSlots(arena);
  std::unordered_set<CellRef> markedSet(marked.begin(), marked.end());
  for (const CellRef slot : marked) {
    const auto target = xanadu::relocationTarget(arena, slot);
    if (!target || !isEphemeral(*target) || arena.isProxy(*target))
      return refuse("exportImageToStore: marked ref has an invalid or foreign "
                    "target");
    if (!arena.holdsOwn(slot) || arena.isProxy(slot))
      return refuse("exportImageToStore: marked ref slot is not locally owned");
    extraRoots.push_back(slot);
    extraRoots.push_back(*target);
    if (arena.valueKindOf(slot) == xanadu::ValueKind::Int64) {
      if (!arena.asInt64(slot))
        return refuse("exportImageToStore: marked Int64 has truncated bits");
      markedInt64.push_back({.slot = slot, .target = *target});
    } else if (arena.valueKindOf(slot) != xanadu::ValueKind::OpHandle) {
      return refuse("exportImageToStore: relocation marker is on a non-ref "
                    "value");
    }
  }
  for (const auto &cell : arena.cells()) {
    if (arena.valueKindOf(cell.birthOp) != xanadu::ValueKind::OpHandle)
      continue;
    const auto target = arena.handleTarget(cell.birthOp);
    if (!target || !arena.contains(*target) || !isEphemeral(*target) ||
        arena.isProxy(*target) || !markedSet.contains(cell.birthOp))
      return refuse("exportImageToStore: OpHandle lacks complete relocation "
                    "coverage");
  }

  static constexpr std::array<std::string_view, 8> ownedDimensions{
      "d.values", "d.params", "d.contract", "d.spin",
      "d.step",   "d.clause", "d.grab",     xanadu::cellRelocationDimension};
  std::unordered_map<DimRef, std::array<std::unordered_set<CellRef>, 2>>
      directedOwners;
  for (const auto &cell : arena.cells()) {
    for (const auto &edge : arena.dimensionsOf(cell.birthOp)) {
      const std::string name = arena.textOf(edge.dim);
      if (name == xanadu::cellRelocationDimension && edge.pos != noCell &&
          arena.textOf(edge.pos) != xanadu::cellRelocationMarker)
        return refuse("exportImageToStore: malformed relocation marker edge");
      if (std::ranges::find(ownedDimensions, std::string_view{name}) ==
          ownedDimensions.end())
        continue;
      const std::array<CellRef, 2> targets{edge.pos, edge.neg};
      for (std::size_t dir = 0; dir < targets.size(); ++dir) {
        const CellRef target = targets[dir];
        if (target == noCell) continue;
        if (!arena.contains(target) || !isEphemeral(target) ||
            arena.isProxy(target))
          return refuse("exportImageToStore: owned edge has a foreign target");
        if (!directedOwners[edge.dim][dir].insert(target).second)
          return refuse("exportImageToStore: single-owner graph discipline "
                        "violated on " +
                        name);
      }
    }
  }

  try {
    zigzag::PromotionBudget budget{};
    budget.maxOps     = static_cast<std::uint32_t>(arena.cellCount());
    budget.wholeSpace = true;
    auto promoted     = zigzag::promote(destStore, MicroversionId{}, arena,
                                        core_.home(), budget, extraRoots);
    if (!promoted)
      return refuse("exportImageToStore: whole-space promotion refused");
    if (promoted->arena.size() != promoted->cells.size())
      return refuse("exportImageToStore: promotion mapping lengths differ");

    std::unordered_map<CellRef, CellRef> mapped;
    mapped.reserve(promoted->arena.size());
    for (std::size_t i = 0; i < promoted->arena.size(); ++i) {
      const CellRef source = promoted->arena[i];
      const CellRef target = promoted->cells[i];
      if (!arena.contains(source) || !arena.holdsOwn(source) ||
          arena.isProxy(source) || !isEphemeral(source) || target == noCell ||
          isEphemeral(target) || !mapped.emplace(source, target).second)
        return refuse("exportImageToStore: invalid or duplicate promotion "
                      "mapping");
    }
    const auto mappedRef = [&](const CellRef source,
                               const std::string_view label)
        -> std::expected<CellRef, std::string> {
      const auto found = mapped.find(source);
      if (found == mapped.end())
        return std::unexpected("exportImageToStore: unmapped " +
                               std::string(label) + " target");
      return found->second;
    };
    std::unordered_map<CellRef, CellRef> restates;
    std::vector<std::pair<CellRef, CellRef>> restateOrder;
    const auto addRestate =
        [&](const CellRef member, const CellRef target,
            const std::string_view label) -> std::expected<void, std::string> {
      if (!mappedRef(member, label))
        return std::unexpected("exportImageToStore: unmapped " +
                               std::string(label) + " ref slot");
      const auto mappedTarget = mappedRef(target, label);
      if (!mappedTarget) return std::unexpected(mappedTarget.error());
      const auto [it, inserted] = restates.emplace(member, *mappedTarget);
      if (!inserted && it->second != *mappedTarget)
        return std::unexpected("exportImageToStore: conflicting ref restates");
      if (inserted) restateOrder.emplace_back(member, *mappedTarget);
      return {};
    };
    for (const auto &ref : markedInt64) {
      if (const auto result = addRestate(ref.slot, ref.target, "marked Int64");
          !result)
        return refuse(result.error());
    }
    for (const auto &ref : positionalRefs) {
      if (const auto result =
              addRestate(ref.member, ref.target, "positional record");
          !result)
        return refuse(result.error());
    }
    for (const CellRef ref : marked) {
      if (arena.valueKindOf(ref) != xanadu::ValueKind::OpHandle) continue;
      const auto target = xanadu::relocationTarget(arena, ref);
      if (!mappedRef(ref, "OpHandle") || !target ||
          !mappedRef(*target, "OpHandle"))
        return refuse("exportImageToStore: unmapped marked OpHandle target");
    }
    for (const auto &ref : marked) {
      if (arena.valueKindOf(ref) == xanadu::ValueKind::OpHandle) {
        const auto target = xanadu::relocationTarget(arena, ref);
        if (!target || !mappedRef(*target, "OpHandle"))
          return refuse("exportImageToStore: unmapped marked OpHandle target");
      }
    }
    for (const CellRef value : fieldValues | std::views::values) {
      if (!mappedRef(value, "manifest value"))
        return refuse("exportImageToStore: unmapped manifest value");
    }
    if (!mappedRef(*imageKey, "manifest key") ||
        !mappedRef(holder, "manifest holder"))
      return refuse("exportImageToStore: unmapped manifest name");
    for (const std::string_view name : fieldNames) {
      if (!mappedRef(fieldKeys.at(std::string(name)), "manifest field key"))
        return refuse("exportImageToStore: unmapped manifest field name");
    }

    if (destStore.opCount() == 0 ||
        destStore.opCount() > std::numeric_limits<std::uint32_t>::max())
      return refuse("exportImageToStore: promoted store has no physical head");
    const auto physicalHeadIndex =
        static_cast<std::uint32_t>(destStore.opCount());
    if (destStore.segmentedOps().idOf(physicalHeadIndex) != promoted->version)
      return refuse("exportImageToStore: promotion did not end at its physical "
                    "head");

    MicroversionId version = promoted->version;
    for (const auto &[member, target] : restateOrder) {
      version = destStore.setValue(
          version, mapped.at(member), xanadu::PrimediaSpan{},
          xanadu::ValueKind::Int64, static_cast<std::uint64_t>(target));
    }
    if (destStore.opCount() == 0 ||
        destStore.opCount() > std::numeric_limits<std::uint32_t>::max() ||
        destStore.segmentedOps().idOf(
            static_cast<std::uint32_t>(destStore.opCount())) != version)
      return refuse("exportImageToStore: ref restates did not end at the "
                    "physical head");

    MicroversionId finalHead = version;
    constexpr std::size_t trailingOps =
        7; // One SetValue per mutable manifest field.
    for (std::size_t i = 0; i < trailingOps; ++i) finalHead = finalHead.next();
    const std::string epochText        = stdlibImageEpoch();
    const std::string headText         = finalHead.str();
    const std::uint64_t oldScrollBytes = destStore.userPermascroll().size();
    const std::uint64_t maxScrollBytes =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    const auto epochBytes = static_cast<std::uint64_t>(epochText.size());
    const auto headBytes  = static_cast<std::uint64_t>(headText.size());
    if (oldScrollBytes > maxScrollBytes ||
        epochBytes > maxScrollBytes - oldScrollBytes ||
        headBytes > maxScrollBytes - oldScrollBytes - epochBytes)
      return refuse("exportImageToStore: final permascroll size exceeds Int64");
    const auto epochSpan =
        xanadu::requireSpoolWrite(destStore.userPermascroll().append(epochText),
                                  "append stdlib image epoch");
    const auto headSpan =
        xanadu::requireSpoolWrite(destStore.userPermascroll().append(headText),
                                  "append stdlib generator head");
    const std::uint64_t scrollBytes = destStore.userPermascroll().size();
    if (scrollBytes != oldScrollBytes + epochBytes + headBytes)
      return refuse("exportImageToStore: appended text spans do not match "
                    "permascroll size");

    const auto writeBits = [&](const std::string_view name,
                               const std::int64_t value) {
      version = destStore.setValue(
          version, mapped.at(fieldValues.at(std::string(name))),
          xanadu::PrimediaSpan{}, xanadu::ValueKind::Int64,
          static_cast<std::uint64_t>(value));
    };
    version =
        destStore.setValue(version, mapped.at(fieldValues.at("imageEpoch")),
                           epochSpan, xanadu::ValueKind::None, 0);
    writeBits("contentVersion", contentVersion);
    writeBits("imageOpcodeCount",
              static_cast<std::int64_t>(stdlibImageOpcodeCount()));
    writeBits("imageVerbCount",
              static_cast<std::int64_t>(stdlibImageVerbCount()));
    writeBits("imageOpcodeCellCount",
              static_cast<std::int64_t>(opsMemberCount));
    version =
        destStore.setValue(version, mapped.at(fieldValues.at("generatorHead")),
                           headSpan, xanadu::ValueKind::None, 0);
    writeBits("expectedScrollBytes", static_cast<std::int64_t>(scrollBytes));
    if (version != finalHead)
      return refuse("exportImageToStore: trailing manifest head prediction "
                    "mismatch");

    if (destStore.opCount() == 0 ||
        destStore.opCount() > std::numeric_limits<std::uint32_t>::max() ||
        destStore.segmentedOps().idOf(
            static_cast<std::uint32_t>(destStore.opCount())) != finalHead)
      return refuse("exportImageToStore: final head is not the physical head");
    auto folded = destStore.rebuildManifold(finalHead);
    if (folded.refusedOps() != 0)
      return refuse("exportImageToStore: final image fold refused operations");
    if (!folded.home() || !folded.dimsDimension() ||
        folded.cells().size() < 2 ||
        folded.cells()[0].birthOp != *folded.home() ||
        folded.cells()[1].birthOp != *folded.dimsDimension())
      return refuse(
          "exportImageToStore: final image has invalid genesis order");
    for (const auto &name : registryNames) {
      if (!folded.dimensionNamed(name, destStore))
        return refuse(
            "exportImageToStore: final dimension registry is missing '" +
            std::string(name) + "'");
    }
    for (const auto &ref : markedInt64) {
      const CellRef slot   = mapped.at(ref.slot);
      const CellRef target = mapped.at(ref.target);
      if (folded.asInt64(slot) != static_cast<std::int64_t>(target) ||
          !folded.contains(target) || isEphemeral(target))
        return refuse("exportImageToStore: marked Int64 relocation did not "
                      "survive the fold");
    }
    for (const CellRef ref : marked) {
      if (arena.valueKindOf(ref) != xanadu::ValueKind::OpHandle) continue;
      const auto sourceTarget = xanadu::relocationTarget(arena, ref);
      if (!sourceTarget)
        return refuse("exportImageToStore: marked OpHandle target disappeared");
      const CellRef target = mapped.at(*sourceTarget);
      if (folded.handleTarget(mapped.at(ref)) != target ||
          !folded.contains(target) || isEphemeral(target))
        return refuse("exportImageToStore: promoted OpHandle relocation did "
                      "not survive the fold");
    }
    for (const auto &ref : positionalRefs) {
      const CellRef target = mapped.at(ref.target);
      if (folded.asInt64(mapped.at(ref.member)) !=
              static_cast<std::int64_t>(target) ||
          !folded.contains(target) || isEphemeral(target))
        return refuse("exportImageToStore: positional relocation did not "
                      "survive the fold");
    }
    if (folded.textOf(mapped.at(fieldValues.at("imageEpoch")), destStore) !=
            stdlibImageEpoch() ||
        folded.textOf(mapped.at(fieldValues.at("generatorHead")), destStore) !=
            finalHead.str() ||
        folded.asInt64(mapped.at(fieldValues.at("contentVersion"))) !=
            contentVersion ||
        folded.asInt64(mapped.at(fieldValues.at("expectedScrollBytes"))) !=
            static_cast<std::int64_t>(destStore.userPermascroll().size()) ||
        folded.asInt64(mapped.at(fieldValues.at("imageOpcodeCount"))) !=
            static_cast<std::int64_t>(stdlibImageOpcodeCount()) ||
        folded.asInt64(mapped.at(fieldValues.at("imageVerbCount"))) !=
            static_cast<std::int64_t>(stdlibImageVerbCount()) ||
        folded.asInt64(mapped.at(fieldValues.at("imageOpcodeCellCount"))) !=
            static_cast<std::int64_t>(opsMemberCount))
      return refuse("exportImageToStore: finalized manifest does not match "
                    "the image");
    return finalHead;
  } catch (const std::exception &error) {
    return refuse("exportImageToStore: " + std::string(error.what()));
  }
}

bool VortexStdLib::exportStandardLibraryToStore(
    xanadu::Store &destStore) const {
  return exportImageToStore(destStore).has_value();
}

std::optional<CellRef>
VortexStdLib::importModuleFromStore(const xanadu::Store &srcStore) {
  auto ver = srcStore.allVersions().empty() ? xanadu::MicroversionId{}
                                            : srcStore.primaryCurrentVersion();
  auto srcManifold = srcStore.rebuildManifold(ver);
  if (srcManifold.cellCount() == 0) {
    return std::nullopt;
  }

  std::unordered_map<CellRef, CellRef> cellMapping;
  for (const auto &slot : srcManifold.cells()) {
    CellRef srcRef = slot.birthOp;
    if (srcRef == noCell) {
      continue;
    }
    std::string text = srcManifold.textOf(srcRef, srcStore);
    CellRef dstRef   = core_.arena().makeCell(text);
    if (slot.valueKind != 0) {
      zigzag::expectWritten(core_.arena().setValueBits(
          dstRef, static_cast<xanadu::ValueKind>(slot.valueKind),
          slot.valueBits));
    }
    cellMapping[srcRef] = dstRef;
  }

  for (const auto &slot : srcManifold.cells()) {
    CellRef srcRef = slot.birthOp;
    if (!cellMapping.contains(srcRef)) {
      continue;
    }
    CellRef dstRef = cellMapping[srcRef];
    for (const auto &link : srcManifold.dimensionsOf(srcRef)) {
      if (!cellMapping.contains(link.dim)) {
        continue;
      }
      DimRef dstDim = cellMapping[link.dim];
      if (link.pos != noCell && cellMapping.contains(link.pos)) {
        zigzag::expectWritten(core_.arena().link(dstRef, dstDim, DimVector::POS,
                                                 cellMapping[link.pos]));
      }
      if (link.neg != noCell && cellMapping.contains(link.neg)) {
        zigzag::expectWritten(core_.arena().link(dstRef, dstDim, DimVector::NEG,
                                                 cellMapping[link.neg]));
      }
    }
  }

  std::optional<CellRef> firstModuleCell;
  for (const auto &[srcRef, dstRef] : cellMapping) {
    std::string text = core_.arena().textOf(dstRef);
    if (text.starts_with("std:") && !text.contains('/')) {
      if (!firstModuleCell) {
        firstModuleCell = dstRef;
      }
      CellRef tail = core_.home();
      auto next =
          core_.arena().linked(tail, core_.dims().stdlib, DimVector::POS);
      while (next) {
        tail = *next;
        if (tail == dstRef) {
          break;
        }
        next = core_.arena().linked(tail, core_.dims().stdlib, DimVector::POS);
      }
      if (tail != dstRef) {
        zigzag::expectWritten(core_.arena().link(tail, core_.dims().stdlib,
                                                 DimVector::POS, dstRef));
      }
    }
  }
  if (firstModuleCell) {
    return firstModuleCell;
  }
  if (cellMapping.empty()) {
    return std::nullopt;
  }
  return cellMapping.begin()->second;
}

CellRef VortexStdLib::bridgeDocText(const xanadu::Store &store) {
  auto ver        = store.allVersions().empty() ? xanadu::MicroversionId{}
                                                : store.primaryCurrentVersion();
  std::string txt = store.textOf(ver);
  return core_.arena().makeCell(txt);
}

CellRef VortexStdLib::bridgeStoreVersion(const xanadu::Store &store) {
  auto ver = store.allVersions().empty() ? xanadu::MicroversionId{}
                                         : store.primaryCurrentVersion();
  return core_.arena().makeCell(ver.str());
}

bool VortexStdLib::bridgeCellToDoc(xanadu::Store &store, CellRef cell,
                                   std::uint32_t docOffset) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return false;
  }
  std::string text = core_.arena().textOf(cell);
  auto parent = store.allVersions().empty() ? xanadu::MicroversionId{}
                                            : store.primaryCurrentVersion();
  auto newVer = store.insert(parent, docOffset, text);
  store.repointCurrentVersion(newVer);
  return true;
}

CellRef VortexStdLib::bridgeDocToCell(xanadu::Store &store,
                                      std::uint32_t docOffset,
                                      std::uint32_t length) {
  auto ver = store.allVersions().empty() ? xanadu::MicroversionId{}
                                         : store.primaryCurrentVersion();
  std::string docText = store.textOf(ver);
  if (docOffset >= docText.size()) {
    return core_.arena().makeCell("");
  }
  std::string sub = docText.substr(docOffset, length);
  return core_.arena().makeCell(sub);
}

std::optional<xanadu::TranscopyrightDescriptor> VortexStdLib::bridgeCellRoyalty(
    const xanadu::ZigzagPresentationSurface &surface, const CellRef cell) {
  return surface.cellRoyalty(cell);
}

bool VortexStdLib::bridgeCellUnlock(xanadu::ZigzagPresentationSurface &surface,
                                    const CellRef cell) {
  return surface.unlockCell(cell);
}

void VortexStdLib::buildXuzzModule(CellRef mod) {
  constexpr std::pair<std::string_view, std::string_view> kXuzzActions[] = {
      {"quit", "#XUZZ_QUIT"},
      {"save", "#XUZZ_SAVE"},
      {"close", "#XUZZ_CLOSE"},
      {"next_doc", "#XUZZ_NEXT_DOC"},
      {"prev_doc", "#XUZZ_PREV_DOC"},
      {"doc_1", "#XUZZ_DOC_1"},
      {"doc_2", "#XUZZ_DOC_2"},
      {"doc_3", "#XUZZ_DOC_3"},
      {"doc_4", "#XUZZ_DOC_4"},
      {"doc_5", "#XUZZ_DOC_5"},
      {"doc_6", "#XUZZ_DOC_6"},
      {"doc_7", "#XUZZ_DOC_7"},
      {"doc_8", "#XUZZ_DOC_8"},
      {"doc_9", "#XUZZ_DOC_9"},
      {"back", "#XUZZ_BACK"},
      {"new_doc", "#XUZZ_NEW_DOC"},
      {"forward", "#XUZZ_FORWARD"},
      {"open_doc", "#XUZZ_OPEN_DOC"},
      {"close_doc", "#XUZZ_CLOSE_DOC"},
      {"onion_skin", "#XUZZ_ONION_SKIN"},
      {"pouch_toggle", "#XUZZ_POUCH_TOGGLE"},
      {"pouch_toggle_f2", "#XUZZ_POUCH_TOGGLE_F2"},
      {"telescope_toggle", "#XUZZ_TELESCOPE_TOGGLE"},
      {"telescope_toggle_f3", "#XUZZ_TELESCOPE_TOGGLE_F3"},
      {"tension_physics_toggle", "#XUZZ_TENSION_PHYSICS_TOGGLE"},
      {"unlock_transcopyright", "#XUZZ_UNLOCK_TRANSCOPYRIGHT"},
      {"unlock_transcopyright_f5", "#XUZZ_UNLOCK_TRANSCOPYRIGHT_F5"},
      {"unlock_transcopyright_ctrl_u", "#XUZZ_UNLOCK_TRANSCOPYRIGHT_CTRL_U"},
      {"scrub_forward", "#XUZZ_SCRUB_FORWARD"},
      {"scrub_backward", "#XUZZ_SCRUB_BACKWARD"},
      {"transclude", "#XUZZ_TRANSCLUDE"},
      {"xanalink", "#XUZZ_XANALINK"},
      {"cancel_link", "#XUZZ_CANCEL_LINK"},
      {"beams", "#XUZZ_BEAMS"},
      {"sworph", "#XUZZ_SWORPH"},
      {"publish", "#XUZZ_PUBLISH"},
      {"history", "#XUZZ_HISTORY"},
      {"delete", "#XUZZ_DELETE"},
      {"page_break", "#XUZZ_PAGE_BREAK"},
      {"hypertime_map", "#XUZZ_HYPERTIME_MAP"},
      {"map", "#XUZZ_MAP"},
      {"scrub_back", "#XUZZ_SCRUB_BACK"},
      {"radial_menu", "#XUZZ_RADIAL_MENU"},
  };

  for (const auto &[name, opcode] : kXuzzActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }
}

void VortexStdLib::buildXuduModule(CellRef mod) {
  constexpr std::pair<std::string_view, std::string_view> kXuduActions[] = {
      {"quit", "#XUDU_QUIT"},
      {"save", "#XUDU_SAVE"},
      {"close", "#XUDU_CLOSE"},
      {"next_doc", "#XUDU_NEXT_DOC"},
      {"prev_doc", "#XUDU_PREV_DOC"},
      {"doc_1", "#XUDU_DOC_1"},
      {"doc_2", "#XUDU_DOC_2"},
      {"doc_3", "#XUDU_DOC_3"},
      {"doc_4", "#XUDU_DOC_4"},
      {"doc_5", "#XUDU_DOC_5"},
      {"doc_6", "#XUDU_DOC_6"},
      {"doc_7", "#XUDU_DOC_7"},
      {"doc_8", "#XUDU_DOC_8"},
      {"doc_9", "#XUDU_DOC_9"},
      {"back", "#XUDU_BACK"},
      {"new_doc", "#XUDU_NEW_DOC"},
      {"forward", "#XUDU_FORWARD"},
      {"open_doc", "#XUDU_OPEN_DOC"},
      {"close_doc", "#XUDU_CLOSE_DOC"},
      {"onion_skin", "#XUDU_ONION_SKIN"},
      {"pouch_toggle", "#XUDU_POUCH_TOGGLE"},
      {"pouch_toggle_f2", "#XUDU_POUCH_TOGGLE_F2"},
      {"telescope_toggle", "#XUDU_TELESCOPE_TOGGLE"},
      {"telescope_toggle_f3", "#XUDU_TELESCOPE_TOGGLE_F3"},
      {"tension_physics_toggle", "#XUDU_TENSION_PHYSICS_TOGGLE"},
      {"unlock_transcopyright", "#XUDU_UNLOCK_TRANSCOPYRIGHT"},
      {"unlock_transcopyright_f5", "#XUDU_UNLOCK_TRANSCOPYRIGHT_F5"},
      {"unlock_transcopyright_ctrl_u", "#XUDU_UNLOCK_TRANSCOPYRIGHT_CTRL_U"},
      {"scrub_forward", "#XUDU_SCRUB_FORWARD"},
      {"scrub_backward", "#XUDU_SCRUB_BACKWARD"},
      {"transclude", "#XUDU_TRANSCLUDE"},
      {"xanalink", "#XUDU_XANALINK"},
      {"cancel_link", "#XUDU_CANCEL_LINK"},
      {"beams", "#XUDU_BEAMS"},
      {"sworph", "#XUDU_SWORPH"},
      {"publish", "#XUDU_PUBLISH"},
      {"history", "#XUDU_HISTORY"},
      {"delete", "#XUDU_DELETE"},
      {"page_break", "#XUDU_PAGE_BREAK"},
      {"hypertime_map", "#XUDU_HYPERTIME_MAP"},
      {"map", "#XUDU_MAP"},
      {"scrub_back", "#XUDU_SCRUB_BACK"},
      {"radial_menu", "#XUDU_RADIAL_MENU"},
  };

  for (const auto &[name, opcode] : kXuduActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  }
}

// -- Module 10: std:zigzag (additions) ---------------------------------------
std::optional<CellRef> VortexStdLib::zzMakeCell(std::string_view text) {
  return core_.arena().makeCell(text);
}

std::optional<std::string> VortexStdLib::zzTextOf(CellRef cell) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return std::nullopt;
  }
  return core_.arena().textOf(cell);
}

bool VortexStdLib::zzSetText(CellRef cell, std::string_view text) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return false;
  }
  return core_.arena().setText(cell, text).has_value();
}

bool VortexStdLib::zzSetValue(CellRef cell, const CellValue &val) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return false;
  }
  return core_.writeValue(cell, 0, std::nullopt, val).has_value();
}

std::optional<DimRef> VortexStdLib::zzResolveDim(std::string_view name) {
  if (core_.dims().dims == noCell ||
      !core_.arena().contains(core_.dims().dims)) {
    return std::nullopt;
  }
  std::string target(name);
  std::string dotted = name.starts_with("d.") ? target : "d." + target;
  for (const CellRef dimCell :
       zigzag::rank(core_.arena(), core_.dims().dims, core_.dims().dims)) {
    const std::string text = core_.arena().textOf(dimCell);
    if (text == target || text == dotted) {
      return dimCell;
    }
  }
  return std::nullopt;
}

std::optional<std::string>
VortexStdLib::zzPromote(CellRef root, std::optional<std::size_t> maxOps) {
  if (!boundStore_) {
    return std::nullopt;
  }
  std::vector<CellRef> extraRoots;
  if (core_.dims().dims != noCell) {
    extraRoots.push_back(core_.dims().dims);
  }
  if (root != noCell) {
    if (const auto relocDim = zzResolveDim("mesh.relocation")) {
      if (const auto target =
              core_.arena().linked(root, *relocDim, DimVector::POS)) {
        extraRoots.push_back(*target);
      }
    }
  }
  // P39: a marked Int64 payload names its referent in scalar bits the
  // edge walk cannot follow — without the harvest the referent never
  // mints a twin and the post-promotion restate has nothing to name.
  // Scoped to this promote's discovery walk: an arena-wide sweep would
  // also seed stdlib-internal refCells this promote never named.
  for (const auto target :
       xanadu::harvestRelocationTargetsFor(core_.arena(), root)) {
    extraRoots.push_back(target);
  }
  const auto shadows = core_.arena().shadowOrder();
  extraRoots.insert(extraRoots.end(), shadows.begin(), shadows.end());

  zigzag::PromotionBudget budget{};
  if (maxOps) {
    budget.maxOps = *maxOps;
  }

  auto promoted =
      zigzag::promote(*boundStore_, boundStore_->primaryCurrentVersion(),
                      core_.arena(), root, budget, extraRoots);
  if (!promoted) {
    return std::nullopt;
  }
  // The generic marked-slot tail restates Int64 payloads at their
  // persistent twins; repoint only after every restate has landed, so
  // the current version names the physical head they wrote.
  promoted->version = xanadu::restateMarkedSlots(
      *boundStore_, promoted->version, core_.arena(), *promoted);
  boundStore_->repointCurrentVersion(promoted->version);
  return promoted->version.str();
}

// -- Module 11: std:env -------------------------------------------------------
std::optional<CellRef> VortexStdLib::envArgs() {
  if (cliArgs_.empty()) {
    return std::nullopt;
  }
  std::vector<CellValue> vals;
  vals.reserve(cliArgs_.size());
  for (const auto &arg : cliArgs_) {
    vals.emplace_back(arg);
  }
  return createList(vals, core_.dims().step);
}

std::optional<std::string> VortexStdLib::envGetVar(std::string_view key) {
  const std::string keyStr(key);
  const char *val = std::getenv(keyStr.c_str());
  if (!val) {
    return std::nullopt;
  }
  return std::string(val);
}

void VortexStdLib::buildEnvModule(CellRef mod) {
  // args: -> listHead (#ENV_ARGS)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#ENV_ARGS");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "args", op);
  }
  // get_var: key -> val (#ENV_GET_VAR)
  {
    CellRef key = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#ENV_GET_VAR");
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {key}, .outputParams = {out}};
    exportSymbol(mod, "get_var", op);
  }
}

// -- Module 12: std:io --------------------------------------------------------
std::optional<std::string> VortexStdLib::ioReadFile(std::string_view path) {
  constexpr std::size_t kMaxInputBytes = 67108864; // 64 MiB
  std::ifstream file(std::string(path), std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    return std::nullopt;
  }
  const auto size = file.tellg();
  if (size < 0 || static_cast<std::size_t>(size) > kMaxInputBytes) {
    return std::nullopt;
  }
  core_.arena().consumeWork(static_cast<std::size_t>(size));
  file.seekg(0, std::ios::beg);
  std::string content(static_cast<std::size_t>(size), '\0');
  if (size > 0 && !file.read(content.data(), size)) {
    return std::nullopt;
  }
  return content;
}

std::optional<std::string> VortexStdLib::ioReadStdin() {
  constexpr std::size_t kMaxInputBytes = 67108864; // 64 MiB
  std::string result;
  constexpr std::size_t kChunkSize = 65536;
  std::vector<char> buffer(kChunkSize);
  while (std::cin.good()) {
    std::cin.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const auto count = std::cin.gcount();
    if (count <= 0) break;
    if (result.size() + static_cast<std::size_t>(count) > kMaxInputBytes) {
      return std::nullopt;
    }
    core_.arena().consumeWork(static_cast<std::size_t>(count));
    result.append(buffer.data(), static_cast<std::size_t>(count));
  }
  return result;
}

void VortexStdLib::ioPrint(std::string_view text) {
  std::cout << text << std::flush;
}

void VortexStdLib::ioEprint(std::string_view text) {
  std::cerr << text << std::flush;
}

void VortexStdLib::buildIoModule(CellRef mod) {
  // read_file: path -> content (#IO_READ_FILE)
  {
    CellRef path = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_READ_FILE");
    core_.bindInput(op, path);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {path}, .outputParams = {out}};
    exportSymbol(mod, "read_file", op);
  }
  // read_stdin: -> content (#IO_READ_STDIN)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#IO_READ_STDIN");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "read_stdin", op);
  }
  // print: text -> (#IO_PRINT)
  {
    CellRef text = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_PRINT");
    core_.bindInput(op, text);
    routineBindings_[op] = {.inputParams = {text}, .outputParams = {}};
    exportSymbol(mod, "print", op);
  }
  // eprint: text -> (#IO_EPRINT)
  {
    CellRef text = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_EPRINT");
    core_.bindInput(op, text);
    routineBindings_[op] = {.inputParams = {text}, .outputParams = {}};
    exportSymbol(mod, "eprint", op);
  }
}

// -- Module 13: std:map (builder) ---------------------------------------------
void VortexStdLib::buildMapModule(CellRef mod) {
  // create: -> mapRoot (#MAP_CREATE)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_CREATE");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, "create", op);
  }
  // set: mapRoot, key, val, marks -> mapRoot (#MAP_SET)
  {
    CellRef root  = core_.arena().makeCell();
    CellRef key   = core_.arena().makeCell();
    CellRef val   = core_.arena().makeCell();
    CellRef marks = core_.arena().makeCell();
    CellRef out   = core_.arena().makeCell();
    CellRef op    = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_SET");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindInput(op, val);
    core_.bindInput(op, marks);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {root, key, val, marks},
                            .outputParams = {out}};
    exportSymbol(mod, "set", op);
  }
  // get: mapRoot, key -> val (#MAP_GET)
  {
    CellRef root = core_.arena().makeCell();
    CellRef key  = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_GET");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root, key}, .outputParams = {out}};
    exportSymbol(mod, "get", op);
  }
  // has: mapRoot, key -> bool (#MAP_HAS)
  {
    CellRef root = core_.arena().makeCell();
    CellRef key  = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_HAS");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root, key}, .outputParams = {out}};
    exportSymbol(mod, "has", op);
  }
  // keys: mapRoot -> listHead (#MAP_KEYS)
  {
    CellRef root = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_KEYS");
    core_.bindInput(op, root);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root}, .outputParams = {out}};
    exportSymbol(mod, "keys", op);
  }
  // len: mapRoot -> count (#MAP_LEN)
  {
    CellRef root = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_LEN");
    core_.bindInput(op, root);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root}, .outputParams = {out}};
    exportSymbol(mod, "len", op);
  }
}

// -- Module 14: std:hypertime -------------------------------------------------
namespace {
std::optional<MicroversionId> tryParseMv(std::string_view text) {
  try {
    // Cells carry the canonical "@…" surface form (sigil + str()); the bare
    // str() path is what MicroversionId::parse reads, so drop the sigil.
    // Op outputs already return bare str(), so this is a no-op for them.
    if (!text.empty() && text.front() == '@') text.remove_prefix(1);
    if (text.empty()) return std::nullopt;
    return MicroversionId::parse(text);
  } catch (...) {
    return std::nullopt;
  }
}
} // namespace

std::optional<MicroversionId>
VortexStdLib::resolveMvArg(std::string_view text) {
  // "@HEAD"/"@head" names the bound store's primary current version — a
  // dynamic value only resolvable with a store, unlike the literal "@…"
  // paths tryParseMv decodes. Everything else falls through to the parse.
  std::string_view bare = text;
  if (!bare.empty() && bare.front() == '@') bare.remove_prefix(1);
  if (bare == "HEAD" || bare == "head") {
    if (!boundStore_) return std::nullopt;
    return boundStore_->primaryCurrentVersion();
  }
  return tryParseMv(text);
}

std::optional<std::int64_t> VortexStdLib::hyperCmp(std::string_view a,
                                                   std::string_view b) {
  const auto mvA = resolveMvArg(a);
  const auto mvB = resolveMvArg(b);
  if (!mvA || !mvB) return std::nullopt;
  // operator<=> orders segment-wise (branch ordinal, then number, then
  // length) — NOT the lexical order of the "@…" str() cells, which inverts
  // on bijective-base-26 branch letters and unpadded segment numbers.
  const auto ord = *mvA <=> *mvB;
  if (ord < 0) return std::int64_t{-1};
  if (ord > 0) return std::int64_t{1};
  return std::int64_t{0};
}

std::optional<std::string> VortexStdLib::hyperLca(std::string_view a,
                                                  std::string_view b) {
  const auto mvA = resolveMvArg(a);
  const auto mvB = resolveMvArg(b);
  if (!mvA || !mvB) return std::nullopt;

  // Store-validated only: a MicroversionId is a name, and name-prefix
  // approximations fabricate ancestry for foreign-store versions — unsafe
  // for swarm MicroVersion exchange. No bound store or a non-member input
  // is `none`, never a guess.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opA = boundStore_->segmentedOps().indexOf(*mvA);
  const auto opB = boundStore_->segmentedOps().indexOf(*mvB);
  if (!opA || !opB) return std::nullopt;
  if (const auto lcaIdx =
          boundStore_->chronofilade()->lowestCommonAncestor(*opA, *opB)) {
    if (const auto mvLca = boundStore_->segmentedOps().idOf(*lcaIdx)) {
      return mvLca->str();
    }
  }
  return std::nullopt;
}

std::vector<std::string> VortexStdLib::hyperPath(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv || mv->isZero()) return {};
  const auto p = mv->path();
  std::vector<std::string> result;
  result.reserve(p.size());
  for (const auto &item : p) {
    result.push_back(item.str());
  }
  return result;
}

bool VortexStdLib::hyperIsAncestorOf(std::string_view a, std::string_view d) {
  const auto mvA = resolveMvArg(a);
  const auto mvD = resolveMvArg(d);
  if (!mvA || !mvD) return false;
  return mvA->isAncestorOf(*mvD);
}

std::optional<std::int64_t> VortexStdLib::hyperDepth(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;

  // Chronofilade depth is store topology, not name arithmetic — a
  // well-formed name absent from the bound store has no depth here.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opIdx = boundStore_->segmentedOps().indexOf(*mv);
  if (!opIdx) return std::nullopt;
  if (const auto d = boundStore_->chronofilade()->depth(*opIdx)) {
    return static_cast<std::int64_t>(*d);
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::hyperJumpAncestor(std::string_view v,
                                                           std::int64_t steps) {
  const auto mv = resolveMvArg(v);
  if (!mv || steps < 0) return std::nullopt;

  // Same store-membership rule as hyperLca/hyperDepth: jumping ancestors
  // of a non-member name would fabricate a lineage the store never had.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opIdx = boundStore_->segmentedOps().indexOf(*mv);
  if (!opIdx) return std::nullopt;
  if (const auto ancIdx = boundStore_->chronofilade()->jumpAncestor(
          *opIdx, static_cast<std::size_t>(steps))) {
    if (const auto ancId = boundStore_->segmentedOps().idOf(*ancIdx)) {
      return ancId->str();
    }
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::hyperParent(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->parent().str();
}

std::optional<std::string> VortexStdLib::hyperNext(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->next().str();
}

std::optional<std::vector<std::string>>
VortexStdLib::hyperChildren(std::string_view v) {
  const auto mv = resolveMvArg(v);
  // nullopt surfaces "no bound store / non-member" as `none`, distinct
  // from a membered version that simply has no children (empty list).
  // Store::children probes derived names, so the parent itself must be
  // verified first — a foreign-store name could collide with real ones.
  if (!boundStore_ || !mv ||
      !boundStore_->segmentedOps().contains(*mv)) {
    return std::nullopt;
  }
  const auto kids = boundStore_->children(*mv);
  std::vector<std::string> result;
  result.reserve(kids.size());
  for (const auto &kid : kids) {
    result.push_back(kid.str());
  }
  return result;
}

std::optional<std::string> VortexStdLib::hyperBranch(std::string_view v,
                                                     std::int64_t ordinal) {
  const auto mv = resolveMvArg(v);
  if (!mv || ordinal <= 0) return std::nullopt;
  return mv->branch(static_cast<std::uint32_t>(ordinal)).str();
}

std::string VortexStdLib::hyperBranchLetters(std::int64_t ordinal) {
  if (ordinal <= 0) return "";
  return MicroversionId::branchLetters(static_cast<std::uint32_t>(ordinal));
}

std::optional<std::string> VortexStdLib::hyperLatest() {
  if (!boundStore_) return std::nullopt;
  return boundStore_->latest().str();
}

std::optional<std::string> VortexStdLib::hyperHead() {
  if (!boundStore_) return std::nullopt;
  return boundStore_->primaryCurrentVersion().str();
}

std::vector<std::string> VortexStdLib::hyperHeads() {
  if (!boundStore_) return {};
  const auto heads = boundStore_->currentVersions();
  std::vector<std::string> result;
  result.reserve(heads.size());
  for (const auto &h : heads) {
    result.push_back(h.str());
  }
  return result;
}

bool VortexStdLib::hyperRepointHead(std::string_view v) {
  if (!boundStore_) return false;
  const auto mv = resolveMvArg(v);
  if (!mv) return false;
  boundStore_->repointCurrentVersion(*mv);
  return true;
}

std::optional<std::string> VortexStdLib::hyperToStr(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->str();
}

std::optional<std::string> VortexStdLib::hyperParse(std::string_view s) {
  const auto mv = resolveMvArg(s);
  if (!mv) return std::nullopt;
  return mv->str();
}

void VortexStdLib::buildHypertimeModule(CellRef mod) {
  const auto reg1 = [&](std::string_view name, std::string_view opcode) {
    CellRef in0 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindInput(op, in0);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  };
  const auto reg2 = [&](std::string_view name, std::string_view opcode) {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  };
  const auto reg0 = [&](std::string_view name, std::string_view opcode) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportSymbol(mod, name, op);
  };

  reg2("lca", "#HYPER_LCA");
  reg1("path", "#HYPER_PATH");
  reg2("is_ancestor_of", "#HYPER_IS_ANCESTOR_OF");
  reg1("depth", "#HYPER_DEPTH");
  reg2("jump_ancestor", "#HYPER_JUMP_ANCESTOR");
  reg1("parent", "#HYPER_PARENT");
  reg1("next", "#HYPER_NEXT");
  reg1("children", "#HYPER_CHILDREN");
  reg2("branch", "#HYPER_BRANCH");
  reg1("branch_letters", "#HYPER_BRANCH_LETTERS");
  reg0("latest", "#HYPER_LATEST");
  reg0("head", "#HYPER_HEAD");
  reg0("heads", "#HYPER_HEADS");
  reg1("repoint_head", "#HYPER_REPOINT_HEAD");
  reg1("to_str", "#HYPER_TO_STR");
  reg1("parse", "#HYPER_PARSE");
}

} // namespace zigzag::vortex
