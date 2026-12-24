/**
 * @file evidence_limits.hpp
 * @brief Every bound of the evidence adapters as a `system://settings` row,
 *        and the snapshot a job reads when it is made
 *        (design/projects/limits-as-settings.md §1.10, card L8).
 *
 * Standard library only (`limit_row.hpp` and `live_limits.hpp` are too), so
 * every adapter header can include it and `limits.hpp` can compose its
 * tables. The structs here are the ones the adapters already used; their
 * member initialisers are the defaults the rows are seeded with.
 *
 * **Which jobs an edit reaches.** One rule for every adapter: a job, session
 * or journal takes the bounds in force when it is made (a request is built
 * from `evidenceLimits()`, a journal or session is constructed with them) and
 * keeps them until it ends. A bound is also written into the evidence it
 * produced (a capture's `limits-rows`, a connection's `message-budget`), so
 * what a retained record says it was bounded by is what bounded it. An edit
 * therefore reaches jobs started after it; nothing already running is
 * stopped, widened or narrowed. The notes of every row say so.
 *
 * **Hostile input.** These adapters read untrusted network bytes, so every
 * row has a finite `max` and none has a minimum below 1: a zero or a missing
 * row never means unlimited. The `max` is 16 times the default, or the
 * ceiling the adapter already enforced when that is larger (the validators
 * that held those ceilings now read the row), and four times the default for
 * the two rows that bound native recursion over MIME parts.
 *
 * **What a refusal says.** A bound that stops a job carries the key of its
 * row as data (`EvidenceLimitExceeded::key`, `limit` fields of the result and
 * error types). A refusal names the row and the numbers; it never carries
 * message text, credentials or addresses.
 */
#ifndef COMMON_XANADU_EVIDENCE_EVIDENCE_LIMITS_HPP
#define COMMON_XANADU_EVIDENCE_EVIDENCE_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu::evidence {

/// An error that names the settings row whose bound caused it, as data. `key`
/// is the row; the message carries the numbers and never the input.
template <class Base> class KeyedLimitError : public Base {
public:
  KeyedLimitError(const std::string_view rowKey, const std::string &message)
      : Base(message), key_(rowKey) {}
  [[nodiscard]] std::string_view key() const noexcept { return key_; }

private:
  std::string_view key_;
};
/// A job stopped by a bound that is a settings row (an input or a result that
/// grew past it).
using EvidenceLimitExceeded = KeyedLimitError<std::length_error>;
/// A request refused because it asked for more than a settings row allows.
using EvidenceLimitRefused = KeyedLimitError<std::invalid_argument>;

/// What every evidence row says about a job already running.
inline constexpr std::string_view kJobRule =
    "read when a job is made and kept by it; an edit reaches jobs "
    "started after it";

