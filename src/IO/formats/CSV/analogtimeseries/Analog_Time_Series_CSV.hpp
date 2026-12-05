/**
 * @file Analog_Time_Series_CSV.hpp
 * @brief CSV loader/saver options and functions for AnalogTimeSeries data.
 */
#ifndef ANALOG_TIME_SERIES_CSV_HPP
#define ANALOG_TIME_SERIES_CSV_HPP

#include "datamanagerio_export.h"

#include "IO/core/LoaderOptionsConcepts.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class AnalogTimeSeries;

/**
 * @brief Plain options struct for loading AnalogTimeSeries data from CSV files.
 *
 * Omitted JSON fields receive their C++ default member initializers via
 * `rfl::DefaultIfMissing`. Use `validate()` to check range/delimiter constraints.
 *
 * @note This struct conforms to ValidLoaderOptions concept.
 */
struct CSVAnalogLoaderOptions {
    std::string filepath;            ///< Path to the CSV file
    std::string delimiter = ",";     ///< Column separator (comma, tab, semicolon, pipe, space)
    bool has_header = false;         ///< Whether the first row is a header line to skip
    bool single_column_format = true;///< If true, read single data column and use row index as time
    int time_column = 0;             ///< 0-based time column index when single_column_format is false (>= 0)
    int data_column = 1;             ///< 0-based data column index when single_column_format is false (>= 0)
};

// Compile-time validation that CSVAnalogLoaderOptions conforms to loader requirements
static_assert(Neuralyzer::ValidLoaderOptions<CSVAnalogLoaderOptions>,
              "CSVAnalogLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate constraints on CSVAnalogLoaderOptions.
 *
 * @param options Options to validate
 * @return Error message if invalid, or std::nullopt if valid
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(CSVAnalogLoaderOptions const & options);

/**
 * @brief load_analog_series_from_csv
 *
 * Loads an analog time series from a CSV file assuming a single column of data.
 * The time is assumed to be the line number (0-indexed).
 *
 * @param filename - the name of the file to load
 * @return a vector of floats representing the analog time series
 */
DATAMANAGERIO_EXPORT std::vector<float> load_analog_series_from_csv(std::string const & filename);

/**
 * @brief Load analog time series data from CSV using specified options
 *
 * @param options Configuration options for loading
 * @return Shared pointer to AnalogTimeSeries object
 */
DATAMANAGERIO_EXPORT std::shared_ptr<AnalogTimeSeries> load(CSVAnalogLoaderOptions const & options);

/**
 * @struct CSVAnalogSaverOptions
 *
 * @brief Options for saving AnalogTimeSeries data to a CSV file.
 *
 * The CSV will typically have two columns: Time and Data.
 *
 * @var CSVAnalogSaverOptions::filename
 * The name of the file to save the data to (e.g., "analog_data.csv").
 *
 * @var CSVAnalogSaverOptions::parent_dir
 * The directory where the file will be saved. Defaults to ".".
 *
 * @var CSVAnalogSaverOptions::delimiter
 * The delimiter to use between columns. Defaults to ",".
 *
 * @var CSVAnalogSaverOptions::line_delim
 * The line delimiter to use. Defaults to "\n".
 *
 * @var CSVAnalogSaverOptions::save_header
 * Whether to save a header row. Defaults to true.
 *
 * @var CSVAnalogSaverOptions::header
 * The header string to use if save_header is true. Defaults to "Time,Data".
 *
 * @var CSVAnalogSaverOptions::precision
 * The number of decimal places for floating point data values. Defaults to 2.
 */
struct CSVAnalogSaverOptions {
    std::string filename = "analog_output.csv";
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "Time,Data";
    int precision = 2;
};

/**
 * @brief Save AnalogTimeSeries to a CSV file.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param analog_data Non-null pointer to the AnalogTimeSeries to save.
 * @param opts        Saver options (directory, filename, delimiters, header, precision).
 * @return true on success, false on I/O error.
 *
 * @pre analog_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(AnalogTimeSeries const * analog_data,
                               CSVAnalogSaverOptions const & opts);

#endif// ANALOG_TIME_SERIES_CSV_HPP
