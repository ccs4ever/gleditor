/**
 * @file main.cpp
 * @brief VProlog CLI Runner and Interactive REPL.
 *
 * Provides standalone Prolog execution over the Vortex / Vlog hyperstructural
 * logic runtime. Supports consulting files, evaluating queries, interactive
 * backtracking, listing knowledge base clauses, and rendering visual 2D/3D
 * Zigzag lattice connection topologies.
 */
#include <argparse/argparse.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/result_slice.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_stream.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/mesh_cli.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/ascii_visualizer.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/lens_repl.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using namespace xanadu::vprolog;
using namespace zigzag;

void printREPLHelp() {
  std::cout
      << "VProlog Interactive REPL Commands:\n"
      << "  <query>.              Execute query and backtrack through "
         "solutions\n"
      << "  assert(<clause>).     Assert a new fact or rule into the database\n"
      << "  consult('<file>').    Consult and compile a Prolog source file\n"
      << "  listing.              List all asserted clauses in the database\n"
      << "  listing(<pred>).      List clauses for predicate <pred>\n"
      << "  :open <store>         Consult fact rows from a result slice\n"
      << "  :save <file>          Save live clauses as Prolog source\n"
      << "  :export <store>       Save the last query solutions as a result "
         "slice\n"
      << "  :grid                 Display ASCII lattice topology of logic "
         "cells\n"
      << zigzag::LensRepl::helpText
      << "  :limits               Show every limit, its value and its source\n"
      << "  :help / help.         Show this help message\n"
      << "  :quit / :exit / halt. Exit the REPL\n";
}

