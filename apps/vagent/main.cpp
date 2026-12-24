#include <cctype>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/local_run.hpp"
#include "common/xanadu/vagent/percept_codec.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/mesh_cli.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace {

using zigzag::vortex::WorkerContext;

void usage(std::ostream &out) {
  out << "Usage: vagent [LIMIT-OPTIONS] [MODULE-OPTIONS] check FILE...\n"
         "       vagent [LIMIT-OPTIONS] [MODULE-OPTIONS] run FILE "
         "[--send 'EVENT{f: v, "
         "...}']...\n"
         "       vagent [LIMIT-OPTIONS] --show-limits\n"
         "       vagent --help\n"
         "       vagent --version\n\n"
         "LIMIT-OPTIONS: --settings DIR reads the limits from that settings\n"
         "store instead of the author's system://settings; --no-settings runs\n"
         "on the compiled-in limits; --limit KEY=VALUE (repeatable) overrides\n"
         "one row; --show-limits prints every limit with its source.\n\n"
         "MODULE-OPTIONS: --with PATH=FILE (repeatable), such as\n"
         "lib:geo=geo.vql, lets a program import the module at PATH from a\n"
         "source file in any of the languages; --library DIR (repeatable)\n"
         "finds lib:geo as geo with a language's extension in DIR; --grant\n"
         "PATH=SERVICE (repeatable) grants a module a service it asks for.\n\n"
         "check validates each source unit without running it. run seeds a\n"
         "local lineage, spawns the program's agent on a single-node\n"
         "MeshActorRuntime, wakes it once so the Initialize handler runs,\n"
         "and pumps turns until the actor goes quiescent. Remote sends\n"
         "and spawn/stop requests dispatch through the runtime, so a\n"
         "spawned child runs on the same node as a real second\n"
         "incarnation. Each --send delivers one fielded percept (ints,\n"
         "floats, bools, \"strings\") after genesis; a --send attaches to\n"
         "the FILE it follows.\n";
}

bool readSource(std::string_view path, std::string &source) {
  if (path == "-") {
    source.assign(std::istreambuf_iterator<char>(std::cin), {});
    if (std::cin.bad()) {
      std::cerr << "vagent: cannot read standard input\n";
      return false;
    }
    return true;
  }
  std::ifstream input{std::string(path)};
  if (!input) {
    std::cerr << path << ": cannot open source file\n";
    return false;
  }
  source.assign(std::istreambuf_iterator<char>(input), {});
  if (input.bad()) {
    std::cerr << path << ": cannot read source file\n";
    return false;
  }
  return true;
}

/// Builds the modules @p source imports, or says why one cannot be.
bool provideModules(const xanadu::ProgramModules &modules,
                    std::string_view path, const std::string &source) {
  const auto provided = modules.provide(xanadu::ModuleLanguage::Vagent, source);
  if (!provided) std::cerr << path << ": " << provided.error() << '\n';
  return provided.has_value();
}

bool checkFile(std::string_view path, const xanadu::ProgramModules &modules) {
  std::string source;
  if (!readSource(path, source) || !provideModules(modules, path, source))
    return false;

  // The staged frontend pipeline — parse → resolve → expand → check — owns
  // invocation order; expand is the seam later phases fill.
  const auto imports = xanadu::vagent::moduleImports(modules.vm());
  auto program       = xanadu::vagent::compile(
      source, {}, modules.given() != nullptr ? &imports : nullptr);
  if (!program) {
    for (const auto &diagnostic : program.error()) {
      std::cerr << path << ':' << xanadu::vagent::formatDiagnostic(diagnostic)
                << '\n';
    }
    return false;
  }
  std::cout << path << ": checked\n";
  return true;
}

// One `Name{f: v, ...}` percept the host stages after genesis — the
// fielded send the bare ActorSend `value` string cannot carry.
using SendSpec = xanadu::vagent::PerceptSpec;
using xanadu::vagent::parsePercept;

/// The VM setup of every context the runner builds: the effective limits,
/// then the VQL contract executor a program may need.
std::vector<zigzag::vortex::abi::ProvidedService>
setUpVm(const xanadu::EngineLimits &limits, zigzag::vortex::VortexVM &vm) {
  limits.apply(vm);
  return xanadu::vql::installContractExecutor(vm);
}