/// The keys of the evidence rows, each written once and used by both the row
/// and the refusal that names it.
namespace evidence_key {
inline constexpr std::string_view capture_maxRows = "evidence.capture.max_rows";
inline constexpr std::string_view capture_maxColumns =
    "evidence.capture.max_columns";
inline constexpr std::string_view capture_maxPages =
    "evidence.capture.max_pages";
inline constexpr std::string_view capture_maxBytes =
    "evidence.capture.max_bytes";
inline constexpr std::string_view capture_timeoutMs =
    "evidence.capture.timeout_ms";
inline constexpr std::string_view effect_timeoutMs =
    "evidence.effect.timeout_ms";
inline constexpr std::string_view effect_maxOutputBytes =
    "evidence.effect.max_output_bytes";
inline constexpr std::string_view effect_maxInputBytes =
    "evidence.effect.max_input_bytes";
inline constexpr std::string_view effect_maxFields =
    "evidence.effect.max_fields";
inline constexpr std::string_view effect_terminateGraceMs =
    "evidence.effect.terminate_grace_ms";
inline constexpr std::string_view communication_maxRecords =
    "evidence.communication.max_records";
inline constexpr std::string_view communication_maxBytes =
    "evidence.communication.max_bytes";
inline constexpr std::string_view communication_maxStringBytes =
    "evidence.communication.max_string_bytes";
inline constexpr std::string_view communication_maxParts =
    "evidence.communication.max_parts";
inline constexpr std::string_view communication_maxPartDepth =
    "evidence.communication.max_part_depth";
inline constexpr std::string_view mime_maxMessageBytes =
    "evidence.mime.max_message_bytes";
inline constexpr std::string_view mime_maxParts = "evidence.mime.max_parts";
inline constexpr std::string_view mime_maxDepth = "evidence.mime.max_depth";
inline constexpr std::string_view mime_maxDecodedBytes =
    "evidence.mime.max_decoded_bytes";
inline constexpr std::string_view mime_maxHeaders = "evidence.mime.max_headers";
inline constexpr std::string_view mime_maxRecipients =
    "evidence.mime.max_recipients";
inline constexpr std::string_view subscription_maxSubscriptions =
    "evidence.subscription.max_subscriptions";
inline constexpr std::string_view subscription_maxBatchOccurrences =
    "evidence.subscription.max_batch_occurrences";
inline constexpr std::string_view subscription_maxBatchGaps =
    "evidence.subscription.max_batch_gaps";
inline constexpr std::string_view
    subscription_maxEvidenceReferencesPerOccurrence =
        "evidence.subscription.max_references_per_occurrence";
inline constexpr std::string_view subscription_maxStringBytes =
    "evidence.subscription.max_string_bytes";
inline constexpr std::string_view subscription_maxMetadataBytes =
    "evidence.subscription.max_metadata_bytes";
inline constexpr std::string_view subscription_maxEvidenceRecords =
    "evidence.subscription.max_evidence_records";
inline constexpr std::string_view workflow_maxSteps =
    "evidence.workflow.max_steps";
inline constexpr std::string_view workflow_maxDependencies =
    "evidence.workflow.max_dependencies";
inline constexpr std::string_view workflow_maxInputs =
    "evidence.workflow.max_inputs";
inline constexpr std::string_view workflow_maxTransitions =
    "evidence.workflow.max_transitions";
inline constexpr std::string_view workflow_maxMetadataBytes =
    "evidence.workflow.max_metadata_bytes";
inline constexpr std::string_view workflow_maxEvidenceRecords =
    "evidence.workflow.max_evidence_records";
inline constexpr std::string_view fediverse_maxPages =
    "evidence.fediverse.max_pages";
inline constexpr std::string_view fediverse_timeoutMs =
    "evidence.fediverse.timeout_ms";
inline constexpr std::string_view fediverse_maxHeaderBytes =
    "evidence.fediverse.max_header_bytes";
inline constexpr std::string_view fediverse_connectTimeoutMs =
    "evidence.fediverse.connect_timeout_ms";
inline constexpr std::string_view irc_maxLineBytes =
    "evidence.irc.max_line_bytes";
inline constexpr std::string_view irc_maxTagBytes =
    "evidence.irc.max_tag_bytes";
inline constexpr std::string_view irc_maxBatchDepth =
    "evidence.irc.max_batch_depth";
inline constexpr std::string_view irc_maxEvents = "evidence.irc.max_events";
inline constexpr std::string_view irc_maxReadTargets =
    "evidence.irc.max_read_targets";
inline constexpr std::string_view irc_maxPendingReads =
    "evidence.irc.max_pending_reads";
inline constexpr std::string_view irc_maxPendingRecords =
    "evidence.irc.max_pending_records";
inline constexpr std::string_view irc_maxPendingBytes =
    "evidence.irc.max_pending_bytes";
inline constexpr std::string_view irc_timeoutMs = "evidence.irc.timeout_ms";
inline constexpr std::string_view irc_maxHistoryMessages =
    "evidence.irc.max_history_messages";
inline constexpr std::string_view irc_maxReadMessages =
    "evidence.irc.max_read_messages";
inline constexpr std::string_view imap_maxMessages =
    "evidence.imap.max_messages";
inline constexpr std::string_view imap_maxMessageBytes =
    "evidence.imap.max_message_bytes";
inline constexpr std::string_view imap_maxTotalBytes =
    "evidence.imap.max_total_bytes";
inline constexpr std::string_view imap_timeoutMs = "evidence.imap.timeout_ms";
inline constexpr std::string_view imap_maxControlBytes =
    "evidence.imap.max_control_bytes";
inline constexpr std::string_view smtp_timeoutMs = "evidence.smtp.timeout_ms";
inline constexpr std::string_view smtp_maxMessageBytes =
    "evidence.smtp.max_message_bytes";
inline constexpr std::string_view smtp_maxRecipients =
    "evidence.smtp.max_recipients";
inline constexpr std::string_view smtp_maxAddressBytes =
    "evidence.smtp.max_address_bytes";
inline constexpr std::string_view mailDraft_maxFieldBytes =
    "evidence.mail_draft.max_field_bytes";
inline constexpr std::string_view mailDraft_maxReferences =
    "evidence.mail_draft.max_references";
inline constexpr std::string_view mailDraft_maxAttachments =
    "evidence.mail_draft.max_attachments";
inline constexpr std::string_view mail_connectTimeoutMs =
    "evidence.mail.connect_timeout_ms";
inline constexpr std::string_view query_maxScanRecords =
    "evidence.query.max_scan_records";
inline constexpr std::string_view query_maxRetainedRecords =
    "evidence.query.max_retained_records";
inline constexpr std::string_view query_maxMetadataBytes =
    "evidence.query.max_metadata_bytes";
inline constexpr std::string_view query_maxScanBytes =
    "evidence.query.max_scan_bytes";
inline constexpr std::string_view query_joinMaxInputRows =
    "evidence.query.max_join_input_rows";
inline constexpr std::string_view query_joinMaxKeyBytes =
    "evidence.query.max_join_key_bytes";
inline constexpr std::string_view query_joinMaxOutputPairs =
    "evidence.query.max_join_output_pairs";
inline constexpr std::string_view query_joinMaxWork =
    "evidence.query.max_join_work";
inline constexpr std::string_view window_maxInputOccurrences =
    "evidence.window.max_input_occurrences";
inline constexpr std::string_view window_maxSourceGaps =
    "evidence.window.max_source_gaps";
inline constexpr std::string_view window_maxSourceGapBytes =
    "evidence.window.max_source_gap_bytes";
inline constexpr std::string_view window_maxKeyBytes =
    "evidence.window.max_key_bytes";
inline constexpr std::string_view window_maxOutputOccurrences =
    "evidence.window.max_output_occurrences";
inline constexpr std::string_view window_maxWork = "evidence.window.max_work";
inline constexpr std::string_view window_maxScanRecords =
    "evidence.window.max_scan_records";
inline constexpr std::string_view window_maxScanBytes =
    "evidence.window.max_scan_bytes";
inline constexpr std::string_view window_maxRetainedRecords =
    "evidence.window.max_retained_records";
inline constexpr std::string_view window_maxMetadataBytes =
    "evidence.window.max_metadata_bytes";
inline constexpr std::string_view sqlPatch_maxBusyRetries =
    "evidence.sql_patch.max_busy_retries";
inline constexpr std::string_view caseStore_maxReferenceDimensions =
    "evidence.case.max_reference_dimensions";
inline constexpr std::string_view credential_maxLeaseMs =
    "evidence.credential.max_lease_ms";
} // namespace evidence_key

