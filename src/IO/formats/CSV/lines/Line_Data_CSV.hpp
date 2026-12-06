/**
 * @file Line_Data_CSV.hpp
 * @brief CSV loader/saver options and functions for LineData.
 */
#ifndef LINE_DATA_LOADER_HPP
#define LINE_DATA_LOADER_HPP

#include "datamanagerio_export.h"

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "IO/core/LoaderOptionsConcepts.hpp"
#include "ParameterSchema/FieldTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class LineData;

/**
 * @brief Path-free format options for loading 2D LineData from a single CSV file.
 */
struct CSVSingleFileLineLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};           ///< Delimiter between columns in each row
    parameter_schema::ColumnDelimiter coordinate_delimiter{","};///< Delimiter within X/Y coordinate lists
    bool has_header = true;                                     ///< Whether the first row is a header line
    std::string header_identifier = "Frame";                    ///< Expected frame-column identifier in header row
    std::optional<parameter_schema::PositiveInt> height;        ///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width;         ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Path-free format options for saving 2D LineData to a single CSV file.
 */
struct CSVSingleFileLineSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Delimiter between coordinate values within X/Y lists
    parameter_schema::LineDelimiter line_delim{"\n"};///< Line ending delimiter
    bool has_header = true;                          ///< Whether to write a header row as the first line
    std::string header = "Frame,X,Y";                ///< Header text to write when has_header is true
    parameter_schema::BoundedInt<0, 15> precision{1};///< Number of decimal places for coordinates
};

/**
 * @brief Path-free format options for loading 2D LineData from a directory of per-frame CSV files.
 */
struct CSVMultiFileLineLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};   ///< Delimiter between X and Y columns in each file
    parameter_schema::NonNegativeInt x_column{0};       ///< 0-based column index for X coordinates
    parameter_schema::NonNegativeInt y_column{1};       ///< 0-based column index for Y coordinates
    bool has_header = true;                             ///< Whether each file starts with a header row
    std::string file_pattern = "*.csv";                 ///< Glob pattern for files under the directory
    std::optional<parameter_schema::PositiveInt> height;///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width; ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Path-free format options for saving 2D LineData to a directory of per-frame CSV files.
 */
struct CSVMultiFileLineSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};       ///< Delimiter between X and Y columns
    parameter_schema::LineDelimiter line_delim{"\n"};       ///< Line ending delimiter
    bool has_header = true;                                 ///< Whether to include a header row in each file
    std::string header = "X,Y";                             ///< Header text when has_header is true
    parameter_schema::BoundedInt<0, 15> precision{1};       ///< Number of decimal places for coordinates
    parameter_schema::BoundedInt<1, 10> frame_id_padding{7};///< Zero-padding width for frame filenames
    bool overwrite_existing = false;                        ///< Overwrite existing files if true
};

/**
 * @brief Load LineData from a single CSV file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::vector<std::pair<TimeFrameIndex, Line2D>> load(
        std::string const & filepath,
        CSVSingleFileLineLoadFormat const & format = {});

/**
 * @brief Load LineData from a directory of per-frame CSV files using path-free format options.
 */
DATAMANAGERIO_EXPORT std::vector<std::pair<TimeFrameIndex, Line2D>> load(
        std::string const & parent_dir,
        CSVMultiFileLineLoadFormat const & format = {});

/**
 * @brief Save LineData to a single CSV file using path-free format options.
 * @pre line_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               LineData const * line_data,
                               CSVSingleFileLineSaveFormat const & format = {});

/**
 * @brief Save LineData to a directory of per-frame CSV files using path-free format options.
 * @pre line_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(std::string const & parent_dir,
                               LineData const * line_data,
                               CSVMultiFileLineSaveFormat const & format = {});

/**
 * @struct CSVSingleFileLineSaverOptions
 *
 * @brief Legacy options for saving 2D LineData into a single CSV file (bundles filename/parent_dir).
 */
struct CSVSingleFileLineSaverOptions {
    std::string filename;
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "Frame,X,Y";
    int precision = 1;
};

/**
 * @struct CSVMultiFileLineSaverOptions
 *
 * @brief Options for saving 2D LineData into multiple CSV files, one per timestamp.
 *
 * Each file contains X values in one column and Y values in another column.
 * Only the first line (index 0) at each timestamp is saved.
 * Filenames are zero-padded timestamps with .csv extension.
 */
struct CSVMultiFileLineSaverOptions {
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "X,Y";
    int precision = 1;
    int frame_id_padding = 7;
    bool overwrite_existing = false;
};

/**
 * @struct CSVMultiFileLineLoaderOptions
 *
 * @brief Plain options struct for loading 2D LineData from multiple CSV files, one per timestamp.
 *
 * Each CSV file should contain X values in one column and Y values in another column.
 * The filename (without extension) is parsed as the timestamp/frame number.
 * Files are expected to be in the format: NNNNNN.csv (zero-padded frame numbers).
 *
 * @note This struct uses parent_dir instead of filepath since it loads from a directory.
 */
