/**
 * @file HDF5_Load_Formats.hpp
 * @brief Path-free load format option structs for HDF5 Line, Digital, Analog, TimeFrame, and Media loaders.
 *
 * Defines `reflect-cpp`-serializable option structs used by `HDF5Loader`, `HDF5FormatLoader`,
 * and `ParameterSchema` extraction for schema-driven HDF5 import configuration and validation.
 *
 * @note Owns only path-free option value types; file I/O and HDF5 API calls live in `HDF5Loader.cpp`.
 */
#ifndef HDF5_LOAD_FORMATS_HPP
#define HDF5_LOAD_FORMATS_HPP

#include "ParameterSchema/FieldTypes.hpp"

#include <optional>
#include <string>
#include <string_view>

/**
 * @brief Triggering edge transition for bit-packed HDF5 digital signals.
 */
enum class HDF5TransitionType {
    rising,
    falling,
};

/**
 * @brief Supported TimeFrame layout modes for HDF5 datasets.
 */
enum class HDF5TimeLayout {
    identity,
};

/**
 * @brief Convert HDF5TransitionType to its canonical lowercase string ("rising" or "falling").
 */
[[nodiscard]] inline std::string_view toTransitionString(HDF5TransitionType transition) noexcept {
    switch (transition) {
        case HDF5TransitionType::rising:
            return "rising";
        case HDF5TransitionType::falling:
            return "falling";
    }
    return "rising";
}

/**
 * @brief Path-free format options for loading ragged LineData from HDF5 files.
 */
struct HDF5LineLoadFormat {
    std::string frame_key = "frames";
    std::string x_key = "y";
    std::string y_key = "x";
    std::optional<parameter_schema::PositiveInt> width;
    std::optional<parameter_schema::PositiveInt> height;
};

/**
 * @brief Path-free format options for loading DigitalEventSeries from HDF5 files.
 *
 * Supports two layouts:
 * - Bit-packed TTL words: set ``data_key`` (plus ``channel``, ``transition``, ``sweep_row``).
 * - Parallel indicator arrays: set ``time_key`` and ``event_key`` (plus ``scale``, ``scale_divide``).
 */
struct HDF5DigitalEventLoadFormat {
    std::string data_key;
    parameter_schema::BoundedInt<0, 15> channel{0};
    HDF5TransitionType transition = HDF5TransitionType::rising;
    parameter_schema::NonNegativeInt sweep_row{0};
    std::string time_key;
    std::string event_key;
    double scale = 1.0;
    bool scale_divide = false;
};

/**
 * @brief Path-free format options for loading bit-packed DigitalIntervalSeries from HDF5 files.
 */
struct HDF5DigitalIntervalLoadFormat {
    std::string data_key;
    parameter_schema::BoundedInt<0, 15> channel{0};
    HDF5TransitionType transition = HDF5TransitionType::rising;
    parameter_schema::NonNegativeInt sweep_row{0};
};

/**
 * @brief Path-free format options for loading AnalogTimeSeries from HDF5 files.
 */
struct HDF5AnalogLoadFormat {
    std::string time_key;
    std::string value_key;
    double scale = 1.0;
    bool scale_divide = false;
};

/**
 * @brief Path-free format options for deriving an identity TimeFrame from an HDF5 dataset shape.
 */
struct HDF5TimeFrameLoadFormat {
    std::string data_key;
    HDF5TimeLayout time_layout = HDF5TimeLayout::identity;
    parameter_schema::NonNegativeInt sweep_row{0};
};

/**
 * @brief Path-free format options for loading a 3D `uint16_t` volume as `MediaData` from HDF5.
 */
struct HDF5MediaLoadFormat {
    std::string data_key = "Data";
};

#endif// HDF5_LOAD_FORMATS_HPP
