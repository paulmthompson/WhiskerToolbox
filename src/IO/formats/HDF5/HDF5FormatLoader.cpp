#include "HDF5FormatLoader.hpp"

#include "HDF5Loader.hpp"
#include "HDF5_Load_Formats_Schema.hpp"
#include "maskdata/Mask_Data_HDF5_Schema.hpp"

#include <iostream>
#include <nlohmann/json.hpp>

LoadResult HDF5FormatLoader::load(std::string const & filepath,
                                  DM_DataType dataType,
                                  nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Mask:
            return loadMaskDataHDF5(filepath, config);

        case DM_DataType::Line:
            return loadLineDataHDF5(filepath, config);

        case DM_DataType::DigitalEvent:
            return loadDigitalEventDataHDF5(filepath, config);

        case DM_DataType::DigitalInterval:
            return loadDigitalIntervalDataHDF5(filepath, config);

        case DM_DataType::Analog:
            return loadAnalogDataHDF5(filepath, config);

        case DM_DataType::Time:
            return loadIdentityTimeFrameHDF5(filepath, config);

        case DM_DataType::Media:
            return loadMediaDataHDF5(filepath, config);

        default:
            return LoadResult("HDF5 loader does not support data type: " + std::to_string(static_cast<int>(dataType)));
    }
}

bool HDF5FormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    if (format != "hdf5") {
        return false;
    }

    switch (dataType) {
        case DM_DataType::Mask:
        case DM_DataType::Line:
        case DM_DataType::DigitalEvent:
        case DM_DataType::DigitalInterval:
        case DM_DataType::Analog:
        case DM_DataType::Time:
        case DM_DataType::Media:
            return true;
        default:
            return false;
    }
}

std::vector<LoaderInfo> HDF5FormatLoader::getLoaderInfo() const {
    static std::string const kHdf5Filter = "HDF5 Files (*.h5 *.hdf5);;All Files (*)";
    return {
            {.format = "hdf5",
             .data_type = DM_DataType::Mask,
             .description = "HDF5 ragged mask data",
             .supports_batch = false,
             .schema = getHDF5MaskLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::Line,
             .description = "HDF5 ragged line data",
             .supports_batch = false,
             .schema = getHDF5LineLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::DigitalEvent,
             .description = "HDF5 digital event series (bit-packed or parallel arrays)",
             .supports_batch = false,
             .schema = getHDF5DigitalEventLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::DigitalInterval,
             .description = "HDF5 bit-packed digital interval series",
             .supports_batch = false,
             .schema = getHDF5DigitalIntervalLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::Analog,
             .description = "HDF5 analog time series",
             .supports_batch = false,
             .schema = getHDF5AnalogLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::Time,
             .description = "HDF5 identity TimeFrame from dataset shape",
             .supports_batch = false,
             .schema = getHDF5TimeFrameLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
            {.format = "hdf5",
             .data_type = DM_DataType::Media,
             .description = "HDF5 3D uint16 image stack (MediaData)",
             .supports_batch = false,
             .schema = getHDF5MediaLoaderSchema(),
             .file_filter = kHdf5Filter,
             .is_directory = false},
    };
}

std::string HDF5FormatLoader::getLoaderName() const {
    return "HDF5FormatLoader";
}

std::optional<std::string> HDF5FormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return HDF5Loader::validateLoadConfig(*this, format, dataType, config);
}

LoadResult HDF5FormatLoader::loadMaskDataHDF5(std::string const & filepath,
                                              nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::Mask, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 MaskData loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadLineDataHDF5(std::string const & filepath,
                                              nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::Line, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 LineData loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadDigitalEventDataHDF5(std::string const & filepath,
                                                      nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::DigitalEvent, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 DigitalEventSeries loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadDigitalIntervalDataHDF5(std::string const & filepath,
                                                         nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::DigitalInterval, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 DigitalIntervalSeries loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadIdentityTimeFrameHDF5(std::string const & filepath,
                                                       nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::Time, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 TimeFrame loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadAnalogDataHDF5(std::string const & filepath,
                                                nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::Analog, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 AnalogTimeSeries loading failed: " + std::string(e.what()));
    }
}

LoadResult HDF5FormatLoader::loadMediaDataHDF5(std::string const & filepath,
                                               nlohmann::json const & config) {
    try {
        HDF5Loader const hdf5_loader;
        return hdf5_loader.loadData(filepath, DM_DataType::Media, config);

    } catch (std::exception const & e) {
        return LoadResult("HDF5 MediaData loading failed: " + std::string(e.what()));
    }
}
