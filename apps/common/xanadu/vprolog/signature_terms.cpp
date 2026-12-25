/**
 * @file signature_terms.cpp
 * @brief Implementation of the reader of types written as terms.
 */
#include "common/xanadu/vprolog/signature_terms.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"

namespace xanadu::vprolog {

namespace {

namespace abi = zigzag::vortex::abi;
using Kind    = abi::SignatureType::Kind;

struct ScalarName {
  std::string_view name;
  Kind kind;
};
constexpr std::array kScalars{
    ScalarName{.name = "int", .kind = Kind::Int},
    ScalarName{.name = "float", .kind = Kind::Float},
    ScalarName{.name = "bool", .kind = Kind::Bool},
    ScalarName{.name = "str", .kind = Kind::Str},
};
constexpr std::string_view kMany  = "many";
constexpr std::string_view kMaybe = "maybe";

[[noreturn]] void refuse(const Term &term, const std::string &why) {
  throw zigzag::vortex::logic::LogicRefusal("signature: " + formatTerm(term) +
                                            " " + why);
}

abi::SignatureType typeOf(const Term &term);

/// The terms that commas join, `(a, b, c)`.
std::vector<const Term *> joined(const Term &term) {
  std::vector<const Term *> out;
  const Term *at = &term;
  for (const auto *pair = at->asCompound();
       pair != nullptr && pair->functor == "," && pair->args.size() == 2;
       pair = at->asCompound()) {
    out.push_back(&pair->args[0]);
    at = &pair->args[1];
  }
  out.push_back(at);
  return out;
}

/// Reads an answer: its type, and how many of it there are.
std::pair<abi::SignatureType, abi::AnswerCount> answerOf(const Term &term) {
  if (const auto *count = term.asCompound();
      count != nullptr && count->args.size() == 1) {
    if (count->functor == kMany)
      return {typeOf(count->args.front()), abi::AnswerCount::Any};
    if (count->functor == kMaybe)
      return {typeOf(count->args.front()), abi::AnswerCount::AtMostOne};
  }
  return {typeOf(term), abi::AnswerCount::One};
}

bool isEmptyList(const Term &term) {
  if (const auto *list = term.asList())
    return list->elements.empty() && !list->tail;
  const auto *atom = term.asAtom();
  return atom != nullptr && atom->name == "[]";
}

abi::SignatureType typeOf(const Term &term) {
  if (term.isVar()) return {};
  if (const auto *atom = term.asAtom()) {
    const auto scalar =
        std::ranges::find(kScalars, atom->name, &ScalarName::name);
    if (scalar != kScalars.end())
      return {.kind = scalar->kind, .name = {}, .parts = {}};
    if (!atom->name.empty() &&
        std::isupper(static_cast<unsigned char>(atom->name.front())) != 0)
      return {.kind = Kind::Named, .name = atom->name, .parts = {}};
  }
  if (const auto *list = term.asList();
      list != nullptr && list->elements.size() == 1 && !list->tail)
    return {.kind  = Kind::List,
            .name  = {},
            .parts = {typeOf(list->elements.front())}};
  if (const auto *pair = term.asCompound();
      pair != nullptr && pair->args.size() == 2) {
    // A list in a clause that is already read.
    if (pair->functor == "." && isEmptyList(pair->args[1]))
      return {.kind = Kind::List, .name = {}, .parts = {typeOf(pair->args[0])}};
    if (pair->functor == "->") {
      abi::SignatureType out{.kind = Kind::Function, .name = {}, .parts = {}};
      if (!isEmptyList(pair->args[0]))
        for (const Term *parameter : joined(pair->args[0]))
          out.parts.push_back(typeOf(*parameter));
      auto [answer, count] = answerOf(pair->args[1]);
      out.parts.push_back(std::move(answer));
      out.count = count;
      return out;
    }
    if (pair->functor == ",") {
      abi::SignatureType out{.kind = Kind::Tuple, .name = {}, .parts = {}};
      for (const Term *part : joined(term)) out.parts.push_back(typeOf(*part));
      return out;
    }
  }
  refuse(term, "is no type; write int, float, bool, str, _, [int], (int, "
               "str), (int -> int) or a type's name in quotes, and many(int) "
               "or maybe(int) for an answer");
}

} // namespace

abi::Signature signatureOf(const Compound &head) {
  if (head.args.empty())
    refuse(Term{head}, "has no type; write one for each argument, the last "
                       "one the answer");
  abi::Signature out;
  for (std::size_t i = 0; i + 1 < head.args.size(); ++i)
    out.parameters.push_back({.type = typeOf(head.args[i]), .several = false});
  auto [answer, count] = answerOf(head.args.back());
  out.answer           = std::move(answer);
  out.count            = count;
  return out;
}

} // namespace xanadu::vprolog