/// What one SQLite or REST capture may retain and how long it may run.
struct CaptureLimits {
  std::size_t maxRows{1000};
  std::size_t maxColumns{64};
  std::size_t maxPages{16};
  std::size_t maxBytes{1024 * 1024};
  long timeoutMs{5000};
  bool operator==(const CaptureLimits &) const = default;
};

inline constexpr std::array kCaptureLimitRows{
    xanadu::limitRow<&CaptureLimits::maxRows>(
        evidence_key::capture_maxRows, "rows",
        "rows one capture retains; past it the capture is partial", kJobRule,
        xanadu::hostileBounds(1000)),
    xanadu::limitRow<&CaptureLimits::maxColumns>(
        evidence_key::capture_maxColumns, "columns",
        "columns one captured result may carry; the rest are "
        "dropped",
        kJobRule, xanadu::hostileBounds(64)),
    xanadu::limitRow<&CaptureLimits::maxPages>(
        evidence_key::capture_maxPages, "pages",
        "REST pages one capture may follow; past it the capture "
        "is partial",
        kJobRule, xanadu::hostileBounds(16)),
    xanadu::limitRow<&CaptureLimits::maxBytes>(
        evidence_key::capture_maxBytes, "bytes",
        "bytes one capture retains; past it the capture is "
        "partial",
        kJobRule, xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&CaptureLimits::timeoutMs>(
        evidence_key::capture_timeoutMs, "milliseconds",
        "wall time one capture may run before it is stopped", kJobRule,
        xanadu::hostileBounds(5000)),
};

/// What one external effect (process, SQL patch, post, send, submit) may take,
/// read and write.
struct EffectLimits {
  std::uint64_t timeoutMs{5000};
  std::uint64_t maxOutputBytes{1024 * 1024};
  std::uint64_t maxInputBytes{64 * 1024};
  std::uint64_t maxFields{4096};
  std::uint64_t terminateGraceMs{100};
  bool operator==(const EffectLimits &) const = default;
};

inline constexpr std::array kEffectLimitRows{
    xanadu::limitRow<&EffectLimits::timeoutMs>(
        evidence_key::effect_timeoutMs, "milliseconds",
        "wall time one effect may run before it is terminated", kJobRule,
        xanadu::hostileBounds(5000)),
    xanadu::limitRow<&EffectLimits::maxOutputBytes>(
        evidence_key::effect_maxOutputBytes, "bytes",
        "bytes of a process's output one effect keeps", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&EffectLimits::maxInputBytes>(
        evidence_key::effect_maxInputBytes, "bytes",
        "bytes of input (arguments, environment, SQL, payload) "
        "one effect may be given; a mail submission's input is its "
        "serialized draft, so the maximum is that of "
        "evidence.smtp.max_message_bytes",
        kJobRule, xanadu::hostileBounds(64 * 1024, 512 * 1024 * 1024)),
    xanadu::limitRow<&EffectLimits::maxFields>(
        evidence_key::effect_maxFields, "fields",
        "audience entries or envelope recipients one effect may "
        "name",
        kJobRule, xanadu::hostileBounds(4096)),
    xanadu::limitRow<&EffectLimits::terminateGraceMs>(
        evidence_key::effect_terminateGraceMs, "milliseconds",
        "how long a stopped process is given to exit before it is "
        "killed",
        kJobRule, xanadu::hostileBounds(100)),
};

/// What one retained mail, IRC or Fediverse observation may hold.
struct CommunicationBounds {
  std::size_t maxRecords{4096};
  std::size_t maxBytes{8 * 1024 * 1024};
  std::size_t maxStringBytes{1024 * 1024};
  std::size_t maxParts{256};
  std::size_t maxPartDepth{24};
  bool operator==(const CommunicationBounds &) const = default;
};

inline constexpr std::array kCommunicationLimitRows{
    xanadu::limitRow<&CommunicationBounds::maxRecords>(
        evidence_key::communication_maxRecords, "records",
        "evidence records one communication observation may "
        "retain",
        kJobRule, xanadu::hostileBounds(4096)),
    xanadu::limitRow<&CommunicationBounds::maxBytes>(
        evidence_key::communication_maxBytes, "bytes",
        "bytes of source-derived text one observation may retain", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024)),
    xanadu::limitRow<&CommunicationBounds::maxStringBytes>(
        evidence_key::communication_maxStringBytes, "bytes",
        "bytes of any one retained string", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&CommunicationBounds::maxParts>(
        evidence_key::communication_maxParts, "parts",
        "MIME parts one retained message may hold", kJobRule,
        xanadu::hostileBounds(256)),
    xanadu::limitRow<&CommunicationBounds::maxPartDepth>(
        evidence_key::communication_maxPartDepth, "levels",
        "nesting of MIME parts one retained message may hold; "
        "each level is native recursion, so the most a setting may name is "
        "what "
        "the native-stack budget holds",
        kJobRule, xanadu::LimitBounds{.min = 1, .max = (24) * 4}),
};

/// What parsing one received MIME message may spend.
struct MimeParseLimits {
  std::size_t maxMessageBytes{8 * 1024 * 1024};
  std::size_t maxParts{256};
  std::size_t maxDepth{24};
  std::size_t maxDecodedBytes{8 * 1024 * 1024};
  std::size_t maxHeaders{4096};
  std::size_t maxRecipients{1024};
  bool operator==(const MimeParseLimits &) const = default;
};

inline constexpr std::array kMimeLimitRows{
    xanadu::limitRow<&MimeParseLimits::maxMessageBytes>(
        evidence_key::mime_maxMessageBytes, "bytes",
        "bytes of one raw message the parser accepts", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024)),
    xanadu::limitRow<&MimeParseLimits::maxParts>(
        evidence_key::mime_maxParts, "parts",
        "MIME parts one parsed message may hold", kJobRule,
        xanadu::hostileBounds(256)),
    xanadu::limitRow<&MimeParseLimits::maxDepth>(
        evidence_key::mime_maxDepth, "levels",
        "nesting of MIME parts one parsed message may hold; "
        "each level is native recursion, so the most a setting may name is "
        "what "
        "the native-stack budget holds",
        kJobRule, xanadu::nativeDepthBounds(8192, 0, 96)),
    xanadu::limitRow<&MimeParseLimits::maxDecodedBytes>(
        evidence_key::mime_maxDecodedBytes, "bytes",
        "bytes one message may decode to across all its parts", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024)),
    xanadu::limitRow<&MimeParseLimits::maxHeaders>(
        evidence_key::mime_maxHeaders, "headers",
        "header lines one parsed message may carry across all its "
        "parts",
        kJobRule, xanadu::hostileBounds(4096)),
    xanadu::limitRow<&MimeParseLimits::maxRecipients>(
        evidence_key::mime_maxRecipients, "recipients",
        "recipient addresses one parsed message may carry; an IMAP read "
        "passes evidence.communication.max_records, so the maximum is that "
        "row's",
        kJobRule, xanadu::hostileBounds(1024, 65536)),
};

