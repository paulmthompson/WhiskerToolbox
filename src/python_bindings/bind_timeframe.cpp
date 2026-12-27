#include "bind_module.hpp"

#include <pybind11/operators.h>
#include <pybind11/stl.h>

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <functional>
#include <string>

void init_timeframe(py::module_ & m) {

    // --- ClockTicks ---
    py::class_<ClockTicks>(m, "ClockTicks",
                           "Strongly-typed absolute clock tick value from acquisition hardware")
            .def(py::init<int64_t>(), py::arg("value"))
            .def("getValue", &ClockTicks::getValue,
                 "Get the underlying int64 tick value")
            .def(py::self == py::self)
            .def(py::self != py::self)
            .def(py::self < py::self)
            .def(py::self > py::self)
            .def(py::self <= py::self)
            .def(py::self >= py::self)
            .def("__hash__", [](ClockTicks const & ticks) {
                return std::hash<int64_t>{}(ticks.getValue());
            })
            .def("__int__", [](ClockTicks const & ticks) {
                return ticks.getValue();
            })
            .def("__index__", [](ClockTicks const & ticks) {
                return ticks.getValue();
            })
            .def("__repr__", [](ClockTicks const & ticks) {
                return "ClockTicks(" + std::to_string(ticks.getValue()) + ")";
            })
            .def("__str__", [](ClockTicks const & ticks) {
                return std::to_string(ticks.getValue());
            });

    py::implicitly_convertible<int64_t, ClockTicks>();

    // --- ClockLookupMode ---
    py::enum_<ClockLookupMode>(m, "ClockLookupMode",
                               "Lookup policy when resolving physical ClockTicks against a TimeFrame")
            .value("Nearest", ClockLookupMode::Nearest,
                   "Snap to the closest frame timestamp in the container's TimeFrame")
            .value("Exact", ClockLookupMode::Exact,
                   "Match only an exact frame timestamp; return empty if none matches");

    // --- ClockTicksInterval (ClockTicks start/end pair) ---
    py::class_<ClockTicksInterval>(m, "ClockTicksInterval",
                                   "Physical time interval with ClockTicks start and end")
            .def(py::init([](ClockTicks start, ClockTicks end) {
                     return ClockTicksInterval{start, end};
                 }),
                 py::arg("start"), py::arg("end"))
            .def_readwrite("start", &ClockTicksInterval::start)
            .def_readwrite("end", &ClockTicksInterval::end)
            .def("__repr__", [](ClockTicksInterval const & iv) {
                return "ClockTicksInterval(" + std::to_string(iv.start.getValue()) + ", " +
                       std::to_string(iv.end.getValue()) + ")";
            })
            .def(py::self == py::self);

    // --- TimeFrameIndex (extended from Phase 1 with arithmetic / hash) ---
    py::class_<TimeFrameIndex>(m, "TimeFrameIndex",
                               "Strongly-typed index into a TimeFrame")
            .def(py::init<int64_t>(), py::arg("value"))
            .def("getValue", &TimeFrameIndex::getValue,
                 "Get the underlying int64 value")
            // Comparison
            .def(py::self == py::self)
            .def(py::self != py::self)
            .def(py::self < py::self)
            .def(py::self > py::self)
            .def(py::self <= py::self)
            .def(py::self >= py::self)
            // Arithmetic
            .def(py::self + py::self)
            .def(py::self - py::self)
            // Python special methods
            .def("__hash__", [](TimeFrameIndex const & t) {
                return std::hash<int64_t>{}(t.getValue());
            })
            .def("__int__", [](TimeFrameIndex const & t) {
                return t.getValue();
            })
            .def("__index__", [](TimeFrameIndex const & t) {
                return t.getValue();
            })
            .def("__repr__", [](TimeFrameIndex const & t) {
                return "TimeFrameIndex(" + std::to_string(t.getValue()) + ")";
            })
            .def("__str__", [](TimeFrameIndex const & t) {
                return std::to_string(t.getValue());
            });

    py::implicitly_convertible<int64_t, TimeFrameIndex>();

    // --- TimeFrame ---
    py::class_<TimeFrame, std::shared_ptr<TimeFrame>>(m, "TimeFrame",
                                                      "Temporal coordinate system mapping indices to absolute times")
            .def(py::init<>())
            .def(py::init<std::vector<int> const &>(), py::arg("times"),
                 "Construct from a vector of absolute time values")
            .def("getTotalFrameCount", &TimeFrame::getTotalFrameCount,
                 "Total number of frames in this time base")
            .def("getTimeAtIndex", &TimeFrame::getTimeAtIndex, py::arg("index"),
                 "Get the absolute time value at a given index")
            .def("getIndexAtTime", &TimeFrame::getIndexAtTime,
                 py::arg("time"), py::arg("preceding") = true,
                 "Get the index closest to the given time")
            .def("__len__", &TimeFrame::getTotalFrameCount)
            .def("__repr__", [](TimeFrame const & tf) {
                return "TimeFrame(frames=" + std::to_string(tf.getTotalFrameCount()) + ")";
            });

    // --- Interval (TimeFrameIndex start/end pair) ---
    py::class_<TimeFrameInterval>(m, "Interval",
                                  "Time interval with TimeFrameIndex start and end")
            .def(py::init([](int64_t start, int64_t end) {
                     return TimeFrameInterval{TimeFrameIndex(start), TimeFrameIndex(end)};
                 }),
                 py::arg("start"), py::arg("end"))
            .def_readwrite("start", &TimeFrameInterval::start)
            .def_readwrite("end", &TimeFrameInterval::end)
            .def("__repr__", [](TimeFrameInterval const & iv) {
                return "Interval(" + std::to_string(iv.start.getValue()) + ", " + std::to_string(iv.end.getValue()) + ")";
            })
            .def(py::self == py::self);
}
