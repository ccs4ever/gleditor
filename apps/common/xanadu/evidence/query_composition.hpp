#ifndef XANADU_EVIDENCE_QUERY_COMPOSITION_HPP
#define XANADU_EVIDENCE_QUERY_COMPOSITION_HPP

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

#include "common/xanadu/evidence/evidence_case.hpp"
#include "common/xanadu/evidence/evidence_limits.hpp"
#include "common/xanadu/vql/relations.hpp"

namespace xanadu::evidence {

struct SqliteObservationJoinRequest {
  RecordId leftObservation{};
  std::string leftKeyColumn;
  RecordId rightObservation{};
  std::string rightKeyColumn;
  vql::RelationJoinKind kind{vql::RelationJoinKind::Inner};
  vql::RelationCardinality cardinality{vql::RelationCardinality::Many};
  vql::RelationNullMatchPolicy nullMatch{vql::RelationNullMatchPolicy::Never};
  std::size_t maxScanRecords{QueryCompositionLimits{}.maxScanRecords};
  std::size_t maxRetainedRecords{QueryCompositionLimits{}.maxRetainedRecords};
  std::size_t maxMetadataBytes{QueryCompositionLimits{}.maxMetadataBytes};
  vql::RelationJoinLimits joinLimits{
      .maxInputRows   = QueryCompositionLimits{}.joinMaxInputRows,
      .maxKeyBytes    = QueryCompositionLimits{}.joinMaxKeyBytes,
      .maxOutputPairs = QueryCompositionLimits{}.joinMaxOutputPairs,
      .maxWork        = QueryCompositionLimits{}.joinMaxWork};
  std::size_t maxScanBytes{QueryCompositionLimits{}.maxScanBytes};
};

/// @p request with the join bounds in force now (`evidence.query.*`): what a
/// join made now is bounded by.
void applyQueryLimitsInForce(SqliteObservationJoinRequest &request);

enum class QueryCompositionErrorCode {
  InvalidRequest,
  ScanLimitExceeded,
  ScanByteLimitExceeded,
  WrongSourceKind,
  InvalidObservation,
  AmbiguousKeyColumn,
  MissingKeyColumn,
  InvalidRetainedRow,
  KeyByteLimitExceeded,
  RetainedRecordLimitExceeded,
  MetadataLimitExceeded,
  InvalidEvaluation,
  DifferentCase,
  KernelFailure
};

struct QueryCompositionError {
  QueryCompositionErrorCode code{QueryCompositionErrorCode::InvalidRequest};
  std::string message;
  // The `evidence.query.*` row whose bound caused this error, as data; empty
  // when no row did. A message never carries it and is never read for it.
  std::string_view limit;
};

/// The row a limit-exceeded @p code is the bound of; empty for any other.
[[nodiscard]] std::string_view
limitKeyOf(QueryCompositionErrorCode code) noexcept;

// Worker-safe value data contains no Store, CellRef, RecordId or EvidenceCase.
struct SqliteJoinEvaluation {
  vql::RelationJoinRequest request;
  std::vector<vql::RelationKey> leftKeys;
  std::vector<vql::RelationKey> rightKeys;
};

// Owner-thread lineage is kept separate from the worker-safe evaluation data.
struct SqliteJoinLineage {
  std::string caseDocumentId;
  RecordId leftObservation{};
  RecordId rightObservation{};
  std::string leftKeyColumn;
  std::string rightKeyColumn;
  std::string leftSourceCoverage;
  std::string rightSourceCoverage;
  vql::RelationInputCoverage leftCoverage{vql::RelationInputCoverage::Complete};
  vql::RelationInputCoverage rightCoverage{
      vql::RelationInputCoverage::Complete};
  std::vector<RecordId> leftRows;
  std::vector<RecordId> rightRows;
  std::vector<RecordId> leftKeyValues;
  std::vector<RecordId> rightKeyValues;
};

struct PreparedSqliteObservationJoin {
  SqliteJoinEvaluation evaluation;
  SqliteJoinLineage lineage;
  std::size_t maxScanRecords{};
  std::size_t maxRetainedRecords{};
  std::size_t maxMetadataBytes{};
  std::size_t maxScanBytes{};
};

struct SqliteObservationJoinRetention {
  RecordId queryRun{};
  std::vector<RecordId> occurrences;
};

[[nodiscard]] std::expected<PreparedSqliteObservationJoin,
                            QueryCompositionError>
prepareSqliteObservationJoin(const EvidenceCase &evidence,
                             const SqliteObservationJoinRequest &request);

[[nodiscard]] std::expected<vql::RelationJoinResult, QueryCompositionError>
evaluateSqliteObservationJoin(const SqliteJoinEvaluation &evaluation);

[[nodiscard]] std::expected<SqliteObservationJoinRetention,
                            QueryCompositionError>
retainSqliteObservationJoin(EvidenceCase &evidence,
                            const PreparedSqliteObservationJoin &prepared,
                            const vql::RelationJoinResult &result);

} // namespace xanadu::evidence
#endif
