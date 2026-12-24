/**
 * @file RaggedAnalogTimeSeries.cpp
 * @brief Explicit template instantiations and helper definitions for `RaggedAnalogTimeSeries`.
 */

#include "RaggedAnalogTimeSeries.hpp"

template class OwningRaggedStorage<float, false>;
template class ViewRaggedStorage<float, false>;
template class RaggedStorageWrapper<float, false>;
template class RaggedTimeSeries<float, false>;
template class RaggedTimeSeriesView<float, false>;

std::vector<float> RaggedAnalogTimeSeries::getValuesAtTimeVec(TimeFrameIndex time) const {
    auto const [start, end] = _storage.getTimeRange(time);
    if (start >= end) {
        return {};
    }

    std::vector<float> result;
    result.reserve(end - start);
    for (std::size_t i = start; i < end; ++i) {
        result.push_back(_storage.getData(i));
    }
    return result;
}

std::vector<TimeFrameIndex> RaggedAnalogTimeSeries::getTimeIndices() const {
    std::vector<TimeFrameIndex> indices;
    auto const time_ranges = _storage.timeRanges();
    indices.reserve(time_ranges.size());

    for (auto const & [time, range]: time_ranges) {
        (void) range;
        indices.push_back(time);
    }

    return indices;
}
