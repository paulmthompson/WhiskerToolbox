#ifndef DIGITAL_EVENT_SERIES_CSV_HPP
#define DIGITAL_EVENT_SERIES_CSV_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <string>
#include <vector>

class DigitalEventSeries;

/**
 * @brief Path-free format options for loading DigitalEventSeries from a CSV file.
 *
 * The CSV can have a single column with event timestamps, or multiple columns
 * where one column contains timestamps and another contains identifiers.
 */
struct CSVEventLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Character separating columns
    bool has_header = false;                         ///< Whether the first row is a header line to skip
    parameter_schema::NonNegativeInt event_column{0};///< 0-based column index for event timestamps
    int identifier_column = -1;                      ///< 0-based column index for identifiers (-1 if none)
    std::string base_name = "events";                ///< Base name prefix for loaded series

    /// Scale factor applied to timestamps BEFORE conversion to integer.
    float scale = 1.0f;

    /// If true, divide by scale instead of multiplying.
    bool scale_divide = false;
};

/**
 * @brief Path-free format options for loading DigitalEventSeries from a directory of CSV or TXT files.
 *
 * Each matching file produces one DigitalEventSeries (single timestamp column per file).
 * Files are processed in alphabetical order by filename for deterministic output.
 */
struct CSVEventMultiFileLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Character separating columns within each file
    bool has_header = false;                         ///< Whether each file's first row is a header line to skip
    parameter_schema::NonNegativeInt event_column{0};///< 0-based column index for event timestamps
    std::string base_name = "events";                ///< Prefix used in loader log messages for each series
    float scale = 1.0f;                              ///< Factor applied to timestamps before integer conversion
    bool scale_divide = false;                       ///< If true, divide by scale instead of multiplying
    std::string file_pattern;                        ///< Optional glob pattern (e.g. "*.txt"); empty loads .csv/.txt
};

/**
 * @brief One DigitalEventSeries loaded from a single file in a multi-file directory load.
 */
struct CSVEventMultiFileLoadEntry {
    std::string file_stem;
    std::shared_ptr<DigitalEventSeries> series;
};

/**
 * @brief Path-free format options for saving DigitalEventSeries data to a CSV file.
 */
struct CSVEventSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Delimiter between columns (if multiple columns)
    parameter_schema::LineDelimiter line_delim{"\n"};///< Line ending delimiter
    bool has_header = true;                          ///< Whether to write a header row as the first line
    std::string header = "Event";                    ///< Header text to write when has_header is true
    parameter_schema::BoundedInt<0, 15> precision{3};///< Number of decimal places for floating-point numbers
};

/**
 * @brief Load digital event series data from a CSV file using path-free format options.
 *
 * @param filepath Path to the CSV file
 * @param format   Format options (delimiter, header, columns, scaling)
 * @return Vector of shared pointers to DigitalEventSeries objects (one per unique identifier, or one total)
 */
DATAMANAGERIO_EXPORT std::vector<std::shared_ptr<DigitalEventSeries>> load(
        std::string const & filepath,
        CSVEventLoadFormat const & format = {});

/**
 * @brief Load digital event series from a directory of CSV or TXT files using path-free format options.
 *
 * @param parent_dir Directory containing event timestamp files
 * @param format     Format options for multi-file loading
 * @return One entry per matched file in alphabetical filename order, with file stem metadata
 */
DATAMANAGERIO_EXPORT std::vector<CSVEventMultiFileLoadEntry> load(
        std::string const & parent_dir,
        CSVEventMultiFileLoadFormat const & format = {});

/**
 * @brief Save DigitalEventSeries to a CSV file using path-free format options.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param filepath   Destination CSV file path.
 * @param event_data Non-null pointer to the DigitalEventSeries to save (non-owning, caller retains ownership).
 * @param format     Format options (delimiters, header, precision).
 * @return true on success, false on I/O error.
 *
 * @pre event_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               DigitalEventSeries const * event_data,
                               CSVEventSaveFormat const & format = {});

/**
 * @struct CSVEventLoaderOptions
 *
 * @brief Legacy options for loading DigitalEventSeries data from a CSV file (bundles filepath).
 */
struct CSVEventLoaderOptions {
    std::string filepath;
    std::string delimiter = ",";
    bool has_header = false;
    int event_column = 0;
    int identifier_column = -1;// -1 means no identifier column
    std::string base_name = "events";
    float scale = 1.0f;
    bool scale_divide = false;
};

/**
 * @struct CSVEventMultiFileLoaderOptions
 *
 * @brief Legacy options for loading DigitalEventSeries from a directory (bundles parent_dir).
 */
struct CSVEventMultiFileLoaderOptions {
    std::string parent_dir;
    std::string delimiter = ",";
    bool has_header = false;
    int event_column = 0;
    std::string base_name = "events";
    float scale = 1.0f;
    bool scale_divide = false;
    std::string file_pattern;
};

/**
 * @struct CSVEventSaverOptions
 *
 * @brief Legacy options for saving DigitalEventSeries data to a CSV file (bundles filename/parent_dir).
 */
struct CSVEventSaverOptions {
    std::string filename = "events_output.csv";
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "Event";
    int precision = 3;
};

/**
 * @brief Load digital event series data from CSV (legacy adapter forwarding to load(filepath, CSVEventLoadFormat))
 */
DATAMANAGERIO_EXPORT std::vector<std::shared_ptr<DigitalEventSeries>> load(CSVEventLoaderOptions const & options);

/**
 * @brief Load digital event series from a directory (legacy adapter forwarding to load(parent_dir, CSVEventMultiFileLoadFormat))
 */
DATAMANAGERIO_EXPORT std::vector<CSVEventMultiFileLoadEntry> load(
        CSVEventMultiFileLoaderOptions const & options);

/**
 * @brief Save DigitalEventSeries to a CSV file (legacy adapter forwarding to save(filepath, event_data, CSVEventSaveFormat))
 * @pre event_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(DigitalEventSeries const * event_data,
                               CSVEventSaverOptions const & opts);

#endif// DIGITAL_EVENT_SERIES_CSV_HPP
