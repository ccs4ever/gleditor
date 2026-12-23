#ifndef XUDU_PUBLICATION_INBOX_HPP
#define XUDU_PUBLICATION_INBOX_HPP

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <vector>

#include "publication_limits.hpp"
#include "publication_outbox.hpp"

namespace xanadu {

enum class PublicationDownloadPhase : std::uint8_t {
  Queued,
  Resolving,
  Downloading,
  Verifying,
  Ready,
  Failed,
  Cancelled
};
[[nodiscard]] std::string_view
publicationDownloadPhaseName(PublicationDownloadPhase phase);

struct PublicationDownloadStatus {
  std::string id;
  std::string uri;
  std::string title;
  PublicationDownloadPhase phase{PublicationDownloadPhase::Queued};
  std::uint64_t completedDependencies{};
  std::uint64_t dependencyCount{};
  std::filesystem::path storePath;
  MicroversionId version;
  std::optional<std::int64_t> sequence;
  InfoHash manifestHash;
  std::string error;
  /// The `system://settings` row whose bound failed the download, as data;
  /// empty when the failure was not a limit. `error` names it as well.
  std::string limit;
};

/// A transport's refusal of a torrent whose size is over the byte budget the
/// caller passed to `fetch`. The caller knows which row the budget came from
/// and turns this into the keyed stop.
class ByteBudgetExceeded : public std::runtime_error {
public:
  ByteBudgetExceeded()
      : std::runtime_error("Publication download exceeds configured byte "
                           "limit") {}
};

/// Constructed, called and destroyed on the inbox worker. Cancellation must
/// interrupt network waits; downloading never accesses the reader's
/// permascroll.
class PublicationDownloadTransport {
public:
  virtual ~PublicationDownloadTransport()              = default;
  virtual MutablePointer resolve(const MutableLink &link,
                                 std::stop_token stop) = 0;
  virtual void fetch(const InfoHash &hash,
                     const std::filesystem::path &directory,
                     std::uint64_t maximumBytes, std::stop_token stop) = 0;
};

/// Downloads are explicit snapshots. No edition changes or subscriptions are
/// inferred from opening a mutable name. Completed native stores remain
/// offline.
class PublicationInbox {
public:
  struct Options {
    std::filesystem::path directory;
    /// The defaults are the rows `publication.inbox.*`, read when the options
    /// are made.
    std::uint64_t maximumManifestBytes{
        publicationLimits().inbox.maxManifestBytes};
    std::uint64_t maximumDependencyBytes{
        publicationLimits().inbox.maxDependencyBytes};
    std::size_t maximumDependencies{publicationLimits().inbox.maxDependencies};
    std::function<std::unique_ptr<PublicationDownloadTransport>()>
        makeTransport;
  };
  explicit PublicationInbox(Options options);
  ~PublicationInbox();
  PublicationInbox(const PublicationInbox &)            = delete;
  PublicationInbox &operator=(const PublicationInbox &) = delete;

  /// A subscription pins its observed lower bound; newer signed responses
  /// are admitted, while rollback and equal-sequence conflicts are refused.
  std::string submit(const MutableLink &link,
                     std::optional<MutablePointer> minimum = std::nullopt);
  std::string submitPinned(const PublicationPin &pin);
  void cancel(std::string_view id);
  void retry(std::string_view id);
  [[nodiscard]] std::vector<PublicationDownloadStatus> statuses() const;
  [[nodiscard]] PublicationDownloadStatus status(std::string_view id) const;
  [[nodiscard]] bool waitFor(std::string_view id,
                             PublicationDownloadPhase phase,
                             std::chrono::milliseconds timeout) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/// Only explicitly named bootstrap nodes and optional direct test peers.
/// Does not verify identity enrollment; signatures authenticate key ownership.
[[nodiscard]] std::function<std::unique_ptr<PublicationDownloadTransport>()>
publicationDownloadSwarmTransport(
    SwarmContentSource::Options options,
    std::vector<std::pair<std::string, std::uint16_t>> nodes,
    std::vector<std::pair<std::string, std::uint16_t>> peers = {},
    std::chrono::milliseconds timeout = std::chrono::milliseconds{
        publicationLimits().inbox.timeoutMs});

} // namespace xanadu
#endif
