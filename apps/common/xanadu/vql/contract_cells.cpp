/**
 * @file contract_cells.cpp
 * @brief A type contract written as, and read from, a tree of cells.
 */
#include "common/xanadu/vql/contract_cells.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <set>
#include <type_traits>

#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace xanadu::vql {

using zigzag::vortex::shapeKindDim;
using zigzag::vortex::shapeNestedDimension;
using zigzag::vortex::viewBidirDimension;
using zigzag::vortex::viewDirDimension;
using zigzag::vortex::viewKindDimension;
using zigzag::vortex::viewRuleDimension;
using zigzag::vortex::viewToDimension;

namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

struct ContractDims {
  DimRef marker{};
  DimRef member{};
  DimRef arg{};
  DimRef refine{};
  DimRef optional{};
  DimRef type{};
  DimRef deflt{};
  DimRef alias{};
  DimRef rule{};
  DimRef kind{};
  DimRef to{};
  DimRef dir{};
  DimRef bidir{};
  DimRef nested{};
};

using NameSlot = std::pair<DimRef ContractDims::*, std::string_view>;
constexpr std::array<NameSlot, 14> dimensionNames{{
    {&ContractDims::marker, contractMarkerDimension},
    {&ContractDims::member, contractMemberDimension},
    {&ContractDims::arg, contractArgDimension},
    {&ContractDims::refine, contractRefineDimension},
    {&ContractDims::optional, contractOptionalDimension},
    {&ContractDims::type, contractTypeDimension},
    {&ContractDims::deflt, contractDefaultDimension},
    {&ContractDims::alias, contractAliasDimension},
    {&ContractDims::rule, viewRuleDimension},
    {&ContractDims::kind, viewKindDimension},
    {&ContractDims::to, viewToDimension},
    {&ContractDims::dir, viewDirDimension},
    {&ContractDims::bidir, viewBidirDimension},
    {&ContractDims::nested, shapeNestedDimension},
}};

constexpr std::string_view retiredTextPrefix = "VQL_CONTRACT/";

[[noreturn]] void unencodable(const std::string_view reason) {
  throw ContractDescriptorError(
      std::format("VQL contract cannot encode {}", reason));
}

[[noreturn]] void malformed(const std::string_view reason) {
  throw ContractDescriptorError(
      std::format("malformed VQL contract cells: {}", reason));
}

ContractDims ensureDims(zigzag::vortex::VortexCore &core) {
  ContractDims dims;
  for (const auto &[member, name] : dimensionNames)
    dims.*member = core.findOrMintDimension(name);
  return dims;
}

std::optional<ContractDims> findDims(const zigzag::vortex::VortexCore &core) {
  ContractDims dims;
  for (const auto &[member, name] : dimensionNames) {
    // A program reloaded over a base manifold has no reader for the rank's
    // text, so the arena's own name table answers where the rank cannot.
    const auto found = core.findDimension(name).or_else(
        [&] { return core.arena().dimensionNamed(name); });
    if (!found) return std::nullopt;
    dims.*member = *found;
  }
  return dims;
}

constexpr std::array<std::pair<BasicType::Kind, std::string_view>, 10>
    basicSpellings{{
        {BasicType::Kind::Cell, "Cell"},
        {BasicType::Kind::Dim, "Dim"},
        {BasicType::Kind::Store, "Store"},
        {BasicType::Kind::Slice, "Slice"},
        {BasicType::Kind::Version, "Version"},
        {BasicType::Kind::Int, "Int"},
        {BasicType::Kind::Float, "Float"},
        {BasicType::Kind::String, "String"},
        {BasicType::Kind::Bool, "Bool"},
        {BasicType::Kind::Any, "Any"},
    }};

// -- Writing -----------------------------------------------------------------

class Writer {
public:
  explicit Writer(zigzag::vortex::VortexCore &core)
      : core_(core), arena_(core.arena()), dims_(ensureDims(core)) {}

