/**
 * @file main.cpp
 * @brief Standalone VQL Compiler CLI (vqueryc).
 *
 * Compiles VQL query expressions into Vortex bytecode on an ArenaManifold or
 * Store. Supports executable store targets (home/d.spin ending in Halt) and
 * module store targets (one module on home/d.stdlib exporting the selected
 * defs and, optionally, the query as `main`; vortex-module-abi.md §11.1), as
 * well as AST dumps and disassembled opcode listings.
 */
#include <argparse/argparse.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/ascii_visualizer.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/parser.hpp"

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  argparse::ArgumentParser program("vqueryc", "1.0.0");

  program.add_argument("query_file")
      .help("Path to VQL query file")
      .default_value(std::string(""));

  program.add_argument("-e", "--eval")
      .help("Compile inline query string")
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

  program.add_argument("--export")
      .help("A def the module exports; repeat for several. Without it, or "
            "--export-main, the module exports every def it can")
      .default_value(std::vector<std::string>{})
      .append();

  program.add_argument("--export-main")
      .help("Also export the whole query as the module's `main` entry")
      .default_value(false)
      .implicit_value(true);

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

  auto started = xanadu::startLimits("vqueryc", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  auto queryText = program.get<std::string>("--eval");
  auto queryFile = program.get<std::string>("query_file");

  // Where the program's imports are looked for first.
  const auto folder = queryText.empty()
                          ? std::filesystem::path(queryFile).parent_path()
                          : std::filesystem::path{};
  if (queryText.empty() && !queryFile.empty()) {
    std::ifstream ifs(queryFile);
    if (!ifs) {
      std::cerr << "Error: cannot open query file: " << queryFile << "\n";
      return 1;
    }
    queryText.assign((std::istreambuf_iterator<char>(ifs)),
                     (std::istreambuf_iterator<char>()));
  }

  if (queryText.empty()) {
    std::cerr << "Error: no query specified. Provide a query file or use -e "
                 "\"<query>\".\n";
    return 1;
  }

  // Parse AST
  xanadu::vql::QueryExpression ast;
  try {
    // A module needs no query beside its defs.
    ast = program.get<std::string>("--module").empty()
              ? xanadu::vql::Parser(std::string_view{queryText}).parseQuery()
              : xanadu::vql::parseFile(queryText);
  } catch (const xanadu::vql::ParseError &err) {
    std::cerr << "Parse error: " << err.what() << "\n";
    return 1;
  }

  if (program.get<bool>("--dump-ast")) {
    std::cout << xanadu::vql::AsciiVisualizer::renderAST(ast) << "\n";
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
    std::cerr << "vqueryc: " << modules.error() << "\n";
    return 1;
  }
  auto provided =
      modules->provide(xanadu::ModuleLanguage::Vql, queryText, folder);
  if (provided)
    provided =
        modules->handOut(xanadu::ModuleLanguage::Vql, queryText).provide(vm);
  if (!provided) {
    std::cerr << "vqueryc: " << provided.error() << "\n";
    return 1;
  }
  xanadu::vql::VQLCompiler compiler(core, vm);

  xanadu::vql::CompilationOptions options;
  if (!modulePath.empty())
    options.module = xanadu::vql::CompilationOptions::ModuleBuild{
        .path        = modulePath,
        .version     = "1",
        .definitions = program.get<std::vector<std::string>>("--export"),
        .entry       = program.get<bool>("--export-main")};
  options.optimize = program.get<bool>("--optimize");

  const bool every = options.module && options.module->definitions.empty() &&
                     !options.module->entry;
  auto [result, leftOut] =
      every ? xanadu::vql::compileDefinitions(compiler, ast, modulePath, "1",
                                              options)
            : xanadu::vql::DefinitionsModule{
                  .compiled = compiler.compile(ast, options), .leftOut = {}};
  if (!result.success) {
    std::cerr << "Compilation failed: "
              << xanadu::namingTheRow(result.errorMessage, limits.get())
              << "\n";
    return 1;
  }

  for (const auto &[name, why] : leftOut)
    std::cerr << "Not exported: " << name << ": " << why << "\n";

  if (program.get<bool>("--dump-asm")) {
    std::cout << result.disassembly << "\n";
  }

  try {
    if (!outPath.empty()) {
      if (result.module) {
        const auto built = result.module->build();
        if (!built)
          throw std::runtime_error("module: " + built.error().message);
        if (const auto filed = modules->saveImports(xanadu::ModuleLanguage::Vql,
                                                    queryText, store);
            !filed)
          throw std::runtime_error("module: " + filed.error());
        const auto exported =
            zigzag::vortex::abi::exportModule(core, built->module, store, {});
        if (!exported)
          throw std::runtime_error("module: " + exported.error().message);
      } else {
        compiler.exportToStore(store);
      }
      store.save(outPath);
      std::cout << "Successfully compiled and saved to " << outPath << "\n";
    }

  } catch (const std::exception &error) {
    std::cerr << "Export failed: " << error.what() << "\n";
    return 1;
  }

  return 0;
}
