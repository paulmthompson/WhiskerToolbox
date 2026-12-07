#ifndef DIGITAL_INTERVAL_SERIES_BINARY_HPP
#define DIGITAL_INTERVAL_SERIES_BINARY_HPP

#include "datamanagerio_export.h"

#include "Binary_Digital_Load_Format.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class DigitalIntervalSeries;

/**
 * @brief Load digital interval series data from a binary file using path-free format options.
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameInterval> loadBinaryIntervals(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

/**
 * @brief Load digital interval series data into a DigitalIntervalSeries object using path-free format options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalIntervalSeries> loadIntoDigitalIntervalSeries(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

/**
 * @struct BinaryIntervalLoaderOptions
 *
 * @brief Legacy options struct for loading DigitalIntervalSeries data from binary files (bundles filepath).
 */
struct BinaryIntervalLoaderOptions {
    std::string filepath;
    std::size_t header_size_bytes = 0;
    int data_type_bytes = 2;// 1=uint8, 2=uint16, 4=uint32, 8=uint64
    int channel = 0;
    std::string transition_type = "rising";
};

/**
 * @brief Load digital interval series data from binary file using legacy options.
 */
DATAMANAGERIO_EXPORT std::vector<TimeFrameInterval> load(BinaryIntervalLoaderOptions const & options);

/**
 * @brief Load digital interval series data into a DigitalIntervalSeries object using legacy options.
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalIntervalSeries> loadIntoDigitalIntervalSeries(BinaryIntervalLoaderOptions const & options);

#endif// DIGITAL_INTERVAL_SERIES_BINARY_HPP
