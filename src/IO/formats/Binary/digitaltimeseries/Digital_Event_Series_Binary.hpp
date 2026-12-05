/**
 * @file Digital_Event_Series_Binary.hpp
 * @brief Binary loader options and functions for DigitalEventSeries data.
 */
#ifndef DIGITAL_EVENT_SERIES_BINARY_HPP
#define DIGITAL_EVENT_SERIES_BINARY_HPP

#include "datamanagerio_export.h"

#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class DigitalEventSeries;

/**
 * @struct BinaryEventLoaderOptions
 *
 * @brief Options for loading DigitalEventSeries data from binary files.
 *        Binary files contain packed digital data where each bit represents a channel.
 *
 * @var BinaryEventLoaderOptions::filepath
 * The path to the binary file to load.
 *
 * @var BinaryEventLoaderOptions::header_size_bytes
 * Number of bytes to skip at the beginning of the file (header). Defaults to 0.
 *
 * @var BinaryEventLoaderOptions::data_type_bytes
 * Size of each data sample in bytes (1, 2, 4, or 8). Defaults to 2 (uint16_t).
 *
 * @var BinaryEventLoaderOptions::channel
 * The channel (bit position) to extract events from. Defaults to 0.
 *
 * @var BinaryEventLoaderOptions::transition_type
 * The type of transition that triggers an event:
 * - "rising": low->high transition records an event timestamp
 * - "falling": high->low transition records an event timestamp
 * Defaults to "rising".
 */
struct BinaryEventLoaderOptions {
    std::string filepath;
    std::size_t header_size_bytes = 0;
    int data_type_bytes = 2;// 1=uint8, 2=uint16, 4=uint32, 8=uint64
    int channel = 0;
    std::string transition_type = "rising";
};

/**
 * @brief Load digital event timestamps from a binary file using specified options.
 *
 * @param options Configuration options for loading
 * @return Vector of event TimeFrameIndex values loaded from the binary file
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameIndex> load(BinaryEventLoaderOptions const & options);

/**
 * @brief Load digital event series data into a DigitalEventSeries object.
 *
 * @param options Configuration options for loading
 * @return Shared pointer to DigitalEventSeries object
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(BinaryEventLoaderOptions const & options);

#endif// DIGITAL_EVENT_SERIES_BINARY_HPP
