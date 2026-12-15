/**
 * @file FilenameTimeFrameLoader.cpp
 * @brief Implementation of FilenameTimeFrameLoader.
 */
#include "FilenameTimeFrameLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "Filename_Time_Frame_Schema.hpp"

#include "CoreUtilities/json_reflection.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <regex>

namespace {

FilenameTimeFrameMode toCoreMode(FilenameTimeFrameFormatMode mode) noexcept {
    switch (mode) {
        case FilenameTimeFrameFormatMode::found_values:
            return FilenameTimeFrameMode::FOUND_VALUES;
        case FilenameTimeFrameFormatMode::zero_to_max:
            return FilenameTimeFrameMode::ZERO_TO_MAX;
        case FilenameTimeFrameFormatMode::min_to_max:
            return FilenameTimeFrameMode::MIN_TO_MAX;
    }
    return FilenameTimeFrameMode::FOUND_VALUES;
}

}// namespace

LoadResult FilenameTimeFrameLoader::load(std::string const & filepath,
                                         DM_DataType dataType,
                                         nlohmann::json const & config) const {
    if (dataType != DM_DataType::Time) {
        return {"FilenameTimeFrameLoader only supports DM_DataType::Time"};
    }

    if (filepath.empty() || !std::filesystem::is_directory(filepath)) {
        return {"FilenameTimeFrameLoader requires an existing directory path: " + filepath};
    }

    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = Neuralyzer::Reflection::parseJson<FilenameTimeFrameLoadFormat>(obj);
        if (!fmt_result) {
            return {"FilenameTimeFrameLoader parsing failed: " +
                    std::string(fmt_result.error().what())};
        }

        auto const & fmt = fmt_result.value();
        if (auto err = parameter_schema::detail::validateFields(fmt)) {
            return {"FilenameTimeFrameLoader validation failed: " + *err};
        }
        if (fmt.regex_pattern.empty()) {
            return {"FilenameTimeFrameLoader requires a non-empty 'regex_pattern'"};
        }

        FilenameTimeFrameOptions opts;
        opts.folder_path = filepath;
        opts.file_extension = fmt.file_extension;
        opts.regex_pattern = fmt.regex_pattern;
        opts.mode = toCoreMode(fmt.mode);
        opts.sort_ascending = fmt.sort_ascending;

        auto timeframe = createTimeFrameFromFilenames(opts);
        if (!timeframe) {
            return {"Failed to create TimeFrame from filenames in: " + filepath};
        }

        std::cout << "FilenameTimeFrameLoader: Created TimeFrame with "
                  << timeframe->getTotalFrameCount() << " frames from " << filepath << std::endl;
        return {std::move(timeframe)};

    } catch (std::exception const & e) {
        return {"FilenameTimeFrameLoader failed: " + std::string(e.what())};
    }
}

LoadResult FilenameTimeFrameLoader::save(std::string const & /*filepath*/,
                                         DM_DataType /*dataType*/,
                                         nlohmann::json const & /*config*/,
                                         void const * /*data*/) const {
    return {"FilenameTimeFrameLoader does not support saving"};
}

bool FilenameTimeFrameLoader::supportsFormat(std::string const & format,
                                             DM_DataType dataType) const {
    return format == "filename" && dataType == DM_DataType::Time;
}

std::string FilenameTimeFrameLoader::getLoaderName() const {
    return "FilenameTimeFrameLoader";
}

std::vector<LoaderInfo> FilenameTimeFrameLoader::getLoaderInfo() const {
    return {
            {.format = "filename",
             .data_type = DM_DataType::Time,
             .description = "TimeFrame extracted from image filenames via regex",
             .supports_batch = false,
             .schema = getFilenameTimeFrameLoaderSchema(),
             .file_filter = {},
             .is_directory = true},
    };
}

std::optional<std::string> FilenameTimeFrameLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return io::validateLoadConfig<FilenameTimeFrameLoadFormat>(
            *this, format, dataType, config, "FilenameTimeFrameLoader",
            [](FilenameTimeFrameLoadFormat const & fmt) -> std::optional<std::string> {
                if (fmt.regex_pattern.empty()) {
                    return "FilenameTimeFrameLoader requires a non-empty 'regex_pattern'";
                }
                try {
                    std::regex const compiled(fmt.regex_pattern);
                    (void) compiled;
                } catch (std::regex_error const & e) {
                    return "FilenameTimeFrameLoader invalid 'regex_pattern': " + std::string(e.what());
                }
                return std::nullopt;
            });
}