/// What one subscription journal may hold.
struct SubscriptionLimits {
  std::size_t maxSubscriptions{256};
  std::size_t maxBatchOccurrences{4096};
  std::size_t maxBatchGaps{256};
  std::size_t maxEvidenceReferencesPerOccurrence{64};
  std::size_t maxStringBytes{4096};
  std::size_t maxMetadataBytes{1024 * 1024};
  std::size_t maxEvidenceRecords{100000};
  bool operator==(const SubscriptionLimits &) const = default;
};

inline constexpr std::array kSubscriptionLimitRows{
    xanadu::limitRow<&SubscriptionLimits::maxSubscriptions>(
        evidence_key::subscription_maxSubscriptions, "subscriptions",
        "subscription definitions one journal may hold", kJobRule,
        xanadu::hostileBounds(256, 1024, 1)),
    xanadu::limitRow<&SubscriptionLimits::maxBatchOccurrences>(
        evidence_key::subscription_maxBatchOccurrences, "occurrences",
        "delivery occurrences one committed batch may carry", kJobRule,
        xanadu::hostileBounds(4096, 4096, 1)),
    xanadu::limitRow<&SubscriptionLimits::maxBatchGaps>(
        evidence_key::subscription_maxBatchGaps, "gaps",
        "gaps one committed batch may declare", kJobRule,
        xanadu::hostileBounds(256, 256, 1)),
    xanadu::limitRow<&SubscriptionLimits::maxEvidenceReferencesPerOccurrence>(
        evidence_key::subscription_maxEvidenceReferencesPerOccurrence,
        "references", "evidence references one delivery occurrence may carry",
        kJobRule, xanadu::hostileBounds(64, 64, 1)),
    xanadu::limitRow<&SubscriptionLimits::maxStringBytes>(
        evidence_key::subscription_maxStringBytes, "bytes",
        "bytes of any one string a journal record keeps", kJobRule,
        xanadu::hostileBounds(4096, 1048576, 48)),
    xanadu::limitRow<&SubscriptionLimits::maxMetadataBytes>(
        evidence_key::subscription_maxMetadataBytes, "bytes",
        "bytes of metadata one journal commit may write", kJobRule,
        xanadu::hostileBounds(1024 * 1024, 1048576, 1)),
    xanadu::limitRow<&SubscriptionLimits::maxEvidenceRecords>(
        evidence_key::subscription_maxEvidenceRecords, "records",
        "evidence records one journal scan may read", kJobRule,
        xanadu::hostileBounds(100000, 100000, 1)),
};

/// What one workflow journal may define, record and scan.
struct WorkflowLimits {
  std::size_t maxSteps{128};
  std::size_t maxDependencies{512};
  std::size_t maxInputs{1024};
  std::size_t maxTransitions{10000};
  std::size_t maxMetadataBytes{65536};
  std::size_t maxEvidenceRecords{10000};
  bool operator==(const WorkflowLimits &) const = default;
};

