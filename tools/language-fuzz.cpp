/**
 * @file language-fuzz.cpp
 * @brief `language-fuzz`: looks for programs of VQL, Vicon, Vprolog, VLACE and
 *        VPL that do something other than what the design says, and for sources
 *        that break their front ends.
 */
#include <poll.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../tests/fuzz/languages/frame.hpp"

namespace {

using namespace xanadu::fuzz;

constexpr std::string_view kUsage =
    "usage: language-fuzz LANGUAGE [--seed N] [--count N] [--seconds N]\n"
    "                     [--jobs N] [--route NAME] [--without FEATURE]...\n"
    "                     [--as-built FAULT]... [--past-known]\n"
    "                     [--spoil]\n"
    "       language-fuzz LANGUAGE --show N\n"
    "       language-fuzz LANGUAGE --found\n"
    "\n"
    "LANGUAGE is vql, vicon, vprolog, vlace or vpl. Makes COUNT programs from\n"
    "SEED on, for SECONDS at most if given, runs each, and holds what it does\n"
    "against the design. One example is shown for each kind of fault, made as\n"
    "small as it gets. --route takes another way to run them than the\n"
    "language's first (`mesh`), and --without leaves out a feature whose\n"
    "faults are known. --as-built puts a known fault into the model too, so\n"
    "that what else is wrong shows, and --past-known does both for all that\n"
    "are open. --spoil breaks the sources first: a front end is then to\n"
    "refuse them or run them, and never to crash or take an open bracket.\n"
    "--show prints the program of one seed and what comes of it on each\n"
    "route. --found runs the faults that were found before.\n"
    "The exit code is 1 if a fault was found.\n";

/// How long one program may take before it counts as one that never ends.
constexpr unsigned kPatience = 20;

struct Options {
  const Language *language{nullptr};
  const Route *route{nullptr};
  std::uint64_t seed{1};
  std::uint64_t count{1000};
  std::uint64_t seconds{0}; ///< to draw programs for; 0 = no limit
  unsigned jobs{4};
  bool spoil{false};
  bool found{false};
  bool pastKnown{false};
  std::set<std::string, std::less<>> without;
  std::optional<std::uint64_t> show;
};

std::optional<Options> parse(const std::vector<std::string_view> &args) {
  Options out;
  std::string_view route;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto which = args[i];
    const auto next  = [&] {
      return i + 1 < args.size() ? args[++i] : std::string_view{};
    };
    if (which == "--spoil") {
      out.spoil = true;
    } else if (which == "--past-known") {
      out.pastKnown = true;
    } else if (which == "--found") {
      out.found = true;
    } else if (which == "--route") {
      route = next();
    } else if (which == "--without") {
      out.without.emplace(next());
    } else if (which == "--as-built") {
      knownFaults().emplace(next());
    } else if (which == "--seed" || which == "--count" || which == "--jobs" ||
               which == "--show" || which == "--seconds") {
      const auto text = next();
      std::uint64_t value{};
      const auto end  = text.data() + text.size();
      const auto done = std::from_chars(text.data(), end, value);
      if (text.empty() || done.ec != std::errc{} || done.ptr != end)
        return std::nullopt;
      if (which == "--seed") out.seed = value;
      if (which == "--count") out.count = value;
      if (which == "--seconds") out.seconds = value;
      if (which == "--jobs")
        out.jobs =
            static_cast<unsigned>(std::clamp<std::uint64_t>(value, 1, 64));
      if (which == "--show") out.show = value;
    } else {
      for (const auto *language : languages())
        if (language->name == which) out.language = language;
      if (out.language == nullptr || out.language->name != which)
        return std::nullopt;
    }
  }
  if (out.language == nullptr) return std::nullopt;
  if (out.pastKnown) {
    for (const auto each : out.language->aside) out.without.emplace(each);
    for (const auto each : out.language->copied) knownFaults().emplace(each);
  }
  out.route = &out.language->routes.front();
  for (const auto &each : out.language->routes)
    if (each.name == route) out.route = &each;
  if (!route.empty() && out.route->name != route) return std::nullopt;
  return out;
}

Node programOf(const Options &options, const std::uint64_t seed) {
  Choices choices{seed, options.without};
  return options.language->generate(choices);
}

