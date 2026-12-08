/**
 * @file Analog_Time_Series_CSV.hpp
 * @brief CSV loader/saver options and functions for AnalogTimeSeries data.
 */
#ifndef ANALOG_TIME_SERIES_CSV_HPP
#define ANALOG_TIME_SERIES_CSV_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <string>
#include <vector>

class AnalogTimeSeries;

/**
 * @brief Path-free format options for loading AnalogTimeSeries data from CSV files.
 */
struct CSVAnalogLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Column separator
    bool has_header = false;                         ///< Whether the first row is a header line to skip
    bool single_column_format = true;                ///< If true, read single data column and use row index as time
    parameter_schema::NonNegativeInt time_column{0}; ///< 0-based time column index when single_column_format is false
    parameter_schema::NonNegativeInt data_column{1}; ///< 0-based data column index when single_column_format is false
};

/**
 * @brief Path-free format options for saving AnalogTimeSeries data to a CSV file.
 */
struct CSVAnalogSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Delimiter between time and data columns
    parameter_schema::LineDelimiter line_delim{"\n"};///< Line ending delimiter
    bool has_header = true;                          ///< Whether to write a header row as the first line
    std::string header = "Time,Data";                ///< Header text to write when has_header is true
    parameter_schema::BoundedInt<0, 15> precision{2};///< Number of decimal places for floating-point values
};

/**
 * @brief Load analog time series data from CSV using path-free format options.
 *
 * @param filepath Path to the CSV file
 * @param format Format options (delimiter, header, column layout)
 * @return Shared pointer to AnalogTimeSeries object
 * @perf_role IO::CSV::AnalogTimeSeries::load
 * @perf_time NlgN
 * @perf_alloc linear_bytes max_allocs=200 max_bytes_per_elem=36
 */
DATAMANAGERIO_EXPORT std::shared_ptr<AnalogTimeSeries> load(std::string const & filepath,
                                                            CSVAnalogLoadFormat const & format = {});

/**
 * @brief Save AnalogTimeSeries to a CSV file using path-free format options.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param filepath    Destination CSV file path.
 * @param analog_data Non-null pointer to the AnalogTimeSeries to save (non-owning, caller retains ownership).
 * @param format      Format options (delimiters, header, precision).
 * @return true on success, false on I/O error.
 *
 * @pre analog_data must not be null.
 * @perf_role IO::CSV::AnalogTimeSeries::save
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               AnalogTimeSeries const * analog_data,
                               CSVAnalogSaveFormat const & format = {});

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

#endif// ANALOG_TIME_SERIES_CSV_HPP
