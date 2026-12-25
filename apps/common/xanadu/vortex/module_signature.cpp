/**
 * @file module_signature.cpp
 * @brief Reading, writing and comparing export signatures.
 */
#include "common/xanadu/vortex/module_signature.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <ranges>
#include <utility>

namespace zigzag::vortex::abi {
namespace {

using Kind = SignatureType::Kind;

constexpr std::array<std::pair<std::string_view, Kind>, 5> kValueTypes{
    {{"_", Kind::Any},
     {"Int", Kind::Int},
     {"Float", Kind::Float},
     {"Bool", Kind::Bool},
     {"Str", Kind::Str}}};

/// How deep a type may nest: past it a text is refused, not recursed into.
constexpr std::size_t kMaxNesting = 16;

class Reader {
public:
  explicit Reader(const std::string_view text) : text_(text) {}

  std::expected<Signature, std::string> signature() {
    std::vector<SignatureParameter> read;
    std::vector<bool> optional;
    std::optional<std::size_t> arrow;
    for (skip(); at_ < text_.size(); skip()) {
      if (text_.substr(at_).starts_with("->")) {
        if (arrow) return refuse("a second `->`");
        arrow = read.size();
        at_ += 2;
        continue;
      }
      auto one = type(0);
      if (!one) return std::unexpected(std::move(one.error()));
      const bool several = accept('*');
      read.push_back({.type = std::move(*one), .several = several});
      optional.push_back(!several && accept('?'));
    }
    if (read.empty()) return refuse("no type");
    const std::size_t before = arrow.value_or(0);
    if (read.size() != before + 1)
      return refuse(arrow ? "one answer is written after `->`"
                          : "`->` is missing before the answer");
    if (std::ranges::contains(
            optional.begin(),
            optional.begin() + static_cast<std::ptrdiff_t>(before), true))
      return refuse("`?` says how many answers there are; an argument takes "
                    "one value, or several with `*`");
    Signature out;
    out.count  = read.back().several ? AnswerCount::Any
                 : optional.back()   ? AnswerCount::AtMostOne
                                     : AnswerCount::One;
    out.answer = std::move(read.back().type);
    read.pop_back();
    out.parameters = std::move(read);
    return out;
  }

private:
  std::expected<SignatureType, std::string> type(const std::size_t depth) {
    if (depth > kMaxNesting) return refuse("types nested too deep");
    skip();
    if (accept('[')) {
      auto element = type(depth + 1);
      if (!element) return element;
      skip();
      if (!accept(']')) return refuse("`]` is missing");
      return SignatureType{
          .kind = Kind::List, .name = {}, .parts = {std::move(*element)}};
    }
    if (accept('(')) {
      SignatureType out{.kind = Kind::Tuple, .name = {}, .parts = {}};
      // `(-> A)` is a function of no arguments.
      skip();
      if (text_.substr(at_).starts_with("->"))
        return function(std::move(out), depth);
      bool listed = false;
      do {
        auto part = type(depth + 1);
        if (!part) return part;
        out.parts.push_back(std::move(*part));
        skip();
        listed = accept(',');
      } while (listed);
      // `(A, B)` is a tuple, and `(A B -> C)` a function.
      if (out.parts.size() == 1 && at_ < text_.size() && text_[at_] != ')')
        return function(std::move(out), depth);
      if (!accept(')')) return refuse("`)` is missing");
      // Brackets around one type only group it.
      if (out.parts.size() == 1) return std::move(out.parts.front());
      return out;
    }
    const auto from = at_;
    while (at_ < text_.size() &&
           (std::isalnum(static_cast<unsigned char>(text_[at_])) != 0 ||
            text_[at_] == '_'))
      ++at_;
    const auto name = text_.substr(from, at_ - from);
    if (name.empty()) return refuse("a type is missing");
    const auto known = std::ranges::find(
        kValueTypes, name, &std::pair<std::string_view, Kind>::first);
    if (known != kValueTypes.end())
      return SignatureType{.kind = known->second, .name = {}, .parts = {}};
    if (std::isupper(static_cast<unsigned char>(name.front())) == 0) {
      at_ = from;
      return refuse(std::format(
          "`{}` is no type; one is _, Int, Float, Bool, Str, [T], (T, U), "
          "(T -> U) or a type's name, which starts with a capital",
          name));
    }
    return SignatureType{
        .kind = Kind::Named, .name = std::string{name}, .parts = {}};
  }

