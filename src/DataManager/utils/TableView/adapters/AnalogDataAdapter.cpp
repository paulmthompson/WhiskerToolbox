#include "AnalogDataAdapter.h"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"

#include <stdexcept>

AnalogDataAdapter::AnalogDataAdapter(std::shared_ptr<AnalogTimeSeries> analogData,
                                     std::shared_ptr<TimeFrame> timeFrame,
                                     std::string name)
    : m_analogData(std::move(analogData)),
      m_timeFrame(std::move(timeFrame)),
      m_name(std::move(name)) {
    if (!m_analogData) {
        throw std::invalid_argument("AnalogTimeSeries cannot be null");
    }
}

std::string const & AnalogDataAdapter::getName() const {
    return m_name;
}

std::shared_ptr<TimeFrame> AnalogDataAdapter::getTimeFrame() const {
    return m_timeFrame;
}

size_t AnalogDataAdapter::size() const {
    return m_analogData->getNumSamples();
}

std::vector<float> AnalogDataAdapter::getDataInRange(TimeFrameIndex start,
                                                     TimeFrameIndex end,
                                                     TimeFrame const * target_timeFrame) {
    TimeFrame const * query_tf =
            (target_timeFrame != nullptr && target_timeFrame->getTotalFrameCount() > 0)
                    ? target_timeFrame
                    : m_timeFrame.get();
    ClockTicksInterval const ticks_range =
            (m_analogData->getTimeFrame() != nullptr &&
             query_tf != nullptr && query_tf->getTotalFrameCount() > 0)
                    ? ClockTicksInterval{query_tf->getTimeAtIndex(start), query_tf->getTimeAtIndex(end)}
                    : ClockTicksInterval{ClockTicks{start.getValue()}, ClockTicks{end.getValue()}};
    auto data_span = m_analogData->getDataInRange(ticks_range);
    return std::vector<float>(data_span.begin(), data_span.end());
}