  CellRef type(const TypeExpr &type) {
    if (type.unionType.members.empty()) unencodable("an empty union");
    const CellRef root = arena_.makeCell();
    zigzag::expectWritten(
        arena_.link(root, dims_.marker, DimVector::POS, root));
    CellRef previous = root;
    for (const auto &member : type.unionType.members) {
      const CellRef cell = primary(member);
      zigzag::expectWritten(arena_.link(previous, dims_.member, false, cell));
      previous = cell;
    }
    return root;
  }

private:
  void kind(const CellRef owner, const std::string_view kind) {
    zigzag::expectWritten(arena_.link(owner, dims_.kind, false,
                                      arena_.makeCell(std::string{kind})));
  }

  CellRef primary(const PrimaryType &member) {
    CellRef cell{};
    std::visit(
        [&](const auto &held) {
          using T = std::decay_t<decltype(held)>;
          if constexpr (std::is_same_v<T, BasicType>) {
            if (held.kind == BasicType::Kind::Contextual) {
              if (held.name.empty()) unencodable("an empty contextual type");
              cell = arena_.makeCell(held.name);
              kind(cell, contractKindContextual);
              return;
            }
            for (const auto &[basic, spelling] : basicSpellings)
              if (basic == held.kind)
                cell = arena_.makeCell(std::string{spelling});
            kind(cell, contractKindBasic);
          } else if constexpr (std::is_same_v<T, GenericType>) {
            if (held.name.empty() || held.args.empty())
              unencodable("an incomplete generic type");
            cell = arena_.makeCell(held.name);
            kind(cell, contractKindGeneric);
            CellRef previous = cell;
            for (const auto &argument : held.args) {
              if (!argument) unencodable("a null generic type argument");
              const CellRef root = type(*argument);
              zigzag::expectWritten(
                  arena_.link(previous, dims_.arg, false, root));
              previous = root;
            }
          } else if constexpr (std::is_same_v<T, ShapeType>) {
            cell = arena_.makeCell();
            kind(cell, contractKindShape);
            fields(cell, held.pattern);
          } else {
            if (!held) unencodable("a null parenthesized type");
            cell = arena_.makeCell();
            kind(cell, contractKindNested);
            zigzag::expectWritten(
                arena_.link(cell, dims_.nested, false, type(*held)));
          }
        },
        member.kind);
    if (member.refinement) {
      const CellRef refinement = arena_.makeCell();
      fields(refinement, member.refinement->pattern);
      zigzag::expectWritten(arena_.link(cell, dims_.refine, false, refinement));
    }
    if (member.isOptional)
      zigzag::expectWritten(
          arena_.link(cell, dims_.optional, DimVector::POS, cell));
    return cell;
  }

  void fields(const CellRef head, const DestructurePattern &pattern) {
    CellRef previous = head;
    for (const auto &field : pattern.fields) {
      const CellRef cell = this->field(field);
      zigzag::expectWritten(arena_.link(previous, dims_.rule, false, cell));
      previous = cell;
    }
  }

  CellRef field(const DestructureField &field) {
    if (field.isContext) {
      if (!field.dimName.empty() || field.defaultValue ||
          field.direction != DimVector::POS || field.isBidir)
        unencodable("a noncanonical context shape field");
    } else if (field.dimName.empty()) {
      unencodable("a shape field with an empty dimension name");
    }
    // The dimension a field names is one the program names, so it is filed on
    // the rank as compiling a contract always did: an export maps the rank's
    // dimensions to the store's by name, and one left off would not map.
    if (!field.isContext) core_.findOrMintDimension(field.dimName);
    const CellRef cell = arena_.makeCell(field.dimName);
    kind(cell, field.isContext ? contractFieldContext : shapeKindDim);
    zigzag::expectWritten(
        arena_.link(cell, dims_.dir, false,
                    arena_.makeScalarCell(static_cast<std::int64_t>(
                        zigzag::toSign(field.direction)))));
    zigzag::expectWritten(arena_.link(cell, dims_.bidir, false,
                                      arena_.makeScalarCell(field.isBidir)));
    if (!field.varName.empty())
      zigzag::expectWritten(
          arena_.link(cell, dims_.to, false, arena_.makeCell(field.varName)));
    if (field.type)
      zigzag::expectWritten(
          arena_.link(cell, dims_.type, false, type(*field.type)));
    if (field.defaultValue) defaultOf(cell, *field.defaultValue);
    return cell;
  }

