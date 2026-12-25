/**
 * @file vagent-fuzz.cpp
 * @brief `vagent-fuzz`: looks for VAgent programs that do something other than
 *        what the design says, and for words that the compiler does not read.
 */
#include <poll.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../tests/fuzz/vagent_language.hpp"

namespace {

using namespace xanadu::vagent::fuzz;

constexpr std::string_view kUsage =
    "usage: vagent-fuzz [--seed N] [--count N] [--seconds N] [--jobs N]\n"
    "                   [--new]\n"
    "       vagent-fuzz [--new] --show N\n"
    "       vagent-fuzz FILE...\n"
    "\n"
    "Makes COUNT programs from SEED on, for SECONDS at most if given, runs\n"
    "each, and holds what it does against the design. One example is shown\n"
    "for each kind of fault, made as small as it gets. --new leaves out what\n"
    "has a fault that is known (tests/fuzz/vagent_language_known.cpp), so all\n"
    "it finds is new. --show prints the program of one seed and what comes of\n"
    "it. With FILEs, it looks for words in them that the compiler does not\n"
    "read: with another in its place, the program is still the same.\n"
    "The exit code is 1 if a fault or such a word was found.\n";

struct Options {
  std::uint64_t seed{1};
  std::uint64_t count{1000};
  std::uint64_t seconds{0}; ///< to draw programs for; 0 = no limit
  unsigned jobs{4};
  Faults faults{Faults::Any};
  std::optional<std::uint64_t> show;
  std::vector<std::string> files;
};

std::optional<Options> parse(const std::vector<std::string_view> &args) {
  Options out;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto number = [&]() -> std::optional<std::uint64_t> {
      if (i + 1 >= args.size()) return std::nullopt;
      const auto text = args[++i];
      std::uint64_t value{};
      const auto end  = text.data() + text.size();
      const auto done = std::from_chars(text.data(), end, value);
      return done.ec == std::errc{} && done.ptr == end ? std::optional{value}
                                                       : std::nullopt;
    };
    if (args[i] == "--new") {
      out.faults = Faults::New;
    } else if (args[i] == "--seed" || args[i] == "--count" ||
               args[i] == "--jobs" || args[i] == "--show" ||
               args[i] == "--seconds") {
      const auto which = args[i];
      const auto value = number();
      if (!value) return std::nullopt;
      if (which == "--seed") out.seed = *value;
      if (which == "--count") out.count = *value;
      if (which == "--seconds") out.seconds = *value;
      if (which == "--jobs")
        out.jobs =
            static_cast<unsigned>(std::clamp<std::uint64_t>(*value, 1, 64));
      if (which == "--show") out.show = *value;
    } else if (args[i].starts_with("-")) {
      return std::nullopt;
    } else {
      out.files.emplace_back(args[i]);
    }
  }
  return out;
}

Node programOf(const Options &options, const std::uint64_t seed) {
  Choices choices{seed};
  return generate(choices, options.faults);
}

std::string sendsOf(const Node &program) {
  std::string out;
  for (const auto &decl : program.kids) {
    if (decl.kind != Kind::Send) continue;
    std::string fields;
    for (const auto &kid : decl.kids)
      fields += std::format("{}{}: {}", fields.empty() ? "" : ", ", kid.label,
                            std::get<std::int64_t>(kid.value));
    out += std::format(" --send '{}{{{}}}'", decl.name, fields);
  }
  return out;
}

bool faulty(const Verdict verdict) {
  return verdict != Verdict::Right && verdict != Verdict::Refused;
}

int show(const Options &options, const std::uint64_t seed) {
  const auto program = programOf(options, seed);
  const auto report  = tryProgram(program);
  std::cout << sourceOf(program) << "// vagent run FILE" << sendsOf(program)
            << "\n// "
            << (report ? std::format("{}: {}", verdictName(report->verdict),
                                     report->detail)
                       : "the model has no answer")
            << '\n';
  return report && faulty(report->verdict) ? 1 : 0;
}