bool runFile(std::string_view path, const std::vector<SendSpec> &sends,
             const xanadu::EngineLimits &limits,
             const xanadu::ProgramModules &modules) {
  std::string source;
  if (!readSource(path, source) || !provideModules(modules, path, source))
    return false;
  auto run = xanadu::vagent::runLocally(
      source,
      {.vmSetup =
           [&limits](zigzag::vortex::VortexVM &vm) {
             return setUpVm(limits, vm);
           },
       .compileSetup =
           [&limits](WorkerContext &compile) { limits.apply(compile); },
       .imports = modules.given() != nullptr
                      ? modules.given()->handOut(xanadu::ModuleLanguage::Vagent,
                                                 source)
                      : xanadu::vagent::ImportedModules{},
       // The adapter reads its `vagent.*` rows through the executor's
       // setting channel; the runner's channel is the effective limits.
       .setting = [&limits](std::string_view key) { return limits.value(key); },
       .sends   = sends,
       .turnFailed =
           [path](const std::string_view why) {
             std::cerr << path << ": turn failed (actor down)"
                       << (why.empty() ? "" : ": ") << why << '\n';
           },
       .output = [](const std::string_view text) { std::cout << text; }});
  if (!run) {
    for (const auto &error : run.error())
      std::cerr << path << (error.diagnostic ? ":" : ": ") << error.detail
                << '\n';
    return false;
  }
  for (const auto &event : run->seen)
    std::cout << path << ": saw " << event << '\n';
  for (const auto &[key, value] : run->vars) {
    std::cout << path << ": var " << key << " = ";
    if (!value) {
      std::cout << "(unset)\n";
    } else if (const auto *b = std::get_if<bool>(&*value)) {
      std::cout << (*b ? "true" : "false") << '\n';
    } else if (const auto *n = std::get_if<std::int64_t>(&*value)) {
      std::cout << *n << '\n';
    } else if (const auto *d = std::get_if<double>(&*value)) {
      std::cout << *d << '\n';
    } else if (const auto *text = std::get_if<std::string>(&*value)) {
      std::cout << '"' << *text << "\"\n";
    } else {
      std::cout << "(cell)\n";
    }
  }
  std::cout << path << ": ran " << run->turns << " turns\n";
  return true;
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  if (const auto mesh = zigzag::vortex::mesh::runMeshCommand(
          zigzag::vortex::mesh::Frontend::Vagent,
          xanadu::frontend_runner::sourceRoutes(), argc, argv))
    return *mesh;
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    usage(std::cout);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--version") {
    std::cout << "vagent 0.2.0 (local runner)\n";
    return 0;
  }
  std::vector<std::string> args(argv + 1, argv + argc);
  const auto taken = xanadu::takeLimitOptions(args);
  if (!taken) {
    std::cerr << "vagent: " << taken.error() << '\n';
    return xanadu::kLimitsRefusedExit;
  }
  const auto takenModules = xanadu::takeModuleOptions(args);
  if (!takenModules) {
    std::cerr << "vagent: " << takenModules.error() << '\n';
    return 1;
  }
  // `--show-limits` stands alone; every other run names a command.
  if (!taken->showLimits && args.size() < 2) {
    usage(std::cerr);
    return 2;
  }
  auto started = xanadu::startLimits("vagent", *taken, std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  const auto &limits = started.limits->get();
  if (args.empty() || (args.front() != "check" && args.front() != "run")) {
    usage(std::cerr);
    return 2;
  }
  const auto modules = xanadu::ProgramModules::open(*takenModules, limits);
  if (!modules) {
    std::cerr << "vagent: " << modules.error() << '\n';
    return 1;
  }
  const bool run = args.front() == "run";
  // A --send binds to the FILE before it: the arg walk groups each
  // file with the sends that trail it, then runs the pairs in order.
  std::vector<std::pair<std::string, std::vector<SendSpec>>> units;
  try {
    for (std::size_t index = 1; index < args.size(); ++index) {
      const std::string_view arg{args[index]};
      if (arg == "--send") {
        if (!run || units.empty() || index + 1 >= args.size()) {
          usage(std::cerr);
          return 2;
        }
        const auto spec = parsePercept(args[++index]);
        if (!spec) {
          std::cerr << "vagent: malformed --send '" << args[index]
                    << "' — expected EVENT{f: v, ...}\n";
          return 2;
        }
        units.back().second.push_back(*spec);
        continue;
      }
      units.emplace_back(std::string{arg}, std::vector<SendSpec>{});
    }
    bool valid = true;
    for (const auto &[file, sends] : units)
      valid = (run ? runFile(file, sends, limits, *modules)
                   : checkFile(file, *modules)) &&
              valid;
    return valid ? 0 : 1;
  } catch (const std::exception &error) {
    std::cerr << "vagent: " << error.what() << '\n';
    return 1;
  }
}
