/**
 * @file Line_Data_CSV.hpp
 * @brief CSV loader/saver options and functions for LineData.
 */
#ifndef LINE_DATA_LOADER_HPP
#define LINE_DATA_LOADER_HPP

#include "datamanagerio_export.h"

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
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
 * @perf_role{IO::CSV::LineData::load}
 * @perf_contract{O(N) bytes, <= O(N log N) time}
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
 * @perf_role{IO::CSV::LineData::save}
 * @perf_contract{O(N) bytes, <= O(N log N) time}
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

void save_line_as_csv(Line2D const & line, std::string const & filename, int point_precision = 2);

std::vector<float> parse_string_to_float_vector(std::string_view str, std::string const & delimiter = ",");

std::vector<std::pair<TimeFrameIndex, Line2D>> load_line_csv(std::string const & filepath);

Line2D load_line_from_csv(std::string const & filename);

#endif// LINE_DATA_LOADER_HPP
