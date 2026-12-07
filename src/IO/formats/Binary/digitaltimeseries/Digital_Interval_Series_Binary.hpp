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
 * @perf_role{IO::Binary::DigitalIntervalSeries::load}
 * @perf_contract{O(N) bytes and <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalIntervalSeries> loadIntoDigitalIntervalSeries(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

#endif// DIGITAL_INTERVAL_SERIES_BINARY_HPP
