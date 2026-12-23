#ifndef XUDU_PUBLICATION_SUBSCRIPTIONS_HPP
#define XUDU_PUBLICATION_SUBSCRIPTIONS_HPP

#include "limit_stop.hpp"
#include "publication_inbox.hpp"

namespace xanadu {
enum class PublicationSubscriptionPhase : std::uint8_t {
  Waiting,
  Checking,
  Downloading,
  Failed,
  Paused
};
struct PublicationUpdateNotice {
  std::int64_t sequence{};
  std::int64_t previousSequence{};
  InfoHash hash;
  MicroversionId version;
  MicroversionId previousVersion;
  std::string title;
  std::string snapshotId;
  std::string previousSnapshotId;
  bool delivered{};
  bool acknowledged{};
};
struct PublicationSubscriptionStatus {
  std::string id;
  std::string uri;
  std::string title;
  std::int64_t sequence{};
  InfoHash hash;
  MicroversionId version;
  std::string snapshotId;
  bool enabled{true};
  PublicationSubscriptionPhase phase{PublicationSubscriptionPhase::Waiting};
  std::string error;
  std::vector<PublicationUpdateNotice> notices;
};
class PublicationSubscriptionsUnreadable : public std::runtime_error,
                                           public LimitKeyHolder {
public:
  explicit PublicationSubscriptionsUnreadable(const std::string &what)
      : std::runtime_error(what), LimitKeyHolder({}) {}
  explicit PublicationSubscriptionsUnreadable(const char *what)
      : std::runtime_error(what), LimitKeyHolder({}) {}
  /// A store refused because a count in it is over the row @p key; the text
  /// names the row, and nothing in the store is changed.
  PublicationSubscriptionsUnreadable(const std::string &what,
                                     const std::string_view key)
      : std::runtime_error(what), LimitKeyHolder(key) {}
};
/// One polling worker resolves signed names; the inbox verifies and retains
/// independent snapshots. Neither polling nor opening repoints an edition.
class PublicationSubscriptions {
public:
  struct Options {
    std::filesystem::path directory;
    PublicationInbox *inbox{};
    std::function<std::unique_ptr<PublicationDownloadTransport>()>
        makeTransport;
    std::chrono::milliseconds pollInterval{std::chrono::seconds{30}};
    /// The defaults are the rows `publication.subscription.*`, read when the
    /// options are made.
    std::chrono::milliseconds retryInterval{
        publicationLimits().subscription.retryIntervalMs};
    std::size_t maximumSubscriptions{
        publicationLimits().subscription.maxSubscriptions};
    std::size_t maximumNotices{publicationLimits().subscription.maxNotices};
  };
  explicit PublicationSubscriptions(Options options);
  ~PublicationSubscriptions();
  PublicationSubscriptions(const PublicationSubscriptions &) = delete;
  PublicationSubscriptions &
  operator=(const PublicationSubscriptions &) = delete;
  std::string subscribe(std::string_view downloadedId);
  void setEnabled(std::string_view id, bool enabled);
  void checkNow(std::string_view id);
  void acknowledge(std::string_view id, std::int64_t sequence);
  [[nodiscard]] std::vector<PublicationSubscriptionStatus> statuses() const;
  [[nodiscard]] PublicationSubscriptionStatus status(std::string_view id) const;
  /// Delivery is committed before the notice leaves this method. Undismissed
  /// notices remain in the Updates palette even after their toast expires.
  [[nodiscard]] std::vector<std::pair<std::string, PublicationUpdateNotice>>
  takeNotifications(std::size_t maximum = 1);
  [[nodiscard]] bool waitForSequence(std::string_view id, std::int64_t sequence,
                                     std::chrono::milliseconds timeout) const;
  [[nodiscard]] bool waitForPhase(std::string_view id,
                                  PublicationSubscriptionPhase phase,
                                  std::chrono::milliseconds timeout) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
[[nodiscard]] std::string_view
publicationSubscriptionPhaseName(PublicationSubscriptionPhase phase);
} // namespace xanadu
#endif
