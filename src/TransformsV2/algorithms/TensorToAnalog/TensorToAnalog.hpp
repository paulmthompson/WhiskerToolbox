/**
 * @file TensorToAnalog.hpp
 * @brief Container transform extracting 2D `TensorData` columns as zero-copy `AnalogTimeSeries` views
 *
 * Exposes selected columns of a 2D `TensorData` as independent `AnalogTimeSeries` column views
 * sharing a single column-major `TensorColumnAnalogStorage` buffer. Preserves exact
 * `TimeIndexStorage` and `TimeFrame` on `RowType::TimeFrameIndex` tensors and allows zero-based
 * ordinal indices strictly on untimed `RowType::Ordinal` tensors (`timeFrame == nullptr`),
 * rejecting `RowType::EntityId`, `RowType::Interval`, and clock-bound `RowType::Ordinal` tensors
 * rather than fabricating timestamps onto a `TimeFrame`.
 *
 * @note Owns 2D tensor-column extraction to `AnalogTimeSeries`; multi-channel assembly in the
 *       reverse direction lives in `AnalogToTensor`.
 */

#ifndef NEURALYZER_V2_TENSOR_TO_ANALOG_HPP
#define NEURALYZER_V2_TENSOR_TO_ANALOG_HPP

#include <memory>
#include <string>
#include <vector>

class AnalogTimeSeries;
class TensorData;

namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Parameters for TensorToAnalog transform (reflect-cpp compatible)
 */
struct TensorToAnalogParams {
    /// Prefix for generated AnalogTimeSeries keys (used by DataManager integration)
    std::string output_key_prefix;

    /// Which columns to extract (0-based indices). Empty means all columns.
    std::vector<int> columns;
};

/**
 * @brief Extract columns from a 2D `TensorData` as independent `AnalogTimeSeries` views
 *
 * Each selected column wraps `TensorColumnAnalogStorage` over a shared column-major tensor handle.
 * `TimeIndexStorage` and `TimeFrame` are preserved when `input.rowType() == RowType::TimeFrameIndex`;
 * untimed `RowType::Ordinal` tensors (`timeFrame == nullptr`) receive dense `0..N-1` ordinal indices
 * with a null `TimeFrame`. Timed non-`TimeFrameIndex` tensors (`RowType::EntityId`, `RowType::Interval`,
 * or clock-bound `RowType::Ordinal`) are rejected.
 *
 * @param input   2D `TensorData` to extract columns from
 * @param params  Parameters (columns to extract, output prefix)
 * @param ctx     Compute context for progress/cancellation/logging
 * @return Vector of `AnalogTimeSeries` (one per selected column), empty on validation failure
 *
 * @pre `input.ndim() == 2`
 * @pre `input.rowType() == RowType::TimeFrameIndex` or untimed `RowType::Ordinal` (`timeFrame == nullptr`)
 * @pre All column indices in `params.columns` must be in `[0, input.numColumns())`
 */
[[nodiscard]] auto tensorToAnalog(
        TensorData const & input,
        TensorToAnalogParams const & params,
        ComputeContext const & ctx) -> std::vector<std::shared_ptr<AnalogTimeSeries>>;

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_TENSOR_TO_ANALOG_HPP
