#include "common/xanadu/zigzag/card_label.hpp"

#include <format>

namespace zigzag {

namespace {

/// Bytes of the line break starting at @p at, or zero.
std::size_t breakLength(const std::string_view text, const std::size_t at) {
  const auto byte = static_cast<unsigned char>(text[at]);
  if (byte == '\n' || byte == '\r') {
    return 1;
  }
  const auto rest = text.substr(at);
  // U+0085 (NEL), U+2028 (LS), U+2029 (PS).
  if (rest.starts_with("\xC2\x85")) {
    return 2;
  }
  if (rest.starts_with("\xE2\x80\xA8") || rest.starts_with("\xE2\x80\xA9")) {
    return 3;
  }
  return 0;
}

bool isSpace(const unsigned char byte) {
  return byte == ' ' || byte == '\t' || byte == '\v' || byte == '\f';
}

} // namespace

CardLabel cardLabel(const std::string_view text, const std::uint64_t id) {
  std::size_t at = 0;
  while (at < text.size()) {
    const auto lineStart = at;
    std::size_t lineEnd  = text.size();
    std::size_t next     = text.size();
    for (std::size_t i = lineStart; i < text.size(); ++i) {
      if (const auto length = breakLength(text, i)) {
        lineEnd = i;
        next    = i + length;
        break;
      }
    }
    auto begin = lineStart;
    auto end   = lineEnd;
    while (begin < end && isSpace(static_cast<unsigned char>(text[begin]))) {
      ++begin;
    }
    while (end > begin && isSpace(static_cast<unsigned char>(text[end - 1]))) {
      --end;
    }
    if (begin < end) {
      return {.begin = begin,
              .end   = end,
              .text  = std::string{text.substr(begin, end - begin)},
              .isId  = false};
    }
    at = next;
  }
  return {.begin = 0, .end = 0, .text = std::format("#{}", id), .isId = true};
}

} // namespace zigzag
