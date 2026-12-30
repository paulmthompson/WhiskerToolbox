/**
 * @file TensorThreePointAngle.hpp
 * @brief Unary TransformsV2 container transform computing the vertex angle across three 2D keypoints stored as named columns of a 2D TensorData.
 *
 * Reads six named coordinate columns `(x1, y1, x2, y2, x3, y3)` per row of a 2D `TensorData`
 * and evaluates the planar angle formed at vertex `(x2, y2)` by rays toward `(x1, y1)` and
 * `(x3, y3)` using `CoreGeometry::angle_between_three_points`. Returning a single
 * `AnalogTimeSeries` preserves 1-to-1 row timing (`TimeIndexStorage` and `TimeFrame`) while
 * keeping the transform unary so standard container-pipeline and provenance machinery applies
 * without requiring ternary transform dispatch.
 *
 * @note Owns only row-wise 2D vertex-angle evaluation over an already-assembled 2D `TensorData`;
 *       does not assemble multi-container tables, manage storage I/O, or propagate uncertainty.
 */

#ifndef NEURALYZER_V2_TENSOR_THREE_POINT_ANGLE_HPP
#define NEURALYZER_V2_TENSOR_THREE_POINT_ANGLE_HPP

#include <memory>
#include <string>

class AnalogTimeSeries;
class TensorData;
struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Parameters for TensorThreePointAngle (reflect-cpp compatible).
 */
struct TensorThreePointAngleParams {
    /// Column name for first endpoint X coordinate
    std::string x1_column = "kp1_x";

    /// Column name for first endpoint Y coordinate
    std::string y1_column = "kp1_y";

    /// Column name for shared vertex X coordinate
    std::string x2_column = "kp2_x";

    /// Column name for shared vertex Y coordinate
    std::string y2_column = "kp2_y";

    /// Column name for second endpoint X coordinate
    std::string x3_column = "kp3_x";

    /// Column name for second endpoint Y coordinate
    std::string y3_column = "kp3_y";

    /// When false (default), emit unsigned interior angle in [0, 180] degrees;
    /// when true, emit signed rotation from (vertex -> p1) to (vertex -> p3) in (-180, 180] degrees.
    bool signed_angle = false;

    /// Minimum allowed Euclidean ray length; rows with shorter rays emit NaN.
    float degenerate_eps = 1e-6f;
};

/**
 * @brief Compute row-wise three-point vertex angles from six named columns of a 2D TensorData.
 *
 * Container signature: `TensorData -> AnalogTimeSeries`.
 *
 * Resolves the six coordinate columns by name, computes the vertex angle in degrees for each row
 * (emitting `NaN` for degenerate or non-finite rows), and preserves `TimeIndexStorage` and
 * `TimeFrame` when the input uses `RowType::TimeFrameIndex`. Untimed `RowType::Ordinal` tensors
 * (`timeFrame == nullptr`) receive dense zero-based ordinal indices with a null `TimeFrame`, while
 * `RowType::EntityId`, `RowType::Interval`, and clock-bound `RowType::Ordinal` tensors are rejected
 * rather than fabricating timestamps onto a `TimeFrame`.
 *
 * @param input  2D `TensorData` containing the six named coordinate columns.
 * @param params Column selection, sign convention, and degeneracy tolerance.
 * @param ctx    Compute context for progress reporting, cancellation, and diagnostics.
 * @return Owning `AnalogTimeSeries` of angles in degrees (length == `input.numRows()`),
 *         or `nullptr` if validation fails or execution is cancelled.
 *
 * @pre `input.ndim() == 2` (enforcement: logs diagnostic and returns `nullptr` otherwise)
 * @pre `input.rowType() == RowType::TimeFrameIndex` or untimed `RowType::Ordinal` (`timeFrame == nullptr`)
 * @pre All six named columns exist in `input.dimensions()` (enforcement: logs diagnostic and returns `nullptr` otherwise)
 * @pre `params.degenerate_eps >= 0.0f` and finite (enforcement: logs diagnostic and returns `nullptr` otherwise)
 * @post When non-null, `result->getNumSamples() == input.numRows()`.
 */
[[nodiscard]] auto tensorThreePointAngle(
        TensorData const & input,
        TensorThreePointAngleParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<AnalogTimeSeries>;

/**
 * @brief Annotate `ParameterSchema` with tooltips and validation hints for `TensorThreePointAngleParams`.
 *
 * @param schema Extracted `ParameterSchema` for `TensorThreePointAngleParams` to annotate in place.
 *
 * @pre `schema` was extracted from `TensorThreePointAngleParams` so all expected field descriptors exist.
 */
void annotateTensorThreePointAngleSchema(ParameterSchema & schema);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_TENSOR_THREE_POINT_ANGLE_HPP
