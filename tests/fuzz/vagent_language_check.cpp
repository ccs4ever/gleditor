/**
 * @file vagent_language_check.cpp
 * @brief Holds VAgent against the fuzzer's model: runs a program, makes a
 *        failing one smaller, and finds words that the compiler does not read.
 */
#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <utility>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lexer.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/local_run.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "vagent_language.hpp"

namespace xanadu::vagent::fuzz {
namespace {

using zigzag::vortex::CellValue;

std::string shown(const Value &value) {
  if (const auto *n = std::get_if<std::int64_t>(&value))
    return std::to_string(*n);
  if (const auto *b = std::get_if<bool>(&value)) return *b ? "true" : "false";
  if (const auto *text = std::get_if<std::string>(&value))
    return '"' + *text + '"';
  return "(unset)";
}

std::optional<Value> valueOf(const std::optional<CellValue> &cell) {
  if (!cell) return Value{};
  if (const auto *n = std::get_if<std::int64_t>(&*cell)) return Value{*n};
  if (const auto *b = std::get_if<bool>(&*cell)) return Value{*b};
  if (const auto *text = std::get_if<std::string>(&*cell)) return Value{*text};
  return std::nullopt;
}

/// The first few differences, as "i0 is 3, not 4".
std::string difference(const Outcome &expected, const Outcome &ran) {
  std::string out;
  const auto add = [&](const std::string &text) {
    out += (out.empty() ? "" : "; ") + text;
  };
  for (const auto &[name, value] : expected.fields) {
    const auto found = ran.fields.find(name);
    if (found == ran.fields.end())
      add(name + " is missing");
    else if (found->second != value)
      add(std::format("{} is {}, not {}", name, shown(found->second),
                      shown(value)));
  }
  for (const auto &[name, count] : expected.events) {
    const auto found = ran.events.find(name);
    const auto came  = found == ran.events.end() ? 0 : found->second;
    if (came != count)
      add(std::format("{} came {} times, not {}", name, came, count));
  }
  for (const auto &[name, count] : ran.events)
    if (!expected.events.contains(name))
      add(std::format("{} came {} times, not 0", name, count));
  return out;
}

/// The names of the fields of the event @p name of @p program, with those of
/// what it extends.
std::set<std::string> fieldsOf(const Node &program, const std::string &name) {
  std::set<std::string> out;
  for (const auto &decl : program.kids) {
    if (decl.kind != Kind::Event || decl.name != name) continue;
    for (const auto &kid : decl.kids)
      if (kid.kind == Kind::Param)
        out.insert(kid.name);
      else if (kid.kind == Kind::Extends && kid.name != name)
        out.merge(fieldsOf(program, kid.name));
  }
  return out;
}

} // namespace

std::string_view verdictName(const Verdict verdict) {
  switch (verdict) {
  case Verdict::Right:
    return "right";
  case Verdict::Refused:
    return "refused";
  case Verdict::Rejected:
    return "rejected by the checker";
  case Verdict::WrongAloud:
    return "wrong, and says that something failed";
  case Verdict::WrongSilently:
    return "wrong, and says nothing";
  case Verdict::Broken:
    return "broken";
  }
  return "";
}

namespace {

/// Whether each part has the parts that it cannot be without: what shrinking
/// takes away may be one of them.
bool whole(const Node &node) {
  const auto needs = [&] {
    switch (node.kind) {
    case Kind::Let:
    case Kind::Assign:
    case Kind::Statement:
    case Kind::Return:
    case Kind::Requires:
    case Kind::Ensures:
    case Kind::Guard:
    case Kind::Field:
    case Kind::While:
    case Kind::Static:
    case Kind::Not:
      return std::size_t{1};
    case Kind::If:
    case Kind::For:
    case Kind::Arithmetic:
    case Kind::Index:
    case Kind::Range:
    case Kind::Compare:
    case Kind::Either:
    case Kind::And:
    case Kind::Or:
      return std::size_t{2};
    case Kind::Conditional:
      return std::size_t{3};
    default:
      return std::size_t{0};
    }
  }();
  if (node.kids.size() < needs) return false;
  const auto blockAt = [&](const std::size_t i) {
    return node.kids[i].kind == Kind::Block;
  };
  switch (node.kind) {
  case Kind::Def:
  case Kind::OnInstall:
  case Kind::Handler:
  case Kind::BeliefHandler:
  case Kind::Plan:
    if (node.kids.empty() || !blockAt(node.kids.size() - 1)) return false;
    break;
  case Kind::If:
    if (!blockAt(1) || (node.kids.size() > 2 && !blockAt(2))) return false;
    break;
  case Kind::For:
    if (!blockAt(1)) return false;
    break;
  case Kind::While:
    if (!blockAt(0)) return false;
    break;
  default:
    break;
  }
  return std::ranges::all_of(node.kids, whole);
}

} // namespace

std::expected<Ran, NotRun> run(const std::string_view source,
                               const std::vector<Sent> &sends) {
  Ran out;
  LocalRunOptions options;
  // A generated program comes to rest in a few turns.
  options.maxTurns  = 2'000;
  const auto failed = [&](const std::string_view why) {
    out.failures.emplace_back(why.empty() ? "a turn failed" : why);
  };
  options.turnFailed = failed;
  options.bodyFailed = failed;
  for (const auto &send : sends) {
    PerceptSpec spec{.name = send.event, .fields = {}};
    for (const auto &[name, value] : send.fields)
      spec.fields.emplace_back(name, CellValue{value});
    options.sends.push_back(std::move(spec));
  }
  std::expected<LocalRun, std::vector<LocalRunError>> ran;
  try {
    ran = runLocally(source, options);
  } catch (const std::exception &error) {
    return std::unexpected(NotRun{.refused = false, .detail = error.what()});
  }
  if (!ran) {
    if (ran.error().empty())
      return std::unexpected(NotRun{.refused = false, .detail = "no reason"});
    const auto &error = ran.error().front();
    // A program too big to store is refused aloud, though with no place.
    return std::unexpected(
        NotRun{.refused = error.diagnostic ||
                          error.detail.contains("promotion budget"),
               .detail = error.detail});
  }
  for (const auto &var : ran->vars)
    if (auto value = valueOf(var.value))
      out.outcome.fields.emplace(var.key, *std::move(value));
  for (const auto &event : ran->seen) ++out.outcome.events[event];
  return out;
}

std::optional<Report> tryProgram(const Node &program) {
  if (!whole(program)) return std::nullopt;
  // What an event is sent with is what it is declared with.
  for (const auto &send : program.kids) {
    if (send.kind != Kind::Send) continue;
    std::set<std::string> given;
    for (const auto &kid : send.kids) given.insert(kid.label);
    if (given != fieldsOf(program, send.name)) return std::nullopt;
  }
  const auto expected = expectedOf(program);
  if (!expected) return std::nullopt;
  const auto source = sourceOf(program);
  if (const auto checked = compile(source); !checked)
    return Report{.verdict = Verdict::Rejected,
                  .detail  = formatDiagnostic(checked.error().front())};

  std::set<std::string> declared;
  std::vector<Sent> sends;
  for (const auto &decl : program.kids) {
    if (decl.kind == Kind::Event) declared.insert(decl.name);
    if (decl.kind != Kind::Send) continue;
    auto &send = sends.emplace_back(Sent{.event = decl.name});
    for (const auto &kid : decl.kids)
      send.fields.emplace_back(kid.label, std::get<std::int64_t>(kid.value));
  }
  auto ran = run(source, sends);
  if (!ran)
    return Report{.verdict =
                      ran.error().refused ? Verdict::Refused : Verdict::Broken,
                  .detail = ran.error().detail};
  auto &[outcome, failures] = *ran;
  std::erase_if(outcome.events, [&](const auto &event) {
    return !declared.contains(event.first);
  });
  const auto wrong = difference(expected->outcome, outcome);
  if (wrong.empty()) return Report{};
  // Where the program should fail in some place, that the run says so does not
  // mean that it knows of this.
  const bool aloud = !failures.empty() && !expected->failure;
  return Report{.verdict = aloud ? Verdict::WrongAloud : Verdict::WrongSilently,
                .detail =
                    aloud ? wrong + " (" + failures.front() + ")" : wrong};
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

/// Offers each program that is @p program with the part at @p way gone or made
/// plainer, until one is taken; says whether one was.
bool smaller(const Node &program, const Way &way,
             const std::function<bool(Node)> &offer) {
  const auto at = [](Node &root, const Way &down,
                     const std::size_t length) -> Node & {
    Node *node = &root;
    for (std::size_t i = 0; i < length; ++i) node = &node->kids[down[i]];
    return *node;
  };
  Node without = program;
  auto &parent = at(without, way, way.size() - 1);
  const auto place =
      parent.kids.begin() + static_cast<std::ptrdiff_t>(way.back());
  const Node part = *place;
  parent.kids.erase(place);
  if (offer(std::move(without))) return true;
  // A part in place of the whole: an arm of an `if`, a side of a sum.
  for (const auto &kid : part.kids) {
    Node instead                 = program;
    auto put                     = kid;
    put.label                    = part.label;
    at(instead, way, way.size()) = std::move(put);
    if (offer(std::move(instead))) return true;
  }
  if (part.kind == Kind::Block || part.kind == Kind::If) {
    // The statements of a block, where the statement with it stood.
    for (const auto &kid : part.kids) {
      if (kid.kind != Kind::Block) continue;
      Node opened = program;
      auto &into  = at(opened, way, way.size() - 1).kids;
      const auto from =
          into.erase(into.begin() + static_cast<std::ptrdiff_t>(way.back()));
      into.insert(from, kid.kids.begin(), kid.kids.end());
      if (offer(std::move(opened))) return true;
    }
  }
  if (part.type != Type::Unit && !part.kids.empty() &&
      part.kind != Kind::Field && part.kind != Kind::Def &&
      part.kind != Kind::Let && part.kind != Kind::Assign &&
      part.kind != Kind::Signature) {
    Node plain       = program;
    auto &node       = at(plain, way, way.size());
    const auto label = node.label;
    node             = {.kind  = Kind::Literal,
                        .type  = part.type,
                        .value = part.type == Type::Str ? Value{std::string{"a"}}
                                 : part.type == Type::Bool ? Value{true}
                                                           : Value{std::int64_t{1}},
                        .label = label};
    if (offer(std::move(plain))) return true;
  }
  return false;
}

} // namespace

Node shrink(Node program, const std::function<bool(const Node &)> &same,
            std::size_t tries) {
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
      if (smaller(Node{program}, ways[i], offer))
        changed = true;
      else
        ++i;
    }
  }
  return program;
}

