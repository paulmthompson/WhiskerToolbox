/**
 * @file DataLoader.hpp
 * @brief Format-plugin loader interface, `LoadedDataVariant` payload type, and `LoadResult`.
 *
 * Defines the polymorphic `DataLoader` plugin contract used by format plugins to load
 * `DataObject` containers or `TimeFrame` clocks from disk into a uniform `LoadedDataVariant`
 * without coupling callers to concrete format libraries.
 *
 * @note Owns only the loader interface and result envelope; format registration lives in
 *       `LoaderRegistry` and session storage lives in `DataManager`.
 */
#ifndef DATAMANAGER_IO_DATALOADER_HPP
#define DATAMANAGER_IO_DATALOADER_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <nlohmann/json_fwd.hpp>

#include <memory>
#include <string>
#include <variant>

class LineData;
class PointData;
class MaskData;
class MediaData;
class AnalogTimeSeries;
class DigitalEventSeries;
class DigitalIntervalSeries;
class TensorData;
class TimeFrame;

/**
 * @brief Variant type for all possible data types that can be loaded
 */
using LoadedDataVariant = std::variant<
        std::shared_ptr<LineData>,
        std::shared_ptr<PointData>,
        std::shared_ptr<MaskData>,
        std::shared_ptr<MediaData>,
        std::shared_ptr<AnalogTimeSeries>,
        std::shared_ptr<DigitalEventSeries>,
        std::shared_ptr<DigitalIntervalSeries>,
        std::shared_ptr<TensorData>,
        std::shared_ptr<TimeFrame>>;

/**
 * @brief Result of a data loading operation
 */
struct LoadResult {
    bool success = false;
    std::string error_message;
    LoadedDataVariant data;
    std::string name;///< Optional name for batch loading (e.g., channel name, bodypart name)

    LoadResult() = default;
    LoadResult(LoadedDataVariant && loaded_data)
        : success(true),
          data(std::move(loaded_data)) {}
    LoadResult(LoadedDataVariant && loaded_data, std::string const & result_name)
        : success(true),
          data(std::move(loaded_data)),
          name(result_name) {}
    LoadResult(std::string const & error)
        : success(false),
          error_message(error) {}
};

/**
 * @brief Abstract base class for data loaders
 * 
 * Each format plugin (e.g., CapnProto, HDF5) should inherit from this
 * and implement loading for the data types it supports.
 */
class DataLoader {
public:
    virtual ~DataLoader() = default;

    /**
     * @brief Get the format identifier (e.g., "capnp", "hdf5", "binary")
     */
    virtual std::string getFormatId() const = 0;

    /**
     * @brief Check if this loader supports the given data type
     */
    virtual bool supportsDataType(DM_DataType data_type) const = 0;

    /**
     * @brief Load data from file
     * 
     * @param file_path Path to the data file
     * @param data_type The type of data to load
     * @param config JSON configuration from the loading config
     * @return LoadResult containing the loaded data or error information
     */
    virtual LoadResult loadData(
            std::string const & file_path,
            DM_DataType data_type,
            nlohmann::json const & config) const = 0;
};

#endif// DATAMANAGER_IO_DATALOADER_HPP
