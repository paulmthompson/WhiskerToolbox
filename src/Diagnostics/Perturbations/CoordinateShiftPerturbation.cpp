/**
 * @file CoordinateShiftPerturbation.cpp
 * @brief Implementation of deterministic per-axis coordinate-shift perturbation helpers.
 */

#include "Diagnostics/Perturbations/CoordinateShiftPerturbation.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/AnalogDataStorage.hpp"
#include "AnalogTimeSeries/storage/VectorAnalogDataStorage.hpp"
#include "CoreGeometry/points.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <cmath>
#include <cstddef>
#include <exception>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Diagnostics {

std::expected<std::shared_ptr<PointData>, std::string>
shiftPointDataAxis(
        PointData const & src,
        CoordinateShiftParams params) {
    if (params.axis >= 2) {
        return std::unexpected("CoordinateShiftPerturbation: PointData axis must be 0 (x) or 1 (y)");
    }
    if (!std::isfinite(params.delta)) {
        return std::unexpected("CoordinateShiftPerturbation: delta must be finite");
    }

    std::vector<std::pair<TimeFrameIndex, Point2D<float>>> pairs;
    pairs.reserve(src.getTotalEntryCount());

    if (params.axis == 0) {
        for (auto const elem: src.elements()) {
            Point2D<float> p = elem.data();
            p.x += params.delta;
            pairs.emplace_back(elem.time(), p);
        }
    } else {
        for (auto const elem: src.elements()) {
            Point2D<float> p = elem.data();
            p.y += params.delta;
            pairs.emplace_back(elem.time(), p);
        }
    }

    auto shifted = std::make_shared<PointData>(std::move(pairs));
    shifted->setTimeFrame(src.getTimeFrame());
    shifted->setImageSize(src.getImageSize());
    return shifted;
}

std::expected<std::shared_ptr<AnalogTimeSeries>, std::string>
shiftAnalogAxis(
        AnalogTimeSeries const & src,
        CoordinateShiftParams params) {
    if (params.axis != 0) {
        return std::unexpected("CoordinateShiftPerturbation: AnalogTimeSeries only supports axis 0");
    }
    if (!std::isfinite(params.delta)) {
        return std::unexpected("CoordinateShiftPerturbation: delta must be finite");
    }

    std::size_t const n = src.getNumSamples();
    std::vector<float> vals(n);
    auto const span = src.getAnalogTimeSeries();
    if (span.size() == n) {
        for (std::size_t i = 0; i < n; ++i) {
            vals[i] = span[i] + params.delta;
        }
    } else {
        std::size_t i = 0;
        for (auto const sample: src.getAllSamples()) {
            vals[i++] = sample.value() + params.delta;
        }
    }

    auto shifted = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(vals))),
            src.getTimeStorage());
    shifted->setTimeFrame(src.getTimeFrame());
    return shifted;
}

std::expected<std::shared_ptr<TensorData>, std::string>
shiftTensor2DColumn(
        TensorData const & src,
        CoordinateShiftParams params) {
    if (src.ndim() != 2 || src.numRows() == 0 || src.numColumns() == 0) {
        return std::unexpected("CoordinateShiftPerturbation: TensorData must be non-empty 2D");
    }
    if (params.axis >= src.numColumns()) {
        return std::unexpected("CoordinateShiftPerturbation: column axis out of range");
    }
    if (!std::isfinite(params.delta)) {
        return std::unexpected("CoordinateShiftPerturbation: delta must be finite");
    }

    try {
        std::size_t const n_rows = src.numRows();
        std::size_t const n_cols = src.numColumns();
        std::vector<float> flat = src.materializeFlat();
        for (std::size_t r = 0; r < n_rows; ++r) {
            flat[r * n_cols + params.axis] += params.delta;
        }
        return std::make_shared<TensorData>(TensorData::create2D(
                flat,
                n_rows,
                n_cols,
                src.rows(),
                src.columnNames(),
                src.getTimeFrame()));
    } catch (std::exception const & ex) {
        return std::unexpected(
                std::string("CoordinateShiftPerturbation: failed to shift TensorData column: ") + ex.what());
    }
}

}// namespace Neuralyzer::Diagnostics
