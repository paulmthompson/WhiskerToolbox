#include "CapnProtoLoader.hpp"
#include "Lines/Line_Data.hpp"
#include "linedata/Line_Data_Binary.hpp"

#include <iostream>
#include <nlohmann/json.hpp>

CapnProtoLoader::CapnProtoLoader() {
    // Register supported data types
    _supported_types.insert(DM_DataType::Line);
}

std::string CapnProtoLoader::getFormatId() const {
    return "capnp";
}

bool CapnProtoLoader::supportsDataType(DM_DataType data_type) const {
    return _supported_types.find(data_type) != _supported_types.end();
}

LoadResult CapnProtoLoader::loadData(
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & config) const {
    switch (data_type) {
        case DM_DataType::Line:
            return loadLineData(file_path, config);

        default:
            return {"CapnProto loader does not support data type: " +
                    std::to_string(static_cast<int>(data_type))};
    }
}

LoadResult CapnProtoLoader::loadLineData(std::string const & file_path, nlohmann::json const & config) const {
    try {
        // Use existing CapnProto loading functionality
        CapnProtoLineFormat const fmt;
        auto line_data = ::load(file_path, fmt);
        if (!line_data) {
            return LoadResult("Failed to load CapnProto LineData from: " + file_path);
        }

        // Apply image size override from config if specified
        if (config.contains("image_width") && config.contains("image_height")) {
            int const width = config["image_width"];
            int const height = config["image_height"];
            line_data->setImageSize(ImageSize{.width = width, .height = height});
        }

        return LoadResult(std::move(line_data));

    } catch (std::exception const & e) {
        return {"CapnProto loading error: " + std::string(e.what())};
    }
}

// Note: CapnProto registration is now handled by the LoaderRegistration system
// The CapnProtoFormatLoader wraps this class for the new registry system
