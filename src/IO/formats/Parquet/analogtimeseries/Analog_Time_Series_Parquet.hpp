/**
 * @file Analog_Time_Series_Parquet.hpp
 * @brief Apache Parquet loader/saver options and functions for AnalogTimeSeries data.
 */
#ifndef ANALOG_TIME_SERIES_PARQUET_HPP
#define ANALOG_TIME_SERIES_PARQUET_HPP

#include "../ParquetCompression.hpp"

#include <memory>
#include <string>

class AnalogTimeSeries;

/**
 * @brief Path-free format options for loading AnalogTimeSeries data from Parquet files.
 */
struct ParquetAnalogLoadFormat {
    std::string time_column = "Time"; ///< Name of the integer timestamp column
    std::string value_column = "Data";///< Name of the floating-point value column
};

/**
 * @brief Path-free format options for saving AnalogTimeSeries data to Parquet files.
 */
struct ParquetAnalogSaveFormat {
    std::string time_column = "Time";                           ///< Name of the output int64 timestamp column
    std::string value_column = "Data";                          ///< Name of the output floating-point value column
    ParquetCompression compression = ParquetCompression::Snappy;///< Lossless Parquet page compression codec
    bool use_float64 = false;                                   ///< Store values as float64 instead of float32
};

/**
 * @brief Load an AnalogTimeSeries from a Parquet file using path-free format options.
 *
 * Accepts int32/int64/uint32/uint64 timestamp columns and float32/float64 value columns.
 * Empty Parquet tables (0 rows) load cleanly as an empty AnalogTimeSeries.
 *
 * @param filepath Path to the source Parquet file.
 * @param format   Column name options.
 * @return Shared pointer to the loaded AnalogTimeSeries.
 * @throws std::runtime_error on I/O, schema, missing-column, or column-type errors.
 */
[[nodiscard]] std::shared_ptr<AnalogTimeSeries> load(
        std::string const & filepath,
        ParquetAnalogLoadFormat const & format = {});

/**
 * @brief Atomically save an AnalogTimeSeries to a Parquet file.
 *
 * Uses @c atomicWritePath() so partial writes never corrupt the destination file.
 *
 * @param filepath    Destination Parquet file path.
 * @param analog_data Non-null pointer to the AnalogTimeSeries to save.
 * @param format      Column name, compression, and precision options.
 * @param error_out   Optional output string populated with diagnostics on failure.
 * @return true on success, false on I/O or Arrow error.
 *
 * @pre analog_data must not be null.
 */
[[nodiscard]] bool save(
        std::string const & filepath,
        AnalogTimeSeries const * analog_data,
        ParquetAnalogSaveFormat const & format = {},
        std::string * error_out = nullptr);

#endif// ANALOG_TIME_SERIES_PARQUET_HPP
