/**
 * @file foreign_types.hpp
 * @brief The VAgent types of a function another module exports.
 */
#ifndef COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP
#define COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP

#include <cstddef>
#include <optional>
#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_signature.hpp"

namespace xanadu::vagent {

struct ForeignSignature {
  std::vector<Type> parameters;
  Type result;
  /// It carries a type, and that type has no effect.
  bool pure{false};
  /// The parameter whose type the answer has, whatever that is.
  std::optional<std::size_t> sameAs{};
  /// Where the foreign signature is a Bool. VAgent has no Bool, so each of
  /// these is an Int here: 0 for false and 1 for true, converted at the
  /// import boundary. Nested Bool containers are opaque instead.
  std::vector<bool> boolParameters{};
  bool boolResult{false};
};

/// Whether @p type is the ABI's Bool.
[[nodiscard]] bool isBoolType(
    const zigzag::vortex::abi::SignatureType &type);
/// Whether @p type is or contains the ABI's Bool.
[[nodiscard]] bool containsBoolType(
    const zigzag::vortex::abi::SignatureType &type);

/// The signature of @p target, one parameter per formal. A VLACE export
/// carries its type, and an `Int`, `Float`, `String` or list of them there is
/// that type here. An argument nothing says more of is `<any>`, and such an
/// answer an `Int`.
[[nodiscard]] ForeignSignature
foreignSignature(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::abi::ImportTarget &target);

/// The type of a value another language's signature calls @p type. A tuple, a
/// constructor and a list of them are `<any>`: a value an agent holds in a
/// Cell and passes on.
[[nodiscard]] Type
signatureType(const zigzag::vortex::abi::SignatureType &type);
/// What a signature calls a value of type @p type; a type it has no name for
/// is any value.
[[nodiscard]] zigzag::vortex::abi::SignatureType
publishedType(const Type &type);

/// Whether an agent calls @p target as it is and evaluates its value where it
/// looks at it, instead of through the frame that checks its signature: the
/// target gives lazy values, and an agent has a type for all its signature
/// says.
[[nodiscard]] bool callsLazily(const zigzag::vortex::VortexCore &core,
                               const zigzag::vortex::abi::ImportTarget &target);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_FOREIGN_TYPES_HPP
