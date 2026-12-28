/**
 * @file bind_media.cpp
 * @brief pybind11 bindings for `MediaData`, `MediaType`, and `MediaStorageType`.
 */

#include "bind_module.hpp"

#include <pybind11/stl.h>

#include "Media/Media_Data.hpp"

#include <string>

void init_media(py::module_ & m) {

    // MediaType enum
    py::enum_<MediaData::MediaType>(m, "MediaType")
            .value("Video", MediaData::MediaType::Video)
            .value("Images", MediaData::MediaType::Images)
            .value("HDF5", MediaData::MediaType::HDF5);

    // MediaStorageType enum
    py::enum_<MediaStorageType>(m, "MediaStorageType")
            .value("Empty", MediaStorageType::Empty)
            .value("InMemory", MediaStorageType::InMemory)
            .value("Images", MediaStorageType::Images)
            .value("Video", MediaStorageType::Video)
            .value("HDF5", MediaStorageType::HDF5);

    // --- MediaData (concrete storage-backed media container) ---
    py::class_<MediaData, std::shared_ptr<MediaData>>(
            m,
            "MediaData",
            "Media data container (video / image sequence / HDF5 / in-memory).")
            .def(py::init<>(), "Construct an empty MediaData backed by EmptyMediaStorage")

            // --- Properties ---
            .def("getHeight", &MediaData::getHeight)
            .def("getWidth", &MediaData::getWidth)
            .def("getImageSize", &MediaData::getImageSize)
            .def("getTotalFrameCount", &MediaData::getTotalFrameCount)
            .def("getFilename", &MediaData::getFilename)
            .def("getMediaType", &MediaData::getMediaType)
            .def("getStorageType", &MediaData::getStorageType)
            .def("findNearestSnapFrame", &MediaData::findNearestSnapFrame, py::arg("frame_id"))
            .def("cloneForWorker", &MediaData::cloneForWorker)

            // --- Bit depth ---
            .def("is8Bit", &MediaData::is8Bit)
            .def("is32Bit", &MediaData::is32Bit)

            // --- Frame data access (copy — per-frame) ---
            .def(
                    "getRawData8",
                    [](MediaData & self, int frame) {
                        return self.getRawData8(frame);
                    },
                    py::arg("frame"),
                    "Get raw 8-bit data for a frame as a list of uint8")

            .def(
                    "getRawData32",
                    [](MediaData & self, int frame) {
                        return self.getRawData32(frame);
                    },
                    py::arg("frame"),
                    "Get raw 32-bit data for a frame as a list of float")

            // --- TimeFrame ---
            .def("setTimeFrame", &MediaData::setTimeFrame, py::arg("time_frame"))
            .def("getTimeFrame", &MediaData::getTimeFrame)

            .def("__repr__", [](MediaData & self) {
                return "MediaData(" + std::to_string(self.getWidth()) + "x" +
                       std::to_string(self.getHeight()) + ", frames=" +
                       std::to_string(self.getTotalFrameCount()) + ")";
            });
}
