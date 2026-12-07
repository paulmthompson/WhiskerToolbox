#include "Digital_Interval_Series_Binary.hpp"

#include "formats/Binary/common/binary_loaders.hpp"

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {

template<typename T>
std::vector<TimeFrameInterval> loadIntervalsFromBinary(std::string const & filepath,
                                                       BinaryDigitalLoadFormat const & format) {
    Loader::BinaryAnalogOptions binary_opts;
    binary_opts.file_path = filepath;
    binary_opts.header_size_bytes = format.header_size_bytes;
    binary_opts.num_channels = 1;// Read packed words, then extract bits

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

    auto interval_pairs = Loader::extractIntervals(
            digital_data, std::string(toTransitionString(format.transition_type)));

    std::vector<TimeFrameInterval> intervals;
    intervals.reserve(interval_pairs.size());
    for (auto const & pair: interval_pairs) {
        intervals.emplace_back(TimeFrameInterval{
                TimeFrameIndex{static_cast<int64_t>(pair.first)},
                TimeFrameIndex{static_cast<int64_t>(pair.second)},
        });
    }

    return intervals;
}

}// namespace

std::vector<TimeFrameInterval> loadBinaryIntervals(std::string const & filepath,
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
                return loadIntervalsFromBinary<uint8_t>(filepath, format);
            case 2:
                return loadIntervalsFromBinary<uint16_t>(filepath, format);
            case 4:
                return loadIntervalsFromBinary<uint32_t>(filepath, format);
            case 8:
                return loadIntervalsFromBinary<uint64_t>(filepath, format);
            default:
                return {};
        }
    } catch (std::exception const & e) {
        std::cerr << "Error loading binary interval data: " << e.what() << std::endl;
        return {};
    }
}

std::shared_ptr<DigitalIntervalSeries> loadIntoDigitalIntervalSeries(std::string const & filepath,
                                                                     BinaryDigitalLoadFormat const & format) {
    auto intervals = loadBinaryIntervals(filepath, format);
    if (!intervals.empty()) {
        return std::make_shared<DigitalIntervalSeries>(std::move(intervals));
    }
    return std::make_shared<DigitalIntervalSeries>();
}

std::vector<TimeFrameInterval> load(BinaryIntervalLoaderOptions const & options) {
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
    return loadBinaryIntervals(options.filepath, fmt);
}

std::shared_ptr<DigitalIntervalSeries> loadIntoDigitalIntervalSeries(BinaryIntervalLoaderOptions const & options) {
    auto intervals = load(options);
    if (!intervals.empty()) {
        return std::make_shared<DigitalIntervalSeries>(std::move(intervals));
    }
    return std::make_shared<DigitalIntervalSeries>();
}