std::set<std::string> subjectsOf(const Node &program) {
  static const std::map<Kind, std::string_view> kSubjects{
      {Kind::Extends, "extends"},
      {Kind::Key, "key"},
      {Kind::Requires, "requires"},
      {Kind::Ensures, "ensures"},
      {Kind::Guard, "guard"},
      {Kind::Priority, "priority"},
      {Kind::BeliefHandler, "belief handler"},
      {Kind::Plan, "plan"},
      {Kind::Skill, "skill"},
      {Kind::OnInstall, "on install"},
      {Kind::Behavior, "behavior"},
      {Kind::If, "if"},
      {Kind::For, "for"},
      {Kind::While, "while"},
      {Kind::Return, "return"},
      {Kind::Fail, "fail"},
      {Kind::Consume, "consume"},
      {Kind::Emit, "emit"},
      {Kind::EmitVar, "emit of a local"},
      {Kind::Believe, "believe"},
      {Kind::Forget, "forget"},
      {Kind::Revise, "revise"},
      {Kind::Install, "install"},
      {Kind::Uninstall, "uninstall"},
      {Kind::Mount, "mount"},
      {Kind::Unmount, "unmount"},
      {Kind::Adopt, "adopt"},
      {Kind::Call, "call"},
      {Kind::SkillCall, "skill call"},
      {Kind::Conditional, "if value"},
      {Kind::Index, "index"},
      {Kind::Static, "static"},
      {Kind::Either, "alternatives"},
      {Kind::Not, "not"},
      {Kind::Or, "or"},
      {Kind::And, "and"},
  };
  std::set<std::string> found;
  const std::function<void(const Node &)> walk = [&](const Node &node) {
    if (const auto name = kSubjects.find(node.kind); name != kSubjects.end())
      found.emplace(name->second);
    if (node.kind == Kind::Arithmetic && (node.name == "/" || node.name == "%"))
      found.insert("division");
    for (const auto &kid : node.kids) walk(kid);
  };
  walk(program);
  return found;
}

