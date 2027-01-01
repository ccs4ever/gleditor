/**
 * @file main.cpp
 * @brief VPL Query Runner and Interactive REPL (vpl).
 *
 * Compiles VPL array expressions into VortexVM bytecode. Supports dual APL/J
 * syntax, 2D/3D lattice grid visualization
 * (:grid), and persistent store modification.
 */
#include <argparse/argparse.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/result_slice.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_stream.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/mesh_cli.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vpl/persisted_text.hpp"
#include "common/xanadu/vpl/view.hpp"
#include "common/xanadu/vql/ascii_visualizer.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/lens_repl.hpp"

namespace {

using namespace xanadu::vpl;
using namespace zigzag;

std::string formatCell(zigzag::vortex::VortexCore &core, CellRef c) {
  const auto &arena = core.arena();
  if (auto term = heldTermText(core, c)) return *std::move(term);
  if (auto iVal = arena.asInt64(c)) return std::to_string(*iVal);
  if (auto dVal = arena.asDouble(c)) {
    std::ostringstream ss;
    ss << *dVal;
    return ss.str();
  }
  // A comparison mints a boolean cell; APL prints it as 1 or 0, as `+` reads
  // it.
  if (auto bVal = arena.asBool(c)) return *bVal ? "1" : "0";
  std::string txt = arena.textOf(c);
  if (!txt.empty()) return txt;
  return "c#" + std::to_string(c);
}

std::string formatView(const VplView &view, zigzag::vortex::VortexCore &core);

std::string persistedViewText(const VplView &view,
                              zigzag::vortex::VortexCore &core) {
  if (view.isScalar()) {
    if (view.isString()) return view.scalarString();
    if (view.isFloat()) return xanadu::scalarValue(view.scalarFloat()).text;
    return xanadu::scalarValue(view.scalarInt()).text;
  }
  return formatView(view, core);
}

std::string formatView(const VplView &view, zigzag::vortex::VortexCore &core) {
  const auto &arena = core.arena();
  if (view.isScalar()) {
    if (view.isString()) return view.scalarString();
    if (view.isFloat()) {
      std::ostringstream ss;
      ss << view.scalarFloat();
      return ss.str();
    }
    return std::to_string(view.scalarInt());
  }

  if (view.isEnclosed() && view.enclosedView()) {
    return "< " + formatView(*view.enclosedView(), core) + " >";
  }

  auto sh    = view.shape(arena);
  auto cells = view.collectCells(arena);
  if (cells.empty()) return "";

  if (sh.size() <= 1) {
    std::ostringstream oss;
    for (std::size_t i = 0; i < cells.size(); ++i) {
      if (i > 0) oss << " ";
      oss << formatCell(core, cells[i]);
    }
    return oss.str();
  }

  if (sh.size() == 2) {
    std::size_t rows = sh[0];
    std::size_t cols = sh[1];
    std::ostringstream oss;
    std::size_t idx = 0;
    for (std::size_t r = 0; r < rows; ++r) {
      if (r > 0) oss << "\n";
      for (std::size_t c = 0; c < cols; ++c) {
        if (c > 0) oss << " ";
        if (idx < cells.size()) {
          oss << formatCell(core, cells[idx++]);
        }
      }
    }
    return oss.str();
  }

  std::ostringstream oss;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    if (i > 0) oss << " ";
    oss << formatCell(core, cells[i]);
  }
  return oss.str();
}

