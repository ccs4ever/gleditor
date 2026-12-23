#ifndef XANADU_OWNER_ONLY_HPP
#define XANADU_OWNER_ONLY_HPP

#include <filesystem>
#include <system_error>

namespace xanadu {

// chmod 0700 through std::filesystem rather than ::chmod, so that it also
// compiles where a path's native string is wide (Windows). Windows has no
// owner-only mode to set; there it can only make sure the read-only bit is
// clear, and the directory's access list decides the rest.
inline bool makeOwnerOnly(const std::filesystem::path &path) {
  std::error_code error;
  std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, error);
  return !error;
}

} // namespace xanadu

#endif
