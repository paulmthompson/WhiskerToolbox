/**
 * @file ParquetFormatProbe.hpp
 * @brief Minimal Arrow/Parquet linkage probe for the Step 4.1 build de-risking spike.
 */

#ifndef PARQUET_FORMAT_PROBE_HPP
#define PARQUET_FORMAT_PROBE_HPP

#include <string>

namespace io::parquet_support {

/**
 * @brief Return the linked Apache Arrow version string to verify Arrow/Parquet header and link integrity.
 */
[[nodiscard]] std::string linkedArrowVersion();

}// namespace io::parquet_support

#endif// PARQUET_FORMAT_PROBE_HPP