/// Prints what @p source has that makes no difference; says whether it has.
bool words(const std::string &name, const std::string &source) {
  const auto unused = unusedWords(source);
  if (!unused) {
    std::cout << name << ": " << unused.error() << '\n';
    return false;
  }
  for (const auto &word : *unused)
    std::cout << std::format("{}:{}:{}: '{}' under '{}' could be '{}'\n", name,
                             word.line, word.column, word.word, word.under,
                             word.instead);
  return !unused->empty();
}

/// One line a worker sends: a tab between the parts, `\n` spelled out.
std::string packed(const std::vector<std::string> &parts) {
  std::string out;
  for (const auto &part : parts) {
    if (!out.empty()) out += '\t';
    for (const char c : part)
      if (c == '\n')
        out += "\\n";
      else
        out += c;
  }
  return out + '\n';
}

std::vector<std::string> unpacked(const std::string &line) {
  std::vector<std::string> out(1);
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\t') {
      out.emplace_back();
    } else if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == 'n') {
      out.back() += '\n';
      ++i;
    } else {
      out.back() += line[i];
    }
  }
  return out;
}

/// The digits of a message out, so that messages of one kind are one.
std::string kindOf(const std::string &detail) {
  std::string out;
  for (const char c : detail) {
    if (c >= '0' && c <= '9') {
      if (out.empty() || out.back() != '#') out += '#';
    } else {
      out += c;
    }
  }
  return out;
}

std::string joined(const std::set<std::string> &subjects) {
  std::string out;
  for (const auto &subject : subjects)
    out += (out.empty() ? "" : ", ") + subject;
  return out.empty() ? "plain statements" : out;
}

/// The message of a diagnostic, without the place.
std::string messageOf(const std::string &detail) {
  return kindOf(detail.substr(detail.find(' ') + 1));
}

/// The programs of every JOBSth seed; the lines go to @p into.
void work(const Options &options, const unsigned which, std::uint64_t *at,
          const int into) {
  const auto send = [&](const std::vector<std::string> &parts) {
    const auto line = packed(parts);
    if (write(into, line.data(), line.size()) < 0) std::_Exit(3);
  };
  // The subjects of the faults that a worker made smaller. A later program with
  // all of one of them most likely shows that fault again; what else may be
  // wrong in it shows in the many programs that are without.
  std::vector<std::set<std::string>> known;
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds{options.seconds};
  for (std::uint64_t i = which; i < options.count; i += options.jobs) {
    if (options.seconds != 0 && std::chrono::steady_clock::now() >= until)
      return;
    const auto seed    = options.seed + i;
    *at                = seed;
    const auto program = programOf(options, seed);
    const auto report  = tryProgram(program);
    if (!report) {
      send({"none"});
      continue;
    }
    if (!faulty(report->verdict)) {
      send({std::string{verdictName(report->verdict)},
            report->verdict == Verdict::Refused ? messageOf(report->detail)
                                                : ""});
      continue;
    }
    const auto subjects = subjectsOf(program);
    const auto again    = std::ranges::find_if(known, [&](const auto &fault) {
      return std::ranges::includes(subjects, fault);
    });
    if (again != known.end()) {
      send(
          {std::string{verdictName(report->verdict)}, joined(*again), "again"});
      continue;
    }
    const auto small = shrink(program, [&](const Node &next) {
      const auto ran = tryProgram(next);
      return ran && ran->verdict == report->verdict &&
             (report->verdict != Verdict::Rejected ||
              messageOf(ran->detail) == messageOf(report->detail));
    });
    const auto last  = tryProgram(small);
    known.push_back(subjectsOf(small));
    send({std::string{verdictName(report->verdict)}, joined(known.back()),
          std::to_string(seed), last ? last->detail : "",
          sourceOf(small) + "// vagent run FILE" + sendsOf(small) + '\n'});
  }
}

