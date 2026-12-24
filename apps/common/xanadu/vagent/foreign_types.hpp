/**
 * @file foreign_types.hpp
 * @brief The VAgent types of a function another module exports.
 */
#ifndef COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP
#define COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP

#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vortex/module_link.hpp"

namespace xanadu::vagent {

struct ForeignSignature {
  std::vector<Type> parameters;
  Type result;
  /// It carries a type, and that type has no effect.
  bool pure{false};
};

/// The signature of @p target, one parameter per formal. A VLACE export
/// carries its type, and an `Int`, `Float`, `String` or list of them there is
/// that type here. What nothing says more of is an `Int`.
[[nodiscard]] ForeignSignature
foreignSignature(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::abi::ImportTarget &target);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP
