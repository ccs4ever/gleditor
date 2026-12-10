/**
 * @file result_rows.hpp
 * @brief The rows a VQL result writes to an output store.
 */
#ifndef COMMON_XANADU_VQL_RESULT_ROWS_HPP
#define COMMON_XANADU_VQL_RESULT_ROWS_HPP

#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/result_slice.hpp"

namespace xanadu {

/**
 * @brief One row per result cell that renders. A result whose value is a cell
 *        is a reference row holding that arena cell; its "#N" spelling is
 *        only the row's display text. Each row's source is the stored cell it
 *        came from. The rows name cells of the coordinator's arena and must
 *        be written (writeResultSlice) or printed while it lives.
 */
[[nodiscard]] std::vector<ResultRow>
vqlResultRows(const MultiStoreCoordinator &coordinator,
              const std::vector<zigzag::CellRef> &results);

} // namespace xanadu

#endif // COMMON_XANADU_VQL_RESULT_ROWS_HPP
