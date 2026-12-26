#include "bind_module.hpp"

#include <pybind11/stl.h>

#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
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

}// namespace

void init_point(py::module_ & m) {

    // Point2D<float> is already registered in init_geometry

    // --- PointData (ragged time series of Point2D<float>) ---
    py::class_<PointData, std::shared_ptr<PointData>>(m, "PointData",
                                                      "Time series of 2-D points (ragged — multiple points per time step)")
            .def(py::init<>())

            // --- Add data ---
            .def("addAtTime", [](PointData & self, ClockTicks ticks, Point2D<float> const & pt) { self.addAtTime(ticks, pt, NotifyObservers::Yes); }, py::arg("time"), py::arg("point"), "Add a point at the given physical ClockTicks timestamp")

            .def("addAtTime", [](PointData & self, TimeFrameIndex t, Point2D<float> const & pt) {
                if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                    self.addAtTime(*ticks, pt, NotifyObservers::Yes);
                } }, py::arg("time"), py::arg("point"), "Add a point at the given TimeFrameIndex (resolved via this container's TimeFrame)")

            .def("addPointsAtTime", [](PointData & self, ClockTicks ticks, std::vector<Point2D<float>> const & pts) { self.addAtTime(ticks, pts, NotifyObservers::Yes); }, py::arg("time"), py::arg("points"), "Add multiple points at the given physical ClockTicks timestamp")

            .def("addPointsAtTime", [](PointData & self, TimeFrameIndex t, std::vector<Point2D<float>> const & pts) {
                if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                    self.addAtTime(*ticks, pts, NotifyObservers::Yes);
                } }, py::arg("time"), py::arg("points"), "Add multiple points at the given TimeFrameIndex (resolved via this container's TimeFrame)")

            // --- Query ---
            .def("getTimeCount", &PointData::getTimeCount)
            .def("getTotalEntryCount", &PointData::getTotalEntryCount)

            .def("getTimesWithData", [](PointData const & self) {
                std::vector<TimeFrameIndex> result;
                for (auto const & t : self.getTimesWithData()) {
                    result.push_back(t);
                }
                return result; }, "Get all time indices that have point data")

            .def("getAtTime", [](PointData const & self, ClockTicks ticks, ClockLookupMode mode) {
                std::vector<Point2D<float>> result;
                for (auto const & pt : self.getAtTime(ticks, mode)) {
                    result.push_back(pt);
                }
                return result; }, py::arg("time"), py::arg("mode") = ClockLookupMode::Nearest, "Get all points at the given physical ClockTicks timestamp")

            .def("getAtTime", [](PointData const & self, TimeFrameIndex t) {
                std::vector<Point2D<float>> result;
                if (auto const ticks = resolveIndexForSelf(self.getTimeFrame(), t)) {
                    for (auto const & pt : self.getAtTime(*ticks, ClockLookupMode::Exact)) {
                        result.push_back(pt);
                    }
                }
                return result; }, py::arg("time"), "Get all points at the given TimeFrameIndex (resolved via this container's TimeFrame)")

            .def("getDataByEntityId", [](PointData const & self, EntityId id) -> py::object {
                auto opt = self.getDataByEntityId(id);
                if (opt) return py::cast(opt->get());
                return py::none(); }, py::arg("entity_id"))

            // --- Image size ---
            .def("getImageSize", &PointData::getImageSize)
            .def("setImageSize", static_cast<void (PointData::*)(ImageSize const &)>(&PointData::setImageSize), py::arg("size"))

            // --- TimeFrame ---
            .def("setTimeFrame", &PointData::setTimeFrame, py::arg("time_frame"))
            .def("getTimeFrame", &PointData::getTimeFrame)

            .def("__repr__", [](PointData const & self) { return "PointData(times=" + std::to_string(self.getTimeCount()) + ", entries=" + std::to_string(self.getTotalEntryCount()) + ")"; });
}
