/**
 * @file card_label.hpp
 * @brief What a ZigZag card is called: the first line of its text.
 *
 * Device-free. A cell's text can be a word or a document; a card is a label,
 * so it carries the first line and leaves the rest to the cell. The `#id`
 * stays on the card, secondary, so cells with the same words can be told
 * apart; a cell with no text is called by its id.
 */
#ifndef COMMON_XANADU_ZIGZAG_CARD_LABEL_HPP
#define COMMON_XANADU_ZIGZAG_CARD_LABEL_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zigzag {

struct CardLabel {
  /// Byte range of the label inside the cell's text; empty when the text has
  /// no visible line and the label is the id.
  std::size_t begin{};
  std::size_t end{};
  /// What the card shows: that range, or "#id" for a cell with no text.
  std::string text;
  /// Whether @c text is the id, standing in for text the cell does not have.
  bool isId{};

  bool operator==(const CardLabel &) const = default;
};

/**
 * The first line of @p text that has anything on it, without the line break or
 * the space around it. A line ends at LF, CR, NEL, LS or PS; the range is on
 * code point boundaries because every one of those is a whole sequence.
 * Bidirectional and wide-character text is left as written, for the shaper.
 */
[[nodiscard]] CardLabel cardLabel(std::string_view text, std::uint64_t id);

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_CARD_LABEL_HPP
