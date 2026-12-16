/**
 * @file Point_Data_Parquet.hpp
 * @brief Apache Parquet loader/saver options and functions for PointData.
 */
#ifndef POINT_DATA_PARQUET_HPP
#define POINT_DATA_PARQUET_HPP

#include "../ParquetCompression.hpp"

#include <memory>
#include <optional>
#include <string>

class PointData;

/**
 * @brief Path-free format options for loading PointData from Parquet files.
 */
struct ParquetPointLoadFormat {
    std::string time_column = "Time";           ///< Name of the integer timestamp column
    std::string x_column = "X";                 ///< Name of the floating-point X coordinate column
    std::string y_column = "Y";                 ///< Name of the floating-point Y coordinate column
    std::optional<std::string> entity_id_column;///< Optional integer EntityId column name
};

/**
 * @brief Path-free format options for saving PointData to Parquet files.
 */
struct ParquetPointSaveFormat {
    std::string time_column = "Time";                           ///< Name of the output int64 timestamp column
    std::string x_column = "X";                                 ///< Name of the output X coordinate column
    std::string y_column = "Y";                                 ///< Name of the output Y coordinate column
    bool include_entity_id = false;                             ///< Whether to include an int64 EntityId column
    std::string entity_id_column = "EntityID";                  ///< Column name used when include_entity_id is true
    ParquetCompression compression = ParquetCompression::Snappy;///< Lossless Parquet page compression codec
    bool use_float64 = false;                                   ///< Store X and Y coordinates as float64 instead of float32
};

/**
 * @brief Load PointData from a Parquet file using path-free format options.
 *
 * Accepts int32/int64/uint32/uint64 timestamp/entity_id columns and float32/float64 X/Y columns.
 * Empty Parquet tables (0 rows) load cleanly as an empty PointData.
 *
 * @param filepath Path to the source Parquet file.
 * @param format   Column name options.
 * @return Shared pointer to the loaded PointData.
 * @throws std::runtime_error on I/O, schema, missing-column, or column-type errors.
 */
[[nodiscard]] std::shared_ptr<PointData> load(
        std::string const & filepath,
        ParquetPointLoadFormat const & format = {});

/**
 * @brief Atomically save PointData to a Parquet file.
 *
 * Uses @c atomicWritePath() so partial writes never corrupt the destination file.
 *
 * @param filepath   Destination Parquet file path.
 * @param point_data Non-null pointer to the PointData to save.
 * @param format     Column name, entity ID, compression, and precision options.
 * @param error_out  Optional output string populated with diagnostics on failure.
 * @return true on success, false on I/O or Arrow error.
 *
 * @pre point_data must not be null.
 */
[[nodiscard]] bool save(
        std::string const & filepath,
        PointData const * point_data,
        ParquetPointSaveFormat const & format = {},
        std::string * error_out = nullptr);

#endif// POINT_DATA_PARQUET_HPP