inline constexpr std::array kWorkflowLimitRows{
    xanadu::limitRow<&WorkflowLimits::maxSteps>(
        evidence_key::workflow_maxSteps, "steps",
        "steps one workflow definition may hold", kJobRule,
        xanadu::hostileBounds(128)),
    xanadu::limitRow<&WorkflowLimits::maxDependencies>(
        evidence_key::workflow_maxDependencies, "dependencies",
        "dependency edges one workflow definition may hold", kJobRule,
        xanadu::hostileBounds(512)),
    xanadu::limitRow<&WorkflowLimits::maxInputs>(
        evidence_key::workflow_maxInputs, "inputs",
        "evidence inputs one workflow run may start with", kJobRule,
        xanadu::hostileBounds(1024)),
    xanadu::limitRow<&WorkflowLimits::maxTransitions>(
        evidence_key::workflow_maxTransitions, "transitions",
        "state transitions one workflow run may record", kJobRule,
        xanadu::hostileBounds(10000)),
    xanadu::limitRow<&WorkflowLimits::maxMetadataBytes>(
        evidence_key::workflow_maxMetadataBytes, "bytes",
        "bytes of metadata one workflow record may write", kJobRule,
        xanadu::hostileBounds(65536)),
    xanadu::limitRow<&WorkflowLimits::maxEvidenceRecords>(
        evidence_key::workflow_maxEvidenceRecords, "records",
        "evidence records one workflow scan may read", kJobRule,
        xanadu::hostileBounds(10000)),
};

/// What one Fediverse read or post may spend on the wire.
struct FediverseWireLimits {
  std::size_t maxPages{16};
  long timeoutMs{5000};
  std::size_t maxHeaderBytes{64 * 1024};
  // The connect phase of one request: it never waits longer than this, nor
  // than `timeoutMs`. Read when the request is made, not part of a caller's
  // `FediverseTransportLimits`.
  long connectTimeoutMs{3000};
  bool operator==(const FediverseWireLimits &) const = default;
};

inline constexpr std::array kFediverseLimitRows{
    xanadu::limitRow<&FediverseWireLimits::maxPages>(
        evidence_key::fediverse_maxPages, "pages",
        "collection pages one read may follow; past it the read "
        "is partial",
        kJobRule, xanadu::hostileBounds(16)),
    xanadu::limitRow<&FediverseWireLimits::timeoutMs>(
        evidence_key::fediverse_timeoutMs, "milliseconds",
        "wall time one Fediverse request may run", kJobRule,
        xanadu::hostileBounds(5000)),
    xanadu::limitRow<&FediverseWireLimits::maxHeaderBytes>(
        evidence_key::fediverse_maxHeaderBytes, "bytes",
        "bytes of response headers one request accepts", kJobRule,
        xanadu::hostileBounds(64 * 1024)),
    xanadu::limitRow<&FediverseWireLimits::connectTimeoutMs>(
        evidence_key::fediverse_connectTimeoutMs, "milliseconds",
        "wall time the connect phase of one Fediverse request may take",
        kJobRule, xanadu::hostileBounds(3000)),
};

/// What one IRC session may parse, buffer and wait for.
struct IrcLimits {
  std::size_t maxLineBytes{8192};
  std::size_t maxTagBytes{4096};
  std::size_t maxBatchDepth{16};
  std::size_t maxEvents{4096};
  std::size_t maxReadTargets{256};
  std::size_t maxPendingReads{64};
  std::size_t maxPendingRecords{4096};
  std::size_t maxPendingBytes{1024 * 1024};
  std::uint32_t timeoutMs{10000};
  std::size_t maxHistoryMessages{1000};
  std::size_t maxReadMessages{100};
  bool operator==(const IrcLimits &) const = default;
};

inline constexpr std::array kIrcLimitRows{
    xanadu::limitRow<&IrcLimits::maxLineBytes>(
        evidence_key::irc_maxLineBytes, "bytes",
        "bytes of one IRC line, tags included, the session "
        "accepts",
        kJobRule, xanadu::hostileBounds(8192, 65536, 64)),
    xanadu::limitRow<&IrcLimits::maxTagBytes>(
        evidence_key::irc_maxTagBytes, "bytes",
        "bytes of the message tags of one IRC line", kJobRule,
        xanadu::hostileBounds(4096)),
    xanadu::limitRow<&IrcLimits::maxBatchDepth>(
        evidence_key::irc_maxBatchDepth, "batches",
        "BATCH blocks one session may hold open at once", kJobRule,
        xanadu::hostileBounds(16, 64, 1)),
    xanadu::limitRow<&IrcLimits::maxEvents>(
        evidence_key::irc_maxEvents, "events",
        "messages one read returns and one observation retains", kJobRule,
        xanadu::hostileBounds(4096, 16384, 1)),
    xanadu::limitRow<&IrcLimits::maxReadTargets>(
        evidence_key::irc_maxReadTargets, "targets",
        "channels or nicks one session may read", kJobRule,
        xanadu::hostileBounds(256, 4096, 1)),
    xanadu::limitRow<&IrcLimits::maxPendingReads>(
        evidence_key::irc_maxPendingReads, "reads",
        "unacknowledged reads one session may cache", kJobRule,
        xanadu::hostileBounds(64, 1024, 1)),
    xanadu::limitRow<&IrcLimits::maxPendingRecords>(
        evidence_key::irc_maxPendingRecords, "records",
        "records unacknowledged reads may hold in all", kJobRule,
        xanadu::hostileBounds(4096, 65536, 1)),
    xanadu::limitRow<&IrcLimits::maxPendingBytes>(
        evidence_key::irc_maxPendingBytes, "bytes",
        "bytes unacknowledged reads may hold in all", kJobRule,
        xanadu::hostileBounds(1024 * 1024, 67108864, 1)),
    xanadu::limitRow<&IrcLimits::timeoutMs>(
        evidence_key::irc_timeoutMs, "milliseconds",
        "wall time one IRC connect, read or send may wait", kJobRule,
        xanadu::hostileBounds(10000, 300000, 1)),
    xanadu::limitRow<&IrcLimits::maxHistoryMessages>(
        evidence_key::irc_maxHistoryMessages, "messages",
        "messages one history request may ask for; the read also "
        "stops at evidence.irc.max_events",
        kJobRule, xanadu::hostileBounds(1000)),
    xanadu::limitRow<&IrcLimits::maxReadMessages>(
        evidence_key::irc_maxReadMessages, "messages",
        "messages one live read job asks for; the read also stops "
        "at evidence.irc.max_events",
        kJobRule, xanadu::hostileBounds(100)),
};