  void defaultOf(const CellRef field, const ValueExpr &value) {
    if (const auto *literal = std::get_if<ScalarLiteral>(&value.kind)) {
      if (const auto *real = std::get_if<double>(&literal->value);
          real && !std::isfinite(*real))
        unencodable("a non-finite floating point default");
      const CellRef cell = std::visit(
          [&](const auto &scalar) -> CellRef {
            using S = std::decay_t<decltype(scalar)>;
            if constexpr (std::is_same_v<S, std::string>)
              return arena_.makeCell(scalar);
            else
              return arena_.makeScalarCell(scalar);
          },
          literal->value);
      zigzag::expectWritten(arena_.link(field, dims_.deflt, false, cell));
      return;
    }
    if (const auto *name = std::get_if<std::string>(&value.kind)) {
      if (name->empty()) unencodable("a default variable with an empty name");
      zigzag::expectWritten(
          arena_.link(field, dims_.alias, false, arena_.makeCell(*name)));
      return;
    }
    unencodable("a default expression other than a scalar or variable alias");
  }

  zigzag::vortex::VortexCore &core_;
  zigzag::ArenaManifold &arena_;
  ContractDims dims_;
};

// -- Reading -----------------------------------------------------------------

class Reader {
public:
  Reader(const zigzag::ArenaManifold &arena, const ContractDims &dims,
         const ContractLimits limits)
      : arena_(arena), dims_(dims), limits_(limits) {}

  TypeExpr type(const CellRef root, const std::size_t depth) {
    if (depth > limits_.maxNesting)
      throw zigzag::BudgetExhausted("VQL contract exceeds the nesting limit",
                                    limit::contractMaxNesting);
    visit(root);
    if (arena_.linked(root, dims_.marker, DimVector::POS) != root) {
      // Named so an old program's operand is told apart from garbage: the
      // retired form was the only text this operand ever held.
      const auto spelled = arena_.textOf(root);
      if (spelled.starts_with(retiredTextPrefix)) {
        const auto line = spelled.substr(0, spelled.find('\n'));
        throw ContractDescriptorError(std::format(
            "VQL contract descriptor {} is the retired text form; a contract "
            "is a cell tree",
            line));
      }
      malformed("the operand is not a contract cell tree: a type root does not "
                "carry the contract marker");
    }
    TypeExpr result;
    auto member = arena_.linked(root, dims_.member, DimVector::POS);
    while (member) {
      visit(*member);
      result.unionType.members.push_back(primary(*member, depth));
      member = arena_.linked(*member, dims_.member, DimVector::POS);
    }
    if (result.unionType.members.empty()) malformed("a type has no members");
    return result;
  }

private:
  void visit(const CellRef cell) {
    arena_.consumeWork();
    if (!arena_.contains(cell)) malformed("a link reaches a missing cell");
    if (++nodes_ > limits_.maxNodes)
      throw zigzag::BudgetExhausted("VQL contract exceeds the node limit",
                                    limit::contractMaxNodes);
  }

  std::string text(const CellRef cell) {
    visit(cell);
    return arena_.textOf(cell);
  }

  std::string kindOf(const CellRef cell) {
    const auto kind = arena_.linked(cell, dims_.kind, DimVector::POS);
    if (!kind) malformed("a cell has no kind");
    return text(*kind);
  }

