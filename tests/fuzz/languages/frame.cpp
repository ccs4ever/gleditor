/**
 * @file frame.cpp
 * @brief The part of the language fuzzers that no language differs in:
 *        choices, verdicts, making a program smaller, spoiling one, and
 *        reading what the mesh evaluator answers.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <format>
#include <ranges>
#include <tuple>
#include <unordered_set>
#include <utility>

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/result_text.hpp"

namespace xanadu::fuzz {

std::size_t Choices::below(const std::size_t count) {
  // SplitMix64: one seed gives one program everywhere.
  state_ += 0x9e3779b97f4a7c15ULL;
  auto z = state_;
  z      = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
  z      = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
  z ^= z >> 31U;
  return count == 0 ? 0 : static_cast<std::size_t>(z % count);
}

bool Choices::uses(const std::string_view feature, const unsigned percent) {
  if (const auto known = uses_.find(feature); known != uses_.end())
    return known->second;
  // Drawn even when the feature is off, so that a seed gives much the same
  // program with it and without.
  const bool drawn = chance(percent);
  const bool used  = drawn && !without_->contains(feature);
  uses_.emplace(feature, used);
  return used;
}

std::set<std::string, std::less<>> &knownFaults() {
  static std::set<std::string, std::less<>> known;
  return known;
}

std::string_view howName(const Ran::How how) {
  switch (how) {
  case Ran::How::Answered:
    return "answers";
  case Ran::How::Refused:
    return "is refused";
  case Ran::How::Rejected:
    return "is rejected";
  case Ran::How::Failed:
    return "fails";
  case Ran::How::Broken:
    return "breaks";
  }
  return "";
}

std::string_view verdictName(const Verdict verdict) {
  switch (verdict) {
  case Verdict::Right:
    return "right";
  case Verdict::Refused:
    return "refused";
  case Verdict::Rejected:
    return "rejected";
  case Verdict::WrongAloud:
    return "wrong, and says that something failed";
  case Verdict::WrongSilently:
    return "wrong, and says nothing";
  case Verdict::Broken:
    return "broken";
  }
  return "";
}

bool faulty(const Verdict verdict) {
  return verdict != Verdict::Right && verdict != Verdict::Refused;
}

namespace {

std::string oneLine(const std::string_view text) {
  std::string out{'"'};
  for (const char c : text)
    if (c == '\n')
      out += " / ";
    else
      out += c;
  return out + '"';
}

} // namespace

Report judge(const Answer &answer, const Ran &ran) {
  using How = Ran::How;
  switch (ran.how) {
  case How::Refused:
    return {.verdict = Verdict::Refused, .detail = ran.text};
  case How::Rejected:
    return {.verdict = Verdict::Rejected, .detail = ran.text};
  case How::Broken:
    return {.verdict = Verdict::Broken, .detail = ran.text};
  case How::Failed:
    if (answer.fails) return {};
    return {.verdict = Verdict::WrongAloud,
            .detail  = std::format("fails ({}), not {}", ran.text,
                                   oneLine(answer.text))};
  case How::Answered:
    break;
  }
  if (answer.fails)
    return {.verdict = Verdict::WrongSilently,
            .detail  = std::format("answers {}, where it is to fail",
                                   oneLine(ran.text))};
  if (answer.text == ran.text) return {};
  return {.verdict = Verdict::WrongSilently,
          .detail  = std::format("answers {}, not {}", oneLine(ran.text),
                                 oneLine(answer.text))};
}

std::optional<Report> tryProgram(const Language &language, const Route &route,
                                 const Node &program) {
  const auto answer = language.expectedOf(program);
  if (!answer) return std::nullopt;
  return judge(*answer, route.run(language.sourceOf(program)));
}

// -- Making a program smaller
// ---------------------------------------------------

namespace {

using Way = std::vector<std::size_t>;

/// The way down to each part of @p program, the biggest parts first.
std::vector<Way> waysOf(const Node &program) {
  std::vector<Way> ways{{}};
  for (std::size_t i = 0; i < ways.size(); ++i) {
    const auto way = ways[i];
    const Node *at = &program;
    for (const auto step : way) at = &at->kids[step];
    for (std::size_t j = 0; j < at->kids.size(); ++j) {
      auto next = way;
      next.push_back(j);
      ways.push_back(std::move(next));
    }
  }
  return ways;
}

Node &partAt(Node &root, const Way &way, const std::size_t length) {
  Node *node = &root;
  for (std::size_t i = 0; i < length; ++i) node = &node->kids[way[i]];
  return *node;
}

/// Offers each program that is @p program with the part at @p way gone or made
/// plainer, until one is taken; says whether one was.
bool smaller(const Language &language, const Node &program, const Way &way,
             const std::function<bool(Node)> &offer) {
  Node without = program;
  auto &parent = partAt(without, way, way.size() - 1);
  const auto place =
      parent.kids.begin() + static_cast<std::ptrdiff_t>(way.back());
  const Node part = *place;
  parent.kids.erase(place);
  if (offer(std::move(without))) return true;
  // A part in place of the whole: an arm of an `if`, a side of a sum.
  for (const auto &kid : part.kids) {
    Node instead                     = program;
    partAt(instead, way, way.size()) = kid;
    if (offer(std::move(instead))) return true;
  }
  // All the parts, where the whole stood.
  if (part.kids.size() > 1) {
    Node opened = program;
    auto &into  = partAt(opened, way, way.size() - 1).kids;
    const auto from =
        into.erase(into.begin() + static_cast<std::ptrdiff_t>(way.back()));
    into.insert(from, part.kids.begin(), part.kids.end());
    if (offer(std::move(opened))) return true;
  }
  if (auto plain = language.plainer ? language.plainer(part) : std::nullopt;
      plain && *plain != part) {
    Node next                     = program;
    partAt(next, way, way.size()) = *std::move(plain);
    if (offer(std::move(next))) return true;
  }
  // A smaller number.
  for (const auto number :
       {std::int64_t{0}, std::int64_t{1}, part.number / 2}) {
    if (number == part.number || std::abs(number) >= std::abs(part.number))
      continue;
    Node next                            = program;
    partAt(next, way, way.size()).number = number;
    if (offer(std::move(next))) return true;
  }
  return false;
}

} // namespace

Node shrink(const Language &language, Node program,
            const std::function<bool(const Node &)> &same, std::size_t tries) {
  const auto offer = [&](Node next) {
    if (tries == 0) return true;
    --tries;
    if (!same(next)) return false;
    program = std::move(next);
    return true;
  };
  for (bool changed = true; changed && tries > 0;) {
    changed = false;
    // What went makes room for the next part, so the place stays.
    for (std::size_t i = 1; tries > 0;) {
      const auto ways = waysOf(program);
      if (i >= ways.size()) break;
      if (smaller(language, Node{program}, ways[i], offer))
        changed = true;
      else
        ++i;
    }
  }
  return program;
}

std::set<std::string> subjectsOf(const Language &language,
                                 const Node &program) {
  std::set<std::string> found;
  const std::function<void(const Node &)> walk = [&](const Node &node) {
    if (!language.plain.contains(node.kind)) {
      // An operator says more than that there is one.
      found.insert(node.kind.ends_with("-op") ? node.name
                                              : std::string{node.kind});
    }
    for (const auto &kid : node.kids) walk(kid);
  };
  walk(program);
  return found;
}

// -- Spoiling a source
// ----------------------------------------------------------

namespace {

/// The words of a source, near enough for any of the languages: names,
/// numbers, strings, and every other character by itself. White space goes
/// with the word before it.
std::vector<std::string> wordsOf(const std::string_view source) {
  std::vector<std::string> out;
  for (std::size_t i = 0; i < source.size();) {
    const auto from = i;
    const auto byte = [&](const std::size_t at) {
      return static_cast<unsigned char>(source[at]);
    };
    if (std::isalnum(byte(i)) != 0 || source[i] == '_') {
      while (i < source.size() &&
             (std::isalnum(byte(i)) != 0 || source[i] == '_'))
        ++i;
    } else if (source[i] == '"' || source[i] == '\'') {
      const auto end = source.find(source[i], i + 1);
      i              = end == std::string_view::npos ? i + 1 : end + 1;
    } else {
      // All the bytes of one character: VPL is written in more than ASCII.
      ++i;
      while (i < source.size() && (byte(i) & 0xC0U) == 0x80U) ++i;
    }
    while (i < source.size() && std::isspace(byte(i)) != 0) ++i;
    out.emplace_back(source.substr(from, i - from));
  }
  return out;
}

std::string joined(const std::vector<std::string> &words) {
  std::string out;
  for (const auto &word : words) out += word;
  return out;
}

} // namespace

std::string mutated(const std::string_view source, Choices &choices) {
  static constexpr std::array<std::string_view, 24> kStrangers{
      "(",   ")",  "[",  "]", "{", "}", ",",
      ";",   ".",  ":",  "|", "-", "0", "9223372036854775807",
      "\"",  "'",  "\\", "$", "=", "<", "1e999",
      "if ", "\n", "x"};
  auto words = wordsOf(source);
  for (auto left = 1 + choices.below(3); left > 0 && !words.empty(); --left) {
    const auto at    = choices.below(words.size());
    const auto place = words.begin() + static_cast<std::ptrdiff_t>(at);
    switch (choices.below(6)) {
    case 0:
      words.erase(place);
      break;
    case 1:
      words.insert(place, std::string{*place});
      break;
    case 2:
      std::swap(words[at], words[choices.below(words.size())]);
      break;
    case 3:
      words[at] = std::string{words[choices.below(words.size())]};
      break;
    case 4:
      words.insert(place, std::string{choices.of(kStrangers)});
      break;
    default:
      words[at] = choices.of(kStrangers);
      break;
    }
  }
  return joined(words);
}

std::optional<std::string>
unclosed(const Language &, const std::string_view source, Choices &choices) {
  auto words = wordsOf(source);
  std::vector<std::size_t> closing;
  for (std::size_t i = 0; i < words.size(); ++i)
    if (words[i].starts_with(')') || words[i].starts_with(']') ||
        words[i].starts_with('}'))
      closing.push_back(i);
  if (closing.empty()) return std::nullopt;
  // White space may be a separator, so it stays.
  auto &word = words[choices.of(closing)];
  word.erase(0, 1);
  return joined(words);
}

// -- What the routes share
// ------------------------------------------------------

bool saysUnsupported(const std::string_view message) {
  static constexpr std::array<std::string_view, 16> kWays{
      "not lowered",   "unsupported",
      "not supported", "does not support",
      "refused",       "not implement",
      "no lowering",   "unlowered",
      "does not have", "has no compiled",
      "not yet",       "cannot be compiled",
      "not available", "not statically known",
      "supports only", "may not write"};
  std::string lower{message};
  std::ranges::transform(lower, lower.begin(), [](const unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return std::ranges::any_of(
      kWays, [&](const auto way) { return lower.contains(way); });
}

namespace {

namespace mesh = zigzag::vortex::mesh;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;

/// The dimension that @p cell has a link along and that is called @p name.
std::optional<zigzag::DimRef> dimensionOf(const ArenaManifold &arena,
                                          const CellRef cell,
                                          const std::string_view name) {
  for (const auto &edge : arena.dimensionsOf(cell))
    if (arena.textOf(edge.dim) == name) return edge.dim;
  return std::nullopt;
}

/// A value of a mesh answer, with what it holds.
std::string shownOnMesh(zigzag::vortex::WorkerContext &context,
                        const CellRef cell, const int depth) {
  const ArenaManifold &arena = context.arena;
  auto out                   = zigzag::vortex::heldText(context.core, cell);
  if (depth > 200) return out + "...";
  const auto argumentsDim = dimensionOf(arena, cell, "d.mesh.arguments");
  if (!argumentsDim) return out;
  std::vector<std::string> parts;
  for (auto record = arena.linked(cell, *argumentsDim, DimVector::POS); record;
       record      = arena.linked(*record, *argumentsDim, DimVector::POS)) {
    const auto valueDim = dimensionOf(arena, *record, "d.mesh.value");
    if (!valueDim) return out + "(?)";
    const auto wrapper = arena.linked(*record, *valueDim, DimVector::POS);
    if (!wrapper) return out + "(?)";
    const auto target = mesh::readOccurrenceTarget(arena, *wrapper);
    if (!target) return out + "(" + target.error() + ")";
    parts.push_back(shownOnMesh(context, *target, depth + 1));
  }
  if (parts.empty()) return out;
  // A list is a chain of terms, and shows as its elements.
  if (out == "." && parts.size() == 2 && parts[1] == "[]")
    return "[" + parts[0] + "]";
  if (out == "." && parts.size() == 2 && parts[1].starts_with('['))
    return "[" + parts[0] + ", " + parts[1].substr(1);
  std::string inside;
  for (const auto &part : parts) inside += (inside.empty() ? "" : ", ") + part;
  return std::format("{}({})", out, inside);
}

} // namespace

Ran runOnMesh(const int frontend, const std::string_view source) {
  using How = Ran::How;
  try {
    const auto evaluated = frontend_runner::evaluate(
        static_cast<mesh::Frontend>(frontend), source,
        {.maxCycles      = 5'000'000,
         .maxCells       = 200'000,
         .maxSolutions   = 2'000,
         .maxOutputBytes = 1U << 20U},
        nullptr, nullptr, {.tokens = 4'096, .nesting = 256});
    if (!evaluated)
      return {.how  = saysUnsupported(evaluated.error()) ? How::Refused
                                                         : How::Failed,
              .text = evaluated.error()};
    const auto cells = mesh::readResultCells(*evaluated);
    if (!cells) return {.how = How::Broken, .text = cells.error()};
    std::string out;
    const auto &arena = evaluated->context->arena;
    for (bool first = true; const auto cell : *cells) {
      if (!std::exchange(first, false)) out += '\n';
      if (arena.textOf(cell) != "solution") {
        out += shownOnMesh(*evaluated->context, cell, 0);
        continue;
      }
      // A solution of a goal: a rank of its variables, each a cell with its
      // name that has its value.
      std::string row;
      const auto valueOf = [&](const CellRef of) -> std::optional<CellRef> {
        const auto valueDim = dimensionOf(arena, of, "d.mesh.value");
        const auto wrapper  = valueDim
                                  ? arena.linked(of, *valueDim, DimVector::POS)
                                  : std::nullopt;
        const auto target   = wrapper
                                  ? mesh::readOccurrenceTarget(arena, *wrapper)
                                  : std::unexpected(std::string{});
        return target ? std::optional{*target} : std::nullopt;
      };
      const auto itemsDim = dimensionOf(arena, cell, "d.mesh.items");
      for (auto record    = itemsDim
                                ? arena.linked(cell, *itemsDim, DimVector::POS)
                                : std::nullopt;
           record; record = arena.linked(*record, *itemsDim, DimVector::POS)) {
        const auto variable = valueOf(*record);
        const auto value    = variable ? valueOf(*variable) : std::nullopt;
        if (!value) return {.how = How::Broken, .text = "a row has no value"};
        row += (row.empty() ? "" : ", ") +
               std::string{arena.textOf(*variable)} + " = " +
               shownOnMesh(*evaluated->context, *value, 0);
      }
      out += row.empty() ? "true" : row;
    }
    return {.how = How::Answered, .text = std::move(out)};
  } catch (const std::exception &error) {
    return {.how = How::Broken, .text = error.what()};
  }
}

Ran runAlone(const Route &route, const std::string_view source) {
  using How = Ran::How;
  std::array<int, 2> ends{};
  if (pipe(ends.data()) != 0)
    return {.how = How::Broken, .text = "no pipe could be made"};
  const auto pid = fork();
  if (pid == 0) {
    close(ends[0]);
    const rlimit room{.rlim_cur = 4UL << 30U, .rlim_max = 4UL << 30U};
    std::ignore = setrlimit(RLIMIT_AS, &room);
    alarm(20);
    const auto ran  = route.run(source);
    const auto line = static_cast<char>(ran.how) + ran.text;
    for (std::size_t sent = 0; sent < line.size();) {
      const auto n = write(ends[1], line.data() + sent, line.size() - sent);
      if (n < 0) std::_Exit(3);
      sent += static_cast<std::size_t>(n);
    }
    std::_Exit(0);
  }
  close(ends[1]);
  std::string got;
  std::array<char, 4096> part{};
  while (true) {
    const auto n = pid < 0 ? 0 : read(ends[0], part.data(), part.size());
    if (n <= 0) break;
    got.append(part.data(), static_cast<std::size_t>(n));
  }
  close(ends[0]);
  int status = 0;
  if (pid < 0 || waitpid(pid, &status, 0) != pid)
    return {.how = How::Broken, .text = "no process could be made"};
  if (WIFSIGNALED(status))
    return {.how = How::Broken,
            .text =
                WTERMSIG(status) == SIGALRM ? "it never ended" : "it crashed"};
  if (got.empty()) return {.how = How::Broken, .text = "it said nothing"};
  return {.how = static_cast<How>(got.front()), .text = got.substr(1)};
}

std::span<const Language *const> languages() {
  static const std::array<const Language *, 5> kLanguages{
      &vql(), &vicon(), &vprolog(), &vlace(), &vpl()};
  return kLanguages;
}

} // namespace xanadu::fuzz
