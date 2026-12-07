/**
 * @file Binary_Digital_Load_Format.hpp
 * @brief Shared path-free load format options for packed binary digital event and interval files.
 */
#ifndef BINARY_DIGITAL_LOAD_FORMAT_HPP
#define BINARY_DIGITAL_LOAD_FORMAT_HPP

#include "ParameterSchema/FieldTypes.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

/**
 * @brief Triggering edge transition for packed binary digital signals.
 */
enum class BinaryTransitionType {
    rising,
    falling,
};

/**
 * @brief Path-free format options shared by binary DigitalEventSeries and DigitalIntervalSeries loaders.
 *
 * Binary digital files store packed unsigned integer words (1, 2, 4, or 8 bytes per sample)
 * where each bit position corresponds to a digital channel.
 */
struct BinaryDigitalLoadFormat {
    std::size_t header_size_bytes = 0;                                  ///< Bytes to skip before sample data
    parameter_schema::BoundedInt<1, 8> data_type_bytes{2};              ///< Packed word width in bytes: 1, 2, 4, or 8
    parameter_schema::NonNegativeInt channel{0};                        ///< 0-based bit position within each word
    BinaryTransitionType transition_type = BinaryTransitionType::rising;///< Edge transition triggering events/intervals
};

/**
 * @brief Convert BinaryTransitionType to its canonical lowercase string ("rising" or "falling").
 */
[[nodiscard]] inline std::string_view toTransitionString(BinaryTransitionType transition) noexcept {
    switch (transition) {
        case BinaryTransitionType::rising:
            return "rising";
        case BinaryTransitionType::falling:
            return "falling";
    }
    return "rising";
}

/**
 * @brief Parse a legacy transition string ("rising" or "falling") into BinaryTransitionType.
 */
[[nodiscard]] inline std::optional<BinaryTransitionType> parseBinaryTransitionType(
        std::string_view transition) noexcept {
    if (transition == "rising") {
        return BinaryTransitionType::rising;
    }
    if (transition == "falling") {
        return BinaryTransitionType::falling;
    }
    return std::nullopt;
}

/**
 * @brief Validate cross-field constraints on BinaryDigitalLoadFormat (word width in {1,2,4,8} and bit range).
 *
 * @return std::nullopt if valid, or a human-readable error message.
 */
[[nodiscard]] inline std::optional<std::string> validateBinaryDigitalFormat(
        BinaryDigitalLoadFormat const & format) {
    int max_channels = 0;
    switch (format.data_type_bytes.value) {
        case 1:
            max_channels = 8;
            break;
        case 2:
            max_channels = 16;
            break;
        case 4:
            max_channels = 32;
            break;
        case 8:
            max_channels = 64;
            break;
        default:
            return "Invalid data_type_bytes '" + std::to_string(format.data_type_bytes.value) +
                   "'. Must be 1, 2, 4, or 8";
    }

    if (format.channel.value < 0 || format.channel.value >= max_channels) {
        return "Channel " + std::to_string(format.channel.value) + " is out of range for " +
               std::to_string(format.data_type_bytes.value) + "-byte data type (0.." +
               std::to_string(max_channels - 1) + ")";
    }

    return std::nullopt;
}

#endif// BINARY_DIGITAL_LOAD_FORMAT_HPP