  PrimaryType primary(const CellRef cell, const std::size_t depth) {
    PrimaryType result;
    const auto kind = kindOf(cell);
    if (kind == contractKindBasic) {
      const auto spelled = text(cell);
      // A plain loop rather than ranges::find and a dereference: gcc's
      // -Warray-bounds cannot see that malformed() leaves before the
      // past-the-end iterator would be read.
      std::optional<decltype(basicSpellings)::value_type::first_type> basic;
      for (const auto &[basicKind, spelling] : basicSpellings)
        if (spelling == spelled) {
          basic = basicKind;
          break;
        }
      if (!basic) malformed("a basic type has an unknown spelling");
      // The parser fills a basic type's name with its spelling; the same here,
      // so a type read back is the type that was written.
      result.kind = BasicType{.kind = *basic, .name = spelled};
    } else if (kind == contractKindContextual) {
      auto name = text(cell);
      if (name.empty()) malformed("a contextual type has no name");
      result.kind = BasicType{.kind = BasicType::Kind::Contextual,
                              .name = std::move(name)};
    } else if (kind == contractKindGeneric) {
      GenericType generic{.name = text(cell)};
      auto argument = arena_.linked(cell, dims_.arg, DimVector::POS);
      while (argument) {
        generic.args.push_back(
            std::make_shared<TypeExpr>(type(*argument, depth + 1)));
        argument = arena_.linked(*argument, dims_.arg, DimVector::POS);
      }
      if (generic.name.empty() || generic.args.empty())
        malformed("a generic type is incomplete");
      result.kind = std::move(generic);
    } else if (kind == contractKindShape) {
      result.kind = ShapeType{.pattern = fields(cell, depth)};
    } else if (kind == contractKindNested) {
      const auto inner = arena_.linked(cell, dims_.nested, DimVector::POS);
      if (!inner) malformed("a nested type has no type");
      result.kind = std::make_shared<TypeExpr>(type(*inner, depth + 1));
    } else {
      malformed("a member has an unknown kind");
    }
    if (const auto refinement =
            arena_.linked(cell, dims_.refine, DimVector::POS)) {
      visit(*refinement);
      result.refinement = ShapeType{.pattern = fields(*refinement, depth)};
    }
    result.isOptional =
        arena_.linked(cell, dims_.optional, DimVector::POS) == cell;
    return result;
  }

  DestructurePattern fields(const CellRef head, const std::size_t depth) {
    DestructurePattern pattern;
    auto cell = arena_.linked(head, dims_.rule, DimVector::POS);
    while (cell) {
      visit(*cell);
      pattern.fields.push_back(field(*cell, depth));
      cell = arena_.linked(*cell, dims_.rule, DimVector::POS);
    }
    return pattern;
  }