std::vector<xanadu::ResultRow> resultRows(const VplView &view,
                                          zigzag::vortex::VortexCore &core,
                                          const Executor &executor) {
  const auto &arena   = core.arena();
  const auto sourceOf = [&](const std::span<const CellRef> dependencies) {
    // Only a stored cell is a source: one the program minted has no origin.
    std::vector<vortex::CellReference> sources;
    for (const auto dependency : dependencies)
      if (arena.ownerOf(dependency))
        sources.push_back(vortex::CellReference{dependency});
    return sources;
  };
  std::vector<xanadu::ResultRow> rows;
  if (view.isScalar()) {
    rows.push_back({.text    = persistedViewText(view, core),
                    .sources = sourceOf(view.dependencies())});
    return rows;
  }
  const auto cells = view.collectCells(arena);
  rows.reserve(cells.size());
  for (const auto cell : cells) {
    std::optional<xanadu::QuotedSpans> quote;
    if (const auto quoted = arena.quotedContent(cell)) {
      quote = xanadu::QuotedSpans{.store = quoted->store,
                                  .spans = std::move(quoted->spans)};
    }
    // An absent cell is the lack of a value, so it is no row.
    auto text = heldTermText(core, cell);
    if (!text) text = xanadu::vpl::persistedCellText(arena, cell);
    if (!text) continue;
    rows.push_back({.text    = std::move(*text),
                    .sources = sourceOf(executor.dependenciesOf(cell)),
                    .quote   = std::move(quote)});
  }
  return rows;
}

std::string renderGrid(const VplView &view, const ArenaManifold &arena,
                       const vortex::VortexCore &core) {
  auto cells = view.collectCells(arena);
  if (cells.empty()) {
    if (const auto origin = view.origin()) {
      cells.push_back(*origin);
    } else {
      return "[ VPL ] Empty view (no cells to visualize).\n";
    }
  }

  std::vector<xanadu::vql::ViewDimension> viewDims;
  if (!view.axes().empty()) {
    for (std::size_t i = 0; i < view.axes().size(); ++i) {
      std::string name   = "d." + std::to_string(i + 1);
      std::string actual = arena.textOf(view.axes()[i].dim);
      if (!actual.empty()) name = actual;
      viewDims.push_back({.name = name, .dim = view.axes()[i].dim});
    }
  } else {
    viewDims.push_back({.name = "d.1", .dim = core.dims().dims});
    viewDims.push_back({.name = "d.spin", .dim = core.dims().spin});
    viewDims.push_back({.name = "d.step", .dim = core.dims().step});
  }

  return xanadu::vql::AsciiVisualizer::renderCellConnections(arena, cells,
                                                             viewDims);
}

void printREPLHelp() {
  std::cout
      << "VPL (Vortex Parallel Language) Interactive REPL Commands:\n"
      << "  <expr>                Evaluate VPL expression (APL glyphs or "
         "J-style ASCII)\n"
      << "  :grid / :view         Render ASCII 2D/3D lattice visualization of "
         "current view\n"
      << "  :dims                 Inspect active system and user dimensions\n"
      << "  :open <store>         Open a slice and bind its result rank as "
         "data\n"
      << "  :rank <dimension>     Bind a rank from the open slice as data\n"
      << "  :save <new-store>     Save the current result as a slice\n"
      << "  ,                     Ravel or join values: data , "
         "+/data\n"
      << "  :engine vortex        Show or select the Vortex VM\n"
      << "  :ast <expr>           Dump abstract syntax tree for expression\n"
      << "  :asm <expr>           Dump compiled Vortex bytecode disassembly\n"
      << "  :time                 Inspect current hypertime microversion\n"
      << zigzag::LensRepl::helpText
      << "  :limits               Show every limit, its value and its source\n"
      << "  :help                 Show this help message\n"
      << "  :quit / :exit / )off  Exit the REPL\n";
}

