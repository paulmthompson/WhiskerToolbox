#ifndef DIGITAL_INTERVAL_SERIES_CSV_HPP
#define DIGITAL_INTERVAL_SERIES_CSV_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/FieldTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <string>
#include <vector>

class DigitalIntervalSeries;

DATAMANAGERIO_EXPORT std::vector<TimeFrameInterval> load_digital_series_from_csv(std::string const & filename, char delimiter = ' ');

/**
 * @brief Path-free format options for loading DigitalIntervalSeries from a CSV file.
 *
 * The CSV should have at least two columns: start and end indices for each interval.
 */
struct CSVIntervalLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Character separating columns
    bool has_header = false;                         ///< Whether the first row is a header line to skip
    parameter_schema::NonNegativeInt start_column{0};///< 0-based column index for interval start values
    parameter_schema::NonNegativeInt end_column{1};  ///< 0-based column index for interval end values
};

/**
 * @brief Path-free format options for saving DigitalIntervalSeries to a CSV file.
 */
struct CSVIntervalSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Delimiter between start and end columns
    parameter_schema::LineDelimiter line_delim{"\n"};///< Line ending delimiter
    bool has_header = true;                          ///< Whether to write a header row as the first line
    std::string header = "Start,End";                ///< Header text to write when has_header is true
};

/**
 * @brief Load digital interval series data from a CSV file using path-free format options.
 *
 * @param filepath Path to the CSV file
 * @param format   Format options (delimiter, header, start/end columns)
 * @return Vector of TimeFrameInterval objects loaded from the CSV file
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameInterval> load(
        std::string const & filepath,
        CSVIntervalLoadFormat const & format = {});

/**
 * @brief Save DigitalIntervalSeries to a CSV file using path-free format options.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param filepath      Destination CSV file path.
 * @param interval_data Non-null pointer to the DigitalIntervalSeries to save (non-owning, caller retains ownership).
 * @param format        Format options (delimiters, header).
 * @return true on success, false on I/O error.
 *
 * @pre interval_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               DigitalIntervalSeries const * interval_data,
                               CSVIntervalSaveFormat const & format = {});

/**
 * @struct CSVIntervalLoaderOptions
 *
 * @brief Legacy options for loading DigitalIntervalSeries data from a CSV file (bundles filepath).
 */
struct CSVIntervalLoaderOptions {
    std::string filepath;
    std::string delimiter = ",";
    bool has_header = false;
    int start_column = 0;
    int end_column = 1;
};

/**
 * @brief Load digital interval series data from CSV (legacy adapter forwarding to load(filepath, CSVIntervalLoadFormat))
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameInterval> load(CSVIntervalLoaderOptions const & options);

/**
 * @struct CSVIntervalSaverOptions
 *
 * @brief Legacy options for saving DigitalIntervalSeries data to a CSV file (bundles filename/parent_dir).
 */
struct CSVIntervalSaverOptions {
    std::string filename = "intervals_output.csv";
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "Start,End";
};

/**
 * @brief Save DigitalIntervalSeries to a CSV file (legacy adapter forwarding to save(filepath, interval_data, CSVIntervalSaveFormat))
 * @pre interval_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(DigitalIntervalSeries const * interval_data,
                               CSVIntervalSaverOptions const & opts);

#endif// DIGITAL_INTERVAL_SERIES_CSV_HPP