int search(const Options &options) {
  auto *const seeds = static_cast<std::uint64_t *>(
      mmap(nullptr, sizeof(std::uint64_t) * options.jobs,
           PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  if (seeds == MAP_FAILED) return 2;
  struct Worker {
    pid_t pid;
    int from;
  };
  std::vector<Worker> workers;
  for (unsigned i = 0; i < options.jobs; ++i) {
    std::array<int, 2> ends{};
    if (pipe(ends.data()) != 0) return 2;
    std::cout.flush();
    const auto pid = fork();
    if (pid == 0) {
      close(ends[0]);
      work(options, i, seeds + i, ends[1]);
      std::_Exit(0);
    }
    close(ends[1]);
    workers.push_back({pid, ends[0]});
  }

  struct Found {
    std::size_t count{0};
    std::string seed;
    std::string detail;
    std::string source;
  };
  std::map<std::string, std::size_t> verdicts;
  std::map<std::string, std::size_t> refusals;
  std::map<std::pair<std::string, std::string>, Found> faults;
  std::map<std::string, std::size_t> likely;
  std::size_t tried = 0;
  bool broken       = false;
  // All at once, so that no worker waits for its lines to be read.
  std::vector<std::string> said(workers.size());
  std::vector<pollfd> open;
  for (const auto &worker : workers)
    open.push_back({.fd = worker.from, .events = POLLIN, .revents = 0});
  for (auto left = workers.size(); left > 0;) {
    if (poll(open.data(), open.size(), -1) < 0) return 2;
    for (std::size_t i = 0; i < open.size(); ++i) {
      if (open[i].revents == 0) continue;
      std::array<char, 65536> buffer{};
      const auto got = read(open[i].fd, buffer.data(), buffer.size());
      if (got > 0) {
        said[i].append(buffer.data(), static_cast<std::size_t>(got));
        continue;
      }
      close(open[i].fd);
      open[i].fd = -1; // poll passes over it
      --left;
    }
  }
  for (std::size_t i = 0; i < workers.size(); ++i) {
    const auto &text = said[i];
    for (std::size_t from = 0; from < text.size();) {
      const auto end   = text.find('\n', from);
      const auto parts = unpacked(text.substr(from, end - from));
      from             = end == std::string::npos ? text.size() : end + 1;
      ++tried;
      ++verdicts[parts[0]];
      if (parts.size() == 2 && !parts[1].empty()) ++refusals[parts[1]];
      if (parts.size() == 3) ++likely[parts[1]];
      if (parts.size() == 5) {
        auto &found = faults[{parts[0], parts[1]}];
        // The shortest example says most.
        if (found.count++ == 0 || parts[4].size() < found.source.size()) {
          found.seed   = parts[2];
          found.detail = parts[3];
          found.source = parts[4];
        }
      }
    }
    int status = 0;
    waitpid(workers[i].pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      broken = true;
      std::cout << "A worker died at seed " << seeds[i] << '\n';
    }
  }

  std::cout << tried << " programs from seed " << options.seed << '\n';
  for (const auto &[name, count] : verdicts)
    std::cout << std::format("{:7}  {}\n", count,
                             name == "none" ? "without an answer from the model"
                                            : name);
  if (!refusals.empty()) std::cout << "\nRefused:\n";
  for (const auto &[why, count] : refusals)
    std::cout << std::format("{:7}  {}\n", count, why);
  for (const auto &[key, found] : faults)
    std::cout << std::format("\n== {}: {} ({} more, seed {})\n{}\n{}",
                             key.first, key.second,
                             found.count - 1 + likely[key.second], found.seed,
                             found.detail, found.source);
  return broken || !faults.empty() ? 1 : 0;
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(const int argc, char *argv[]) {
  const auto options = parse({argv + 1, argv + argc});
  if (!options) {
    std::cerr << kUsage;
    return 2;
  }
  if (options->show) return show(*options, *options->show);
  if (options->files.empty()) return search(*options);
  bool found = false;
  for (const auto &file : options->files) {
    std::ifstream input{file};
    if (!input) {
      std::cerr << file << ": cannot open source file\n";
      return 2;
    }
    found = words(file, {std::istreambuf_iterator<char>(input), {}}) || found;
  }
  return found ? 1 : 0;
}
