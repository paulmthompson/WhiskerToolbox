/**
 * @file PointCoordinate.cpp
 * @brief Implementation of PointData coordinate projection.
 */

#include "PointCoordinate.hpp"

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Points/Point_Data.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

[[nodiscard]] float coordinateValue(
        Point2D<float> const & point,
        PointCoordinateComponent coordinate) {
    switch (coordinate) {
        case PointCoordinateComponent::X:
            return point.x;
        case PointCoordinateComponent::Y:
            return point.y;
    }
    return point.x;
}

}// namespace

std::shared_ptr<RaggedAnalogTimeSeries> pointCoordinate(
        PointData const & input,
        PointCoordinateParams const & params,
        ComputeContext const & ctx) {
    auto builder = RaggedAnalogTimeSeries::builder();
    builder.reserve(input.getTotalEntryCount());

    std::size_t processed = 0;
    for (auto const elem: input.elements()) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }

        builder.append(
                elem.time(),
                coordinateValue(elem.data(), params.coordinate));
        ++processed;
    }

    if (processed > 0) {
        ctx.reportProgress(100);
    }
    return std::move(builder).build(input.getTimeFrame());
}

}// namespace Neuralyzer::Transforms::V2::Examples
