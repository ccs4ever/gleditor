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
 *
 * A cell the callee linked is a value too (KeptCells), and so is the cell a
 * view is over: it is copied with every cell its links lead to that the call
 * made, and the copies are linked as those were. Answers that share such cells
 * share the copies, as long as nothing about them changed in between. A cell
 * from before the call stays the one it is, and is linked to the copies again
 * where its own end is free.
 */

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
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
    std::optional<CellRef> outside;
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
    /// The place in KeptCells of the cell a view is over, which goes with every
    /// link it has: a shape can go along any of them.
    std::optional<std::size_t> linked;
  };
  std::vector<Cell> cells;
};

/// The root first, every part after the value it belongs to. An unbound
/// variable holds no value and is named by the cell it was, so one that occurs
/// twice stays one variable.
struct KeptTerm {
  struct Node {
    std::optional<CellValue> value;
    std::optional<CellRef> variable;
    /// A term's arguments, a function's captured cells one stream after
    /// another, or the one cell a reference names or a lazy value runs.
    std::vector<std::size_t> args;
    /// The names of a term's arguments, as far as they have any: an argument
    /// may be a part that stands in several places.
    std::vector<std::optional<std::string>> fields;
    /// A cell that backtracking leaves, which stays the one it is.
    std::optional<CellRef> standing;
    /// The place in KeptCells of a cell that has links.
    std::optional<std::size_t> linked;
    /// A function's descriptor, and how many cells each captured stream has.
    std::optional<CellRef> descriptor;
    std::vector<std::size_t> streams;
    bool reference{false};
    bool lazy{false};
    /// Whether the text in `value` is a string (string_mark.hpp).
    bool string{false};
    std::shared_ptr<const KeptHandle> handle;
  };
  std::vector<Node> nodes;
};

/// The linked cells that the answers of one collection hold.
struct KeptCells {
  struct Link {
    CellRef dim;
    /// The name of a dimension the call made.
    std::string name;
    zigzag::DimVector dir{zigzag::DimVector::POS};
    CellRef to;
    /// The place of the copy of @p to, or none for one that stands.
    std::optional<std::size_t> place;
  };
  struct Cell {
    /// The cell it was, and the epoch that was born in.
    CellRef was;
    std::optional<std::uint64_t> epoch;
    std::optional<CellValue> value;
    /// The place of the cell a reference names, when the call made it.
    std::optional<std::size_t> names;
    std::vector<Link> links;
    /// What it is, for a term, a function, a shape, a path or a view.
    std::shared_ptr<const KeptTerm> term;
    /// The name of a dimension the call made, when it is one.
    std::optional<std::string> dimension;
    /// Which group of cells it was copied with.
    std::size_t group{0};
  };
  std::vector<Cell> cells;
  /// Where the latest copy of a cell is.
  std::unordered_map<CellRef, std::size_t> latest;
  /// Whether each group stands as it was copied: no cell of it was written
  /// since, and none is a term, whose parts are not watched.
  std::vector<bool> current;
  /// How many cells each group has.
  std::vector<std::size_t> sizes;
  /// What was written since, and how far it is read.
  std::shared_ptr<const zigzag::WriteJournal> writes;
  std::uint64_t read{0};
};

/// One answer, copied: a cell with links, by its place in KeptCells; a cell
/// with links that backtracking leaves; or a term. None of them for a value
/// its content alone says.
struct KeptAnswer {
  std::optional<std::size_t> linked;
  std::optional<CellRef> standing;
  std::shared_ptr<const KeptTerm> term;

  [[nodiscard]] bool empty() const { return !linked && !standing && !term; }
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

/// Whether @p cell has links of its own: not those that make it a term or an
/// argument of one, bind a variable to it or name what it is a copy of.
[[nodiscard]] bool hasOwnLinks(const VortexCore &core, CellRef cell);

/// The value at @p root, copied, with what its lazy parts gave; its linked
/// cells go to @p cells. What was made before @p since is not copied when it is
/// a function, a shape, a path or a cell with links: backtracking to that mark
/// leaves it. With @p plain, a value its content alone says is a term too, and
/// otherwise it answers nothing. Nothing as well when the value reaches itself
/// (the copy would not end) or a part of a term is not evaluated.
[[nodiscard]] KeptAnswer keepAnswer(const VortexVM &vm, VortexCore &core,
                                    CellRef root, const zigzag::Mark &since,
                                    KeptCells &cells, bool plain = false);

/// The value a variable holds at @p root, copied as keepAnswer copies it, but
/// one not evaluated yet, or whose evaluation the backtracking ends, is copied
/// as what is to be evaluated.
[[nodiscard]] KeptAnswer keepHeld(const VortexVM &vm, VortexCore &core,
                                  CellRef root, const zigzag::Mark &since,
                                  KeptCells &cells);

/// @p kept in fresh cells, linked as they were: each one's cell, by its place.
[[nodiscard]] std::vector<CellRef> mintCells(VortexVM &vm, VortexCore &core,
                                             const KeptCells &kept);

/// The cell of @p kept, with @p cells what mintCells made.
[[nodiscard]] CellRef mintAnswer(VortexVM &vm, VortexCore &core,
                                 const KeptAnswer &kept,
                                 std::span<const CellRef> cells);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_KEPT_TERM_HPP
