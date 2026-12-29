/**
 * @file PointCoordinate.cpp
 * @brief Implementation of 2D point coordinate element projection (`Point2D<float> -> float`)
 */

#include "PointCoordinate.hpp"

#include "CoreGeometry/points.hpp"

namespace Neuralyzer::Transforms::V2::Examples {

float pointCoordinate(
        Point2D<float> const & point,
        PointCoordinateParams const & params) noexcept {
    switch (params.coordinate) {
        case PointCoordinateComponent::X:
            return point.x;
        case PointCoordinateComponent::Y:
            return point.y;
    }
    return point.x;
}

}// namespace Neuralyzer::Transforms::V2::Examples
