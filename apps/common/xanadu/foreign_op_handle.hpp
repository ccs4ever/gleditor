#ifndef COMMON_XANADU_FOREIGN_OP_HANDLE_HPP
#define COMMON_XANADU_FOREIGN_OP_HANDLE_HPP

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "extern_ref.hpp"

namespace zigzag {
class ArenaManifold;
}
namespace xanadu {
class SpanReader;

enum class ForeignOpHandleError {
  WrongKind,
  InvalidDescriptor,
  UnsupportedVersion,
  UnavailableHistory,
  AbsentOperation,
};

inline constexpr std::string_view cellRelocationDimension = "d.mesh.relocation";
inline constexpr std::string_view cellRelocationMarker    = "cell";

/// `std:map:set`'s marks operand (P39): a license bitmask over the two
/// payload slots a store writes — bit 0 the key cell, bit 1 the value
/// cell. The lowering sets a bit only when that slot's payload is a cell
/// index; the operand cannot see ephemerality, so each mint site still
/// decodes the stored bits and gates on isEphemeral before marking.
inline constexpr std::int64_t mapSetMarkKey   = 0x1;
inline constexpr std::int64_t mapSetMarkValue = 0x2;

/// `#SET`'s (FieldSet) marks operand: a single-slot license — bit 0
/// licenses a relocation mark on the written member's payload when it
/// decodes to an ephemeral cell index. Same mint-gate/clear discipline
/// as mapSet's syncMark; the compiler sets the bit from the written
/// expression's payload channel, never from runtime value shape.
inline constexpr std::int64_t fieldSetMarkValue = 0x1;
[[nodiscard]] bool isCellRelocationHandle(const zigzag::Manifold &manifold,
                                          zigzag::CellRef handle,
                                          const SpanReader &reader);
[[nodiscard]] bool isCellRelocationHandle(const zigzag::ArenaManifold &arena,
                                          zigzag::CellRef handle);

/// Versioned, bounded descriptor. No local operation index appears in it.
[[nodiscard]] std::string writeForeignOpHandle(const GlobalOpRef &target);
[[nodiscard]] std::expected<GlobalOpRef, ForeignOpHandleError>
readForeignOpHandle(std::string_view descriptor);

[[nodiscard]] std::expected<GlobalOpRef, ForeignOpHandleError>
foreignOpTarget(const zigzag::Manifold &manifold, zigzag::CellRef handle,
                const SpanReader &reader);
[[nodiscard]] std::expected<GlobalOpRef, ForeignOpHandleError>
foreignOpTarget(const zigzag::ArenaManifold &arena, zigzag::CellRef handle,
                const SpanReader *reader = nullptr);

/// The operation's owning history is inseparable from its local index. A
/// resolved Insert/SetValue/etc. is an operation, never a cell placeholder.
struct ResolvedForeignOperation {
  const Store &store;
  std::uint32_t index;
};
[[nodiscard]] std::expected<ResolvedForeignOperation, ForeignOpHandleError>
resolveForeignOperation(const GlobalOpRef &target, const Store &history,
                        const Scroll &sealedAs);
} // namespace xanadu
#endif