  DestructureField field(const CellRef cell, const std::size_t depth) {
    DestructureField result;
    const auto kind = kindOf(cell);
    result.dimName  = text(cell);
    const auto dir  = arena_.linked(cell, dims_.dir, DimVector::POS);
    const auto sign = dir ? arena_.asInt64(*dir) : std::nullopt;
    if (!sign || (*sign != 1 && *sign != -1))
      malformed("a field direction is not +1 or -1");
    result.direction = zigzag::fromSign(*sign);
    const auto bidir = arena_.linked(cell, dims_.bidir, DimVector::POS);
    const auto both  = bidir ? arena_.asBool(*bidir) : std::nullopt;
    if (!both) malformed("a field has no bidirectional flag");
    result.isBidir = *both;
    if (kind == contractFieldContext) {
      result.isContext = true;
      if (!result.dimName.empty() || result.direction != DimVector::POS ||
          result.isBidir || arena_.linked(cell, dims_.deflt, DimVector::POS) ||
          arena_.linked(cell, dims_.alias, DimVector::POS))
        malformed("a context field is not canonical");
    } else if (kind != shapeKindDim || result.dimName.empty()) {
      malformed("a field has an unknown kind or no dimension");
    }
    if (const auto to = arena_.linked(cell, dims_.to, DimVector::POS))
      result.varName = text(*to);
    if (const auto typed = arena_.linked(cell, dims_.type, DimVector::POS))
      result.type = std::make_shared<TypeExpr>(type(*typed, depth + 1));
    const auto literal = arena_.linked(cell, dims_.deflt, DimVector::POS);
    const auto alias   = arena_.linked(cell, dims_.alias, DimVector::POS);
    if (literal && alias)
      malformed("a field default is both a literal and an alias");
    if (literal) {
      visit(*literal);
      ScalarLiteral scalar;
      switch (arena_.valueKindOf(*literal)) {
      case xanadu::ValueKind::Int64:
        scalar.value = *arena_.asInt64(*literal);
        break;
      case xanadu::ValueKind::Double:
        scalar.value = *arena_.asDouble(*literal);
        break;
      case xanadu::ValueKind::Bool:
        scalar.value = *arena_.asBool(*literal);
        break;
      case xanadu::ValueKind::None:
        scalar.value = arena_.textOf(*literal);
        break;
      default:
        malformed("a field default is not a scalar");
      }
      result.defaultValue =
          std::make_shared<ValueExpr>(ValueExpr{.kind = std::move(scalar)});
    } else if (alias) {
      auto name = text(*alias);
      if (name.empty()) malformed("a default alias has no name");
      result.defaultValue =
          std::make_shared<ValueExpr>(ValueExpr{.kind = std::move(name)});
    }
    return result;
  }

  const zigzag::ArenaManifold &arena_;
  ContractDims dims_;
  ContractLimits limits_;
  std::size_t nodes_{0};
};

} // namespace

void ensureContractDimensions(zigzag::vortex::VortexCore &core) {
  (void)ensureDims(core);
}

CellRef mintContractCells(zigzag::vortex::VortexCore &core,
                          const TypeExpr &type) {
  (void)contractDefaultVariables(type);
  return Writer(core).type(type);
}

TypeExpr readContractCells(const zigzag::vortex::VortexCore &core,
                           const CellRef root, const ContractLimits limits) {
  if (!core.arena().contains(root))
    malformed("the contract operand is not a cell");
  const auto dims = findDims(core);
  if (!dims)
    malformed("the operand is not a contract cell tree: a type root does not "
              "carry the contract marker");
  auto type = Reader(core.arena(), *dims, limits).type(root, 0);
  (void)contractDefaultVariables(type);
  return type;
}

std::vector<std::string> contractDefaultVariables(const TypeExpr &type) {
  std::set<std::string> names;
  std::function<void(const TypeExpr &)> visitType;
  std::function<void(const DestructurePattern &)> visitPattern;
  visitPattern = [&](const DestructurePattern &pattern) {
    for (const auto &field : pattern.fields) {
      if (field.defaultValue) {
        if (const auto *name =
                std::get_if<std::string>(&field.defaultValue->kind)) {
          if (name->empty())
            unencodable("a default variable with an empty name");
          names.insert(*name);
        } else if (!std::holds_alternative<ScalarLiteral>(
                       field.defaultValue->kind)) {
          unencodable("a default expression other than a scalar or variable "
                      "alias");
        }
      }
      if (field.type) visitType(*field.type);
    }
  };
  visitType = [&](const TypeExpr &current) {
    for (const auto &member : current.unionType.members) {
      if (const auto *shape = std::get_if<ShapeType>(&member.kind)) {
        visitPattern(shape->pattern);
      } else if (const auto *generic = std::get_if<GenericType>(&member.kind)) {
        for (const auto &argument : generic->args)
          if (argument) visitType(*argument);
      } else if (const auto *nested =
                     std::get_if<std::shared_ptr<TypeExpr>>(&member.kind)) {
        if (*nested) visitType(**nested);
      }
      if (member.refinement) visitPattern(member.refinement->pattern);
    }
  };
  visitType(type);
  return {names.begin(), names.end()};
}

} // namespace xanadu::vql
