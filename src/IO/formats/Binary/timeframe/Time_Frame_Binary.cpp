/**
 * @file Time_Frame_Binary.cpp
 * @brief Implementation of binary TimeFrame loaders (TTL edge timestamps and sample-count identity).
 */
#include "Time_Frame_Binary.hpp"

#include "formats/Binary/common/binary_loaders.hpp"

#include "TimeFrame/TimeFrame.hpp"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <vector>

namespace {

template<typename T>
std::shared_ptr<TimeFrame> loadEventsTimeFrame(std::string const & filepath,
                                               BinaryTimeFrameEventsLoadFormat const & format) {
    Loader::BinaryAnalogOptions opts;
    opts.file_path = filepath;
    opts.header_size_bytes = static_cast<std::size_t>(format.header_size.value);
    opts.num_channels = 1;

    auto const raw = Loader::readBinaryFile<T>(opts);
    if (raw.empty()) {
        return nullptr;
    }

    auto const digital_data = Loader::extractDigitalData(raw, format.channel.value);
    auto const events = Loader::extractEvents(
            digital_data, std::string(toTransitionString(format.transition)));

    std::vector<int> times;
    times.reserve(events.size());
    for (auto const e: events) {
        times.push_back(static_cast<int>(e.getValue()));
    }

    return std::make_shared<TimeFrame>(times);
}

template<typename T>
std::shared_ptr<TimeFrame> loadLengthTimeFrame(std::string const & filepath,
                                               BinaryTimeFrameLengthLoadFormat const & format) {
    Loader::BinaryAnalogOptions opts;
    opts.file_path = filepath;
    opts.header_size_bytes = static_cast<std::size_t>(format.header_size.value);
    opts.num_channels = 1;

    auto const raw = Loader::readBinaryFile<T>(opts);
    if (raw.empty()) {
        return nullptr;
    }

    std::vector<int> times(raw.size());
    std::ranges::iota(times, 0);
    return std::make_shared<TimeFrame>(times);
}

}// namespace

std::shared_ptr<TimeFrame> loadBinaryTimeFrameEvents(std::string const & filepath,
                                                     BinaryTimeFrameEventsLoadFormat const & format) {
    if (filepath.empty() || !std::filesystem::exists(filepath)) {
        std::cerr << "Error: Binary TimeFrame file does not exist: " << filepath << std::endl;
        return nullptr;
    }
    if (auto err = validateBinaryTimeFrameEventsFormat(format)) {
        std::cerr << "Error: " << *err << std::endl;
        return nullptr;
    }

    switch (format.data_type_bytes.value) {
        case 1:
            return loadEventsTimeFrame<uint8_t>(filepath, format);
        case 2:
            return loadEventsTimeFrame<uint16_t>(filepath, format);
        case 4:
            return loadEventsTimeFrame<uint32_t>(filepath, format);
        case 8:
            return loadEventsTimeFrame<uint64_t>(filepath, format);
        default:
            return nullptr;
    }
}

std::shared_ptr<TimeFrame> loadBinaryTimeFrameLength(std::string const & filepath,
                                                     BinaryTimeFrameLengthLoadFormat const & format) {
    if (filepath.empty() || !std::filesystem::exists(filepath)) {
        std::cerr << "Error: Binary TimeFrame file does not exist: " << filepath << std::endl;
        return nullptr;
    }
    if (auto err = validateBinaryTimeFrameLengthFormat(format)) {
        std::cerr << "Error: " << *err << std::endl;
        return nullptr;
    }

    switch (format.data_type_bytes.value) {
        case 1:
            return loadLengthTimeFrame<uint8_t>(filepath, format);
        case 2:
            return loadLengthTimeFrame<uint16_t>(filepath, format);
        case 4:
            return loadLengthTimeFrame<uint32_t>(filepath, format);
        case 8:
            return loadLengthTimeFrame<uint64_t>(filepath, format);
        default:
            return nullptr;
    }
}