std::vector<std::string> reorderArgs(int argc, char *argv[]) {
  std::vector<std::string> options;
  std::vector<std::string> positionals;
  options.emplace_back(argv[0]);

  const std::vector<std::string> valueOptions = {
      "-e",      "--eval",   "-f",       "--file",       "-o", "--output-store",
      "--store", "--engine", "--format", "--permascroll"};

  bool pastDoubleDash = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (pastDoubleDash) {
      positionals.push_back(arg);
      continue;
    }
    if (arg == "--") {
      pastDoubleDash = true;
      continue;
    }
    bool isValueOpt = std::ranges::contains(xanadu::kLimitValueOptions, arg) ||
                      std::ranges::contains(xanadu::kModuleValueOptions, arg);
    for (const auto &opt : valueOptions) {
      if (arg == opt) {
        isValueOpt = true;
        break;
      }
    }
    if (isValueOpt) {
      if (i + 1 < argc) {
        std::string next = argv[++i];
        if (next == "-" && (arg == "-o" || arg == "--output-store")) {
          options.push_back("--output-store=-");
        } else if (next == "-" && arg == "--store") {
          options.push_back("--store=-");
        } else {
          options.push_back(arg);
          options.push_back(std::move(next));
        }
      } else {
        options.push_back(arg);
      }
    } else if (arg.starts_with("-") && arg != "-") {
      options.push_back(arg);
    } else {
      positionals.push_back(arg);
    }
  }

  options.insert(options.end(), positionals.begin(), positionals.end());
  return options;
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  if (const auto mesh = zigzag::vortex::mesh::runMeshCommand(
          zigzag::vortex::mesh::Frontend::Vpl,
          xanadu::frontend_runner::sourceRoutes(), argc, argv))
    return *mesh;
  argparse::ArgumentParser program("vpl", "1.0.0");

  program.add_argument("file")
      .help("Path to VPL source script to execute")
      .default_value(std::string(""));

  program.add_argument("-e", "--eval")
      .help("Execute inline VPL expression")
      .default_value(std::string(""));

  program.add_argument("-f", "--file")
      .help("Path to VPL source script (alternative to positional)")
      .default_value(std::string(""));

  program.add_argument("--engine")
      .help("Execution engine ('vortex' only)")
      .default_value(std::string("vortex"));

  program.add_argument("-o", "--output-store")
      .help("Path to result store to create or update")
      .default_value(std::string(""));

  program.add_argument("--lens")
      .help("Open a lens URI (path, dir:, git:, sql:, cfg:, log:, journal:, "
            "union:, meta:<label>) and print its projected tree")
      .default_value(std::string{});
  program.add_argument("--store")
      .help("Path to input store directory to load")
      .default_value(std::string(""));

  program.add_argument("--permascroll")
      .help("Separate user permascroll directory (created if absent)")
      .default_value(std::string(""));

  program.add_argument("--format")
      .help("Output format: 'text', 'ascii', 'grid', 'view'")
      .default_value(std::string("text"));

  program.add_argument("--grid")
      .help("Shorthand for --format grid (2D/3D lattice visualization)")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--view")
      .help("Alias for --grid")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--dump-ast")
      .help("Print formatted AST before execution")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--dump-asm")
      .help("Print compiled Vortex bytecode disassembly")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("-O", "--optimize")
      .help("Enable compiler optimization passes in vortex engine mode")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--headless")
      .help("Run headless (no interactive display or prompts)")
      .default_value(false)
      .implicit_value(true);
  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    auto args = reorderArgs(argc, argv);
    program.parse_args(args);
  } catch (const std::exception &err) {
    std::cerr << "Error: " << err.what() << "\n";
    std::cerr << program;
    return 1;
  }

  auto started = xanadu::startLimits("vpl", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  auto vplText = program.get<std::string>("--eval");
  auto vplFile = program.get<std::string>("file");
  if (vplFile.empty()) {
    vplFile = program.get<std::string>("--file");
  }

  if (vplText.empty() && !vplFile.empty()) {
    std::ifstream ifs(vplFile);
    if (!ifs) {
      std::cerr << "Error: cannot open script file: " << vplFile << "\n";
      return 1;
    }
    vplText.assign((std::istreambuf_iterator<char>(ifs)),
                   (std::istreambuf_iterator<char>()));
  }

  auto engineMode = program.get<std::string>("--engine");
  if (engineMode != "vortex") {
    std::cerr << "Unsupported VPL execution engine '" << engineMode
              << "'; only 'vortex' is available.\n";
    return 2;
  }
  auto format = program.get<std::string>("--format");
  if (program.get<bool>("--grid") || program.get<bool>("--view")) {
    format = "grid";
  }

  bool dumpAst  = program.get<bool>("--dump-ast");
  bool dumpAsm  = program.get<bool>("--dump-asm");
  bool optimize = program.get<bool>("--optimize");

  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "vpl: " << modules.error() << "\n";
    return 1;
  }
  auto &core  = modules->core();
  auto &vm    = modules->vm();
  auto &arena = core.arena();
  Executor executor(core, vm);
  VPLCompiler compiler(core, vm);
  xanadu::MultiStoreCoordinator coordinator(core);

  // Optional store loading
  auto inputStore = program.get<std::string>("--store");
  std::unique_ptr<xanadu::TemporaryStreamStore> stdinStore;
  if (inputStore == "-") {
    stdinStore = std::make_unique<xanadu::TemporaryStreamStore>(std::cin);
    inputStore = stdinStore->path().string();
  }
  const auto permascrollPath = program.get<std::string>("--permascroll");
  std::shared_ptr<xanadu::UserPermascroll> permascroll =
      permascrollPath.empty()
          ? xanadu::PermascrollRegistry::instance().defaultUser()
          : std::make_shared<xanadu::UserPermascroll>(
                xanadu::UserPermascroll::Config{.storageDir = permascrollPath});
  xanadu::Store store(permascroll);
  std::optional<xanadu::StoreInfo> currentStore;
  if (!inputStore.empty() &&
      std::filesystem::exists(inputStore + "/ops.nodes")) {
    coordinator.loadAndAddStore(
        std::filesystem::path(inputStore).filename().string(), "primary",
        inputStore, permascroll);
    currentStore = coordinator.stores().back();
    if (const auto dim = currentStore->manifold->dimensionNamed(
            "d.result", *currentStore->store);
        dim && currentStore->manifold->home()) {
      const auto first = currentStore->manifold->linked(
          *currentStore->manifold->home(), *dim, DimVector::POS);
      if (first) {
        auto remaining =
            static_cast<CellRef>(currentStore->manifold->cellCount());
        for (auto cell = first; cell && remaining-- > 0;
             cell =
                 currentStore->manifold->linked(*cell, *dim, DimVector::POS)) {
          arena.proxyFor(currentStore->spaceId, *cell);
        }
        const auto axis = executor.resolveDimension("d.result");
        arena.bindDimension(axis, currentStore->spaceId, *dim,
                            DimensionBindingMode::NameMatch);
        executor.setVariable(
            "data", VplView(arena.proxyFor(currentStore->spaceId, *first),
                            {DirectedDim{axis, DimVector::POS}}));
      }
    }
  }

  // meta:<label> binds the coordinator's matching store -- or its
  // primary when the label is empty -- as a frozen fold for MetaLens.
  const zigzag::LensRepl::MetaSource lensMeta =
      [&coordinator](std::string_view label)
      -> std::expected<std::pair<zigzag::Manifold, const xanadu::SpanReader *>,
                       std::string> {
    const auto info = label.empty() ? coordinator.primaryStore()
                                    : coordinator.findStore(label);
    if (!info || info->store == nullptr) {
      return std::unexpected("no store named '" + std::string{label} + "'");
    }
    const auto &store = info->store;
    return std::pair{store->rebuildManifold(store->primaryCurrentVersion()),
                     store.get()};
  };
  // Lens cells land in the shared core and bindRank can reach them as a rank.
  zigzag::LensRepl lensRepl(core);

  // --lens is the programmatic surface: print the projection and exit.
  {
    const auto lensUri = program.get<std::string>("--lens");
    if (!lensUri.empty()) {
      if (lensUri.starts_with("meta:")) {
        std::ostringstream buf;
        const auto outcome = lensRepl.run(":lens " + lensUri, buf, lensMeta);
        std::cout << buf.str();
        return outcome.exitStatus();
      }
      return zigzag::runLensRaster(lensUri, std::cout);
    }
  }

  // Batch Mode (expression or file provided)
  if (!vplText.empty()) {
    const auto outStore     = program.get<std::string>("--output-store");
    const bool streamOutput = outStore == "-";
    auto *originalOutput    = std::cout.rdbuf();
    if (streamOutput) std::cout.rdbuf(std::cerr.rdbuf());
    std::optional<VplView> batchResult;
    std::shared_ptr<Program> ast;
    try {
      Parser parser(vplText);
      ast = parser.parseProgram();
      if (!ast) {
        std::cerr << "Parse error: received null AST\n";
        return 1;
      }
    } catch (const std::exception &err) {
      std::cerr << "Parse error: " << err.what() << "\n";
      return 1;
    }

    if (const auto provided =
            modules->provide(xanadu::ModuleLanguage::Vpl, vplText);
        !provided) {
      std::cerr << "Compilation failed: " << provided.error() << "\n";
      return 1;
    }
    // Read again now that its imports are here: a name whose export takes no
    // argument is a value, not a verb.
    if (!ast->imports().empty())
      ast = Parser(vplText, importedValues(vm)).parseProgram();

    if (dumpAst) {
      std::cout << VPLCompiler::renderAST(*ast) << "\n";
    }

    if (dumpAsm || engineMode == "vortex") {
      const auto execution =
          executor.execute(*ast, kDefaultCycleBudget, optimize);
      if (!execution) {
        std::cerr << (execution.error().stage == ExecutionError::Stage::Compile
                          ? "Compilation failed: "
                          : "Execution error: ")
                  << xanadu::namingTheRow(execution.error().message,
                                          limits.get())
                  << "\n";
        return 1;
      }
      if (dumpAsm) std::cout << execution->disassembly << "\n";
      batchResult = execution->view;
      std::cout << (format == "grid" ? renderGrid(*batchResult, arena, core)
                                     : formatView(*batchResult, core))
                << "\n";
    }

    if (!outStore.empty()) {
      if (!streamOutput && std::filesystem::exists(outStore)) {
        std::cerr << "Result path already exists: " << outStore << "\n";
        return 1;
      }
      if (!batchResult) {
        std::cerr << "No result to save.\n";
        return 1;
      }
      std::unique_ptr<xanadu::TemporaryStreamStore> streamStore;
      if (streamOutput)
        streamStore = std::make_unique<xanadu::TemporaryStreamStore>();
      const auto destination =
          streamOutput ? streamStore->path() : std::filesystem::path(outStore);
      xanadu::writeResultSlice(store, resultRows(*batchResult, core, executor),
                               arena);
      store.save(destination.string());
      if (streamOutput) {
        std::cout.flush();
        std::cout.rdbuf(originalOutput);
        xanadu::writeStoreStream(destination, std::cout);
        std::cout.flush();
      } else {
        std::cout << "Successfully saved to " << outStore << "\n";
      }
    }

    return 0;
  }

  // Interactive REPL Mode
  bool isTty = isatty(STDIN_FILENO) && !program.get<bool>("--headless");
  if (isTty) {
    std::cout << "VPL (Vortex Parallel Language) 1.0.0\n"
              << "Type APL glyphs or J-style ASCII. Type :help for commands.\n";
  }

  VplView lastView;
  bool hasView = false;
  std::string line;

  const auto bindRank = [&](const std::string_view name) -> bool {
    std::optional<DimRef> dim;
    if (currentStore) {
      dim = currentStore->manifold->dimensionNamed(name, *currentStore->store);
    }
    if (!dim) {
      // A lens projects into `arena` (the engine's own core), not a
      // store fold: bind the rank its root holds on the named dim,
      // walking d.seq between the siblings that dim's links reach.
      std::optional<CellRef> first;
      if (const auto lroot = lensRepl.root()) {
        const auto ldim = core.findDimension(name);
        if (ldim) {
          first = arena.linked(*lroot, *ldim, DimVector::POS);
        }
        if (!first) {
          const auto cont = core.findDimension("d.contains");
          if (cont) {
            first = arena.linked(*lroot, *cont, DimVector::POS);
          }
        }
      }
      if (!first) {
        std::cerr << "No dimension named " << name
                  << " in the open store or lens.\n";
        return false;
      }
      const auto axis = core.findDimension("d.seq");
      if (!axis) {
        std::cerr << "The lens has no d.seq dimension.\n";
        return false;
      }
      lastView = VplView(*first, {DirectedDim{*axis, DimVector::POS}});
      executor.setVariable("data", lastView);
      hasView = true;
      std::cout << "data: " << formatView(lastView, core) << "\n";
      return true;
    }
    const auto home = currentStore->manifold->home();
    if (!home) {
      std::cerr << "The open store has no home cell.\n";
      return false;
    }
    const auto first =
        currentStore->manifold->linked(*home, *dim, DimVector::POS);
    if (!first) {
      std::cerr << "Dimension " << name << " has no cells off home.\n";
      return false;
    }
    // Federated edges return only proxies already minted in this arena.
    std::size_t remaining = currentStore->manifold->cellCount();
    for (auto cell = first; cell && remaining-- > 0;
         cell = currentStore->manifold->linked(*cell, *dim, DimVector::POS)) {
      arena.proxyFor(currentStore->spaceId, *cell);
    }
    const auto origin = arena.proxyFor(currentStore->spaceId, *first);
    const auto axis   = executor.resolveDimension(name);
    arena.bindDimension(axis, currentStore->spaceId, *dim,
                        DimensionBindingMode::NameMatch);
    lastView = VplView(origin, {DirectedDim{axis, DimVector::POS}});
    executor.setVariable("data", lastView);
    hasView = true;
    std::cout << "data: " << formatView(lastView, core) << "\n";
    return true;
  };

  if (currentStore && currentStore->manifold->dimensionNamed(
                          "d.result", *currentStore->store)) {
    bindRank("d.result");
  }

  while (true) {
    if (isTty) {
      std::cout << "      " << std::flush;
    }
    if (!std::getline(std::cin, line)) {
      break;
    }

    // Trim leading whitespace
    std::size_t start = line.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
      continue;
    }
    std::string trimmed = line.substr(start);

    // REPL Commands
    if (trimmed == ":quit" || trimmed == ":exit" || trimmed == ")off" ||
        trimmed == ")OFF") {
      break;
    }
    if (trimmed == ":help") {
      printREPLHelp();
      continue;
    }
    if (xanadu::isLimitsCommand(trimmed)) {
      if (limits.refresh()) modules->apply(limits.get());
      std::cout << limits.table();
      continue;
    }
    if (zigzag::LensRepl::handles(trimmed)) {
      lensRepl.run(trimmed, std::cout, lensMeta);
      continue;
    }
    if (trimmed.starts_with(":open ")) {
      const auto path = trimmed.substr(6);
      try {
        coordinator.loadAndAddStore(
            std::filesystem::path(path).filename().string(), "library", path,
            permascroll);
        currentStore = coordinator.stores().back();
        std::cout << "Opened " << path << " with "
                  << currentStore->manifold->cellCount() << " cells.\n";
        hasView  = false;
        lastView = {};
        executor.setVariable("data", {});
        if (!currentStore->manifold->dimensionNamed("d.result",
                                                    *currentStore->store) ||
            !bindRank("d.result")) {
          std::cout << "Use :rank <dimension> to select data.\n";
        }
      } catch (const std::exception &error) {
        std::cerr << "Open error: " << error.what() << "\n";
      }
      continue;
    }
    if (trimmed.starts_with(":rank ")) {
      bindRank(trimmed.substr(6));
      continue;
    }
    if (trimmed.starts_with(":save")) {
      const auto pathStart = trimmed.find_first_not_of(' ', 5);
      if (pathStart == std::string::npos || trimmed.substr(0, 5) != ":save") {
        std::cout << "Usage: :save <new-store-path>\n";
      } else if (!hasView) {
        std::cerr << "Evaluate an expression before saving.\n";
      } else {
        const auto path = trimmed.substr(pathStart);
        try {
          if (std::filesystem::exists(path)) {
            throw std::invalid_argument("result path already exists: " + path);
          }
          const auto rows = resultRows(lastView, core, executor);
          xanadu::Store output(permascroll);
          xanadu::writeResultSlice(output, rows, arena);
          output.save(path);
          std::cout << "Saved " << rows.size() << " result rows to " << path
                    << "\n";
        } catch (const std::exception &error) {
          std::cerr << "Save error: " << error.what() << "\n";
        }
      }
      continue;
    }
    if (trimmed == ":grid" || trimmed == ":view") {
      std::cout << renderGrid(lastView, arena, core) << "\n";
      continue;
    }
    if (trimmed == ":dims") {
      if (currentStore) {
        std::cout << "Dimensions in " << currentStore->path << ":\n";
        for (const auto dim : currentStore->manifold->dimensions()) {
          const auto name =
              currentStore->manifold->textOf(dim, *currentStore->store);
          std::cout << "  " << name;
          if (const auto home = currentStore->manifold->home()) {
            const auto first =
                currentStore->manifold->linked(*home, dim, DimVector::POS);
            if (first) {
              std::cout << " (first: "
                        << currentStore->manifold->textOf(*first,
                                                          *currentStore->store)
                        << ")";
            }
          }
          std::cout << "\n";
        }
      } else {
        std::cout
            << "Open a store with :open <path> to inspect its dimensions.\n";
      }
      continue;
    }
    if (trimmed.starts_with(":engine")) {
      std::string arg    = trimmed.substr(7);
      std::size_t aStart = arg.find_first_not_of(" \t");
      if (aStart != std::string::npos) {
        std::string mode = arg.substr(aStart);
        if (mode == "vortex") {
          engineMode = mode;
          std::cout << "Execution engine switched to: " << engineMode << "\n";
        } else {
          std::cout << "Unknown engine '" << mode
                    << "'. VPL supports only the Vortex VM.\n";
        }
      } else {
        std::cout << "Current execution engine: " << engineMode << "\n";
      }
      continue;
    }
    if (trimmed.starts_with(":ast ")) {
      std::string code = trimmed.substr(5);
      try {
        Parser p(code);
        auto pAst = p.parseProgram();
        if (pAst) {
          std::cout << VPLCompiler::renderAST(*pAst) << "\n";
        }
      } catch (const std::exception &err) {
        std::cerr << "Parse error: " << err.what() << "\n";
      }
      continue;
    }
    if (trimmed.starts_with(":asm ")) {
      std::string code = trimmed.substr(5);
      try {
        Parser p(code);
        auto pAst = p.parseProgram();
        if (pAst) {
          CompilationOptions cOpts;
          cOpts.optimize        = optimize;
          cOpts.initialBindings = executor.variables();
          auto cRes             = compiler.compile(*pAst, cOpts);
          std::cout << cRes.disassembly << "\n";
        }
      } catch (const std::exception &err) {
        std::cerr << "Compilation error: " << err.what() << "\n";
      }
      continue;
    }
    if (trimmed == ":time") {
      std::cout << "Microversion: head\n";
      continue;
    }

    // Evaluate VPL expression
    try {
      Parser p(trimmed);
      auto pAst = p.parseProgram();
      if (!pAst) continue;

      hasView = false;
      if (limits.refresh()) modules->apply(limits.get());
      if (const auto provided =
              modules->provide(xanadu::ModuleLanguage::Vpl, trimmed);
          !provided) {
        std::cerr << "Compilation error: " << provided.error() << "\n";
        continue;
      }
      const auto execution =
          executor.execute(*pAst, kDefaultCycleBudget, optimize);
      if (!execution) {
        std::cerr << (execution.error().stage == ExecutionError::Stage::Compile
                          ? "Compilation error: "
                          : "Execution error: ")
                  << xanadu::namingTheRow(execution.error().message,
                                          limits.get())
                  << "\n";
        continue;
      }
      lastView = execution->view;
      hasView  = true;
      std::cout << formatView(lastView, core) << "\n";
    } catch (const std::exception &err) {
      hasView = false;
      std::cerr << "Error: " << err.what() << "\n";
    }
  }

  return 0;
}
