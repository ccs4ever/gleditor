/**
 * @file main.cpp
 * @brief Standalone VPL Bytecode Compiler CLI (vplc).
 *
 * Compiles VPL array expressions into Vortex bytecode on an ArenaManifold or
 * Store. Supports executable store targets (home/d.spin ending in Halt) and
 * module store targets (one module on home/d.stdlib that exports every name the
 * program sets, and its result; vortex-module-abi.md §11.2), as well as AST
 * dumps and disassembled opcode listings.
 */
#include <argparse/argparse.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/parser.hpp"

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  argparse::ArgumentParser program("vplc", "1.0.0");

  program.add_argument("file")
      .help("Path to VPL source file")
      .default_value(std::string(""));

  program.add_argument("-e", "--eval")
      .help("Compile inline VPL expression")
      .default_value(std::string(""));

  program.add_argument("-o", "--output")
      .help("Path to output store directory")
      .default_value(std::string(""));

  program.add_argument("--executable")
      .help("Produce an executable store (home/d.spin) [default]")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--module")
      .help("Produce a module store with this module path (home/d.stdlib)")
      .default_value(std::string(""));

  program.add_argument("--view")
      .help("The name the module exports the value the program ends with "
            "under; every name the program sets is exported as itself")
      .default_value(std::string("main"));

  program.add_argument("--dump-ast")
      .help("Print formatted AST representation")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--dump-asm")
      .help("Disassemble generated Vortex bytecode")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("-O", "--optimize")
      .help("Enable compiler optimization passes")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--headless")
      .help("Run headless (no display)")
      .default_value(false)
      .implicit_value(true);

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    program.parse_args(argc, argv);
  } catch (const std::exception &err) {
    std::cerr << "Error: " << err.what() << "\n";
    std::cerr << program;
    return 1;
  }

  auto started = xanadu::startLimits("vplc", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  auto vplText = program.get<std::string>("--eval");
  auto vplFile = program.get<std::string>("file");

  // Where the program's imports are looked for first.
  const auto folder = vplText.empty()
                          ? std::filesystem::path(vplFile).parent_path()
                          : std::filesystem::path{};
  if (vplText.empty() && !vplFile.empty()) {
    std::ifstream ifs(vplFile);
    if (!ifs) {
      std::cerr << "Error: cannot open source file: " << vplFile << "\n";
      return 1;
    }
    vplText.assign((std::istreambuf_iterator<char>(ifs)),
                   (std::istreambuf_iterator<char>()));
  }

  if (vplText.empty()) {
    std::cerr << "Error: no VPL source specified. Provide a source file or use "
                 "-e \"<vpl-code>\".\n";
    return 1;
  }

  const auto outPath    = program.get<std::string>("--output");
  const auto modulePath = program.get<std::string>("--module");
  // The author's own, so that the saved store has its text when another program
  // reads it.
  xanadu::Store store(xanadu::PermascrollRegistry::instance().defaultUser());
  // A module's code names home, which promotion keeps only as the store's
  // own home, so a module bound for a store compiles over that store.
  std::optional<zigzag::Manifold> fold;
  if (!outPath.empty()) try {
      std::filesystem::create_directories(outPath);
      if (std::filesystem::exists(outPath + "/ops.nodes")) store.load(outPath);
      if (!modulePath.empty()) {
        if (!store.homeCell())
          std::ignore = store.sliceGenesis(store.allVersions().empty()
                                               ? xanadu::MicroversionId{}
                                               : store.primaryCurrentVersion());
        fold = store.rebuildManifold(store.primaryCurrentVersion());
      }
    } catch (const std::exception &error) {
      std::cerr << "Export failed: " << error.what() << "\n";
      return 1;
    }
  const auto arena =
      fold ? std::make_unique<zigzag::ArenaManifold>(&*fold, store)
           : std::make_unique<zigzag::ArenaManifold>();
  zigzag::vortex::VortexCore core(*arena);
  zigzag::vortex::VortexVM vm(core);
  limits.get().apply(vm);
  // The modules it imports are built apart and copied onto the core it is
  // compiled on, which may be a store's and then has the standard library
  // their code calls.
  zigzag::vortex::VortexStdLib stdlib(core, vm);
  limits.get().apply(stdlib);
  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "vplc: " << modules.error() << "\n";
    return 1;
  }
  auto provided =
      modules->provide(xanadu::ModuleLanguage::Vpl, vplText, folder);
  if (provided)
    provided =
        modules->handOut(xanadu::ModuleLanguage::Vpl, vplText).provide(vm);
  if (!provided) {
    std::cerr << "vplc: " << provided.error() << "\n";
    return 1;
  }
  // After the imports are there: a name that imports a value is no function.
  std::shared_ptr<xanadu::vpl::Program> ast;
  try {
    xanadu::vpl::Parser parser(vplText, xanadu::vpl::importedValues(vm));
    ast = parser.parseProgram();
    if (!ast) {
      std::cerr << "Parse error: received null AST from parser\n";
      return 1;
    }
  } catch (const std::exception &err) {
    std::cerr << "Parse error: " << err.what() << "\n";
    return 1;
  }

  if (program.get<bool>("--dump-ast")) {
    std::cout << xanadu::vpl::VPLCompiler::renderAST(*ast) << "\n";
  }

  xanadu::vpl::VPLCompiler compiler(core, vm);

  xanadu::vpl::CompilationOptions options;
  if (!modulePath.empty())
    options.module = xanadu::vpl::CompilationOptions::ModuleBuild{
        .path    = modulePath,
        .version = "1",
        .view    = program.get<std::string>("--view")};
  options.optimize = program.get<bool>("--optimize");

  auto result = compiler.compile(*ast, options);
  if (!result.success) {
    std::cerr << "Compilation failed: "
              << xanadu::namingTheRow(result.errorMessage, limits.get())
              << "\n";
    return 1;
  }

  // vplc exports the program without running it, so Executor::run's check
  // never sees it.
  if (const auto unplaced =
          xanadu::vpl::unplacedBranchTarget(vm, result.generatedOpcodes)) {
    std::cerr << "Compilation failed: " << *unplaced << "\n";
    return 1;
  }

  for (const auto &[name, why] : result.leftOut)
    std::cerr << "Not exported: " << name << ": " << why << "\n";

  if (program.get<bool>("--dump-asm")) {
    std::cout << result.disassembly << "\n";
  }

  if (!outPath.empty()) {
    if (result.module) {
      const auto built = result.module->build();
      if (!built) {
        std::cerr << "Export failed: " << built.error().message << "\n";
        return 1;
      }
      if (const auto filed =
              modules->saveImports(xanadu::ModuleLanguage::Vpl, vplText, store);
          !filed) {
        std::cerr << "Export failed: " << filed.error() << "\n";
        return 1;
      }
      const auto exported =
          zigzag::vortex::abi::exportModule(core, built->module, store, {});
      if (!exported) {
        std::cerr << "Export failed: " << exported.error().message << "\n";
        return 1;
      }
    } else {
      compiler.exportToStore(store);
    }
    store.save(outPath);
    std::cout << "Successfully compiled and saved to " << outPath << "\n";
  }

  return 0;
}
