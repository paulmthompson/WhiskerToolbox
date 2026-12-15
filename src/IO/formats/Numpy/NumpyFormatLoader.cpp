#include "NumpyFormatLoader.hpp"

#include "../../core/FormatConfigValidation.hpp"
#include "NumpyLoader.hpp"
#include "Tensors/TensorData.hpp"
#include "tensordata/Tensor_Data_numpy.hpp"
#include "tensordata/Tensor_Data_numpy_Schema.hpp"

#include <iostream>
#include <nlohmann/json.hpp>

LoadResult NumpyFormatLoader::load(std::string const & filepath,
                                   DM_DataType dataType,
                                   nlohmann::json const & config) const {
    switch (dataType) {
        case DM_DataType::Tensor:
            return loadTensorDataNumpy(filepath, config);

        default:
            return LoadResult("Numpy loader does not support data type: " +
                              std::to_string(static_cast<int>(dataType)));
    }
}

LoadResult NumpyFormatLoader::save(std::string const & filepath,
                                   DM_DataType dataType,
                                   nlohmann::json const & /*config*/,
                                   void const * data) const {
    if (dataType != DM_DataType::Tensor) {
        return LoadResult("Numpy loader only supports saving TensorData");
    }
    if (data == nullptr) {
        return LoadResult("Numpy save failed: data pointer is null");
    }

    try {
        auto const * tensor = static_cast<TensorData const *>(data);

        if (!::save(filepath, tensor, NpyTensorSaveFormat{})) {
            return LoadResult("Numpy TensorData save failed");
        }

        LoadResult result;
        result.success = true;
        return result;
    } catch (std::exception const & e) {
        return LoadResult("Numpy TensorData saving failed: " + std::string(e.what()));
    }
}

bool NumpyFormatLoader::supportsFormat(std::string const & format, DM_DataType dataType) const {
    // Support numpy format for TensorData
    if (format == "numpy" && dataType == DM_DataType::Tensor) {
        return true;
    }

    return false;
}

std::vector<LoaderInfo> NumpyFormatLoader::getLoaderInfo() const {
    return {
            {.format = "numpy",
             .data_type = DM_DataType::Tensor,
             .description = "Numpy (.npy) tensor data",
             .supports_batch = false,
             .schema = getNpyTensorLoaderSchema(),
             .file_filter = "NumPy Files (*.npy);;All Files (*)",
             .is_directory = false},
    };
}

std::vector<SaverInfo> NumpyFormatLoader::getSaverInfo() const {
    return {
            {.format = "numpy",
             .data_type = DM_DataType::Tensor,
             .description = "Numpy (.npy) tensor data",
             .schema = getNpyTensorSaverSchema(),
             .file_filter = "NumPy Files (*.npy);;All Files (*)",
             .is_directory = false},
    };
}

std::string NumpyFormatLoader::getLoaderName() const {
    return "NumpyFormatLoader";
}

std::optional<std::string> NumpyFormatLoader::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return io::validateLoadConfig<NpyTensorLoadFormat>(
            *this, format, dataType, config, "Numpy TensorData config");
}

std::optional<std::string> NumpyFormatLoader::validateSaveConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    return io::validateSaveConfig<NpyTensorSaveFormat>(
            *this, format, dataType, config, "Numpy TensorData save config");
}

LoadResult NumpyFormatLoader::loadTensorDataNumpy(std::string const & filepath,
                                                  nlohmann::json const & config) const {
    try {
        NumpyLoader numpy_loader;
        return numpy_loader.loadData(filepath, DM_DataType::Tensor, config);

    } catch (std::exception const & e) {
        return LoadResult("Numpy TensorData loading failed: " + std::string(e.what()));
    }
}