  /// The rest of `(A B -> C)` after its first type, which @p out holds.
  std::expected<SignatureType, std::string> function(SignatureType out,
                                                     const std::size_t depth) {
    out.kind = Kind::Function;
    for (skip(); !text_.substr(at_).starts_with("->"); skip()) {
      auto part = type(depth + 1);
      if (!part) return part;
      out.parts.push_back(std::move(*part));
    }
    at_ += 2;
    auto answer = type(depth + 1);
    if (!answer) return answer;
    out.parts.push_back(std::move(*answer));
    if (accept('*'))
      out.count = AnswerCount::Any;
    else if (accept('?'))
      out.count = AnswerCount::AtMostOne;
    skip();
    if (!accept(')')) return refuse("`)` is missing");
    return out;
  }

  void skip() {
    while (at_ < text_.size() &&
           std::isspace(static_cast<unsigned char>(text_[at_])) != 0)
      ++at_;
  }
  bool accept(const char wanted) {
    if (at_ >= text_.size() || text_[at_] != wanted) return false;
    ++at_;
    return true;
  }
  [[nodiscard]] std::unexpected<std::string>
  refuse(const std::string_view why) const {
    return std::unexpected(
        std::format("signature \"{}\", at {}: {}", text_, at_ + 1, why));
  }

  std::string_view text_;
  std::size_t at_{0};
};

/// Whether a value of one of the types may be one of the other.
bool agrees(const SignatureType &a, const SignatureType &b) {
  if (a.kind == Kind::Any || b.kind == Kind::Any) return true;
  // The name of a type says nothing about what it is made of: a tuple or a
  // list may be called by one, a number or a text may not.
  if (a.kind == Kind::Named && b.kind == Kind::Named) return a.name == b.name;
  return a.kind == b.kind && a.parts.size() == b.parts.size() &&
         std::ranges::equal(a.parts, b.parts, agrees);
}

/// What follows an answer's type.
std::string_view countText(const AnswerCount count) {
  return count == AnswerCount::Any         ? "*"
         : count == AnswerCount::AtMostOne ? "?"
                                           : "";
}

} // namespace

std::expected<Signature, std::string>
parseSignature(const std::string_view text) {
  return Reader{text}.signature();
}

std::string typeText(const SignatureType &type) {
  switch (type.kind) {
  case Kind::List:
    return "[" + typeText(type.parts.front()) + "]";
  case Kind::Tuple: {
    std::string out;
    for (const auto &part : type.parts)
      out += (out.empty() ? "(" : ", ") + typeText(part);
    return out + ")";
  }
  case Kind::Named:
    return type.name;
  case Kind::Function: {
    std::string out{"("};
    for (const auto &part :
         type.parts | std::views::take(type.parts.size() - 1))
      out += typeText(part) + " ";
    return out + "-> " + typeText(type.parts.back()) +
           std::string{countText(type.count)} + ")";
  }
  default:
    return std::string{
        std::ranges::find(kValueTypes, type.kind,
                          &std::pair<std::string_view, Kind>::second)
            ->first};
  }
}

std::string signatureText(const Signature &signature) {
  std::string out;
  for (const auto &parameter : signature.parameters)
    out += typeText(parameter.type) + (parameter.several ? "* " : " ");
  if (!out.empty()) out += "-> ";
  out += typeText(signature.answer);
  return out + std::string{countText(signature.count)};
}

std::optional<std::string> signatureConflict(const Signature &exported,
                                             const Signature &imported) {
  if (exported.parameters.size() != imported.parameters.size())
    return std::format("it takes {} arguments, not {}",
                       exported.parameters.size(), imported.parameters.size());
  for (std::size_t i = 0; i < exported.parameters.size(); ++i) {
    const auto &takes  = exported.parameters[i];
    const auto &passes = imported.parameters[i];
    if (!agrees(takes.type, passes.type) || (passes.several && !takes.several))
      return std::format("argument {} is {}{}, not {}{}", i + 1,
                         typeText(takes.type), takes.several ? "*" : "",
                         typeText(passes.type), passes.several ? "*" : "");
  }
  const auto &gives    = exported.answer;
  const auto &wants    = imported.answer;
  const auto elementOf = [](const SignatureType &list,
                            const SignatureType &one) {
    return list.kind == Kind::List && agrees(list.parts.front(), one);
  };
  if (agrees(gives, wants) ||
      // Several answers as one list, or a list's elements one at a time.
      (exported.count == AnswerCount::Any && elementOf(wants, gives)) ||
      (imported.count == AnswerCount::Any && elementOf(gives, wants)))
    return std::nullopt;
  return std::format("it answers {}, not {}", typeText(gives), typeText(wants));
}

} // namespace zigzag::vortex::abi
