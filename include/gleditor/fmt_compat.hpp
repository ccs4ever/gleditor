/**
 * @file fmt_compat.hpp
 * @brief Lets spdlog's headers compile with clang 20 or newer against fmt 10.
 *
 * fmt before 11 builds FMT_STRING's view of the string afresh each time it
 * is asked for one, and clang 20 made every evaluation of a string literal
 * its own object. fmt's compile-time check then subtracts pointers into two
 * different copies, which is not a constant expression, so clang rejects
 * every FMT_STRING use. spdlog's headers wrap their own format strings in it
 * (SPDLOG_FMT_STRING), which breaks any file that includes spdlog with that
 * pairing -- Ubuntu 26.04 and Debian forky both ship it. Spelling FMT_STRING
 * as the bare literal keeps the same compile-time check, through
 * format_string's ordinary constructor, which clang accepts.
 *
 * Include this before any spdlog header. It changes nothing with fmt 11 or
 * later, or with any compiler other than clang 20+.
 */
#ifndef GLEDITOR_FMT_COMPAT_HPP
#define GLEDITOR_FMT_COMPAT_HPP

#include <spdlog/fmt/fmt.h>

#if !defined(SPDLOG_USE_STD_FORMAT) && defined(FMT_VERSION) &&                 \
    FMT_VERSION < 110000 && defined(__clang__) && __clang_major__ >= 20
#undef FMT_STRING
#define FMT_STRING(s) s
#endif

#endif // GLEDITOR_FMT_COMPAT_HPP
