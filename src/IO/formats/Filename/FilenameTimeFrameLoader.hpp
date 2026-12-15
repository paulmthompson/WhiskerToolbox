/**
 * @file FilenameTimeFrameLoader.hpp
 * @brief Path-free format options and IFormatLoader for extracting a TimeFrame from directory filenames.
 */
#ifndef FILENAME_TIME_FRAME_LOADER_HPP
#define FILENAME_TIME_FRAME_LOADER_HPP

#include "IO/core/IFormatLoader.hpp"

#include <string>

/**
 * @brief Mode for constructing a TimeFrame from numerical values extracted from filenames.
 */
enum class FilenameTimeFrameFormatMode {
    found_values,///< Use only values found in filenames (sparse)
    zero_to_max, ///< Dense range [0, max_found]
    min_to_max,  ///< Dense range [min_found, max_found]
};

/**
 * @brief Path-free format options for extracting a TimeFrame from image filenames in a directory.
 */
struct FilenameTimeFrameLoadFormat {
    std::string file_extension;                                                  ///< Optional extension filter (e.g. ".jpg", ".png")
    std::string regex_pattern = R"((\d+))";                                      ///< Regex with 1 capture group for frame number
    FilenameTimeFrameFormatMode mode = FilenameTimeFrameFormatMode::found_values;///< TimeFrame construction mode
    bool sort_ascending = true;                                                  ///< Sort extracted values ascending
};

/**
 * @brief Format loader that extracts a TimeFrame from numerical tokens in directory filenames.
 */
class FilenameTimeFrameLoader final : public IFormatLoader {
public:
    FilenameTimeFrameLoader() = default;
    ~FilenameTimeFrameLoader() override = default;

    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    LoadResult save(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config,
                    void const * data) const override;

    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    std::string getLoaderName() const override;

    [[nodiscard]] std::vector<LoaderInfo> getLoaderInfo() const override;

    [[nodiscard]] std::optional<std::string> validateLoadConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;
};

#endif// FILENAME_TIME_FRAME_LOADER_HPP
