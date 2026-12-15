#ifndef XANADU_SOCKET_COMPAT_HPP
#define XANADU_SOCKET_COMPAT_HPP

// The little of the BSD socket interface the network transports use directly:
// everything else goes through curl. POSIX and Winsock agree on the shape of
// these and differ only in names and headers, so the transports call the
// spelling here and stay free of platform conditionals.
//
// A socket is carried as an int, the way the transports have always held
// one. On Windows that is a SOCKET, which is a kernel handle; Windows keeps
// handle values within 32 bits so they can be shared with 32-bit processes,
// so the round trip through int loses nothing.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#endif

namespace xanadu::net {

// What one wait on one socket saw: the count poll returns, and the events
// that came back.
struct PollResult {
  int ready{};
  short revents{};
};

inline PollResult pollSocket(int socket, short events,
                             int timeoutMilliseconds) {
#if defined(_WIN32)
  WSAPOLLFD descriptor{};
  descriptor.fd     = static_cast<SOCKET>(socket);
  descriptor.events = events;
  const int ready   = ::WSAPoll(&descriptor, 1, timeoutMilliseconds);
#else
  pollfd descriptor{};
  descriptor.fd     = socket;
  descriptor.events = events;
  const int ready   = ::poll(&descriptor, 1, timeoutMilliseconds);
#endif
  return {.ready = ready, .revents = descriptor.revents};
}

// Whether a failed wait was only interrupted by a signal and is worth trying
// again. Winsock has no signals to be interrupted by.
inline bool pollInterrupted() noexcept {
#if defined(_WIN32)
  return false;
#else
  return errno == EINTR;
#endif
}

inline void shutdownSocket(int socket) noexcept {
#if defined(_WIN32)
  static_cast<void>(::shutdown(static_cast<SOCKET>(socket), SD_BOTH));
#else
  static_cast<void>(::shutdown(socket, SHUT_RDWR));
#endif
}

} // namespace xanadu::net

#endif