/// What one IMAP mailbox read may fetch and wait for.
struct ImapLimits {
  std::size_t maxMessages{100};
  std::size_t maxMessageBytes{1024 * 1024};
  std::size_t maxTotalBytes{8 * 1024 * 1024};
  long timeoutMs{15000};
  std::size_t maxControlBytes{1024 * 1024};
  bool operator==(const ImapLimits &) const = default;
};

inline constexpr std::array kImapLimitRows{
    xanadu::limitRow<&ImapLimits::maxMessages>(
        evidence_key::imap_maxMessages, "messages",
        "messages one mailbox read fetches", kJobRule,
        xanadu::hostileBounds(100, 4096, 1)),
    xanadu::limitRow<&ImapLimits::maxMessageBytes>(
        evidence_key::imap_maxMessageBytes, "bytes",
        "bytes of one fetched message", kJobRule,
        xanadu::hostileBounds(1024 * 1024, 33554432, 1)),
    xanadu::limitRow<&ImapLimits::maxTotalBytes>(
        evidence_key::imap_maxTotalBytes, "bytes",
        "bytes one mailbox read fetches in all", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024, 134217728, 1)),
    xanadu::limitRow<&ImapLimits::timeoutMs>(
        evidence_key::imap_timeoutMs, "milliseconds",
        "wall time one mailbox read may run", kJobRule,
        xanadu::hostileBounds(15000, 300000, 1)),
    xanadu::limitRow<&ImapLimits::maxControlBytes>(
        evidence_key::imap_maxControlBytes, "bytes",
        "bytes of IMAP control traffic one read accepts beyond "
        "its message bytes",
        kJobRule, xanadu::hostileBounds(1024 * 1024)),
};

/// What one SMTP submission and the draft it sends may hold.
struct SmtpLimits {
  long timeoutMs{30000};
  std::size_t maxMessageBytes{32 * 1024 * 1024};
  std::size_t maxRecipients{1024};
  std::size_t maxAddressBytes{4096};
  bool operator==(const SmtpLimits &) const = default;
};

inline constexpr std::array kSmtpLimitRows{
    xanadu::limitRow<&SmtpLimits::timeoutMs>(
        evidence_key::smtp_timeoutMs, "milliseconds",
        "wall time one SMTP submission may run", kJobRule,
        xanadu::hostileBounds(30000, 300000, 1)),
    xanadu::limitRow<&SmtpLimits::maxMessageBytes>(
        evidence_key::smtp_maxMessageBytes, "bytes",
        "bytes of one serialized mail draft, built or submitted", kJobRule,
        xanadu::hostileBounds(32 * 1024 * 1024)),
    xanadu::limitRow<&SmtpLimits::maxRecipients>(
        evidence_key::smtp_maxRecipients, "recipients",
        "recipients one draft or envelope may name", kJobRule,
        xanadu::hostileBounds(1024)),
    xanadu::limitRow<&SmtpLimits::maxAddressBytes>(
        evidence_key::smtp_maxAddressBytes, "bytes",
        "bytes of one envelope address", kJobRule, xanadu::hostileBounds(4096)),
};

/// How long a mail connection may take to be made, IMAP and SMTP alike.
struct MailConnectLimits {
  long connectTimeoutMs{15000};
  bool operator==(const MailConnectLimits &) const = default;
};

inline constexpr std::array kMailConnectLimitRows{
    xanadu::limitRow<&MailConnectLimits::connectTimeoutMs>(
        evidence_key::mail_connectTimeoutMs, "milliseconds",
        "wall time one IMAP or SMTP connection (TCP and TLS) may take to be "
        "made; the whole read or submission is bounded by its own timeout",
        kJobRule, xanadu::hostileBounds(15000)),
};

/// What a locally authored mail draft may hold.
struct MailDraftLimits {
  std::size_t maxFieldBytes{1024 * 1024};
  std::size_t maxReferences{256};
  std::size_t maxAttachments{256};
  bool operator==(const MailDraftLimits &) const = default;
};