struct CSVMultiFileLineLoaderOptions {
    std::string parent_dir;            ///< Directory containing CSV files (required)
    std::string delimiter = ",";       ///< Delimiter between X and Y columns
    int x_column = 0;                  ///< 0-based column index for X coordinates (>= 0)
    int y_column = 1;                  ///< 0-based column index for Y coordinates (>= 0)
    bool has_header = true;            ///< Whether each file starts with a header row
    std::string file_pattern = "*.csv";///< Glob pattern for files under parent_dir
    std::optional<int> height;         ///< Optional image height in pixels (>= 1)
    std::optional<int> width;          ///< Optional image width in pixels (>= 1)
};

/**
 * @struct CSVSingleFileLineLoaderOptions
 *
 * @brief Plain options struct for loading 2D LineData from a single CSV file containing all timestamps.
 *
 * The CSV file should have a format where the first column is the frame number,
 * followed by comma-separated X coordinates and comma-separated Y coordinates.
 * X and Y coordinate lists are typically enclosed in quotes.
 *
 * @note This struct conforms to ValidLoaderOptions concept.
 */
struct CSVSingleFileLineLoaderOptions {
    std::string filepath;                   ///< Path to the CSV file (required)
    std::string delimiter = ",";            ///< Delimiter between columns in each row
    std::string coordinate_delimiter = ","; ///< Delimiter within X/Y coordinate lists
    bool has_header = true;                 ///< Whether the first row is a header line
    std::string header_identifier = "Frame";///< Expected frame-column identifier in header row
    std::optional<int> height;              ///< Optional image height in pixels (>= 1)
    std::optional<int> width;               ///< Optional image width in pixels (>= 1)
};

// Compile-time validation that CSVSingleFileLineLoaderOptions conforms to loader requirements
static_assert(Neuralyzer::ValidLoaderOptions<CSVSingleFileLineLoaderOptions>,
              "CSVSingleFileLineLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate constraints on CSVMultiFileLineLoaderOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(CSVMultiFileLineLoaderOptions const & opts);

/**
 * @brief Validate constraints on CSVSingleFileLineLoaderOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(CSVSingleFileLineLoaderOptions const & opts);

void save_line_as_csv(Line2D const & line, std::string const & filename, int point_precision = 2);

/**
 * @brief Save LineData to a single CSV file.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param line_data Non-null pointer to the LineData to save.
 * @param opts      Saver options (directory, filename, delimiters, header, precision).
 * @return true on success, false on I/O error.
 *
 * @pre line_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(LineData const * line_data,
                               CSVSingleFileLineSaverOptions const & opts);

/**
 * @brief Save LineData to multiple CSV files, one per timestamp.
 *
 * Creates one CSV file per timestamp containing X and Y coordinates in separate columns.
 * Only saves the first line (index 0) at each timestamp.
 * Filenames are zero-padded frame numbers with .csv extension.
 * Each per-frame file is written atomically.
 *
 * @param line_data Non-null pointer to the LineData to save.
 * @param opts      Options controlling the save behavior.
 * @return true on success, false if any file write failed.
 *
 * @pre line_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(LineData const * line_data,
                               CSVMultiFileLineSaverOptions const & opts);

/**
 * @brief Load LineData from multiple CSV files, one per timestamp
 *
 * Loads CSV files from a directory where each file represents one timestamp.
 * The filename (without extension) is parsed as the frame number.
 * Each file should contain X and Y coordinates in separate columns.
 *
 * @param opts Options controlling the load behavior
 * @return Vector of (TimeFrameIndex, Line2D) entries
 */
DATAMANAGERIO_EXPORT std::vector<std::pair<TimeFrameIndex, Line2D>> load(CSVMultiFileLineLoaderOptions const & opts);

/**
 * @brief Load LineData from a single CSV file containing all timestamps
 *
 * Loads line data from a single CSV file where each row contains a frame number
 * followed by comma-separated X coordinates and comma-separated Y coordinates.
 *
 * @param opts Options controlling the load behavior
 * @return Vector of (TimeFrameIndex, Line2D) entries
 */
DATAMANAGERIO_EXPORT std::vector<std::pair<TimeFrameIndex, Line2D>> load(CSVSingleFileLineLoaderOptions const & opts);

std::vector<float> parse_string_to_float_vector(std::string_view str, std::string const & delimiter = ",");

std::vector<std::pair<TimeFrameIndex, Line2D>> load_line_csv(std::string const & filepath);

Line2D load_line_from_csv(std::string const & filename);

#endif// LINE_DATA_LOADER_HPP
