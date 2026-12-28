#include "bind_module.hpp"

#include <pybind11/stl.h>

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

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

[[nodiscard]] std::optional<ClockTicksInterval> resolveIntervalForSelf(
        std::shared_ptr<TimeFrame> const & tf,
        TimeFrameInterval const & iv) {
    auto const start = resolveIndexForSelf(tf, iv.start);
    auto const end = resolveIndexForSelf(tf, iv.end);
    if (!start.has_value() || !end.has_value()) {
        return std::nullopt;
    }
    return ClockTicksInterval{*start, *end};
}

}// namespace

void init_digital_interval(py::module_ & m) {

    py::class_<DigitalIntervalSeries, std::shared_ptr<DigitalIntervalSeries>>(
            m, "DigitalIntervalSeries",
            "Series of time intervals (start, end pairs)")
            // --- Constructors ---
            .def(py::init<>(), "Construct an empty interval series")
            .def(py::init<std::vector<TimeFrameInterval>>(), py::arg("intervals"),
                 "Construct from a vector of TimeFrameInterval objects")

            // --- Mutation ---
            .def(
                    "addEvent",
                    [](DigitalIntervalSeries & self, ClockTicksInterval const & interval, ClockLookupMode mode) {
                        static_cast<void>(self.addEvent(interval, mode));
                    },
                    py::arg("interval"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Add an interval specified in physical ClockTicks")
            .def(
                    "addEvent",
                    [](DigitalIntervalSeries & self, ClockTicks start, ClockTicks end, ClockLookupMode mode) {
                        static_cast<void>(self.addEvent(start, end, mode));
                    },
                    py::arg("start"), py::arg("end"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Add an interval from physical ClockTicks start and end")
            .def(
                    "addEvent",
                    [](DigitalIntervalSeries & self, TimeFrameInterval const & interval) {
                        if (auto const clock_iv = resolveIntervalForSelf(self.getTimeFrame(), interval)) {
                            static_cast<void>(self.addEvent(*clock_iv, ClockLookupMode::Exact));
                        }
                    },
                    py::arg("interval"),
                    "Add an interval specified in TimeFrameIndex coordinates (resolved via this container's TimeFrame)")
            .def(
                    "addEvent",
                    [](DigitalIntervalSeries & self, TimeFrameIndex start, TimeFrameIndex end) {
                        if (auto const clock_iv = resolveIntervalForSelf(self.getTimeFrame(), TimeFrameInterval{start, end})) {
                            static_cast<void>(self.addEvent(*clock_iv, ClockLookupMode::Exact));
                        }
                    },
                    py::arg("start"), py::arg("end"),
                    "Add an interval from start and end TimeFrameIndex values (resolved via this container's TimeFrame)")
            .def(
                    "addInterval",
                    [](DigitalIntervalSeries & self, ClockTicks start, ClockTicks end, ClockLookupMode mode) {
                        static_cast<void>(self.addEvent(start, end, mode));
                    },
                    py::arg("start"), py::arg("end"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Add an interval from physical ClockTicks start and end")
            .def(
                    "addInterval",
                    [](DigitalIntervalSeries & self, TimeFrameIndex start, TimeFrameIndex end) {
                        if (auto const clock_iv = resolveIntervalForSelf(self.getTimeFrame(), TimeFrameInterval{start, end})) {
                            static_cast<void>(self.addEvent(*clock_iv, ClockLookupMode::Exact));
                        }
                    },
                    py::arg("start"), py::arg("end"),
                    "Add an interval from start and end TimeFrameIndex values (resolved via this container's TimeFrame)")
            .def(
                    "removeInterval",
                    [](DigitalIntervalSeries & self, ClockTicksInterval const & interval, ClockLookupMode mode) -> bool {
                        return static_cast<bool>(self.removeInterval(interval, mode));
                    },
                    py::arg("interval"), py::arg("mode") = ClockLookupMode::Nearest,
                    "Remove an interval specified in physical ClockTicks (returns true if found)")
            .def(
                    "removeInterval",
                    [](DigitalIntervalSeries & self, TimeFrameInterval const & interval) -> bool {
                        if (auto const clock_iv = resolveIntervalForSelf(self.getTimeFrame(), interval)) {
                            return static_cast<bool>(self.removeInterval(*clock_iv, ClockLookupMode::Exact));
                        }
                        return false;
                    },
                    py::arg("interval"),
                    "Remove an interval specified in TimeFrameIndex coordinates (resolved via this container's TimeFrame)")
            .def("clear", [](DigitalIntervalSeries & self) {
                // Clear by reconstructing
                self = DigitalIntervalSeries(); }, "Remove all intervals")

            // --- Queries ---
            .def("hasIntervalAtTime", [](DigitalIntervalSeries const & self, ClockTicks ticks, ClockLookupMode mode) { return self.hasIntervalAtTime(ticks, mode); }, py::arg("time"), py::arg("mode") = ClockLookupMode::Nearest, "Check whether any interval covers the given physical ClockTicks timestamp")
            .def("hasIntervalAtTime", [](DigitalIntervalSeries const & self, TimeFrameIndex t) {
                        if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                            return self.hasIntervalAtTime(*ticks, ClockLookupMode::Exact);
                        }
                        return false; }, py::arg("time"), "Check whether any interval covers the given TimeFrameIndex (resolved via this container's TimeFrame)")
            .def("size", &DigitalIntervalSeries::size, "Number of intervals")
            .def("__len__", &DigitalIntervalSeries::size)

            // --- Iteration / bulk access ---
            .def("toList", [](DigitalIntervalSeries const & self) {
                std::vector<TimeFrameInterval> result;
                result.reserve(self.size());
                for (size_t i = 0; i < self.size(); ++i) {
                    result.push_back(self.getStoredInterval(i));
                }
                return result; }, "Get all intervals as a list of Interval objects")

            .def("toListWithIds", [](DigitalIntervalSeries const & self) {
                py::list result;
                auto const view = self.view();
                for (size_t i = 0; i < self.size(); ++i) {
                    result.append(py::make_tuple(self.getStoredInterval(i), view[i].id()));
                }
                return result; }, "Get all intervals as (Interval, EntityId) tuples")

            // --- TimeFrame ---
            .def("setTimeFrame", &DigitalIntervalSeries::setTimeFrame, py::arg("time_frame"))
            .def("getTimeFrame", &DigitalIntervalSeries::getTimeFrame)

            // --- Storage info ---
            .def("isView", &DigitalIntervalSeries::isView)
            .def("isLazy", &DigitalIntervalSeries::isLazy)

            .def("__repr__", [](DigitalIntervalSeries const & self) { return "DigitalIntervalSeries(intervals=" + std::to_string(self.size()) + ")"; });
}
