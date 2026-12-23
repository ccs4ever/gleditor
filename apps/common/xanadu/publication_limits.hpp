/**
 * @file publication_limits.hpp
 * @brief The bounds of publication download, upload, discovery, subscription
 *        and link-package exchange as `system://settings` rows, and the
 *        snapshot their option structs take their defaults from
 *        (design/projects/limits-as-settings.md §1.9, card L7).
 *
 * Standard library only, so the publication headers can include it and
 * `limits.hpp` can compose its tables.
 *
 * **Which objects an edit reaches.** Each of these services is one object with
 * a worker thread, made once per session from an `Options` struct. The
 * struct's defaults are read from `publicationLimits()` when it is made, so a
 * service made after an edit has the edit; one already running keeps the
 * values it was made with until the session restarts. The notes of every row
 * say so. (A caller that sets a field itself, as the tests do, keeps its own.)
 *
 * **Hostile input.** The inbox's manifest, dependency and piece bounds, the
 * discovery catalog count and the request, subscription and notice counts all
 * bound what an untrusted publisher or peer can make this machine fetch,
 * keep or hold. Each has a finite `max`: sixteen times its default. A
 * duration is not hostile input and has a `max` of one day.
 *
 * **What lowering does.** Nothing here removes, truncates or rewrites a
 * stored record. A subscription or link-package store that holds more than a
 * lowered count refuses to open and names its row (`LimitStop`); raising the
 * row, or lowering it back, opens it again with every record intact.
 */
#ifndef COMMON_XANADU_PUBLICATION_LIMITS_HPP
#define COMMON_XANADU_PUBLICATION_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu {

/// The keys of the publication rows, each written once and used by both the
/// row and the refusal that names it.
namespace publication_key {
inline constexpr std::string_view inboxManifestBytes =
    "publication.inbox.max_manifest_bytes";
inline constexpr std::string_view inboxDependencyBytes =
    "publication.inbox.max_dependency_bytes";
inline constexpr std::string_view inboxDependencies =
    "publication.inbox.max_dependencies";
inline constexpr std::string_view inboxPieceBytes =
    "publication.inbox.max_piece_bytes";
inline constexpr std::string_view inboxTimeout = "publication.inbox.timeout_ms";

inline constexpr std::string_view outboxRetry =
    "publication.outbox.retry_interval_ms";
inline constexpr std::string_view outboxNameRefresh =
    "publication.outbox.name_refresh_ms";
inline constexpr std::string_view outboxCatalogRetry =
    "publication.outbox.catalog_retry_ms";

inline constexpr std::string_view discoveryRequests =
    "publication.discovery.max_requests";
inline constexpr std::string_view discoveryTimeout =
    "publication.discovery.timeout_ms";
inline constexpr std::string_view discoveryCatalogs =
    "publication.discovery.max_catalogs";
inline constexpr std::string_view discoveryLinkKeys =
    "publication.discovery.max_link_keys";

inline constexpr std::string_view subscriptionCount =
    "publication.subscription.max_subscriptions";
inline constexpr std::string_view subscriptionNotices =
    "publication.subscription.max_notices";
inline constexpr std::string_view subscriptionRetry =
    "publication.subscription.retry_interval_ms";

inline constexpr std::string_view exchangeRequests =
    "publication.link_exchange.max_requests";
inline constexpr std::string_view exchangeRetry =
    "publication.link_exchange.retry_interval_ms";
} // namespace publication_key

