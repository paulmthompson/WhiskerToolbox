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
std::vector<TimeFrameIndex> loadEventsFromBinary(std::string const & filepath,
                                                 BinaryDigitalLoadFormat const & format) {
    Loader::BinaryAnalogOptions binary_opts;
    binary_opts.file_path = filepath;
    binary_opts.header_size_bytes = format.header_size_bytes;
    binary_opts.num_channels = 1;// Read packed words, then extract bit channel

    auto raw_data = Loader::readBinaryFile<T>(binary_opts);
    if (raw_data.empty()) {
        std::cerr << "Error: No data loaded from binary file: " << filepath << std::endl;
        return {};
    }

    auto digital_data = Loader::extractDigitalData(raw_data, format.channel.value);
    if (digital_data.empty()) {
        std::cerr << "Error: No digital data extracted for channel " << format.channel.value << std::endl;
        return {};
    }

    return Loader::extractEvents(digital_data, std::string(toTransitionString(format.transition_type)));
}

}// namespace

std::vector<TimeFrameIndex> loadBinaryEvents(std::string const & filepath,
                                             BinaryDigitalLoadFormat const & format) {
    if (filepath.empty()) {
        std::cerr << "Error: Filepath cannot be empty" << std::endl;
        return {};
    }

    if (auto err = validateBinaryDigitalFormat(format)) {
        std::cerr << "Error: " << *err << std::endl;
        return {};
    }

    try {
        switch (format.data_type_bytes.value) {
            case 1:
                return loadEventsFromBinary<uint8_t>(filepath, format);
            case 2:
                return loadEventsFromBinary<uint16_t>(filepath, format);
            case 4:
                return loadEventsFromBinary<uint32_t>(filepath, format);
            case 8:
                return loadEventsFromBinary<uint64_t>(filepath, format);
            default:
                return {};
        }
    } catch (std::exception const & e) {
        std::cerr << "Error loading binary event data: " << e.what() << std::endl;
        return {};
    }
}

std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(std::string const & filepath,
                                                               BinaryDigitalLoadFormat const & format) {
    auto events = loadBinaryEvents(filepath, format);
    return std::make_shared<DigitalEventSeries>(std::move(events));
}

std::vector<TimeFrameIndex> load(BinaryEventLoaderOptions const & options) {
    auto const transition = parseBinaryTransitionType(options.transition_type);
    if (!transition) {
        std::cerr << "Error: Invalid transition type '" << options.transition_type
                  << "'. Must be 'rising' or 'falling'" << std::endl;
        return {};
    }

    BinaryDigitalLoadFormat fmt;
    fmt.header_size_bytes = options.header_size_bytes;
    fmt.data_type_bytes = options.data_type_bytes;
    fmt.channel = options.channel;
    fmt.transition_type = *transition;
    return loadBinaryEvents(options.filepath, fmt);
}

std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(BinaryEventLoaderOptions const & options) {
    auto events = load(options);
    return std::make_shared<DigitalEventSeries>(std::move(events));
}