inline constexpr std::array kMailDraftLimitRows{
    xanadu::limitRow<&MailDraftLimits::maxFieldBytes>(
        evidence_key::mailDraft_maxFieldBytes, "bytes",
        "bytes of any one draft header or body field", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&MailDraftLimits::maxReferences>(
        evidence_key::mailDraft_maxReferences, "references",
        "message references one draft may carry", kJobRule,
        xanadu::hostileBounds(256)),
    xanadu::limitRow<&MailDraftLimits::maxAttachments>(
        evidence_key::mailDraft_maxAttachments, "attachments",
        "attachments one draft may carry", kJobRule,
        xanadu::hostileBounds(256)),
};

/// What one local join over retained observations may scan, hold and compute.
struct QueryCompositionLimits {
  std::size_t maxScanRecords{100000};
  std::size_t maxRetainedRecords{10000};
  std::size_t maxMetadataBytes{1024 * 1024};
  std::size_t maxScanBytes{8 * 1024 * 1024};
  std::size_t joinMaxInputRows{10000};
  std::size_t joinMaxKeyBytes{1024 * 1024};
  std::size_t joinMaxOutputPairs{1000};
  std::size_t joinMaxWork{1000000};
  bool operator==(const QueryCompositionLimits &) const = default;
};

inline constexpr std::array kQueryCompositionLimitRows{
    xanadu::limitRow<&QueryCompositionLimits::maxScanRecords>(
        evidence_key::query_maxScanRecords, "records",
        "evidence records one join may scan", kJobRule,
        xanadu::hostileBounds(100000)),
    xanadu::limitRow<&QueryCompositionLimits::maxRetainedRecords>(
        evidence_key::query_maxRetainedRecords, "records",
        "evidence records one join may retain", kJobRule,
        xanadu::hostileBounds(10000)),
    xanadu::limitRow<&QueryCompositionLimits::maxMetadataBytes>(
        evidence_key::query_maxMetadataBytes, "bytes",
        "bytes of metadata one join may write", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&QueryCompositionLimits::maxScanBytes>(
        evidence_key::query_maxScanBytes, "bytes",
        "bytes of evidence one join may scan", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024)),
    xanadu::limitRow<&QueryCompositionLimits::joinMaxInputRows>(
        evidence_key::query_joinMaxInputRows, "rows",
        "rows each side of one join may hold", kJobRule,
        xanadu::hostileBounds(10000)),
    xanadu::limitRow<&QueryCompositionLimits::joinMaxKeyBytes>(
        evidence_key::query_joinMaxKeyBytes, "bytes",
        "bytes of join keys one join may read", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&QueryCompositionLimits::joinMaxOutputPairs>(
        evidence_key::query_joinMaxOutputPairs, "pairs",
        "result pairs one join may produce", kJobRule,
        xanadu::hostileBounds(1000)),
    xanadu::limitRow<&QueryCompositionLimits::joinMaxWork>(
        evidence_key::query_joinMaxWork, "work units",
        "comparisons one join may spend", kJobRule,
        xanadu::hostileBounds(1000000)),
};

/// What one local time window over a retained observation may scan, hold and
/// compute.
struct WindowCompositionLimits {
  std::size_t maxInputOccurrences{10000};
  std::size_t maxSourceGaps{1000};
  std::size_t maxSourceGapBytes{1024 * 1024};
  std::size_t maxKeyBytes{1024 * 1024};
  std::size_t maxOutputOccurrences{1000};
  std::size_t maxWork{1000000};
  std::size_t maxScanRecords{100000};
  std::size_t maxScanBytes{8 * 1024 * 1024};
  std::size_t maxRetainedRecords{10000};
  std::size_t maxMetadataBytes{1024 * 1024};
  bool operator==(const WindowCompositionLimits &) const = default;
};

inline constexpr std::array kWindowCompositionLimitRows{
    xanadu::limitRow<&WindowCompositionLimits::maxInputOccurrences>(
        evidence_key::window_maxInputOccurrences, "occurrences",
        "rows one window may take as input", kJobRule,
        xanadu::hostileBounds(10000, 10000, 1)),
    xanadu::limitRow<&WindowCompositionLimits::maxSourceGaps>(
        evidence_key::window_maxSourceGaps, "gaps",
        "source gaps one window may carry", kJobRule,
        xanadu::hostileBounds(1000, 1000, 1)),
    xanadu::limitRow<&WindowCompositionLimits::maxSourceGapBytes>(
        evidence_key::window_maxSourceGapBytes, "bytes",
        "bytes of source-gap text one window may carry", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&WindowCompositionLimits::maxKeyBytes>(
        evidence_key::window_maxKeyBytes, "bytes",
        "bytes of time and key values one window may read", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
    xanadu::limitRow<&WindowCompositionLimits::maxOutputOccurrences>(
        evidence_key::window_maxOutputOccurrences, "occurrences",
        "rows one window may produce", kJobRule,
        xanadu::hostileBounds(1000, 10000, 1)),
    xanadu::limitRow<&WindowCompositionLimits::maxWork>(
        evidence_key::window_maxWork, "work units",
        "steps one window evaluation may spend", kJobRule,
        xanadu::hostileBounds(1000000)),
    xanadu::limitRow<&WindowCompositionLimits::maxScanRecords>(
        evidence_key::window_maxScanRecords, "records",
        "evidence records one window may scan", kJobRule,
        xanadu::hostileBounds(100000)),
    xanadu::limitRow<&WindowCompositionLimits::maxScanBytes>(
        evidence_key::window_maxScanBytes, "bytes",
        "bytes of evidence one window may scan", kJobRule,
        xanadu::hostileBounds(8 * 1024 * 1024)),
    xanadu::limitRow<&WindowCompositionLimits::maxRetainedRecords>(
        evidence_key::window_maxRetainedRecords, "records",
        "evidence records one window may retain", kJobRule,
        xanadu::hostileBounds(10000, 50000, 1)),
    xanadu::limitRow<&WindowCompositionLimits::maxMetadataBytes>(
        evidence_key::window_maxMetadataBytes, "bytes",
        "bytes of metadata one window may write", kJobRule,
        xanadu::hostileBounds(1024 * 1024)),
};

/// What one SQL patch effect may wait for.
struct SqlPatchLimits {
  std::size_t maxBusyRetries{1000};
  bool operator==(const SqlPatchLimits &) const = default;
};

inline constexpr std::array kSqlPatchLimitRows{
    xanadu::limitRow<&SqlPatchLimits::maxBusyRetries>(
        evidence_key::sqlPatch_maxBusyRetries, "retries",
        "times one SQL patch retries a locked database, five "
        "milliseconds apart",
        kJobRule, xanadu::hostileBounds(1000)),
};

/// What an evidence case file may hold.
struct CaseLimits {
  std::size_t maxReferenceDimensions{4096};
  bool operator==(const CaseLimits &) const = default;
};

inline constexpr std::array kCaseLimitRows{
    xanadu::limitRow<&CaseLimits::maxReferenceDimensions>(
        evidence_key::caseStore_maxReferenceDimensions, "dimensions",
        "reference dimensions one evidence case may hold; a case "
        "over it is refused when read",
        kJobRule, xanadu::hostileBounds(4096)),
};

/// How long a session credential lease may live.
struct CredentialLimits {
  std::int64_t maxLeaseMs{900000};
  bool operator==(const CredentialLimits &) const = default;
};

inline constexpr std::array kCredentialLimitRows{
    xanadu::limitRow<&CredentialLimits::maxLeaseMs>(
        evidence_key::credential_maxLeaseMs, "milliseconds",
        "lifetime one session credential lease may be given", kJobRule,
        xanadu::hostileBounds(900000)),
};

/// Every evidence limit in force for the process.
struct EvidenceLimits {
  CaptureLimits capture{};
  EffectLimits effect{};
  CommunicationBounds communication{};
  MimeParseLimits mime{};
  SubscriptionLimits subscription{};
  WorkflowLimits workflow{};
  FediverseWireLimits fediverse{};
  IrcLimits irc{};
  ImapLimits imap{};
  SmtpLimits smtp{};
  MailDraftLimits mailDraft{};
  MailConnectLimits mailConnect{};
  QueryCompositionLimits query{};
  WindowCompositionLimits window{};
  SqlPatchLimits sqlPatch{};
  CaseLimits caseStore{};
  CredentialLimits credential{};
  bool operator==(const EvidenceLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline xanadu::LiveLimits<EvidenceLimits> &liveEvidenceLimits() {
  static xanadu::LiveLimits<EvidenceLimits> live;
  return live;
}
/// The limits in force now. A job reads them when it is made and keeps what
/// it read; never cache the reference past that. One acquire load; the
/// reference stays valid, and unchanged, for the life of the process.
[[nodiscard]] inline const EvidenceLimits &evidenceLimits() noexcept {
  return liveEvidenceLimits().get();
}
/// Replaces the limits in force. Thread-safe; a job already made keeps the
/// values it took.
inline void setEvidenceLimits(EvidenceLimits limits) {
  liveEvidenceLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes. For a
/// test that edits a limit.
class ScopedEvidenceLimits {
public:
  explicit ScopedEvidenceLimits(EvidenceLimits limits)
      : scope_(liveEvidenceLimits(), std::move(limits)) {}

private:
  xanadu::ScopedLiveLimits<EvidenceLimits> scope_;
};

/// The row of @p rows whose member is above the row's own maximum in
/// @p limits, or null. How a validator checks a whole struct against the rows
/// instead of against a constant of its own. Only the upper side: what a zero
/// means (a finite "none", never "unlimited") stays each validator's own.
template <class Owner, std::size_t N>
[[nodiscard]] const xanadu::LimitRow<Owner> *
firstOverMax(const std::array<xanadu::LimitRow<Owner>, N> &rows,
             const Owner &limits) noexcept {
  for (const auto &row : rows)
    if (row.get(limits) > row.max) return &row;
  return nullptr;
}

/// The row of @p rows whose member is below the row's own minimum in
/// @p limits, or null.
template <class Owner, std::size_t N>
[[nodiscard]] const xanadu::LimitRow<Owner> *
firstBelowMin(const std::array<xanadu::LimitRow<Owner>, N> &rows,
              const Owner &limits) noexcept {
  for (const auto &row : rows)
    if (row.get(limits) < row.min) return &row;
  return nullptr;
}

/// The text of a refusal that a value is below its row's minimum.
template <class Owner>
[[nodiscard]] std::string underMinText(const xanadu::LimitRow<Owner> &row,
                                       const std::int64_t value) {
  return std::string(row.key) + " = " + std::to_string(value) +
         " is below its minimum " + std::to_string(row.min);
}

/// The text of a refusal that a value is above its row's maximum: the row and
/// the numbers, never the input that carried them.
[[nodiscard]] inline std::string overMaxText(const std::string_view key,
                                             const std::int64_t value,
                                             const std::int64_t max) {
  return std::string(key) + " = " + std::to_string(value) +
         " is above its maximum " + std::to_string(max);
}

template <class Owner>
[[nodiscard]] std::string overMaxText(const xanadu::LimitRow<Owner> &row,
                                      const std::int64_t value) {
  return overMaxText(row.key, value, row.max);
}

} // namespace xanadu::evidence

#endif // COMMON_XANADU_EVIDENCE_EVIDENCE_LIMITS_HPP
