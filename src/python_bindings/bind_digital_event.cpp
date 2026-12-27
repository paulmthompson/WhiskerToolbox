#include "bind_module.hpp"

#include <pybind11/stl.h>

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

[[nodiscard]] std::optional<ClockTicks> resolveIndexForSelf(
        std::shared_ptr<TimeFrame> const & tf,
        TimeFrameIndex t) {
    if (tf && tf->getTotalFrameCount() > 0) {
        if (t.getValue() < 0 || t.getValue() >= tf->getTotalFrameCount()) {
            return std::nullopt;
        }
        return tf->getTimeAtIndex(t);
    }
    return ClockTicks{t.getValue()};
}

}// namespace

void init_digital_event(py::module_ & m) {

    py::class_<DigitalEventSeries, std::shared_ptr<DigitalEventSeries>>(
            m, "DigitalEventSeries",
            "Series of discrete time events")
            // --- Constructors ---
            .def(py::init<>(), "Construct an empty event series")
            .def(py::init<std::vector<TimeFrameIndex>>(), py::arg("events"),
                 "Construct from a vector of time indices")

            // --- Mutation ---
            .def(
                    "addEvent",
                    [](DigitalEventSeries & self, ClockTicks ticks, ClockLookupMode mode) {
                        self.addEvent(ticks, mode);
                    },
                    py::arg("time"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Add an event at the given physical ClockTicks timestamp")
            .def(
                    "addEvent",
                    [](DigitalEventSeries & self, TimeFrameIndex t) {
                        if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                            self.addEvent(*ticks, ClockLookupMode::Exact);
                        }
                    },
                    py::arg("time"),
                    "Add an event at the given TimeFrameIndex (resolved via this container's TimeFrame)")
            .def(
                    "removeEvent",
                    [](DigitalEventSeries & self, ClockTicks ticks, ClockLookupMode mode) {
                        return self.removeEvent(ticks, mode);
                    },
                    py::arg("time"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Remove an event at the given physical ClockTicks timestamp")
            .def(
                    "removeEvent",
                    [](DigitalEventSeries & self, TimeFrameIndex t) {
                        if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                            return self.removeEvent(*ticks, ClockLookupMode::Exact);
                        }
                        return false;
                    },
                    py::arg("time"),
                    "Remove an event at the given TimeFrameIndex (resolved via this container's TimeFrame)")
            .def("clear", &DigitalEventSeries::clear, "Remove all events")

            // --- Queries ---
            .def("size", &DigitalEventSeries::size, "Number of events")
            .def("__len__", &DigitalEventSeries::size)

            // --- Iteration / bulk access ---
            .def("toList", [](DigitalEventSeries const & self) {
                std::vector<ClockTicks> result;
                result.reserve(self.size());
                if (auto const time_frame = self.getTimeFrame()) {
                    for (std::size_t i = 0; i < self.size(); ++i) {
                        result.push_back(time_frame->getTimeAtIndex(self.getStoredEvent(i)));
                    }
                } else {
                    for (std::size_t i = 0; i < self.size(); ++i) {
                        result.emplace_back(self.getStoredEvent(i).getValue());
                    }
                }
                return result; }, "Get all event times as a list of ClockTicks")

            .def("toListWithIds", [](DigitalEventSeries const & self) {
                py::list result;
                if (auto const time_frame = self.getTimeFrame()) {
                    for (std::size_t i = 0; i < self.size(); ++i) {
                        result.append(py::make_tuple(
                                time_frame->getTimeAtIndex(self.getStoredEvent(i)),
                                self.getStoredEntityId(i)));
                    }
                } else {
                    for (std::size_t i = 0; i < self.size(); ++i) {
                        result.append(py::make_tuple(
                                ClockTicks(self.getStoredEvent(i).getValue()),
                                self.getStoredEntityId(i)));
                    }
                }
                return result; }, "Get all events as a list of (ClockTicks, EntityId) tuples")

            // --- TimeFrame ---
            .def("setTimeFrame", &DigitalEventSeries::setTimeFrame, py::arg("time_frame"))
            .def("getTimeFrame", &DigitalEventSeries::getTimeFrame)

            // --- Storage info ---
            .def("isView", &DigitalEventSeries::isView)
            .def("isLazy", &DigitalEventSeries::isLazy)

            .def("__repr__", [](DigitalEventSeries const & self) { return "DigitalEventSeries(events=" + std::to_string(self.size()) + ")"; });
}