bool consultFile(Compiler &compiler, const xanadu::ProgramModules &modules,
                 std::vector<Clause> &clauses, const std::string &path) {
  std::ifstream f(path);
  if (!f.is_open()) {
    std::cerr << "Error: could not open file '" << path << "'\n";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  std::string content = ss.str();
  if (const auto provided =
          modules.provide(xanadu::ModuleLanguage::Vprolog, content);
      !provided) {
    std::cerr << "Error consulting '" << path << "': " << provided.error()
              << "\n";
    return false;
  }
  try {
    Parser p(content);
    Program prog = p.parseProgram();
    // As one program: its import directives are read before its goals.
    compiler.compileProgram(prog);
    clauses.insert(clauses.end(), prog.clauses.begin(), prog.clauses.end());
    std::cout << "% Consulted '" << path << "' (" << prog.clauses.size()
              << " clauses)\n";
    return true;
  } catch (const std::exception &ex) {
    std::cerr << "Error parsing '" << path << "': " << ex.what() << "\n";
    return false;
  }
}

/// Where an opened fact store is and which of its cells the facts are: the
/// result rows written from them name those cells, not a "<path>#cell=<N>".
/// The sources are cells of the compiler's arena, so a row built from them is
/// written while that arena and the opened stores (@ref OpenedStores) live.
struct InputProvenance {
  std::string path;
  std::vector<zigzag::vortex::CellReference> sources;
};

/// Every fact store opened in a session. The arena holds each as a space by
/// pointer, so none may be released before the arena is.
using OpenedStores = std::vector<std::shared_ptr<xanadu::Store>>;

InputProvenance
openFactStore(Compiler &compiler, OpenedStores &opened,
              std::vector<Clause> &clauses, const std::string &path,
              const std::shared_ptr<xanadu::UserPermascroll> &permascroll,
              const bool streamed = false) {
  const auto &input =
      *opened.emplace_back(std::make_shared<xanadu::Store>(permascroll));
  opened.back()->load(path);
  // The facts' own rows are the provenance of what is written next, so the
  // input's sources, which may name stores this session never opened, are not
  // resolved.
  auto &arena        = compiler.core().arena();
  const auto version = input.primaryCurrentVersion();
  const auto rows =
      xanadu::readResultSlice(input, version, arena, xanadu::SourceCells::Skip);
  InputProvenance provenance{.path = streamed ? std::string{} : path,
                             .sources =
                                 xanadu::resultCells(arena, input, version)};
  std::vector<Clause> parsed;
  parsed.reserve(rows.size());
  for (const auto &row : rows) {
    Parser parser(row.text);
    parsed.push_back(parser.parseClause());
  }
  for (const auto &clause : parsed) {
    compiler.compileClause(clause);
    clauses.push_back(clause);
  }
  std::cout << "% Opened " << rows.size() << " facts from " << path << "\n";
  return provenance;
}

void printListing(const std::vector<Clause> &clauses,
                  std::string_view filterPred = {}) {
  for (const auto &cl : clauses) {
    if (!filterPred.empty()) {
      std::string fn;
      if (const auto *c = cl.head.asCompound()) {
        fn = c->functor;
      } else if (const auto *a = cl.head.asAtom()) {
        fn = a->name;
      }
      if (fn != filterPred) {
        continue;
      }
    }
    std::cout << formatClause(cl) << "\n";
  }
}

void printGrid(Compiler &compiler) {
  auto preds = compiler.customPredicates();
  if (preds.empty()) {
    std::cout << "[ VProlog ] No custom predicates in database.\n";
    return;
  }
  std::vector<xanadu::vql::ViewDimension> viewDims = {
      {.name = "d.clause", .dim = compiler.core().dims().clause},
      {.name = "d.grab", .dim = compiler.core().dims().grab},
      {.name = "d.spin", .dim = compiler.core().dims().spin},
      {.name = "d.step", .dim = compiler.core().dims().step}};

  std::vector<CellRef> cellsToInspect;
  for (CellRef pred : preds) {
    cellsToInspect.push_back(pred);
    auto cl = compiler.core().arena().linked(
        pred, compiler.core().dims().clause, false);
    std::size_t limit = 50;
    while (cl && limit-- > 0) {
      cellsToInspect.push_back(*cl);
      const auto hd = compiler.core().arena().linked(
          *cl, compiler.core().dims().grab, false);
      if (hd) {
        cellsToInspect.push_back(*hd);
      }
      cl = compiler.core().arena().linked(*cl, compiler.core().dims().clause,
                                          false);
    }
  }
  std::cout << xanadu::vql::AsciiVisualizer::renderCellConnections(
                   compiler.core().arena(), cellsToInspect, viewDims)
            << "\n";
}

/// Hands the effective limits to what the compiler built.
void applyLimits(Compiler &compiler, const xanadu::ProgramModules &modules,
                 const xanadu::EngineLimits &limits) {
  modules.apply(limits);
  limits.apply(compiler.vm());
  limits.apply(compiler.stdlib());
}

void runREPL(Compiler &compiler, const xanadu::ProgramModules &modules,
             std::vector<Clause> &clauses,
             const std::shared_ptr<xanadu::UserPermascroll> &permascroll,
             xanadu::ProgramLimits &limits) {
  std::cout << "VProlog 0.1.0 (Vortex/Vlog Hyperstructural Logic Engine)\n"
            << "Type ':help' or 'help.' for commands. 'halt.' to exit.\n\n";

  std::string buffer;
  std::vector<xanadu::ResultRow> lastResults;
  bool hasQuery = false;
  InputProvenance inputProvenance;
  OpenedStores opened;
  // The compiler's core: projected cells are cells goals can unify over.
  zigzag::LensRepl lensRepl(compiler.core());
  // :open consumes the store it loads, so meta: opens its own on first
  // use -- the shared_ptr keeps the SpanReader alive for the session.
  std::shared_ptr<xanadu::Store> metaStore;
  const zigzag::LensRepl::MetaSource meta =
      [&metaStore, &inputProvenance, &permascroll](const std::string_view label)
      -> std::expected<std::pair<zigzag::Manifold, const xanadu::SpanReader *>,
                       std::string> {
    const auto path = label.empty() ? inputProvenance.path : std::string{label};
    if (!std::filesystem::exists(path)) {
      return std::unexpected("meta: needs an open store -- :open one first");
    }
    metaStore = std::make_shared<xanadu::Store>(permascroll);
    metaStore->load(path);
    return std::pair{
        metaStore->rebuildManifold(metaStore->primaryCurrentVersion()),
        metaStore.get()};
  };
  while (true) {
    if (buffer.empty()) {
      std::cout << "?- " << std::flush;
    } else {
      std::cout << "|  " << std::flush;
    }

    std::string line;
    if (!std::getline(std::cin, line)) {
      std::cout << "\n";
      break;
    }

    auto endTrim = line.find_last_not_of(" \t\r\n");
    if (endTrim == std::string::npos) {
      continue;
    }
    line = line.substr(0, endTrim + 1);

    if (buffer.empty()) {
      if (line == ":quit" || line == ":exit" || line == "halt." ||
          line == "halt") {
        break;
      }
      if (line == ":help" || line == "help." || line == "help") {
        printREPLHelp();
        continue;
      }
      if (xanadu::isLimitsCommand(line)) {
        if (limits.refresh()) applyLimits(compiler, modules, limits.get());
        std::cout << limits.table();
        continue;
      }
      if (zigzag::LensRepl::handles(line)) {
        const auto before = std::string{lensRepl.label()};
        lensRepl.run(line, std::cout, meta);
        if (lensRepl.label() != before && !lensRepl.label().empty()) {
          std::cout << "% lens: " << lensRepl.entries().size()
                    << " entries seeded as lens_entry(Key, Text)\n";
          // The projection enters the term space as facts, so goals
          // unify over the lens: lens_entry(Key, Text). A malformed
          // source cell's text can't break the REPL.
          for (const auto &[key, text] : lensRepl.entries()) {
            auto quoted = [](std::string_view s) {
              std::string q;
              for (const char ch : s) {
                if (ch == '\'')
                  q += "''";
                else if (ch == '\\')
                  q += "\\\\";
                else
                  q += ch;
              }
              return q;
            };
            const auto fact =
                "lens_entry('" + quoted(key) + "', '" + quoted(text) + "').";
            try {
              Parser fp(fact);
              for (const auto &c : fp.parseProgram().clauses) {
                compiler.compileClause(c);
                clauses.push_back(c);
              }
            } catch (const std::exception &ex) {
              std::cout << "% seed failed on " << fact << " : " << ex.what()
                        << "\n";
            }
          }
        }
        continue;
      }
      if (line == ":listing" || line == "listing." || line == "listing") {
        printListing(clauses);
        continue;
      }
      if (line.starts_with("listing(") && line.ends_with(").")) {
        std::string pred = line.substr(8, line.size() - 10);
        printListing(clauses, pred);
        continue;
      }
      if (line == ":grid") {
        printGrid(compiler);
        continue;
      }
      if (line.starts_with(":open ")) {
        const auto path = line.substr(6);
        try {
          inputProvenance =
              openFactStore(compiler, opened, clauses, path, permascroll);
        } catch (const std::exception &error) {
          std::cerr << "Open error: " << error.what() << "\n";
        }
        continue;
      }
      if (line.starts_with(":save ")) {
        const auto path = line.substr(6);
        if (std::filesystem::exists(path)) {
          std::cerr << "Save error: path already exists: " << path << "\n";
        } else {
          std::ofstream output(path);
          if (!output) {
            std::cerr << "Save error: cannot open " << path << "\n";
          } else {
            for (const auto &clause : clauses) {
              output << formatClause(clause) << "\n";
            }
            output.close();
            if (output) {
              std::cout << "% Saved " << clauses.size() << " clauses to "
                        << path << "\n";
            } else {
              std::cerr << "Save error: write failed for " << path << "\n";
            }
          }
        }
        continue;
      }
      if (line.starts_with(":export ")) {
        const auto path = line.substr(8);
        try {
          if (!hasQuery) {
            throw std::invalid_argument("run a query before exporting");
          }
          if (std::filesystem::exists(path)) {
            throw std::invalid_argument("result path already exists: " + path);
          }
          xanadu::Store output(permascroll);
          xanadu::writeResultSlice(output, lastResults,
                                   compiler.core().arena());
          output.save(path);
          std::cout << "% Exported " << lastResults.size() << " solutions to "
                    << path << "\n";
        } catch (const std::exception &error) {
          std::cerr << "Export error: " << error.what() << "\n";
        }
        continue;
      }
      if (line.starts_with(":consult ")) {
        std::string path = line.substr(9);
        consultFile(compiler, modules, clauses, path);
        continue;
      }
      if (line.starts_with("consult(") && line.ends_with(").")) {
        std::string path = line.substr(8, line.size() - 10);
        if (path.size() >= 2 &&
            ((path.front() == '\'' && path.back() == '\'') ||
             (path.front() == '"' && path.back() == '"'))) {
          path = path.substr(1, path.size() - 2);
        }
        consultFile(compiler, modules, clauses, path);
        continue;
      }
      if ((line.starts_with("assert(") || line.starts_with("assertz(")) &&
          line.ends_with(").")) {
        std::size_t prefixLen = line.starts_with("assert(") ? 7 : 8;
        std::string clauseStr =
            line.substr(prefixLen, line.size() - prefixLen - 2) + ".";
        try {
          Parser cp(clauseStr);
          Clause cl = cp.parseClause();
          compiler.compileClause(cl);
          clauses.push_back(cl);
          std::cout << "true.\n";
        } catch (const std::exception &ex) {
          std::cerr << "Error: " << ex.what() << "\n";
        }
        continue;
      }
    }

    buffer += (buffer.empty() ? "" : " ") + line;

    if (!buffer.empty() && buffer.back() == '.') {
      std::string input = buffer;
      buffer.clear();

      try {
        if (limits.refresh()) applyLimits(compiler, modules, limits.get());
        CompiledQuery q = compiler.compileQuery(input);
        auto sols       = compiler.solve(q, 100);
        lastResults.clear();
        hasQuery = true;
        for (const auto &sol : sols) {
          std::string value;
          for (std::size_t vi = 0; vi < q.variables.size(); ++vi) {
            const auto &name = q.variables[vi].first;
            const auto found = sol.formatted.find(name);
            if (vi > 0) value += ", ";
            if (q.variables.size() > 1) value += name + " = ";
            value += found != sol.formatted.end() ? found->second : "_";
          }
          if (q.variables.empty()) value = "true";
          lastResults.push_back(
              {.text = std::move(value), .sources = inputProvenance.sources});
        }

        if (sols.empty()) {
          std::cout << "false.\n";
        } else {
          if (q.variables.empty()) {
            std::cout << "true.\n";
          } else {
            for (std::size_t i = 0; i < sols.size(); ++i) {
              const auto &sol = sols[i];
              std::string out;
              for (std::size_t vi = 0; vi < q.variables.size(); ++vi) {
                if (vi > 0) out += ", ";
                const auto &varName = q.variables[vi].first;
                auto it             = sol.formatted.find(varName);
                std::string val =
                    (it != sol.formatted.end()) ? it->second : "_";
                out += varName;
                out += " = ";
                out += val;
              }
              std::cout << out;

              if (i + 1 < sols.size()) {
                if (isatty(STDIN_FILENO)) {
                  std::cout << " " << std::flush;
                  std::string resp;
                  std::getline(std::cin, resp);
                  if (!resp.empty() && resp != ";" && resp != " ") {
                    break;
                  }
                } else {
                  std::cout << " ;\n";
                }
              } else {
                std::cout << ".\n";
              }
            }
          }
        }
      } catch (const std::exception &ex) {
        std::cerr << "Error: " << xanadu::namingTheRow(ex.what(), limits.get())
                  << "\n";
      }
    }
  }
}

std::vector<std::string> reorderArgs(int argc, char *argv[]) {
  std::vector<std::string> options;
  std::vector<std::string> positionals;
  options.emplace_back(argv[0]);

  const std::vector<std::string> valueOptions = {
      "-e",           "--eval",          "-q", "--query",
      "-m",           "--max-solutions", "-o", "--output-store",
      "--permascroll"};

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
          zigzag::vortex::mesh::Frontend::Vprolog,
          xanadu::frontend_runner::sourceRoutes(), argc, argv))
    return *mesh;
  argparse::ArgumentParser program("vprolog", "0.1.0");
  program.add_description(
      "VProlog — Hyperstructural Logic Engine (Nelsonian Prolog on Vortex / "
      "Vlog)");

  program.add_argument("-e", "--eval")
      .help("Evaluate a Prolog query and exit")
      .default_value(std::string(""));

  program.add_argument("-q", "--query")
      .help("Alias for --eval")
      .default_value(std::string(""));

  program.add_argument("-m", "--max-solutions")
      .help("Maximum number of solutions to compute")
      .scan<'i', int>()
      .default_value(100);

  program.add_argument("-o", "--output-store")
      .help("Save query solutions as a result store; '-' writes native store "
            "tar to stdout")
      .default_value(std::string(""));

  program.add_argument("-t", "--top-level")
      .help("Enter interactive REPL even after evaluating files")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--grid")
      .help("Display ASCII visualizer of the logic database manifold")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--listing")
      .help("List loaded predicates and clauses before exiting")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--lens")
      .help("Open a lens URI (path, dir:, git:, sql:, cfg:, log:, journal:, "
            "union:) and print its projected tree")
      .default_value(std::string{});
  program.add_argument("--headless")
      .help("Run without touching display devices")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--permascroll")
      .help("Separate user permascroll directory (created if absent)")
      .default_value(std::string(""));

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);
  program.add_argument("files")
      .help("Prolog source files (.pl / .vlog) to consult")
      .remaining();

  auto reordered = reorderArgs(argc, argv);
  try {
    program.parse_args(reordered);
  } catch (const std::exception &err) {
    std::cerr << err.what() << "\n" << program;
    return 1;
  }

  auto started = xanadu::startLimits("vprolog", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "vprolog: " << modules.error() << "\n";
    return 1;
  }
  Compiler compiler(modules->core(), modules->vm());
  applyLimits(compiler, *modules, limits.get());
  std::vector<Clause> loadedClauses;
  const auto permascrollPath = program.get<std::string>("--permascroll");
  std::shared_ptr<xanadu::UserPermascroll> permascroll =
      permascrollPath.empty()
          ? xanadu::PermascrollRegistry::instance().defaultUser()
          : std::make_shared<xanadu::UserPermascroll>(
                xanadu::UserPermascroll::Config{.storageDir = permascrollPath});
  {
    const auto lensUri = program.get<std::string>("--lens");
    if (!lensUri.empty()) {
      return zigzag::runLensRaster(lensUri, std::cout);
    }
  }

  std::unique_ptr<xanadu::TemporaryStreamStore> stdinStore;
  InputProvenance inputProvenance;
  OpenedStores opened;
  const auto outputStore  = program.get<std::string>("--output-store");
  const bool streamOutput = outputStore == "-";
  auto *originalOutput    = std::cout.rdbuf();
  if (streamOutput) std::cout.rdbuf(std::cerr.rdbuf());

  if (program.is_used("files")) {
    auto files = program.get<std::vector<std::string>>("files");
    for (const auto &file : files) {
      try {
        std::string path = file;
        if (file == "-") {
          if (stdinStore)
            throw std::invalid_argument("only one stdin store allowed");
          stdinStore = std::make_unique<xanadu::TemporaryStreamStore>(std::cin);
          path       = stdinStore->path().string();
        }
        if (std::filesystem::is_directory(path)) {
          inputProvenance = openFactStore(compiler, opened, loadedClauses, path,
                                          permascroll, file == "-");
        } else if (!consultFile(compiler, *modules, loadedClauses, path)) {
          return 1;
        }
      } catch (const std::exception &error) {
        std::cerr << "Open error: " << error.what() << "\n";
        return 1;
      }
    }
  }

  if (program.get<bool>("--listing")) {
    printListing(loadedClauses);
  }

  auto evalQuery = program.get<std::string>("-e");
  if (evalQuery.empty()) {
    evalQuery = program.get<std::string>("-q");
  }

  const bool enterRepl = program.get<bool>("-t") || evalQuery.empty();
  if (streamOutput && enterRepl) {
    std::cerr << "-o - requires a batch query without --top-level.\n";
    return 1;
  }

  if (!evalQuery.empty()) {
    try {
      CompiledQuery query = compiler.compileQuery(evalQuery);
      const int maxSols   = program.get<int>("-m");
      auto solutions = compiler.solve(query, static_cast<std::size_t>(maxSols));
      std::unique_ptr<xanadu::TemporaryStreamStore> streamStore;
      std::filesystem::path destination;
      if (!outputStore.empty()) {
        if (!streamOutput && std::filesystem::exists(outputStore)) {
          throw std::invalid_argument("result path already exists: " +
                                      outputStore);
        }
        std::vector<xanadu::ResultRow> rows;
        rows.reserve(solutions.size());
        for (const auto &solution : solutions) {
          std::string value;
          for (std::size_t i = 0; i < query.variables.size(); ++i) {
            const auto &name = query.variables[i].first;
            if (i > 0) value += ", ";
            if (query.variables.size() > 1) value += name + " = ";
            const auto found = solution.formatted.find(name);
            value += found != solution.formatted.end() ? found->second : "_";
          }
          if (query.variables.empty()) value = "true";
          rows.push_back(
              {.text = std::move(value), .sources = inputProvenance.sources});
        }
        if (streamOutput) {
          streamStore = std::make_unique<xanadu::TemporaryStreamStore>();
        }
        destination = streamOutput ? streamStore->path()
                                   : std::filesystem::path(outputStore);
        xanadu::Store output(permascroll);
        xanadu::writeResultSlice(output, rows, compiler.core().arena());
        output.save(destination.string());
      }

      if (solutions.empty()) {
        std::cout << "false.\n";
        if (program.get<bool>("--grid")) {
          printGrid(compiler);
        }
      } else {
        if (query.variables.empty()) {
          std::cout << "true.\n";
        } else {
          for (std::size_t i = 0; i < solutions.size(); ++i) {
            const auto &sol = solutions[i];
            std::string out;
            for (std::size_t vi = 0; vi < query.variables.size(); ++vi) {
              if (vi > 0) out += ", ";
              const auto &varName = query.variables[vi].first;
              auto it             = sol.formatted.find(varName);
              std::string val = (it != sol.formatted.end()) ? it->second : "_";
              out += varName;
              out += " = ";
              out += val;
            }
            std::cout << out;
            if (i + 1 < solutions.size()) {
              std::cout << " ;\n";
            } else {
              std::cout << ".\n";
            }
          }
        }
        if (program.get<bool>("--grid")) {
          printGrid(compiler);
        }
      }
      if (streamOutput) {
        std::cout.flush();
        std::cout.rdbuf(originalOutput);
        xanadu::writeStoreStream(destination, std::cout);
        std::cout.flush();
      }
      if (solutions.empty() && !enterRepl) return 1;
    } catch (const std::exception &ex) {
      std::cerr << "Error: " << xanadu::namingTheRow(ex.what(), limits.get())
                << "\n";
      return 1;
    }
  }

  if (enterRepl) {
    runREPL(compiler, *modules, loadedClauses, permascroll, limits);
  }

  return 0;
}
