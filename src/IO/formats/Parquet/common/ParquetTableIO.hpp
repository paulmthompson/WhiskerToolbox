/**
 * @file ParquetTableIO.hpp
 * @brief Shared Apache Arrow / Parquet table reading, column extraction, and atomic writing helpers.
 */
#ifndef DATAMANAGER_IO_PARQUET_TABLE_IO_HPP
#define DATAMANAGER_IO_PARQUET_TABLE_IO_HPP

#include "ParquetCompression.hpp"

#include <arrow/table.h>
#include <parquet/properties.h>

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace io::parquet_internal {

/**
 * @brief Map ParquetCompression enum to Arrow/Parquet compression codec.
 */
[[nodiscard]] ::parquet::Compression::type toArrowCompression(ParquetCompression compression) noexcept;

/**
 * @brief Atomically write an Arrow table to a Parquet file via @c atomicWritePath().
 *
 * Writes to a sibling @c .tmp file, explicitly closes the output stream, and
 * atomically renames over @p filepath. On failure the temporary file is removed
 * and @p filepath is left untouched.
 *
 * @param filepath    Destination Parquet file path.
 * @param table       Non-null Arrow table to write.
 * @param compression Lossless Parquet compression codec.
 * @param error_out   Optional output string populated with diagnostic details on failure.
 * @return true on success, false on I/O or Arrow error.
 *
 * @pre table must not be null.
 */
[[nodiscard]] bool writeParquetTableAtomic(
        std::string const & filepath,
        std::shared_ptr<::arrow::Table> const & table,
        ParquetCompression compression,
        std::string * error_out = nullptr);

/**
 * @brief Read selected columns from a Parquet file into an Arrow table.
 *
 * Validates that every name in @p required_columns exists in the file's schema
 * (returning an actionable error listing available columns if any are missing)
 * and reads only the projected columns.
 *
 * @param filepath         Source Parquet file path.
 * @param required_columns Non-empty list of column names to read.
 * @return Shared pointer to the loaded Arrow table (throws std::runtime_error on failure).
 */
[[nodiscard]] std::shared_ptr<::arrow::Table> readParquetTable(
        std::string const & filepath,
        std::vector<std::string> const & required_columns);

/**
 * @brief Read all columns from a Parquet file into an Arrow table.
 *
 * Used for formats with arbitrary user-defined feature columns (such as TensorData).
 *
 * @param filepath Source Parquet file path.
 * @return Loaded Arrow table on success, or an error diagnostic string on I/O/parse failure.
 */
[[nodiscard]] std::expected<std::shared_ptr<::arrow::Table>, std::string> readParquetTableAll(
        std::string const & filepath);

/**
 * @brief Extract an integer column (int64, int32, uint32, uint64) as int64 values.
 *
 * Rejects null entries and non-integer Arrow types with a descriptive @c std::runtime_error.
 */
[[nodiscard]] std::vector<int64_t> extractInt64Column(
        ::arrow::ChunkedArray const & column,
        std::string_view column_name);

/**
 * @brief Extract a floating-point column (float32 or float64) as float values.
 *
 * Arrow null entries are converted to quiet NaN to preserve row alignment with
 * Python/Pandas Parquet writers; non-floating Arrow types throw @c std::runtime_error.
 */
[[nodiscard]] std::vector<float> extractFloatColumn(
        ::arrow::ChunkedArray const & column,
        std::string_view column_name);

/**
 * @brief Build a non-null Arrow int64 array from a vector of int64 values.
 */
[[nodiscard]] std::shared_ptr<::arrow::Array> buildInt64Array(
        std::vector<int64_t> const & values);

/**
 * @brief Build a non-null Arrow float32 or float64 array from a vector of float values.
 */
[[nodiscard]] std::shared_ptr<::arrow::Array> buildFloatArray(
        std::vector<float> const & values,
        bool use_float64);

}// namespace io::parquet_internal

#endif// DATAMANAGER_IO_PARQUET_TABLE_IO_HPP
