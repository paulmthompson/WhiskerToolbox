/**
 * @file Point_Data_CSV.hpp
 * @brief CSV and DeepLabCut (DLC) loader/saver options and functions for PointData.
 */
#ifndef POINT_DATA_CSV_HPP
#define POINT_DATA_CSV_HPP

#include "CoreGeometry/points.hpp"
#include "ParameterSchema/FieldTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <nlohmann/json_fwd.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PointData;

/**
 * @enum NaNHandling
 * @brief Controls how NaN coordinate values are treated during CSV load and save operations.
 */
enum class NaNHandling {
    Skip,  ///< Skip rows where x or y is NaN (default)
    Include///< Preserve rows with NaN coordinates
};

/**
 * @brief Path-free format options for loading PointData from a CSV file.
 */
struct CSVPointLoadFormat {
    parameter_schema::NonNegativeInt frame_column{0};   ///< 0-based column index for frame number
    parameter_schema::NonNegativeInt x_column{1};       ///< 0-based column index for x coordinate
    parameter_schema::NonNegativeInt y_column{2};       ///< 0-based column index for y coordinate
    parameter_schema::ColumnDelimiter delimiter{" "};   ///< Column separator
    NaNHandling nan_handling = NaNHandling::Skip;       ///< How to handle NaN coordinate rows
    std::optional<parameter_schema::PositiveInt> height;///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width; ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Path-free format options for saving PointData to a CSV file.
 */
struct CSVPointSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};///< Delimiter between frame, x, and y columns
    parameter_schema::LineDelimiter line_delim{"\n"};///< Line ending delimiter
    bool has_header = true;                          ///< Whether to write a header row as the first line
    std::string header = "frame,x,y";                ///< Header text to write when has_header is true
    NaNHandling nan_handling = NaNHandling::Skip;    ///< How to handle NaN coordinate rows
};

/**
 * @brief Path-free format options for loading DLC (DeepLabCut) format CSV files.
 */
struct DLCPointLoadFormat {
    parameter_schema::NonNegativeInt frame_column{0};             ///< 0-based column index for frame number
    parameter_schema::NonNegativeFloat likelihood_threshold{0.0f};///< Minimum likelihood to keep a sample
    bool all_bodyparts = true;                                    ///< Load every bodypart in the file when bodypart is empty
    std::string bodypart;                                         ///< Specific bodypart name to load (empty loads all or first)
    std::optional<parameter_schema::PositiveInt> height;          ///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width;           ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Load PointData from a CSV file using path-free format options.
 * @perf_role IO::CSV::PointData::load
 * @perf_time NlgN
 * @perf_alloc linear_bytes max_allocs_per_elem=4.5
 */
std::map<TimeFrameIndex, Point2D<float>> load(
        std::string const & filepath,
        CSVPointLoadFormat const & format = {});

/**
 * @brief Save PointData to a CSV file using path-free format options.
 * @pre point_data must not be null.
 * @perf_role IO::CSV::PointData::save
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 */
bool save(std::string const & filepath,
          PointData const * point_data,
          CSVPointSaveFormat const & format = {});

/**
 * @brief Load DeepLabCut CSV multi-bodypart point data using path-free format options.
 */
std::map<std::string, std::vector<std::pair<TimeFrameIndex, Point2D<float>>>>
load_dlc_csv(std::string const & filepath, DLCPointLoadFormat const & format = {});

std::map<std::string, std::map<TimeFrameIndex, Point2D<float>>> load_multiple_points_from_csv(std::string const & filename, int frame_column);

/**
 * @brief Load multiple PointData objects from DLC CSV format
 *
 * Used for loading DeepLabCut multi-bodypart tracking data where each bodypart
 * becomes a separate PointData object. Parses JSON configuration to extract
 * DLC loader options, loads the CSV, and applies image size configuration.
 *
 * @param file_path Path to the DLC CSV file
 * @param item JSON configuration with DLC-specific options
 * @return Map of bodypart name to PointData
 */
std::map<std::string, std::shared_ptr<PointData>> load_multiple_PointData_from_dlc(std::string const & file_path, nlohmann::basic_json<> const & item);

#endif// POINT_DATA_CSV_HPP
