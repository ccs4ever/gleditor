/**
 * @file polyglot_callees.hpp
 * @brief One small module in each of the six Vortex languages, and how a
 *        program in each of them asks it for 42.
 */
#pragma once

#include <string>
#include <string_view>

namespace test_support::polyglot {

/// One module of a library folder and how its export is asked for 42.
struct Callee {
  std::string_view name; ///< its path is `lib:<name>`
  std::string_view file;
  std::string_view source;
  enum class Form { Function, Predicate, View } form;
};

inline constexpr Callee kCallees[]{
    {"geo", "geo.vql", "def pure inc($a: Int): Int := $a + 1;",
     Callee::Form::Function},
    {"icon", "icon.icn", "procedure inc(n) n + 1 end\ninc(1)\n",
     Callee::Form::Function},
    {"fun", "fun.vlace", "inc x = x + 1;\n", Callee::Form::Function},
    {"logic", "logic.pl", "inc(X, Y) :- Y is X + 1.\n",
     Callee::Form::Predicate},
    {"agent", "agent.vagent",
     "module lib:agent\nevent Boot\nagent A {\n"
     "  def inc(x: Int): Int { x + 1 }\n  on Boot { }\n}\n",
     Callee::Form::Function},
    {"view", "view.vpl", "20 + 22\n", Callee::Form::View},
};

/// What each program writes to import @p callee and ask it for 42.
inline std::string importOf(const Callee &callee, const std::string_view before,
                            const std::string_view after) {
  return std::string{before} + "lib:" + std::string{callee.name} +
         std::string{after};
}
inline std::string exportOf(const Callee &callee) {
  return callee.form == Callee::Form::View ? "main" : "inc";
}
/// The call as C-like languages write it: `inc(41)`, `inc(41, _)`, `main()`.
inline std::string callOf(const Callee &callee) {
  switch (callee.form) {
  case Callee::Form::Function:
    return "inc(41)";
  case Callee::Form::Predicate:
    return "inc(41, _)";
  case Callee::Form::View:
    return "main()";
  }
  return {};
}

} // namespace test_support::polyglot