int show(const Options &options, const std::uint64_t seed) {
  const auto &language = *options.language;
  const auto program   = programOf(options, seed);
  const auto answer    = language.expectedOf(program);
  std::cout << language.sourceOf(program);
  if (!answer) {
    std::cout << language.comment
              << " the model has no answer: " << answer.error() << '\n';
    return 0;
  }
  std::cout << language.comment
            << " design: " << (answer->fails ? "to fail" : answer->text)
            << '\n';
  bool wrong = false;
  for (const auto &route : language.routes) {
    const auto ran    = route.run(language.sourceOf(program));
    const auto report = judge(*answer, ran);
    wrong             = wrong || faulty(report.verdict);
    std::cout << std::format("{} {}: {}; {}\n", language.comment, route.name,
                             verdictName(report.verdict), report.detail);
  }
  return wrong ? 1 : 0;
}

int runFound(const Options &options) {
  const auto &language = *options.language;
  int changed          = 0;
  for (const auto &fault : language.found) {
    const Route *route = &language.routes.front();
    for (const auto &each : language.routes)
      if (each.name == fault.route) route = &each;
    const auto ran = runAlone(*route, fault.source);
    const bool right =
        ran.how == fault.right.how &&
        (ran.how != Ran::How::Answered || ran.text == fault.right.text);
    if (right == fault.open) ++changed;
    std::cout << std::format(
        "== {} ({}{})\n{}\n{}\n{} it {} \"{}\"; it {} \"{}\"\n\n", fault.name,
        right ? "right" : "wrong", right == fault.open ? ", CHANGED" : "",
        fault.what, fault.source, language.comment, howName(ran.how), ran.text,
        "should", fault.right.text);
  }
  for (const auto &missing : language.missing) {
    const auto ran = runAlone(language.routes.front(), missing.source);
    std::cout << std::format("-- {} ({}): {} \"{}\"\n{}\n\n", missing.name,
                             missing.where, howName(ran.how), ran.text,
                             missing.source);
  }
  return changed == 0 ? 0 : 1;
}

/// One line a worker sends: a tab between the parts, `\n` spelled out.
std::string packed(const std::vector<std::string> &parts) {
  std::string out;
  for (const auto &part : parts) {
    if (!out.empty()) out += '\t';
    for (const char c : part)
      if (c == '\n')
        out += "\\n";
      else if (c == '\\')
        out += "\\\\";
      else
        out += c == '\t' ? ' ' : c;
  }
  return out + '\n';
}

std::vector<std::string> unpacked(const std::string &line) {
  std::vector<std::string> out(1);
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\t') {
      out.emplace_back();
    } else if (line[i] == '\\' && i + 1 < line.size()) {
      out.back() += line[++i] == 'n' ? '\n' : line[i];
    } else {
      out.back() += line[i];
    }
  }
  return out;
}

/// The numbers and names of a message out, so that messages of one kind are
/// one.
std::string kindOf(const std::string &detail) {
  std::string out;
  bool quoted = false;
  for (const char c : detail) {
    if (c == '"' || c == '\'') quoted = !quoted;
    if (c == '\n') break;
    if (quoted && c != '"' && c != '\'') continue;
    if (c >= '0' && c <= '9') {
      if (out.empty() || out.back() != '#') out += '#';
    } else {
      out += c;
    }
  }
  return out.substr(0, 160);
}

std::string joined(const std::set<std::string> &subjects) {
  std::string out;
  for (const auto &subject : subjects)
    out += (out.empty() ? "" : ", ") + subject;
  return out.empty() ? "plain parts" : out;
}

using Send = std::function<void(const std::vector<std::string> &)>;

