/**
 * @file MultiColumnBinaryCSV.hpp
 * @brief Options and loaders for multi-column binary-state CSV files (DigitalIntervalSeries and TimeFrame).
 */
#ifndef MULTI_COLUMN_BINARY_CSV_HPP
#define MULTI_COLUMN_BINARY_CSV_HPP

#include "datamanagerio_export.h"

#include "IO/core/LoaderOptionsConcepts.hpp"
#include "TimeFrame/interval_data.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class DigitalIntervalSeries;
class TimeFrame;

/**
 * @brief Plain options struct for loading multi-column binary event data from CSV-like files.
 *
 * This loader handles files with the following format:
 * - Multiple header lines (date, time, blank lines) that can be skipped
 * - A column header row with column names
 * - Data rows with a time column and multiple binary event columns (0/1 values)
 *
 * Example file format:
 * @code
 * 11/28/2025
 * 10:23:25 AM
 *
 *
 * Time    v0    v1    v2    v3    y0    y1    y2    y3
 * 0.000000    1.000000    0.000000    0.000000    0.000000
 * 0.000071    1.000000    0.000000    0.000000    0.000000
 * @endcode
 */
struct MultiColumnBinaryCSVLoaderOptions {
    /// Path to the CSV file (required)
    std::string filepath;

    /// Number of header lines to skip before reaching column headers (>= 0)
    int header_lines_to_skip = 5;

    /// Column index (0-based) containing time values (>= 0)
    int time_column = 0;

    /// Column index (0-based) containing binary event data to extract (>= 0)
    int data_column = 1;

    /// Delimiter between columns (default: "\t" for tab-separated)
    std::string delimiter = "\t";

    /// Sampling rate in Hz for converting fractional time to integer indices (>= 0.0; 0 uses row indices)
    double sampling_rate = 0.0;

    /// Threshold for considering a value as "on" (values >= threshold are 1, < threshold are 0)
    double binary_threshold = 0.5;
};

// Compile-time validation
static_assert(Neuralyzer::ValidLoaderOptions<MultiColumnBinaryCSVLoaderOptions>,
              "MultiColumnBinaryCSVLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Plain options struct for loading TimeFrame from multi-column binary CSV files.
 *
 * Extracts the time column and converts to integer time values using
 * the specified sampling rate.
 */
struct MultiColumnBinaryCSVTimeFrameOptions {
    /// Path to the CSV file (required)
    std::string filepath;

    /// Number of header lines to skip before reaching column headers (>= 0)
    int header_lines_to_skip = 5;

    /// Column index (0-based) containing time values (>= 0)
    int time_column = 0;

    /// Delimiter between columns (default: "\t" for tab-separated)
    std::string delimiter = "\t";

    /// Sampling rate in Hz for converting fractional time to integer indices (>= 0.0)
    double sampling_rate = 1.0;
};

// Compile-time validation
static_assert(Neuralyzer::ValidLoaderOptions<MultiColumnBinaryCSVTimeFrameOptions>,
              "MultiColumnBinaryCSVTimeFrameOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate constraints on MultiColumnBinaryCSVLoaderOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(MultiColumnBinaryCSVLoaderOptions const & opts);

/**
 * @brief Validate constraints on MultiColumnBinaryCSVTimeFrameOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(MultiColumnBinaryCSVTimeFrameOptions const & opts);

/**
 * @brief Load digital interval series from a multi-column binary CSV file
 *
 * Parses the specified data column, finds contiguous regions where value >= threshold,
 * and converts them to intervals. The time indices are based on row position
 * or calculated from the time column using the sampling rate.
 *
 * @param opts Configuration options for loading
 * @return Shared pointer to DigitalIntervalSeries, or nullptr on error
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalIntervalSeries> load(MultiColumnBinaryCSVLoaderOptions const & opts);

/**
 * @brief Load TimeFrame from a multi-column binary CSV file
 *
 * Extracts the time column and converts fractional time values to integers
 * using the specified sampling rate.
 *
 * @param opts Configuration options for loading
 * @return Shared pointer to TimeFrame, or nullptr on error
 */
DATAMANAGERIO_EXPORT std::shared_ptr<TimeFrame> load(MultiColumnBinaryCSVTimeFrameOptions const & opts);

/**
 * @brief Extract column names from a multi-column binary CSV file
 *
 * Useful for inspecting which columns are available in a file.
 *
 * @param filepath Path to the CSV file
 * @param header_lines_to_skip Number of lines to skip before header row
 * @param delimiter Column delimiter
 * @return Vector of column names, empty on error
 */
DATAMANAGERIO_EXPORT std::vector<std::string> getColumnNames(
        std::string const & filepath,
        int header_lines_to_skip = 5,
        std::string const & delimiter = "\t");

#endif// MULTI_COLUMN_BINARY_CSV_HPP
