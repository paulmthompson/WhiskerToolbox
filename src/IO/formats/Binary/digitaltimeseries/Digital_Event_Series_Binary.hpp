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
 * @perf_role{IO::Binary::DigitalEventSeries::load}
 * @perf_contract{O(N) bytes and <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT std::shared_ptr<DigitalEventSeries> loadIntoDigitalEventSeries(
        std::string const & filepath,
        BinaryDigitalLoadFormat const & format = {});

#endif// DIGITAL_EVENT_SERIES_BINARY_HPP