/// Runs a spoiled source: anything but a crash, a hang or an exception that is
/// no message goes, and an open bracket is to be told.
void trySpoiled(const Options &options, const std::uint64_t seed,
                const Send &send) {
  const auto &language = *options.language;
  const auto source    = language.sourceOf(programOf(options, seed));
  Choices choices{seed ^ 0x5bd1e995U};
  const auto open =
      choices.chance(30) ? unclosed(language, source, choices) : std::nullopt;
  const auto text = open ? *open : mutated(source, choices);
  const auto ran  = options.route->run(text);
  if (ran.how == Ran::How::Broken)
    send({"broken", kindOf(ran.text), std::to_string(seed), ran.text, text});
  else if (open && ran.how != Ran::How::Rejected &&
           ran.how != Ran::How::Refused && ran.how != Ran::How::Failed)
    send({"an open bracket is taken", std::string{howName(ran.how)},
          std::to_string(seed), ran.text, text});
  else
    send({std::string{howName(ran.how)}, ""});
}

struct Place {
  std::uint64_t index;
  bool shrinking;
};

/// The programs of every JOBSth seed from @p from on; the lines go to @p into.
void work(const Options &options, const unsigned which,
          const std::uint64_t from, Place *at, const int into) {
  const auto &language = *options.language;
  const auto &route    = *options.route;
  const rlimit room{.rlim_cur = 6UL << 30U, .rlim_max = 6UL << 30U};
  std::ignore     = setrlimit(RLIMIT_AS, &room);
  const Send send = [&](const std::vector<std::string> &parts) {
    const auto line = packed(parts);
    for (std::size_t sent = 0; sent < line.size();) {
      const auto n = write(into, line.data() + sent, line.size() - sent);
      if (n < 0) std::_Exit(3);
      sent += static_cast<std::size_t>(n);
    }
  };
  // The subjects of the faults that a worker made smaller. A later program with
  // all of one of them most likely shows that fault again; what else may be
  // wrong in it shows in the many programs that are without.
  std::vector<std::set<std::string>> known;
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds{options.seconds};
  for (std::uint64_t i = from; i < options.count; i += options.jobs) {
    if (options.seconds != 0 && std::chrono::steady_clock::now() >= until)
      return;
    const auto seed = options.seed + i;
    at[which]       = {.index = i, .shrinking = false};
    alarm(kPatience);
    if (options.spoil) {
      trySpoiled(options, seed, send);
      continue;
    }
    const auto program = programOf(options, seed);
    const auto report  = tryProgram(language, route, program);
    if (!report) {
      send({"none"});
      continue;
    }
    if (!faulty(report->verdict)) {
      send({std::string{verdictName(report->verdict)},
            report->verdict == Verdict::Refused ? kindOf(report->detail) : ""});
      continue;
    }
    const auto subjects = subjectsOf(language, program);
    const auto again    = std::ranges::find_if(known, [&](const auto &fault) {
      return std::ranges::includes(subjects, fault);
    });
    if (again != known.end()) {
      send(
          {std::string{verdictName(report->verdict)}, joined(*again), "again"});
      continue;
    }
    at[which].shrinking = true;
    const bool said     = report->verdict == Verdict::Rejected ||
                      report->verdict == Verdict::Broken ||
                      report->verdict == Verdict::WrongAloud;
    const auto small = shrink(language, program, [&](const Node &next) {
      alarm(kPatience);
      const auto ran = tryProgram(language, route, next);
      return ran && ran->verdict == report->verdict &&
             (!said || kindOf(ran->detail) == kindOf(report->detail));
    });
    const auto last  = tryProgram(language, route, small);
    known.push_back(subjectsOf(language, small));
    send({std::string{verdictName(report->verdict)}, joined(known.back()),
          std::to_string(seed), last ? last->detail : "",
          language.sourceOf(small)});
  }
}

