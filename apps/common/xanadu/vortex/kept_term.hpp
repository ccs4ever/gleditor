#ifndef COMMON_XANADU_VORTEX_KEPT_TERM_HPP
#define COMMON_XANADU_VORTEX_KEPT_TERM_HPP

/**
 * @file kept_term.hpp
 * @brief A value copied out of the arena, so that it can be made again after
 *        backtracking has released its cells (ext.linked-calls).
 *
 * A collecting call undoes everything its callee did, so an answer that names
 * a cell the callee made is copied here first and made again once the answers
 * are in. What is copied is what the shared VM knows of a value: a term and
 * its arguments, a function with what it captured, a shape or a path with its
 * rules or steps, and a view with its shape. Which language made it plays no
 * part.
 */

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

struct KeptTerm;

/// A shape, a path or a view (shape_cells.hpp, path_cells.hpp,
/// view_cells.hpp): its cells, the handle first, and the links between them.
struct KeptHandle {
  struct Cell {
    CellValue value;
    /// The cell of this handle a reference names, or the one outside it.
    std::optional<std::size_t> names;
    CellRef outside{noCell};
    /// The name of the dimension a reference names.
    std::optional<std::string> dimension;
    /// Links as a dimension's place in the shared list of them, and the cell.
    std::vector<std::pair<std::size_t, std::size_t>> links;
    /// The function a reference names, when backtracking releases it.
    std::shared_ptr<const KeptTerm> function;
    /// Whether it records the epoch it was made in.
    bool witnessed{false};
    /// Whether it is a view, which records the epochs of its cell and shape.
    bool view{false};
    /// For the cell a view is over, and what that leads to: every link, as the
    /// name of its dimension and the cell. A shape can go along any of them.
    std::vector<std::pair<std::string, std::size_t>> named;
  };
  std::vector<Cell> cells;
};

/// The root first, every part after the value it belongs to. An unbound
/// variable holds no value and is named by the cell it was, so one that occurs
/// twice stays one variable.
struct KeptTerm {
  struct Node {
    std::optional<CellValue> value;
    CellRef variable{noCell};
    /// A term's arguments, a function's captured cells one stream after
    /// another, or the one cell a reference names or a lazy value runs.
    std::vector<std::size_t> args;
    /// The names of a term's arguments, as far as they have any: an argument
    /// may be a part that stands in several places.
    std::vector<std::optional<std::string>> fields;
    /// A cell that backtracking leaves, which stays the one it is.
    CellRef standing{noCell};
    /// A function's descriptor, and how many cells each captured stream has.
    std::optional<CellRef> descriptor;
    std::vector<std::size_t> streams;
    bool reference{false};
    bool lazy{false};
    std::shared_ptr<const KeptHandle> handle;
  };
  std::vector<Node> nodes;
};

/// "shape", "path" or "view" when @p cell is one.
[[nodiscard]] std::optional<std::string_view> handleKind(const VortexCore &core,
                                                         CellRef cell);

/// Whether @p cell is a value whose content alone does not say it: a term
/// with arguments, a function, a shape, a path or a view, or an unbound
/// variable.
[[nodiscard]] bool isStructured(VortexCore &core, CellRef cell);

/// The cell that holds the value of @p cell, through the variables bound to it
/// and a lazy value already evaluated; nothing for one that is not.
[[nodiscard]] std::optional<CellRef> valueCell(const VortexVM &vm,
                                               VortexCore &core, CellRef cell);

/// The value at @p root, copied, with what its lazy parts gave. A function, a
/// shape or a path made before @p since is not copied: backtracking to that
/// mark leaves it. Nothing when the value reaches itself (the copy would not
/// end) or a part of a term is not evaluated.
[[nodiscard]] std::shared_ptr<const KeptTerm>
copyTerm(const VortexVM &vm, VortexCore &core, CellRef root,
         const zigzag::Mark &since);

/// copyTerm of a structured value; nothing for one its content alone says.
[[nodiscard]] std::shared_ptr<const KeptTerm>
keepTerm(const VortexVM &vm, VortexCore &core, CellRef root,
         const zigzag::Mark &since);

/// @p kept in fresh cells: its root.
[[nodiscard]] CellRef mintTerm(VortexVM &vm, VortexCore &core,
                               const KeptTerm &kept);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_KEPT_TERM_HPP