// -- Words that make no difference
// -----------------------------------------------

namespace {

/// The id of the module that @p source compiles to.
std::expected<zigzag::vortex::abi::ModuleId, std::string>
moduleIdOf(const std::string_view source) try {
  Store lineage;
  zigzag::ArenaManifold stage;
  auto filed = fileDimensionVocabulary(lineage, stage, {});
  if (!filed) return std::unexpected(filed.error());
  zigzag::vortex::WorkerContext context{&filed->fold, &lineage};
  auto artifacts = compileArtifacts(source);
  if (!artifacts)
    return std::unexpected(formatDiagnostic(artifacts.error().front()));
  auto image = lowerProgram(artifacts->program, context.core, context.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return std::unexpected(formatDiagnostic(image.error().front()));
  if (!image->unlowered.empty())
    return std::unexpected(formatDiagnostic(image->unlowered.front().why));
  // A declaration is passed on to the programs that import it as it is written.
  // Its words count here only where this program's own code reads them.
  image->shared.clear();
  auto host = loadAgentImage(&filed->fold, &lineage, context.core, *image);
  if (!host) return std::unexpected(host.error());
  const auto id = host->id;
  if (auto unloaded = unloadAgentImage(*host); !unloaded)
    return std::unexpected(unloaded.error());
  return id;
} catch (const std::exception &error) {
  return std::unexpected(error.what());
}

/// The words that are names to the lexer and head a clause to the parser.
const std::set<std::string, std::less<>> kClauses{
    "as",       "by",       "ensures", "extends", "implements",
    "priority", "requires", "succeed", "when",    "within"};

/// The words that could stand where @p token does.
std::vector<std::string> insteadOf(const Token &token,
                                   const std::vector<Token> &tokens) {
  static const std::map<std::string_view, std::vector<std::string>> kOthers{
      {"true", {"false"}},    {"false", {"true"}},
      {"==", {"!="}},         {"!=", {"=="}},
      {"<", {">="}},          {"<=", {">"}},
      {">", {"<="}},          {">=", {"<"}},
      {"+", {"-"}},           {"-", {"+"}},
      {"*", {"+"}},           {"/", {"*"}},
      {"%", {"*"}},           {"&", {"|"}},
      {"|", {"&"}},           {"++", {}},
      {"key", {""}},          {"not", {""}},
      {"consume", {"()"}},    {"native", {""}},
      {"preempts", {""}},     {"requires", {}},
      {"ensures", {}},        {"believe", {"revise"}},
      {"revise", {"forget"}}, {"tell", {"untell"}},
      {"untell", {"tell"}},   {"for", {}},
  };
  switch (token.kind) {
  case TokenKind::IntegerLiteral:
    return {token.text == "7" ? "8" : "7"};
  case TokenKind::FloatLiteral:
    return {token.text == "7.5" ? "8.5" : "7.5"};
  case TokenKind::DurationLiteral:
    return {token.text == "7s" ? "8s" : "7s", token.text + "0"};
  case TokenKind::StringLiteral:
    return {token.text == "\"qq\"" ? "\"rr\"" : "\"qq\""};
  case TokenKind::Identifier: {
    // Another name of the program: one that does not fit is refused. A name
    // that stands once is of something that nothing uses.
    std::map<std::string, int> names;
    for (const auto &other : tokens)
      if (other.kind == TokenKind::Identifier && !kClauses.contains(other.text))
        ++names[other.text];
    if (names[token.text] < 2) return {};
    names.erase(token.text);
    return names | std::views::keys | std::ranges::to<std::vector>();
  }
  default:
    break;
  }
  const auto found = kOthers.find(token.text);
  return found == kOthers.end() ? std::vector<std::string>{} : found->second;
}

} // namespace

std::expected<std::vector<Unused>, std::string>
unusedWords(const std::string_view source) {
  const auto id = moduleIdOf(source);
  if (!id) return std::unexpected(id.error());
  const auto tokens = Lexer(source).tokenize();
  if (!tokens) return std::unexpected(formatDiagnostic(tokens.error()));
  std::vector<Unused> out;
  std::string under;
  for (const auto &token : *tokens) {
    if (token.kind == TokenKind::Keyword || kClauses.contains(token.text))
      under = token.text;
    for (const auto &instead : insteadOf(token, *tokens)) {
      std::string changed{source};
      changed.replace(token.loc.offset, token.text.size(), instead);
      // The checker and the compiler refuse most changes; one that gives the
      // same module is a word that nothing after them reads.
      if (const auto other = moduleIdOf(changed); other && *other == *id) {
        out.push_back({.line    = token.loc.line,
                       .column  = token.loc.column,
                       .word    = token.text,
                       .instead = instead,
                       .under   = under});
        break;
      }
    }
  }
  return out;
}

} // namespace xanadu::vagent::fuzz
