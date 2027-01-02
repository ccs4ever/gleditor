#ifndef XANADU_VAGENT_DESUGAR_HPP
#define XANADU_VAGENT_DESUGAR_HPP

#include "common/xanadu/vagent/ast.hpp"

#include <string_view>

namespace xanadu::vagent {

/// The parameter that holds an event's details, those that no event declares:
/// a record of the fields `source` and `ordinal`. '$' never lexes, so no
/// program has the name.
inline constexpr std::string_view kEventDetails = "$details";

/// The value of a body whose `ensures` are still to be tested.
inline constexpr std::string_view kContractResult = "$result";

/// The agent that holds the defs of a program that declares none.
inline constexpr std::string_view kDefsHolder = "$defs";
/// The def that gives an agent's fields their computed starting values, and
/// the field that is 1 once it has run.
inline constexpr std::string_view kStartFields   = "$start_fields";
inline constexpr std::string_view kFieldsStarted = "$fields_started";

/// The name a call goes by: `m` of `m(...)`, `C.m` of `C.m(...)`; empty if the
/// callee is no name.
[[nodiscard]] std::string calleeName(const Expr &call);

/// The capacities of @p program that @p names are or extend, themselves
/// included, each once.
[[nodiscard]] std::vector<const Decl *>
capacitiesOf(const Program &program, const std::vector<std::string> &names);

/// A copy of the checked @p program in which what has no lowering of its own is
/// written with what has:
///  - a def outside every agent is one of the agent and of each skill and
///    behavior that calls it;
///  - the computed starting values of an agent's fields are a def, which its
///    creation (its `initializer`) and each def that reads one call;
///  - a def's `requires` and `ensures`, and those of the capacity method it
///    implements, are statements around its body, which fails with them;
///  - an effect's are statements before its call;
///  - an event's own details, `e.source` and `e.ordinal`, are fields of
///    kEventDetails;
///  - `emit x` of a local that holds an event written out emits that event.
[[nodiscard]] Program desugar(const Program &program);

} // namespace xanadu::vagent

#endif // XANADU_VAGENT_DESUGAR_HPP