/// What `PublicationInbox` will fetch and keep for one download.
struct InboxLimits {
  std::uint64_t maxManifestBytes{16ULL * 1024 * 1024};
  std::uint64_t maxDependencyBytes{1024ULL * 1024 * 1024};
  std::size_t maxDependencies{4096};
  std::uint64_t maxPieceBytes{16ULL * 1024 * 1024};
  std::uint32_t timeoutMs{60'000};
  bool operator==(const InboxLimits &) const = default;
};

/// How often `PublicationOutbox` retries.
struct OutboxLimits {
  std::uint32_t retryIntervalMs{2000};
  std::uint32_t nameRefreshMs{5000};
  std::uint32_t catalogRetryMs{2000};
  bool operator==(const OutboxLimits &) const = default;
};

/// What `PublicationDiscovery` holds and waits for.
struct DiscoveryLimits {
  std::size_t maxRequests{128};
  std::uint32_t timeoutMs{30'000};
  std::size_t maxCatalogs{64};
  std::size_t maxLinkKeys{64};
  bool operator==(const DiscoveryLimits &) const = default;
};

/// What `PublicationSubscriptions` holds. Its poll interval is the existing
/// setting `publicationPollSeconds`, not a row here.
struct SubscriptionLimits {
  std::size_t maxSubscriptions{128};
  std::size_t maxNotices{128};
  std::uint32_t retryIntervalMs{5000};
  bool operator==(const SubscriptionLimits &) const = default;
};

/// What `LinkPackageExchange` holds and how often it retries.
struct LinkExchangeLimits {
  std::size_t maxRequests{128};
  std::uint32_t retryIntervalMs{2000};
  bool operator==(const LinkExchangeLimits &) const = default;
};

/// What every publication row says about a service already running.
inline constexpr std::string_view kServiceRule =
    "read when the service is made; an edit reaches a service made after it";

inline constexpr LimitBounds kPublicationDuration{.max = kDurationCeilingMs};

inline constexpr std::array kInboxLimitRows{
    limitRow<&InboxLimits::maxManifestBytes>(
        publication_key::inboxManifestBytes, "bytes",
        "bytes of signed manifest one publication download may fetch, and a "
        "retained manifest may hold; a larger download fails (a retained one "
        "over a lowered row stops the inbox opening, with nothing removed)",
        kServiceRule, hostileBounds(16LL * 1024 * 1024)),
    limitRow<&InboxLimits::maxDependencyBytes>(
        publication_key::inboxDependencyBytes, "bytes",
        "bytes of dependency torrents one publication download may fetch in "
        "all; a publication needing more fails the download",
        kServiceRule, hostileBounds(1024LL * 1024 * 1024)),
    limitRow<&InboxLimits::maxDependencies>(
        publication_key::inboxDependencies, "torrents",
        "dependency torrents one publication may name; a publication naming "
        "more fails the download",
        kServiceRule, hostileBounds(4096)),
    limitRow<&InboxLimits::maxPieceBytes>(
        publication_key::inboxPieceBytes, "bytes",
        "length of a piece in a publication torrent; a hostile layout of "
        "larger pieces is refused before any read can allocate it",
        kServiceRule, hostileBounds(16LL * 1024 * 1024)),
    limitRow<&InboxLimits::timeoutMs>(
        publication_key::inboxTimeout, "milliseconds",
        "how long a publication download waits for a torrent's metadata "
        "before it fails",
        kServiceRule, kPublicationDuration),
};

inline constexpr std::array kOutboxLimitRows{
    limitRow<&OutboxLimits::retryIntervalMs>(
        publication_key::outboxRetry, "milliseconds",
        "wait before a failed publication upload is attempted again",
        kServiceRule, kPublicationDuration),
    limitRow<&OutboxLimits::nameRefreshMs>(
        publication_key::outboxNameRefresh, "milliseconds",
        "how long a published mutable name is left before it is announced "
        "to the swarm again",
        kServiceRule, kPublicationDuration),
    limitRow<&OutboxLimits::catalogRetryMs>(
        publication_key::outboxCatalogRetry, "milliseconds",
        "wait before the author's catalog is announced again after a failure",
        kServiceRule, kPublicationDuration),
};

inline constexpr std::array kDiscoveryLimitRows{
    limitRow<&DiscoveryLimits::maxRequests>(
        publication_key::discoveryRequests, "requests",
        "discovery searches the service holds at once; a new one past it is "
        "refused",
        kServiceRule, hostileBounds(128)),
    limitRow<&DiscoveryLimits::timeoutMs>(
        publication_key::discoveryTimeout, "milliseconds",
        "how long one discovery search waits for answers from the swarm",
        kServiceRule, kPublicationDuration),
    limitRow<&DiscoveryLimits::maxCatalogs>(
        publication_key::discoveryCatalogs, "catalogs",
        "author catalogs one discovery search may take from the swarm; a "
        "search whose answer is larger is refused",
        kServiceRule, hostileBounds(64)),
    limitRow<&DiscoveryLimits::maxLinkKeys>(
        publication_key::discoveryLinkKeys, "scroll keys",
        "global scroll keys one links-and-responses request may name; a "
        "request naming more is refused, and a saved request naming more "
        "than a lowered row stops the exchange store opening, with every "
        "record kept",
        kServiceRule, hostileBounds(64)),
};

inline constexpr std::array kSubscriptionLimitRows{
    limitRow<&SubscriptionLimits::maxSubscriptions>(
        publication_key::subscriptionCount, "subscriptions",
        "publication subscriptions held at once; a new one past it is "
        "refused, and a store holding more than a lowered row stops opening, "
        "with every record kept",
        kServiceRule, hostileBounds(128)),
    limitRow<&SubscriptionLimits::maxNotices>(
        publication_key::subscriptionNotices, "notices",
        "unreviewed update notices one subscription holds; past it new "
        "updates wait until some are reviewed, and a store holding more than "
        "a lowered row stops opening, with every record kept",
        kServiceRule, hostileBounds(128)),
    limitRow<&SubscriptionLimits::retryIntervalMs>(
        publication_key::subscriptionRetry, "milliseconds",
        "wait before a failed subscription check is attempted again",
        kServiceRule, kPublicationDuration),
};

inline constexpr std::array kLinkExchangeLimitRows{
    limitRow<&LinkExchangeLimits::maxRequests>(
        publication_key::exchangeRequests, "requests",
        "link-package exchanges held at once; a new one past it is refused, "
        "and a store holding more than a lowered row stops opening, with "
        "every record kept",
        kServiceRule, hostileBounds(128)),
    limitRow<&LinkExchangeLimits::retryIntervalMs>(
        publication_key::exchangeRetry, "milliseconds",
        "wait before a failed link-package exchange is attempted again",
        kServiceRule, kPublicationDuration),
};

/// Every publication limit in force for the process.
struct PublicationLimits {
  InboxLimits inbox{};
  OutboxLimits outbox{};
  DiscoveryLimits discovery{};
  SubscriptionLimits subscription{};
  LinkExchangeLimits linkExchange{};
  bool operator==(const PublicationLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline LiveLimits<PublicationLimits> &livePublicationLimits() {
  static LiveLimits<PublicationLimits> live;
  return live;
}
/// The limits in force now; read where an `Options` struct takes its defaults.
[[nodiscard]] inline const PublicationLimits &publicationLimits() noexcept {
  return livePublicationLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setPublicationLimits(PublicationLimits limits) {
  livePublicationLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedPublicationLimits {
public:
  explicit ScopedPublicationLimits(PublicationLimits limits)
      : scope_(livePublicationLimits(), std::move(limits)) {}

private:
  ScopedLiveLimits<PublicationLimits> scope_;
};

} // namespace xanadu

#endif // COMMON_XANADU_PUBLICATION_LIMITS_HPP
