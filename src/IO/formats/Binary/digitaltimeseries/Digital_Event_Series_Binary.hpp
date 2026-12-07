/**
 * @file Digital_Event_Series_Binary.hpp
 * @brief Binary loader options and functions for DigitalEventSeries data.
 */
#ifndef DIGITAL_EVENT_SERIES_BINARY_HPP
#define DIGITAL_EVENT_SERIES_BINARY_HPP

#include "datamanagerio_export.h"

#include "Binary_Digital_Load_Format.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class DigitalEventSeries;

/**
 * @brief Load digital event timestamps from a binary file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameIndex> loadBinaryEvents(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

/**
 * @brief Load digital event series data into a DigitalEventSeries object using path-free format options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

/**
 * @struct BinaryEventLoaderOptions
 *
 * @brief Legacy options struct for loading DigitalEventSeries data from binary files (bundles filepath).
 */
struct BinaryEventLoaderOptions {
    std::string filepath;
    std::size_t header_size_bytes = 0;
    int data_type_bytes = 2;// 1=uint8, 2=uint16, 4=uint32, 8=uint64
    int channel = 0;
    std::string transition_type = "rising";
};

/**
 * @brief Load digital event timestamps from a binary file using legacy options.
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameIndex> load(BinaryEventLoaderOptions const & options);

/**
 * @brief Load digital event series data into a DigitalEventSeries object using legacy options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(BinaryEventLoaderOptions const & options);

#endif// DIGITAL_EVENT_SERIES_BINARY_HPP
