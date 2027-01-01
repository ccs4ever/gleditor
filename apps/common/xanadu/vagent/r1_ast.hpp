#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

inline constexpr std::string_view kR1AstKinds[] = {
    // Literals and atoms.
    "lit.int",
    "lit.float",
    "lit.str",
    "lit.unit",
    "lit.microversion",
    "lit.duration",
    "ident",
    // Operators and references.
    "unary",
    "binary",
    "assign",
    "call",
    "field",
    // Compound expressions.
    "let",
    "if",
    "block",
    "list",
    "cells",
    "record",
    "term",
    "map",
    "tuple",
    "range",
    "index",
    "match",
    "match.arm",
    // Loops.
    "while",
    "for",
    "for.believes",
    // Statements and verbs.
    "return",
    "fail",
    "yield",
    "consume",
    "emit",
    "tell",
    "untell",
    "believe",
    "forget",
    "revise",
    "spawn",
    "adopt",
    "achieve",
    "ask",
    "await.term",
    "await.event",
    "drop",
    "install",
    "uninstall",
    "mount",
    "unmount",
    "stop",
    "terminate",
    "splice",
    "static",
    // Belief and code literals.
    "believes",
    "findall",
    "code",
    // Patterns.
    "pattern.tuple",
    "pattern.list",
    "pattern.record",
    "pattern.wildcard",
    "pattern.ctor",
    // Declarations — one tag per DeclKind so marshalDeclToR1 stays lossless.
    "decl.agent",
    "decl.event",
    "decl.record",
    "decl.predicate",
    "decl.question",
    "decl.capacity",
    "decl.skill",
    "decl.behavior",
    "decl.goal",
    "decl.plan",
    "decl.fn",
    "decl.answer",
    "decl.handler",
    "decl.field",
    "decl.uses",
    "decl.install",
    "decl.behavioruse",
    "decl.belief",
    "decl.lifecycle",
    // Structural nodes.
    "program",
    "import",
    "param",
    "plan.arm",
    "contract",
    "goalclause",
    // A variable of a term or a query, `?x`.
    "variable",
};

/// Files the canonical R1 AST kind strings on `programRoot +d.ast.kinds`.
void ensureR1AstVocabulary(zigzag::ArenaManifold &arena,
                           zigzag::vortex::VortexCore &core,
                           zigzag::CellRef programRoot);

/// Whether the record under @p key on a node's d.record-key rank holds a tree of
/// its own, as a guard does, and not a text.
[[nodiscard]] bool holdsTree(std::string_view key);

/// Writes where @p node starts as the text "line:column" along its +d.at.
void setPlace(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
              zigzag::CellRef node, SourceLocation place);

/// What setPlace() wrote; empty for a node that has none.
[[nodiscard]] std::string placeOf(const zigzag::ArenaManifold &arena,
                                  const zigzag::vortex::VortexCore &core,
                                  zigzag::CellRef node);

/// Takes what setPlace() wrote on @p node, if anything, into @p place.
void readPlace(const zigzag::ArenaManifold &arena,
               const zigzag::vortex::VortexCore &core, zigzag::CellRef node,
               SourceLocation &place);

/// Marshals a parsed VAgent `Expr` into the 2-degree-safe R1 AST cell schema:
/// - Node cell text = canonical kind tag (`"lit.int"`, `"binary"`, etc.)
/// - `node +d.name` -> token/operator/identifier text cell
/// - `node +d.grab` -> first child, siblings chained on `+d.step`
/// - `node +d.values` -> optional fresh type-annotation cell
/// - `node +d.at` -> where it starts, "line:column" (placeOf)
[[nodiscard]] std::expected<zigzag::CellRef, std::string>
marshalAstToR1(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
               const Expr &expr);

/// The kind a node made of @p expression or of a declaration of @p kind has in
/// the tree, "lit.int" or "decl.fn"; empty for what the tree has no kind for.
[[nodiscard]] std::string_view r1KindTag(const Expr &expression);
[[nodiscard]] std::string_view r1KindTag(DeclKind kind);

/// The type a tree's `+d.values` text spells, or nothing for no text.
[[nodiscard]] std::optional<Type> parseTypeString(std::string_view text);

/// Marshals a parsed VAgent `Decl` into the R1 AST cell schema.
[[nodiscard]] std::expected<zigzag::CellRef, std::string>
marshalDeclToR1(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
                const Decl &decl);

/// Marshals a full parsed VAgent `Program` into the R1 AST cell schema.
[[nodiscard]] std::expected<zigzag::CellRef, std::string>
marshalProgramToR1(zigzag::ArenaManifold &arena,
                   zigzag::vortex::VortexCore &core, const Program &program);

/// Unmarshals a 2-degree R1 AST cell tree back into an `ExprPtr` for round-trip
/// verification and host interop.
[[nodiscard]] std::expected<ExprPtr, std::string>
unmarshalR1ToAst(const zigzag::ArenaManifold &arena,
                 const zigzag::vortex::VortexCore &core, zigzag::CellRef root);

/// Unmarshals a 2-degree R1 AST declaration cell back into a `Decl`.
[[nodiscard]] std::expected<Decl, std::string>
unmarshalR1ToDecl(const zigzag::ArenaManifold &arena,
                  const zigzag::vortex::VortexCore &core, zigzag::CellRef root);

/// Unmarshals a 2-degree R1 AST program root cell back into a `Program`.
[[nodiscard]] std::expected<Program, std::string>
unmarshalR1ToProgram(const zigzag::ArenaManifold &arena,
                     const zigzag::vortex::VortexCore &core,
                     zigzag::CellRef root);

} // namespace xanadu::vagent
