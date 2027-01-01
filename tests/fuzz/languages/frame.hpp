/**
 * @file frame.hpp
 * @brief What the fuzzers of VQL, Vicon, Vprolog, VLACE and VPL share: a
 *        program as a tree, the routes that run its source, and what a run is
 *        held against.
 *
 * Each language gives a generator, a writer and a model. The model reads the
 * language's design document and shares no code with its front end, so a
 * construct that the front end drops or misreads still counts in it.
 */
#ifndef TESTS_FUZZ_LANGUAGES_FRAME_HPP
#define TESTS_FUZZ_LANGUAGES_FRAME_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xanadu::fuzz {

/// Where a generator's choices come from: a seed.
class Choices {
public:
  /// @p without are features that no program is to use.
  explicit Choices(std::uint64_t seed,
                   const std::set<std::string, std::less<>> &without = {})
      : state_(seed), without_(&without) {}

  /// A number under @p count.
  std::size_t below(std::size_t count);
  bool chance(unsigned percent) { return below(100) >= 100U - percent; }
  /// Whether this program uses @p feature at all, which is drawn once: a
  /// fault in one feature then leaves most programs as they were.
  bool uses(std::string_view feature, unsigned percent = 25);
  template <class Range> decltype(auto) of(const Range &range) {
    return range[below(std::size(range))];
  }

private:
  std::uint64_t state_;
  const std::set<std::string, std::less<>> *without_;
  std::map<std::string, bool, std::less<>> uses_;
};

/// One part of a program, from the program down to a literal. Its language
/// says what the kinds are and what kids each has.
struct Node {
  std::string_view kind;
  std::string name{};
  std::int64_t number{0};
  std::vector<Node> kids{};
  bool operator==(const Node &) const = default;
};

/// What the design says that a program gives, as its language shows it, or
/// that it fails in a way that the run is to say.
struct Answer {
  std::string text;
  bool fails{false};
};

/// What a route did with a source.
struct Ran {
  enum class How : std::uint8_t {
    Answered,
    /// The compiler says that it cannot run this: `text` names the feature.
    Refused,
    /// The lexer, the parser or the checker does not take it.
    Rejected,
    /// It ran, and says that it failed.
    Failed,
    /// It threw something that is no message to the author, or never ended.
    Broken,
  };
  How how{How::Answered};
  std::string text;
};
[[nodiscard]] std::string_view howName(Ran::How how);

/// One way to have a source run.
struct Route {
  std::string_view name;
  std::function<Ran(std::string_view source)> run;
};

/// A program that a reader or the fuzzer found.
struct FoundFault {
  std::string_view name;
  /// What went wrong, in a sentence.
  std::string_view what;
  std::string_view source;
  /// What it should do, by the design.
  Ran right;
  /// Whether it still goes wrong. The test holds an open one to that too, so
  /// that mending it shows here.
  bool open{true};
  /// The route that shows it, the first one if empty.
  std::string_view route{};
};

/// Something that the design documents describe and the language has only in
/// part or not at all.
struct Missing {
  std::string_view name;
  /// Where the design has it.
  std::string_view where;
  std::string_view source;
  /// What the design says that the source gives.
  std::string_view right;
};

/// What @p route makes of @p source in a process of its own, with a limit on
/// its time and its memory, so that a program that crashes the language is
/// `Broken` and no more.
[[nodiscard]] Ran runAlone(const Route &route, std::string_view source);

/// The faults that the models are to have too: with a known one copied, the
/// programs that show it say again whether anything else is wrong in them.
[[nodiscard]] std::set<std::string, std::less<>> &knownFaults();
[[nodiscard]] inline bool asBuilt(const std::string_view fault) {
  return knownFaults().contains(fault);
}

struct Language {
  std::string_view name;
  std::function<Node(Choices &)> generate;
  std::function<std::string(const Node &)> sourceOf;
  /// What the design says that a program does, or why it has no answer. A
  /// tree with a part missing has none.
  std::function<std::expected<Answer, std::string>(const Node &)> expectedOf;
  /// The routes, the one that a user takes first.
  std::vector<Route> routes;
  /// Kinds that every program has, which say nothing about a fault.
  std::set<std::string_view> plain;
  /// A plainer part to try in place of @p node, or none.
  std::function<std::optional<Node>(const Node &)> plainer;
  std::span<const FoundFault> found;
  std::span<const Missing> missing;
  /// The open faults that the model can copy (see asBuilt), and the features
  /// that the others are in: with both, nothing is known to go wrong. Mending
  /// one takes it off its list.
  std::vector<std::string_view> copied;
  std::vector<std::string_view> aside;
  /// How a line comment starts.
  std::string_view comment;
};
[[nodiscard]] const Language &vicon();
[[nodiscard]] const Language &vprolog();
[[nodiscard]] const Language &vlace();
[[nodiscard]] const Language &vpl();
[[nodiscard]] const Language &vql();
[[nodiscard]] std::span<const Language *const> languages();

enum class Verdict : std::uint8_t {
  Right,
  /// The compiler says that it cannot run the program.
  Refused,
  /// The parser or the checker does not take it.
  Rejected,
  /// It does something else, and says that something failed.
  WrongAloud,
  /// It does something else and says nothing.
  WrongSilently,
  /// It threw, crashed or never came to rest.
  Broken,
};
[[nodiscard]] std::string_view verdictName(Verdict verdict);
/// Whether a program with this verdict shows a fault.
[[nodiscard]] bool faulty(Verdict verdict);

struct Report {
  Verdict verdict{Verdict::Right};
  /// The message, or how the answers differ.
  std::string detail;
};

/// How @p ran compares with @p answer.
[[nodiscard]] Report judge(const Answer &answer, const Ran &ran);

/// Runs @p program by @p route and holds what it does against the model. None
/// if the model has no answer.
[[nodiscard]] std::optional<Report>
tryProgram(const Language &language, const Route &route, const Node &program);

/// The smallest program made from @p program by leaving parts out for which
/// @p same still holds, after at most @p tries of it.
[[nodiscard]] Node shrink(const Language &language, Node program,
                          const std::function<bool(const Node &)> &same,
                          std::size_t tries = 1500);

/// The kinds and operators that say what a shrunk program is about. Two
/// findings of one fault mostly share them.
[[nodiscard]] std::set<std::string> subjectsOf(const Language &language,
                                               const Node &program);

/// @p source with a few of its words left out, doubled, swapped or put in
/// place of others: mostly no program at all, which a front end is to say.
[[nodiscard]] std::string mutated(std::string_view source, Choices &choices);

/// @p source with one closing bracket gone, which no language takes; none if
/// it has none outside a string.
[[nodiscard]] std::optional<std::string>
unclosed(const Language &language, std::string_view source, Choices &choices);

// -- What the languages' files share
// ---------------------------------------------

/// The value of the mesh evaluator's answer as text, by the terms' own form:
/// `f(a, 1)`; or how it ended. The names of one solution's variables stand
/// before their values.
[[nodiscard]] Ran runOnMesh(int frontend, std::string_view source);

/// Whether @p message says that the compiler cannot run something, rather
/// than that the source is wrong.
[[nodiscard]] bool saysUnsupported(std::string_view message);

} // namespace xanadu::fuzz

#endif // TESTS_FUZZ_LANGUAGES_FRAME_HPP
