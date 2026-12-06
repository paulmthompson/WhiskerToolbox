#include "NumpyFormatLoader.hpp"

#include "NumpyLoader.hpp"
#include "tensordata/Tensor_Data_numpy_Schema.hpp"

#include <iostream>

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

std::string NumpyFormatLoader::getLoaderName() const {
    return "NumpyFormatLoader";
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
