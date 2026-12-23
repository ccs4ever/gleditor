#ifndef XANADU_EVIDENCE_MIME_HPP
#define XANADU_EVIDENCE_MIME_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "common/xanadu/evidence/communications.hpp"
#include "common/xanadu/evidence/evidence_limits.hpp"

namespace xanadu::evidence {

[[nodiscard]] MailMessageEvidence
parseMimeMessage(std::string_view rawMessage, std::uint64_t uidValidity,
                 std::uint32_t uid, std::uint32_t sequenceNumber,
                 const MimeParseLimits &limits = evidenceLimits().mime);

} // namespace xanadu::evidence

#endif
