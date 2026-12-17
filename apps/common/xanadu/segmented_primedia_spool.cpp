#include "segmented_primedia_spool.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#ifdef _WIN32
#include <io.h> // _commit, _get_osfhandle
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstddef>
#include <cstdint>
#include <limits>

namespace xanadu {

namespace {

// pread and pwrite: reads and writes at a stated offset, which leave the
// descriptor's own offset alone for anybody else using it. MinGW has
// neither; ReadFile and WriteFile given the offset in an OVERLAPPED do the
// same thing on Windows.
std::ptrdiff_t readAt(int fd, void *buffer, std::size_t size,
                      std::uint64_t offset) {
#ifdef _WIN32
  OVERLAPPED at{};
  at.Offset     = static_cast<DWORD>(offset);
  at.OffsetHigh = static_cast<DWORD>(offset >> 32);
  DWORD done{};
  const auto chunk = static_cast<DWORD>(
      std::min<std::size_t>(size, std::numeric_limits<DWORD>::max()));
  if (!::ReadFile(reinterpret_cast<HANDLE>(::_get_osfhandle(fd)), buffer, chunk,
                  &done, &at))
    return ::GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
  return static_cast<std::ptrdiff_t>(done);
#else
  return ::pread(fd, buffer, size, static_cast<off_t>(offset));
#endif
}

std::ptrdiff_t writeAt(int fd, const void *buffer, std::size_t size,
                       std::uint64_t offset) {
#ifdef _WIN32
  OVERLAPPED at{};
  at.Offset     = static_cast<DWORD>(offset);
  at.OffsetHigh = static_cast<DWORD>(offset >> 32);
  DWORD done{};
  const auto chunk = static_cast<DWORD>(
      std::min<std::size_t>(size, std::numeric_limits<DWORD>::max()));
  if (!::WriteFile(reinterpret_cast<HANDLE>(::_get_osfhandle(fd)), buffer,
                   chunk, &done, &at))
    return -1;
  return static_cast<std::ptrdiff_t>(done);
#else
  return ::pwrite(fd, buffer, size, static_cast<off_t>(offset));
#endif
}

constexpr std::size_t defaultPrimediaReservation =
    512UZ * 1024 * 1024; // 512 MB

std::optional<int> openDescriptor(const char *path, const int flags,
                                  const mode_t mode = 0) {
  const int descriptor = ::open(path, flags, mode);
  if (descriptor < 0) {
    return std::nullopt;
  }
  return descriptor;
}
} // namespace

SegmentedPrimediaSpool::SegmentedPrimediaSpool() {
  arena.reserve(defaultPrimediaReservation);
}

SegmentedPrimediaSpool::~SegmentedPrimediaSpool() { reset(); }

SegmentedPrimediaSpool::SegmentedPrimediaSpool(
    SegmentedPrimediaSpool &&other) noexcept
    : arena(std::move(other.arena)), segmentList(std::move(other.segmentList)),
      totalBytes(other.totalBytes.load(std::memory_order_relaxed)),
      committedBytes(other.committedBytes), activeFd(other.activeFd),
      activePath(std::move(other.activePath)), activeStart(other.activeStart),
      flushedBytes(other.flushedBytes), readOnly(other.readOnly) {
  // Relaxed throughout: moving a spool is not something another thread can be
  // reading through, and pretending otherwise with an ordering would only
  // suggest it were.
  other.totalBytes.store(0, std::memory_order_relaxed);
  other.committedBytes = 0;
  other.activeFd.reset();
  other.activePath.clear();
  other.activeStart  = 0;
  other.flushedBytes = 0;
  other.readOnly     = false;
}

SegmentedPrimediaSpool &
SegmentedPrimediaSpool::operator=(SegmentedPrimediaSpool &&other) noexcept {
  if (this != &other) {
    reset();
    arena       = std::move(other.arena);
    segmentList = std::move(other.segmentList);
    totalBytes.store(other.totalBytes.load(std::memory_order_relaxed),
                     std::memory_order_relaxed);
    committedBytes = other.committedBytes;
    activeFd       = other.activeFd;
    activePath     = std::move(other.activePath);
    activeStart    = other.activeStart;
    flushedBytes   = other.flushedBytes;
    readOnly       = other.readOnly;
    other.totalBytes.store(0, std::memory_order_relaxed);
    other.committedBytes = 0;
    other.activeFd.reset();
    other.activePath.clear();
    other.activeStart  = 0;
    other.flushedBytes = 0;
    other.readOnly     = false;
  }
  return *this;
}

bool SegmentedPrimediaSpool::ensureCommitted(const std::size_t requiredBytes) {
  if (!arena.isValid()) {
    if (!arena.reserve(defaultPrimediaReservation)) {
      return false;
    }
  }
  if (requiredBytes <= committedBytes) {
    return true;
  }
  const auto aligned = VirtualMemoryArena::alignToPage(requiredBytes);
  if (aligned > arena.capacity()) {
    return false;
  }
  const auto toCommit = aligned - committedBytes;
  if (!arena.commitAnonymous(arena.base() + committedBytes, toCommit)) {
    return false;
  }
  committedBytes = aligned;
  return true;
}

SpoolResult<PrimediaSpan>
SegmentedPrimediaSpool::append(const std::string_view bytes) {
  if (readOnly) {
    return std::unexpected(SpoolRefusal::ReadOnly);
  }
  // Relaxed: an appender is the only writer, so it is reading back what it
  // itself published and needs no ordering to see it.
  const auto start = totalBytes.load(std::memory_order_relaxed);
  if (bytes.empty()) {
    return PrimediaSpan{.scroll = localScroll, .start = start, .length = 0};
  }
  const auto nextTotal = start + bytes.size();
  if (!ensureCommitted(nextTotal)) {
    throw std::bad_alloc();
  }
  std::memcpy(arena.base() + start, bytes.data(), bytes.size());
  // Release, and after the copy: this store is what publishes the bytes above,
  // and a reader's acquire load of the size is the other end of that edge. Were
  // the store first, a reader could see the size and read bytes nobody had
  // written yet -- which is the whole reason this is not a plain assignment.
  totalBytes.store(nextTotal, std::memory_order_release);
  return PrimediaSpan{
      .scroll = localScroll, .start = start, .length = bytes.size()};
}

std::string SegmentedPrimediaSpool::read(const PrimediaSpan &span) const {
  if (!span.isLocal()) {
    throw std::runtime_error("primedia spool read: span is not local");
  }
  // The size first and the base address second, in that order, deliberately.
  // An acquire load stops the compiler and the processor hoisting the base()
  // read above it, so a reader that sees a nonzero size also sees the
  // reservation that size was measured against -- which is what makes reading
  // `base` without a lock sound rather than merely usually fine.
  const auto published = totalBytes.load(std::memory_order_acquire);
  if (span.empty() || span.start >= published || nullptr == arena.base()) {
    return {};
  }
  const auto count = std::min(span.length, published - span.start);
  return {reinterpret_cast<const char *>(arena.base() + span.start),
          static_cast<std::size_t>(count)};
}

std::string_view
SegmentedPrimediaSpool::readView(const PrimediaSpan &span) const {
  const auto published = totalBytes.load(std::memory_order_acquire);
  if (!span.isLocal() || span.empty() || span.start >= published ||
      nullptr == arena.base()) {
    return {};
  }
  // Clamped to what was published rather than to what was asked for, which is
  // what makes the view safe to hold while an append runs: the bytes under it
  // are already written and will never be rewritten.
  const auto count = std::min(span.length, published - span.start);
  return {reinterpret_cast<const char *>(arena.base() + span.start),
          static_cast<std::size_t>(count)};
}

std::string_view SegmentedPrimediaSpool::bytes() const {
  const auto published = totalBytes.load(std::memory_order_acquire);
  if (0 == published || nullptr == arena.base()) {
    return {};
  }
  return {reinterpret_cast<const char *>(arena.base()),
          static_cast<std::size_t>(published)};
}

SpoolResult<SegmentedPrimediaSpool *>
SegmentedPrimediaSpool::adopt(const std::string_view data) {
  if (readOnly) {
    return std::unexpected(SpoolRefusal::ReadOnly);
  }
  reset();
  auto appended = append(data);
  if (!appended) {
    return std::unexpected(appended.error());
  }
  return this;
}

bool SegmentedPrimediaSpool::addSealedSegment(
    const std::filesystem::path &path) {
  // path.c_str() is a wchar_t* on Windows; open() needs a narrow string.
  const int fd = ::open(path.string().c_str(), O_RDONLY);
  if (fd < 0) {
    return false;
  }
  struct stat st{};
  if (::fstat(fd, &st) < 0 || st.st_size <= 0) {
    ::close(fd);
    return false;
  }
  const auto segSize = static_cast<std::size_t>(st.st_size);
  const auto start   = totalBytes.load(std::memory_order_relaxed);

  // Try Tier 1 MAP_FIXED only if both start offset and segment size are
  // page-aligned
  bool mapped   = false;
  const auto ps = VirtualMemoryArena::pageSize();
  if (arena.isValid() && (start % ps == 0) && (segSize % ps == 0)) {
    mapped = arena.mapFileFixed(arena.base() + start, fd, 0, segSize, false);
    if (mapped) {
      committedBytes =
          std::max(committedBytes, static_cast<std::size_t>(start + segSize));
    }
  }

  if (!mapped) {
    // Tier 2 Fallback: commit anonymous and read bytes directly
    if (!ensureCommitted(start + segSize)) {
      ::close(fd);
      return false;
    }
    const auto readBytes = ::read(fd, arena.base() + start, segSize);
    if (std::cmp_not_equal(readBytes, segSize)) {
      ::close(fd);
      return false;
    }
  }

  SegmentInfo info;
  info.startOffset = start;
  info.length      = segSize;
  info.path        = path.string();
  info.fd          = fd;
  info.isReadOnly  = true;
  segmentList.push_back(std::move(info));

  // Release, for the same reason append() uses one: the segment's bytes are
  // in the arena before its size is published.
  totalBytes.store(start + segSize, std::memory_order_release);
  return true;
}

bool SegmentedPrimediaSpool::openActiveSegment(
    const std::filesystem::path &path, const bool requestedReadOnly) {
  if (activeFd.has_value()) {
    ::close(*activeFd);
    activeFd.reset();
  }
  readOnly   = false;
  activePath = path.string();
  readOnly   = false;
  if (requestedReadOnly) {
    activeFd = openDescriptor(activePath.c_str(), O_RDONLY);
    readOnly = activeFd.has_value();
  } else {
    activeFd = openDescriptor(activePath.c_str(), O_RDWR | O_CREAT, 0644);
    if (!activeFd && (errno == EACCES || errno == EROFS || errno == EPERM)) {
      activeFd = openDescriptor(activePath.c_str(), O_RDONLY);
      readOnly = activeFd.has_value();
    }
  }
  if (!activeFd) {
    return false;
  }

  // Whatever the file already holds is primedia this spool has recorded
  // before, and it takes the addresses it had then: the active segment begins
  // at the spool's current end, so reopening a permascroll puts every byte
  // back where the spans naming it expect to find it. Read rather than mapped
  // -- the active segment is the one that grows, and a shared file mapping
  // cannot be extended in place the way appending needs.
  activeStart = totalBytes.load(std::memory_order_relaxed);
  struct stat st{};
  if (::fstat(*activeFd, &st) < 0) {
    ::close(*activeFd);
    activeFd.reset();
    readOnly = false;
    return false;
  }
  if (st.st_size > 0) {
    const auto have = static_cast<std::size_t>(st.st_size);
    if (!ensureCommitted(activeStart + have)) {
      ::close(*activeFd);
      activeFd.reset();
      readOnly = false;
      return false;
    }
    std::size_t got = 0;
    while (got < have) {
      const auto n =
          readAt(*activeFd, arena.base() + activeStart + got, have - got, got);
      if (n <= 0) {
        ::close(*activeFd);
        activeFd.reset();
        readOnly = false;
        return false;
      }
      got += static_cast<std::size_t>(n);
    }
    totalBytes.store(activeStart + have, std::memory_order_release);
  }
  // Nothing appended since the file was read, so there is no tail to write.
  flushedBytes = totalBytes.load(std::memory_order_relaxed);
  return true;
}

bool SegmentedPrimediaSpool::refreshActiveSegment() {
  if (!activeFd) {
    return false;
  }
  struct stat st{};
  if (::fstat(*activeFd, &st) < 0) {
    return false;
  }
  const auto currentLoaded =
      totalBytes.load(std::memory_order_relaxed) - activeStart;
  if (st.st_size <= static_cast<off_t>(currentLoaded)) {
    return true;
  }
  const auto newBytes = static_cast<std::size_t>(st.st_size) -
                        static_cast<std::size_t>(currentLoaded);
  if (!ensureCommitted(activeStart + currentLoaded + newBytes)) {
    return false;
  }
  std::size_t got = 0;
  while (got < newBytes) {
    const auto n =
        readAt(*activeFd, arena.base() + activeStart + currentLoaded + got,
               newBytes - got, currentLoaded + got);
    if (n <= 0) {
      break;
    }
    got += static_cast<std::size_t>(n);
  }
  totalBytes.store(activeStart + currentLoaded + got,
                   std::memory_order_release);
  flushedBytes = totalBytes.load(std::memory_order_relaxed);
  return got == newBytes;
}

bool SegmentedPrimediaSpool::sealActive(
    const std::filesystem::path &newActivePath) {
  if (readOnly || !flush()) {
    return false;
  }
  if (activeFd.has_value()) {
    ::close(*activeFd);
    activeFd.reset();
  }
  // The sealed range is already in the arena at the addresses it will keep --
  // openActiveSegment() read it there. Recording it is therefore bookkeeping,
  // not a second read: addSealedSegment() would map the same bytes in *again*
  // at the spool's end, giving every one of them a second address and moving
  // the end past content that does not exist.
  const auto held = totalBytes.load(std::memory_order_relaxed);
  if (!activePath.empty() && held > activeStart) {
    SegmentInfo info;
    info.startOffset = activeStart;
    info.length      = held - activeStart;
    info.path        = activePath;
    info.fd.reset();
    info.isReadOnly = true;
    segmentList.push_back(std::move(info));
  }
  return openActiveSegment(newActivePath);
}

bool SegmentedPrimediaSpool::flush() {
  if (readOnly) {
    return false;
  }
  // Acquire, so that a flush from a thread other than the appender writes out
  // every byte that appender had published rather than a prefix of them.
  const auto published = totalBytes.load(std::memory_order_acquire);
  if (nullptr != arena.base() && published > 0) {
    // Only reaches the disk for ranges backed by a file mapping, which is the
    // sealed segments. The active segment is written below: appending commits
    // anonymous pages, and msync on anonymous memory has nowhere to write.
    // That asymmetry is why this used to persist nothing at all -- the fsync
    // that followed it synced a file no byte had ever been written to.
    arena.flush(arena.base(), static_cast<std::size_t>(published));
  }
  if (!activeFd || activePath.empty()) {
    return true;
  }
  while (flushedBytes < published) {
    const auto pending = static_cast<std::size_t>(published - flushedBytes);
    const auto n = writeAt(*activeFd, arena.base() + flushedBytes, pending,
                           flushedBytes - activeStart);
    if (n <= 0) {
      return false;
    }
    flushedBytes += static_cast<std::uint64_t>(n);
  }
  // MinGW's io.h has no fsync(); _commit() is its file-durability
  // equivalent.
#ifdef _WIN32
  ::_commit(*activeFd);
#else
  ::fsync(*activeFd);
#endif
  return true;
}

SpoolResult<SegmentedPrimediaSpool *> SegmentedPrimediaSpool::clear() {
  if (readOnly) {
    return std::unexpected(SpoolRefusal::ReadOnly);
  }
  reset();
  return this;
}

void SegmentedPrimediaSpool::reset() {
  if (activeFd.has_value()) {
    ::close(*activeFd);
    activeFd.reset();
  }
  for (auto &seg : segmentList) {
    if (seg.fd.has_value()) {
      ::close(*seg.fd);
      seg.fd.reset();
    }
  }
  segmentList.clear();
  arena.release();
  totalBytes.store(0, std::memory_order_relaxed);
  committedBytes = 0;
  activeStart    = 0;
  flushedBytes   = 0;
  readOnly       = false;
  activePath.clear();
}

} // namespace xanadu
