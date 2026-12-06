/**
 * @file Point_Data_CSV.hpp
 * @brief CSV and DeepLabCut (DLC) loader/saver options and functions for PointData.
 */
#ifndef POINT_DATA_CSV_HPP
#define POINT_DATA_CSV_HPP

#include "datamanagerio_export.h"

#include "CoreGeometry/points.hpp"
#include "IO/core/LoaderOptionsConcepts.hpp"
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
    std::optional<parameter_schema::PositiveInt> height;          ///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width;           ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Load PointData from a CSV file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::map<TimeFrameIndex, Point2D<float>> load(
        std::string const & filepath,
        CSVPointLoadFormat const & format = {});

/**
 * @brief Save PointData to a CSV file using path-free format options.
 * @pre point_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               PointData const * point_data,
                               CSVPointSaveFormat const & format = {});

/**
 * @brief Load DeepLabCut CSV multi-bodypart point data using path-free format options.
 */
DATAMANAGERIO_EXPORT std::map<std::string, std::vector<std::pair<TimeFrameIndex, Point2D<float>>>>
load_dlc_csv(std::string const & filepath, DLCPointLoadFormat const & format = {});

/**
 * @struct CSVPointLoaderOptions
 *
 * @brief Legacy options struct for loading point data from CSV files (bundles filepath).
 */
struct CSVPointLoaderOptions {
    std::string filepath;                        ///< Path to the CSV file (required)
    int frame_column = 0;                        ///< 0-based column index for frame number (>= 0)
    int x_column = 1;                            ///< 0-based column index for x coordinate (>= 0)
    int y_column = 2;                            ///< 0-based column index for y coordinate (>= 0)
    std::string column_delim = " ";              ///< Column separator (first character used)
    NaNHandling nan_handling = NaNHandling::Skip;///< How to handle NaN coordinate rows
    std::optional<int> height;                   ///< Optional image height in pixels (>= 1)
    std::optional<int> width;                    ///< Optional image width in pixels (>= 1)
};

// Compile-time validation that CSVPointLoaderOptions conforms to loader requirements
static_assert(Neuralyzer::ValidLoaderOptions<CSVPointLoaderOptions>,
              "CSVPointLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate constraints on CSVPointLoaderOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(CSVPointLoaderOptions const & opts);

DATAMANAGERIO_EXPORT std::map<TimeFrameIndex, Point2D<float>> load(CSVPointLoaderOptions const & opts);

/**
 * @struct CSVPointSaverOptions
 *
 * @brief Options for saving points to a CSV file.
 */
struct CSVPointSaverOptions {
    std::string filename;
    std::string parent_dir = ".";
    std::string delimiter = ",";
    std::string line_delim = "\n";
    bool save_header = true;
    std::string header = "frame,x,y";
    NaNHandling nan_handling = NaNHandling::Skip;
};

/**
 * @brief Save PointData to a CSV file.
 *
 * Uses atomic writes: data is written to a temporary file and then
 * renamed over the target to prevent corruption on crash.
 *
 * @param point_data Non-null pointer to the PointData to save.
 * @param opts       Saver options (directory, filename, delimiters, header).
 * @return true on success, false on I/O error.
 *
 * @pre point_data must not be null.
 */
DATAMANAGERIO_EXPORT bool save(PointData const * point_data, CSVPointSaverOptions const & opts);

std::map<std::string, std::map<TimeFrameIndex, Point2D<float>>> load_multiple_points_from_csv(std::string const & filename, int frame_column);

/**
 * @struct DLCPointLoaderOptions
 *
 * @brief Plain options struct for loading DLC (DeepLabCut) format CSV files.
 *
 * @note This struct conforms to ValidLoaderOptions concept.
 */
struct DLCPointLoaderOptions {
    std::string filepath;             ///< Path to the DLC CSV file (required)
    int frame_column = 0;             ///< 0-based column index for frame number (>= 0)
    float likelihood_threshold = 0.0f;///< Minimum likelihood to keep a sample (>= 0.0)
    std::optional<int> height;        ///< Optional image height in pixels (>= 1)
    std::optional<int> width;         ///< Optional image width in pixels (>= 1)
};

// Compile-time validation that DLCPointLoaderOptions conforms to loader requirements
static_assert(Neuralyzer::ValidLoaderOptions<DLCPointLoaderOptions>,
              "DLCPointLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate constraints on DLCPointLoaderOptions.
 * @return Error message if invalid, or std::nullopt if valid.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(DLCPointLoaderOptions const & opts);

DATAMANAGERIO_EXPORT std::map<std::string, std::vector<std::pair<TimeFrameIndex, Point2D<float>>>> load_dlc_csv(DLCPointLoaderOptions const & opts);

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
DATAMANAGERIO_EXPORT std::map<std::string, std::shared_ptr<PointData>> load_multiple_PointData_from_dlc(std::string const & file_path, nlohmann::basic_json<> const & item);

#endif// POINT_DATA_CSV_HPP
