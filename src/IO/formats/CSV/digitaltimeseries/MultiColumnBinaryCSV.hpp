/**
 * @file MultiColumnBinaryCSV.hpp
 * @brief Options and loaders for multi-column binary-state CSV files (DigitalIntervalSeries and TimeFrame).
 */
#ifndef MULTI_COLUMN_BINARY_CSV_HPP
#define MULTI_COLUMN_BINARY_CSV_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/FieldTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <memory>
#include <string>
#include <vector>

class DigitalIntervalSeries;
class TimeFrame;

/**
 * @brief Path-free format options for loading DigitalIntervalSeries from multi-column binary-state CSV files.
 *
 * Handles files with preamble header lines, a column header row, a time column,
 * and one or more binary (0/1) data columns converted into on/off intervals.
 */
struct MultiColumnBinaryCSVLoadFormat {
    parameter_schema::NonNegativeInt header_lines_to_skip{5};///< Lines to skip before column headers
    parameter_schema::NonNegativeInt time_column{0};         ///< 0-based column index for time values
    parameter_schema::NonNegativeInt data_column{1};         ///< 0-based column index for binary data
    bool all_columns = false;                                ///< Load every non-time column as its own interval series
    parameter_schema::ColumnDelimiter delimiter{"\t"};       ///< Delimiter between columns
    parameter_schema::NonNegativeDouble sampling_rate{0.0};  ///< Sampling rate in Hz (0 uses row indices)
    double binary_threshold = 0.5;                           ///< Values >= threshold are treated as on
};

/**
 * @brief Path-free format options for loading TimeFrame from multi-column binary-state CSV files.
 */
struct MultiColumnBinaryCSVTimeFrameFormat {
    parameter_schema::NonNegativeInt header_lines_to_skip{5};///< Lines to skip before column headers
    parameter_schema::NonNegativeInt time_column{0};         ///< 0-based column index for time values
    parameter_schema::ColumnDelimiter delimiter{"\t"};       ///< Delimiter between columns
    parameter_schema::NonNegativeDouble sampling_rate{1.0};  ///< Sampling rate in Hz
};

/**
 * @brief Load digital interval series from a multi-column binary CSV file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalIntervalSeries> load(
        std::string const & filepath,
        MultiColumnBinaryCSVLoadFormat const & format = {});

/**
 * @brief Load TimeFrame from a multi-column binary CSV file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<TimeFrame> load(
        std::string const & filepath,
        MultiColumnBinaryCSVTimeFrameFormat const & format = {});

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
