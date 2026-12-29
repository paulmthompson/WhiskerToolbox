/**
 * @file PointCoordinate.hpp
 * @brief Element transform projecting a 2D point onto its scalar X or Y coordinate (`Point2D<float> -> float`)
 *
 * Extracts either the horizontal (`X`) or vertical (`Y`) scalar component from a single
 * `Point2D<float>`. Defining coordinate projection at the element level allows `TransformPipeline`
 * to lift it automatically over `PointData` into `RaggedAnalogTimeSeries` via L1-batched execution
 * while also composing directly after `Point2D<float>`-producing element steps (`CalculateMaskCentroid`,
 * `ExtractLinePoint`) and point-row pipelines.
 *
 * @note Pure 1-to-1 coordinate projection; collapsing multiple points within a single timestamp
 *       into one value belongs to `PointCoordinateReduction` or downstream time-grouped reductions.
 */

#ifndef NEURALYZER_V2_POINT_COORDINATE_HPP
#define NEURALYZER_V2_POINT_COORDINATE_HPP

template<typename T>
struct Point2D;

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Coordinate component to extract from each 2D point.
 */
enum class PointCoordinateComponent {
    X,
    Y
};

/**
 * @brief Parameters for `PointCoordinate` (`Point2D<float> -> float`).
 */
struct PointCoordinateParams {
    PointCoordinateComponent coordinate{PointCoordinateComponent::X};
};

/**
 * @brief Extract the selected scalar coordinate (`X` or `Y`) from @p point.
 *
 * @param point Input 2D point
 * @param params Coordinate component selector
 * @return `point.x` when `params.coordinate == PointCoordinateComponent::X`, otherwise `point.y`
 */
[[nodiscard]] float pointCoordinate(
        Point2D<float> const & point,
        PointCoordinateParams const & params) noexcept;

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_POINT_COORDINATE_HPP
