/**
 * @file filesystem_lens.cpp
 * @brief Implementation of the directory-tree projection lens.
 */
#include "common/xanadu/zigzag/filesystem_lens.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <format>
#include <system_error>
#include <unordered_map>

#include "common/xanadu/magic_mime.hpp"

namespace zigzag {

namespace {

// What the walk needs to know of one directory entry, without following a
// symbolic link: lstat's answer on POSIX.
struct NodeInfo {
  std::uint64_t device{};
  std::uint64_t inode{};
  std::int64_t size{};
  std::int64_t mtime{};
  std::uint32_t mode{}; // permission bits
  bool directory{};
  bool symlink{};
};

#ifdef _WIN32
// Windows has no lstat, and MinGW's stat reports every inode as 0, which
// would give every entry the same key. The volume serial number and the file
// index are what Windows offers in their place: together they name one file
// on one machine, and survive a rename.
bool statOf(const std::filesystem::path &p, NodeInfo &info) {
  HANDLE file = ::CreateFileW(
      p.c_str(), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  BY_HANDLE_FILE_INFORMATION about{};
  const bool known = ::GetFileInformationByHandle(file, &about) != 0;
  ::CloseHandle(file);
  if (!known) return false;
  info.device = about.dwVolumeSerialNumber;
  info.inode  = (static_cast<std::uint64_t>(about.nFileIndexHigh) << 32) |
               about.nFileIndexLow;
  info.size = static_cast<std::int64_t>(
      (static_cast<std::uint64_t>(about.nFileSizeHigh) << 32) |
      about.nFileSizeLow);
  // FILETIME counts 100 ns ticks from 1601; 11644473600 s separate that from
  // the Unix epoch the POSIX side reports.
  const auto ticks =
      (static_cast<std::uint64_t>(about.ftLastWriteTime.dwHighDateTime) << 32) |
      about.ftLastWriteTime.dwLowDateTime;
  info.mtime = static_cast<std::int64_t>(ticks / 10000000ULL) - 11644473600LL;
  info.directory = (about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                   (about.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
  info.symlink = (about.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  // The closest Windows has to permission bits: read-only or not.
  info.mode =
      (about.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0 ? 0444U : 0666U;
  if (info.directory) info.mode |= 0111U;
  return true;
}
#else
bool statOf(const std::filesystem::path &p, NodeInfo &info) {
  struct stat st{};
  if (::lstat(p.c_str(), &st) != 0) return false;
  info.device    = static_cast<std::uint64_t>(st.st_dev);
  info.inode     = static_cast<std::uint64_t>(st.st_ino);
  info.size      = static_cast<std::int64_t>(st.st_size);
  info.mtime     = static_cast<std::int64_t>(st.st_mtime);
  info.mode      = static_cast<std::uint32_t>(st.st_mode & 07777U);
  info.directory = S_ISDIR(st.st_mode);
  info.symlink   = S_ISLNK(st.st_mode);
  return true;
}
#endif

// The stable key for an entry: "fs:<dev>:<ino>" so a rename / intra-device move
// preserves identity (§5.2).
ExternalKey keyForStat(const NodeInfo &info) {
  return std::format("fs:{}:{}", info.device, info.inode);
}

} // namespace

FilesystemLens::FilesystemLens(std::filesystem::path root)
    : root_(std::move(root)) {
  walk();
}

void FilesystemLens::walk() {
  xanadu::MagicMimeDetector mime;

  // A deterministic sorted depth-first walk (invariant 6): at each directory,
  // sort children by filename so one tree always projects to one cell layout.
  struct Frame {
    std::filesystem::path path;
    std::optional<ExternalKey> parentKey;
  };

  auto makeEntry = [&](const std::filesystem::path &p,
                       std::optional<ExternalKey> parent,
                       std::uint64_t order) -> std::optional<Entry> {
    NodeInfo st{};
    if (!statOf(p, st)) return std::nullopt;
    Entry e;
    e.key    = keyForStat(st);
    e.path   = p;
    e.name   = p.filename().empty() ? p.string() : p.filename().string();
    e.parent = std::move(parent);
    e.order  = order;
    e.size   = st.size;
    e.mtime  = st.mtime;
    e.perm   = static_cast<std::int64_t>(st.mode);
    if (st.directory) {
      e.role = "dir";
      e.mime = "inode/directory";
    } else if (st.symlink) {
      e.role = "symlink";
      e.mime = "inode/symlink";
      std::error_code ec;
      auto tgt = std::filesystem::read_symlink(p, ec);
      if (!ec) {
        // Resolve the target's key if it exists and is stat-able.
        auto abs = tgt.is_absolute() ? tgt : (p.parent_path() / tgt);
        NodeInfo tst{};
        if (statOf(abs, tst)) e.symTarget = keyForStat(tst);
      }
    } else {
      e.role = "file";
      std::error_code ec;
      e.mime = mime.identifyFile(p.string());
      if (e.mime.empty()) e.mime = "application/octet-stream";
    }
    return e;
  };

  // Root entry.
  {
    auto root = makeEntry(root_, std::nullopt, 0);
    if (!root) return; // root unreadable -> empty projection
    entries_.push_back(*root);
  }

  // Iterative DFS so a deep tree does not blow the stack. Each frame expands a
  // directory's sorted children.
  std::vector<Frame> stack;
  stack.push_back({.path = root_, .parentKey = entries_.front().key});
  while (!stack.empty()) {
    Frame f = std::move(stack.back());
    stack.pop_back();

    NodeInfo st{};
    if (!statOf(f.path, st) || !st.directory) continue;

    std::vector<std::filesystem::path> children;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(f.path, ec), end;
         !ec && it != end; it.increment(ec)) {
      children.push_back(it->path());
    }
    std::ranges::sort(children, [](const auto &a, const auto &b) {
      return a.filename().string() < b.filename().string();
    });

    std::uint64_t order = 0;
    for (const auto &child : children) {
      auto e = makeEntry(child, f.parentKey, order++);
      if (!e) continue;
      ExternalKey childKey            = e->key;
      std::filesystem::path childPath = child;
      std::string role                = e->role;
      entries_.push_back(std::move(*e));
      if (role == "dir")
        stack.push_back({.path = childPath, .parentKey = childKey});
    }
  }
}

std::vector<std::pair<std::string, std::optional<GenericDim>>>
FilesystemLens::dimensions() const {
  return {
      {std::string(genericDimName(GenericDim::Containment)),
       GenericDim::Containment},
      {std::string(genericDimName(GenericDim::Sequence)), GenericDim::Sequence},
      {std::string(genericDimName(GenericDim::Reference)),
       GenericDim::Reference},
      {"d.role", std::nullopt},
      {"d.mime", std::nullopt},
      {"d.size", std::nullopt},
      {"d.mtime", std::nullopt},
      {"d.perm", std::nullopt},
      {"d.name", std::nullopt},
  };
}

void FilesystemLens::forEachNode(
    gleditor::cpp26::function_ref<void(const SourceNode &)> emit) const {
  for (const auto &e : entries_) {
    SourceNode node;
    node.key     = e.key;
    node.content = e.name; // the cell's text is the entry name
    node.order   = e.order;
    node.attributes.emplace_back("d.role", e.role);
    node.attributes.emplace_back("d.mime", e.mime);
    node.attributes.emplace_back("d.size", std::to_string(e.size));
    node.attributes.emplace_back("d.mtime", std::to_string(e.mtime));
    node.attributes.emplace_back("d.perm", std::format("{:o}", e.perm));
    emit(node);
  }
}

void FilesystemLens::forEachEdge(
    gleditor::cpp26::function_ref<void(const SourceEdge &)> emit) const {
  // Containment: parent -> FIRST child only (a dimension gives each cell one
  // posward neighbour; siblings chain on d.seq, Xanadu's rank model). Sequence:
  // chain siblings in sorted order. Reference: symlink -> target.
  std::unordered_map<ExternalKey, ExternalKey> lastSiblingOf;
  for (const auto &e : entries_) {
    if (e.parent) {
      const auto it = lastSiblingOf.find(*e.parent);
      if (it == lastSiblingOf.end()) {
        // First child of this parent: the containment edge.
        emit(SourceEdge{
            .from      = *e.parent,
            .to        = e.key,
            .dimension = std::string(genericDimName(GenericDim::Containment)),
            .dir       = Posward});
      } else {
        // A later sibling: chain it after the previous one on d.seq.
        emit(SourceEdge{.from = it->second,
                        .to   = e.key,
                        .dimension =
                            std::string(genericDimName(GenericDim::Sequence)),
                        .dir = Posward});
      }
      lastSiblingOf[*e.parent] = e.key;
    }
    if (e.symTarget) {
      emit(SourceEdge{.from = e.key,
                      .to   = *e.symTarget,
                      .dimension =
                          std::string(genericDimName(GenericDim::Reference)),
                      .dir = Posward});
    }
  }
}

std::optional<std::filesystem::path>
FilesystemLens::pathFor(const ExternalKey &key) const {
  for (const auto &e : entries_) {
    if (e.key == key) {
      return e.path;
    }
  }
  return std::nullopt;
}

std::vector<ExternalKey>
FilesystemLens::childKeys(const ExternalKey &parent) const {
  std::vector<const Entry *> kids;
  for (const auto &e : entries_) {
    if (e.parent.has_value() && *e.parent == parent) {
      kids.push_back(&e);
    }
  }
  std::ranges::sort(
      kids, [](const Entry *a, const Entry *b) { return a->order < b->order; });
  std::vector<ExternalKey> out;
  out.reserve(kids.size());
  for (const Entry *e : kids) {
    out.push_back(e->key);
  }
  return out;
}

std::optional<ExternalKey> FilesystemLens::rootKey() const {
  if (entries_.empty()) {
    return std::nullopt;
  }
  return entries_.front().key;
}

} // namespace zigzag