/// What a crashing seed's source is, in a process of its own for each try.
std::string crashSource(const Options &options, const std::uint64_t seed,
                        const int signal) {
  const auto &language = *options.language;
  const auto program   = programOf(options, seed);
  if (options.spoil) {
    Choices choices{seed ^ 0x5bd1e995U};
    const auto source = language.sourceOf(program);
    const auto open =
        choices.chance(30) ? unclosed(language, source, choices) : std::nullopt;
    return open ? *open : mutated(source, choices);
  }
  const auto crashes = [&](const Node &next) {
    const auto pid = fork();
    if (pid == 0) {
      alarm(5);
      std::ignore = tryProgram(language, *options.route, next);
      std::_Exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == signal;
  };
  return language.sourceOf(
      shrink(language, program, crashes, signal == SIGALRM ? 60 : 400));
}

int search(const Options &options) {
  auto *const places = static_cast<Place *>(
      mmap(nullptr, sizeof(Place) * options.jobs, PROT_READ | PROT_WRITE,
           MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  if (places == MAP_FAILED) return 2;
  const auto started = std::chrono::steady_clock::now();
  std::vector<pid_t> pids(options.jobs);
  std::vector<pollfd> open(options.jobs);
  std::vector<std::string> said(options.jobs);
  const auto start = [&](const unsigned i, const std::uint64_t from) {
    std::array<int, 2> ends{};
    if (pipe(ends.data()) != 0) return false;
    std::cout.flush();
    const auto pid = fork();
    if (pid == 0) {
      close(ends[0]);
      auto left = options;
      if (options.seconds != 0) {
        const auto gone = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::steady_clock::now() - started)
                              .count();
        left.seconds = static_cast<std::uint64_t>(gone) >= options.seconds
                           ? 1
                           : options.seconds - static_cast<std::uint64_t>(gone);
      }
      work(left, i, from, places, ends[1]);
      std::_Exit(0);
    }
    close(ends[1]);
    pids[i] = pid;
    open[i] = {.fd = ends[0], .events = POLLIN, .revents = 0};
    return true;
  };
  for (unsigned i = 0; i < options.jobs; ++i)
    if (!start(i, i)) return 2;

  struct Crash {
    std::uint64_t seed;
    int signal;
    bool shrinking;
  };
  std::vector<Crash> crashes;
  for (auto left = options.jobs; left > 0;) {
    if (poll(open.data(), open.size(), -1) < 0) return 2;
    for (unsigned i = 0; i < open.size(); ++i) {
      if (open[i].fd < 0 || open[i].revents == 0) continue;
      std::array<char, 65536> buffer{};
      const auto got = read(open[i].fd, buffer.data(), buffer.size());
      if (got > 0) {
        said[i].append(buffer.data(), static_cast<std::size_t>(got));
        continue;
      }
      close(open[i].fd);
      open[i].fd = -1; // poll passes over it
      int status = 0;
      waitpid(pids[i], &status, 0);
      if (WIFSIGNALED(status) && crashes.size() < 200) {
        crashes.push_back({.seed      = options.seed + places[i].index,
                           .signal    = WTERMSIG(status),
                           .shrinking = places[i].shrinking});
        // The line that it was in the middle of is lost.
        said[i].erase(said[i].rfind('\n') + 1);
        if (start(i, places[i].index + options.jobs)) continue;
      }
      --left;
    }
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
  std::size_t tried = crashes.size();
  for (const auto &text : said) {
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
  }

  const auto took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - started)
          .count();
  std::cout << std::format("{} programs from seed {} on {} {}, {:.0f} s\n",
                           tried, options.seed, options.language->name,
                           options.route->name, took);
  if (!crashes.empty())
    std::cout << std::format("{:7}  crashed or never ended\n", crashes.size());
  for (const auto &[name, count] : verdicts)
    std::cout << std::format("{:7}  {}\n", count,
                             name == "none" ? "without an answer from the model"
                                            : name);
  if (!refusals.empty()) std::cout << "\nRefused:\n";
  for (const auto &[why, count] : refusals)
    std::cout << std::format("{:7}  {}\n", count, why);
  for (const auto &[key, found] : faults)
    std::cout << std::format("\n== {}: {} ({} more, seed {})\n{}\n{}\n",
                             key.first, key.second,
                             found.count - 1 + likely[key.second], found.seed,
                             found.detail, found.source);
  std::map<int, int> shown;
  for (const auto &crash : crashes) {
    if (++shown[crash.signal] > 4) continue;
    std::cout << std::format(
        "\n== {} (seed {}{})\n{}\n",
        crash.signal == SIGALRM ? std::string{"never ends"}
                                : std::format("signal {}", crash.signal),
        crash.seed, crash.shrinking ? ", while made smaller" : "",
        crashSource(options, crash.seed, crash.signal));
  }
  return !crashes.empty() || !faults.empty() ? 1 : 0;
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
  if (options->found) return runFound(*options);
  return search(*options);
}
