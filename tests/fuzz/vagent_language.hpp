/**
 * @file vagent_language.hpp
 * @brief Finds what VAgent gets wrong without saying so. A generated program
 *        is run beside a model of the design's rules, and a source is compiled
 *        again with one word of it changed.
 *
 * The model reads design/vagent-agent-language.md and shares no code with the
 * compiler or the executor, so a construct they drop still counts in it.
 */
#ifndef TESTS_FUZZ_VAGENT_LANGUAGE_HPP
#define TESTS_FUZZ_VAGENT_LANGUAGE_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace xanadu::vagent::fuzz {

/// Where a generator's choices come from: a seed.
class Choices {
public:
  explicit Choices(std::uint64_t seed) : state_(seed) {}

  /// A number under @p count.
  std::size_t below(std::size_t count);
  bool chance(unsigned percent) { return below(100) >= 100U - percent; }

private:
  std::uint64_t state_;
};

enum class Type : std::uint8_t { Unit, Int, Str, Bool };
using Value = std::variant<std::monostate, std::int64_t, std::string, bool>;

/// What a Node is. The comment is what its kids are, in order.
enum class Kind : std::uint8_t {
  // Declarations.
  Program,       // declarations, then one Send for each event it is sent
  Event,         // Extends?, Param*
  Extends,       //
  Param,         //
  Key,           // a Param of a predicate that is a key
  Predicate,     // Key*, Param*
  Capacity,      // Extends?, Signature*
  Signature,     // Param*, Requires*
  Skill,         // Field*, Def*, OnInstall?
  OnInstall,     // Block
  Behavior,      // Uses*, Field*, Def*, Handler*, BeliefHandler*
  Goal,          // Param*
  Agent,         // Uses*, creation members, Field*, Def*, handlers, Plan*
  Uses,          //
  Creation,      // `install S()` or `behavior B()`
  Field,         // the starting value
  Def,           // Param*, Requires*, Ensures*, Block
  Requires,      // a condition
  Ensures,       // a condition
  Handler,       // Guard?, Priority?, Block
  Guard,         // a condition
  Priority,      //
  BeliefHandler, // Param*, Block
  Plan,          // Block
  Send,          // a literal for each field
  // Statements.
  Block,
  Let,       // a value
  Assign,    // a value
  If,        // a condition, a Block, a Block?
  For,       // Range or List, Block
  While,     // Block; it counts to its number
  Statement, // a value or a call
  Return,    // a value
  Fail,
  Consume,
  Emit,    // a value for each field
  EmitVar, // the same, through a local that holds the event
  Believe, // a literal for each argument
  Forget,  // a literal or a Hole for each argument
  Revise,  // a literal for each argument
  Install,
  Uninstall,
  Mount,
  Unmount,
  Adopt, // a literal for each parameter
  // Values.
  Literal,
  Name,
  EventField,  // of the event a handler has as `it`
  Arithmetic,  // two values
  Call,        // an argument for each parameter
  SkillCall,   // the same, by the capacity's name
  Conditional, // a condition, two values
  Index,       // List, a value
  List,        // literals
  Range,       // two values
  Static,      // a value of literals
  Hole,
  // Conditions.
  Compare, // two values, or a value and Either
  Either,  // two values
  And,
  Or,
  Not,
};

/// One part of a program, from the program down to a literal.
struct Node {
  Kind kind{Kind::Block};
  std::string name{};
  /// The second name a kind has: a skill's capacity, a type's base, an
  /// operator's sign.
  std::string other{};
  Type type{Type::Unit};
  Value value{};
  /// The field that a value of an event is for.
  std::string label{};
  std::vector<Node> kids{};
};

/// Which features a program may use: any, or only those without a fault that
/// knownFaults() lists, so that whatever goes wrong in it is new.
enum class Faults : std::uint8_t { Any, New };

/// A program that uses a few of the language's features, as valid VAgent.
[[nodiscard]] Node generate(Choices &choices, Faults faults = Faults::Any);

/// Its source text.
[[nodiscard]] std::string sourceOf(const Node &program);

/// What a run is seen to do.
struct Outcome {
  std::map<std::string, Value> fields;
  /// How often each event the program declares was handled.
  std::map<std::string, int> events;
  bool operator==(const Outcome &) const = default;
};

/// What the design says that @p program does, and whether a body in it fails,
/// which a run is then right to say; or why it has no answer.
struct Expected {
  Outcome outcome;
  bool failure{false};
  /// The fields of the behaviors, as `B0.x`, when the event Check came: no run
  /// shows them, so a generated program asks for them.
  std::map<std::string, Value> hidden;
};
[[nodiscard]] std::expected<Expected, std::string>
expectedOf(const Node &program);

enum class Verdict : std::uint8_t {
  Right,
  /// The compiler says that it cannot run the program, and where.
  Refused,
  /// The checker does not take it, so the generator or the checker is wrong.
  Rejected,
  /// It does something else, and says that something failed.
  WrongAloud,
  /// It does something else and says nothing.
  WrongSilently,
  /// It threw, or never came to rest.
  Broken,
};
[[nodiscard]] std::string_view verdictName(Verdict verdict);

struct Report {
  Verdict verdict{Verdict::Right};
  /// The first message, or how the outcomes differ.
  std::string detail;
};

/// Runs @p program and holds what it does against expectedOf(). None if it has
/// no expected answer.
[[nodiscard]] std::optional<Report> tryProgram(const Node &program);

/// What a run of a source did.
struct Ran {
  Outcome outcome;
  /// What the run says went wrong in it.
  std::vector<std::string> failures;
};
/// Why a source did not run, and whether that is the compiler's word on it.
struct NotRun {
  bool refused{false};
  std::string detail;
};
struct Sent {
  std::string event;
  std::vector<std::pair<std::string, std::int64_t>> fields{};
};
[[nodiscard]] std::expected<Ran, NotRun> run(std::string_view source,
                                             const std::vector<Sent> &sends);

/// A program that does not do what the design says, as things stand.
struct KnownFault {
  std::string_view name;
  /// What happens, in a sentence.
  std::string_view what;
  std::string_view source;
  std::vector<Sent> sends;
  /// What the design says that these fields hold in the end.
  std::map<std::string, Value> right;
};
/// The faults that are known and still there. A test holds each to that, so
/// the work that mends one takes it from here, and from the features that a
/// program without known faults leaves out.
[[nodiscard]] const std::vector<KnownFault> &knownFaults();

/// The smallest program made from @p program by leaving parts out for which
/// @p same still holds, after at most @p tries of it.
[[nodiscard]] Node shrink(Node program,
                          const std::function<bool(const Node &)> &same,
                          std::size_t tries = 1500);

/// The kinds that say what a shrunk program is about, as "Ensures, Extends".
/// Two findings of one fault mostly share them.
[[nodiscard]] std::set<std::string> subjectsOf(const Node &program);

/// A word of a source that the compiled program does not depend on.
struct Unused {
  std::size_t line{0};
  std::size_t column{0};
  std::string word;
  /// The word that gave the same program in its place; empty for none.
  std::string instead;
  /// The keyword it stands under.
  std::string under;
};

/// Compiles @p source with each of its words changed, one at a time, and
/// returns those that make no difference to the id of the module. An error
/// says why @p source itself does not compile.
[[nodiscard]] std::expected<std::vector<Unused>, std::string>
unusedWords(std::string_view source);

} // namespace xanadu::vagent::fuzz

#endif // TESTS_FUZZ_VAGENT_LANGUAGE_HPP
