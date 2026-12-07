/**
 * @file Time_Frame_Binary.hpp
 * @brief Path-free load format options and loaders for binary TimeFrame extraction.
 */
#ifndef TIME_FRAME_BINARY_HPP
#define TIME_FRAME_BINARY_HPP

#include "datamanagerio_export.h"

#include "IO/formats/Binary/digitaltimeseries/Binary_Digital_Load_Format.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <optional>
#include <string>

class TimeFrame;

/**
 * @brief Path-free format options for extracting a TimeFrame from packed binary TTL edges.
 */
struct BinaryTimeFrameEventsLoadFormat {
    parameter_schema::NonNegativeInt header_size{0};               ///< Bytes to skip before sample data
    parameter_schema::BoundedInt<1, 8> data_type_bytes{2};         ///< Packed word width in bytes: 1, 2, 4, or 8
    parameter_schema::NonNegativeInt channel{0};                   ///< 0-based bit position within each word
    BinaryTransitionType transition = BinaryTransitionType::rising;///< Edge transition triggering timestamps
};

/**
 * @brief Path-free format options for creating an identity TimeFrame (0..N-1) from a binary file's sample count.
 */
struct BinaryTimeFrameLengthLoadFormat {
    parameter_schema::NonNegativeInt header_size{0};      ///< Bytes to skip before sample data
    parameter_schema::BoundedInt<1, 8> data_type_bytes{2};///< Sample width in bytes: 1, 2, 4, or 8
};

/**
 * @brief Validate cross-field word-width and bit-range constraints on BinaryTimeFrameEventsLoadFormat.
 */
[[nodiscard]] inline std::optional<std::string> validateBinaryTimeFrameEventsFormat(
        BinaryTimeFrameEventsLoadFormat const & format) {
    BinaryDigitalLoadFormat digital;
    digital.header_size_bytes = static_cast<std::size_t>(format.header_size.value);
    digital.data_type_bytes = format.data_type_bytes;
    digital.channel = format.channel;
    digital.transition_type = format.transition;
    return validateBinaryDigitalFormat(digital);
}

/**
 * @brief Validate word-width constraint (1, 2, 4, or 8 bytes) on BinaryTimeFrameLengthLoadFormat.
 */
[[nodiscard]] inline std::optional<std::string> validateBinaryTimeFrameLengthFormat(
        BinaryTimeFrameLengthLoadFormat const & format) {
    switch (format.data_type_bytes.value) {
        case 1:
        case 2:
        case 4:
        case 8:
            return std::nullopt;
        default:
            return "Invalid data_type_bytes '" + std::to_string(format.data_type_bytes.value) +
                   "'. Must be 1, 2, 4, or 8";
    }
}

/**
 * @brief Load a TimeFrame from rising/falling TTL edge sample indices in a packed binary file.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<TimeFrame> loadBinaryTimeFrameEvents(
        std::string const & filepath,
        BinaryTimeFrameEventsLoadFormat const & format = {});

/**
 * @brief Load an identity TimeFrame [0, N-1] sized to the number of words in a binary file.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<TimeFrame> loadBinaryTimeFrameLength(
        std::string const & filepath,
        BinaryTimeFrameLengthLoadFormat const & format = {});

#endif// TIME_FRAME_BINARY_HPP
