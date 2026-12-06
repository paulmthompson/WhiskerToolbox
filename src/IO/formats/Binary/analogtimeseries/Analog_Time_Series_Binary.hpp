/**
 * @file Analog_Time_Series_Binary.hpp
 * @brief Binary loader options and functions for AnalogTimeSeries data.
 */
#ifndef ANALOG_TIME_SERIES_LOADER_HPP
#define ANALOG_TIME_SERIES_LOADER_HPP

#include "datamanagerio_export.h"

#include "IO/core/LoaderOptionsConcepts.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class AnalogTimeSeries;
class TensorData;

/**
 * @brief Supported on-disk sample encodings for binary AnalogTimeSeries files.
 */
enum class BinaryAnalogDataType {
    int8,
    int16,
    uint16,
    float32,
    float64,
};

/**
 * @brief Path-free format options for loading AnalogTimeSeries data from binary files.
 */
struct BinaryAnalogLoadFormat {
    parameter_schema::NonNegativeInt header_size{0};                    ///< Header bytes to skip
    parameter_schema::PositiveInt num_channels{1};                      ///< Number of interleaved channels
    bool use_memory_mapped = false;                                     ///< Use memory-mapped I/O for large files
    std::size_t offset = 0;                                             ///< Starting sample index in interleaved stream
    parameter_schema::PositiveInt stride{1};                            ///< Sample stride per channel (>= 1)
    BinaryAnalogDataType binary_data_type = BinaryAnalogDataType::int16;///< Sample encoding on disk
    float scale_factor = 1.0f;                                          ///< Multiplicative scale factor (mmap path)
    float offset_value = 0.0f;                                          ///< Additive offset after scaling (mmap path)
    std::size_t num_samples = 0;                                        ///< Max samples per channel; 0 = all (mmap path)
    bool use_tensor_backed = false;                                     ///< Shared TensorData matrix when num_channels > 1
};

/**
 * @brief Result of tensor-backed binary loading
 *
 * When use_tensor_backed is true and num_channels > 1, the loader produces
 * a TensorData that owns the multi-channel data and per-channel
 * AnalogTimeSeries views backed by TensorColumnAnalogStorage (zero-copy).
 */
struct BinaryAnalogLoadResult {
    std::shared_ptr<TensorData> tensor;                     ///< Memory owner (null when not tensor-backed)
    std::vector<std::shared_ptr<AnalogTimeSeries>> channels;///< Per-channel series (views when tensor != null)
};

/**
 * @brief Load AnalogTimeSeries channels from a binary file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::vector<std::shared_ptr<AnalogTimeSeries>> load(
        std::string const & filepath,
        BinaryAnalogLoadFormat const & format = {});

/**
 * @brief Load binary analog data with optional tensor-backed storage using path-free format options.
 */
DATAMANAGERIO_EXPORT BinaryAnalogLoadResult loadTensorBacked(
        std::string const & filepath,
        BinaryAnalogLoadFormat const & format = {});

/**
 * @brief Legacy options struct for loading AnalogTimeSeries data from binary files (bundles filepath/parent_dir).
 */
struct BinaryAnalogLoaderOptions {
    std::string filepath;                  ///< Path to the binary file
    std::string parent_dir = ".";          ///< Base directory for relative filepaths
    int header_size = 0;                   ///< Header bytes to skip (>= 0)
    int num_channels = 1;                  ///< Number of interleaved channels (>= 1)
    bool use_memory_mapped = false;        ///< Use memory-mapped I/O for large files
    std::size_t offset = 0;                ///< Starting sample index in interleaved stream
    std::size_t stride = 1;                ///< Sample stride per channel (>= 1)
    std::string binary_data_type = "int16";///< Sample encoding: int8, int16, uint16, float32, float64
    float scale_factor = 1.0f;             ///< Multiplicative scale factor (mmap path)
    float offset_value = 0.0f;             ///< Additive offset after scaling (mmap path)
    std::size_t num_samples = 0;           ///< Max samples per channel; 0 = all (mmap path)
    bool use_tensor_backed = false;        ///< Use shared TensorData matrix when num_channels > 1
};

// Compile-time validation that BinaryAnalogLoaderOptions conforms to loader requirements
static_assert(Neuralyzer::ValidLoaderOptions<BinaryAnalogLoaderOptions>,
              "BinaryAnalogLoaderOptions must have 'filepath' field and must not have 'data_type' or 'name' fields");

/**
 * @brief Validate range and enum constraints on BinaryAnalogLoaderOptions.
 */
DATAMANAGERIO_EXPORT std::optional<std::string> validate(BinaryAnalogLoaderOptions const & opts);

DATAMANAGERIO_EXPORT std::vector<std::shared_ptr<AnalogTimeSeries>> load(BinaryAnalogLoaderOptions const & opts);

DATAMANAGERIO_EXPORT BinaryAnalogLoadResult loadTensorBacked(BinaryAnalogLoaderOptions const & opts);

#endif// ANALOG_TIME_SERIES_LOADER_HPP
