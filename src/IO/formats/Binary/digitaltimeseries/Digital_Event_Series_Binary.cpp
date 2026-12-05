/**
 * @file Digital_Event_Series_Binary.cpp
 * @brief Implementation of binary loading for DigitalEventSeries data.
 */
#include "Digital_Event_Series_Binary.hpp"

#include "formats/Binary/common/binary_loaders.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {

template<typename T>
std::vector<TimeFrameIndex> loadEventsFromBinary(BinaryEventLoaderOptions const & options) {
    Loader::BinaryAnalogOptions binary_opts;
    binary_opts.file_path = options.filepath;
    binary_opts.header_size_bytes = options.header_size_bytes;
    binary_opts.num_channels = 1;// Read packed words, then extract bit channel

    auto raw_data = Loader::readBinaryFile<T>(binary_opts);
    if (raw_data.empty()) {
        std::cerr << "Error: No data loaded from binary file: " << options.filepath << std::endl;
        return {};
    }

    auto digital_data = Loader::extractDigitalData(raw_data, options.channel);
    if (digital_data.empty()) {
        std::cerr << "Error: No digital data extracted for channel " << options.channel << std::endl;
        return {};
    }

    return Loader::extractEvents(digital_data, options.transition_type);
}

}// namespace

std::vector<TimeFrameIndex> load(BinaryEventLoaderOptions const & options) {
    if (options.filepath.empty()) {
        std::cerr << "Error: Filepath cannot be empty" << std::endl;
        return {};
    }

    if (options.channel < 0) {
        std::cerr << "Error: Channel must be non-negative, got: " << options.channel << std::endl;
        return {};
    }

    if (options.transition_type != "rising" && options.transition_type != "falling") {
        std::cerr << "Error: Invalid transition type '" << options.transition_type
                  << "'. Must be 'rising' or 'falling'" << std::endl;
        return {};
    }

    int max_channels = 0;
    switch (options.data_type_bytes) {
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
            std::cerr << "Error: Invalid data_type_bytes '" << options.data_type_bytes
                      << "'. Must be 1, 2, 4, or 8" << std::endl;
            return {};
    }

    if (options.channel >= max_channels) {
        std::cerr << "Error: Channel " << options.channel << " is out of range for "
                  << options.data_type_bytes << "-byte data type (max: " << (max_channels - 1) << ")"
                  << std::endl;
        return {};
    }

    try {
        switch (options.data_type_bytes) {
            case 1:
                return loadEventsFromBinary<uint8_t>(options);
            case 2:
                return loadEventsFromBinary<uint16_t>(options);
            case 4:
                return loadEventsFromBinary<uint32_t>(options);
            case 8:
                return loadEventsFromBinary<uint64_t>(options);
            default:
                return {};
        }
    } catch (std::exception const & e) {
        std::cerr << "Error loading binary event data: " << e.what() << std::endl;
        return {};
    }
}

std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(BinaryEventLoaderOptions const & options) {
    auto events = load(options);
    return std::make_shared<DigitalEventSeries>(std::move(events));
}
