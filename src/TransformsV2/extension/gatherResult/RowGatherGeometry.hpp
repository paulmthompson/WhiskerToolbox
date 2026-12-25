/**
 * @file RowGatherGeometry.hpp
 * @brief Helpers for resolving tensor row-pipeline gather windows and sample times without throwing
 *
 * Parses and executes per-column `row_pipeline_json` definitions against row-defining
 * `DigitalIntervalSeries`, returning either transformed `DigitalIntervalSeries` gather windows
 * or row-aligned `DigitalEventSeries` sample times via `std::expected<..., PipelineError>`.
 *
 * @note Owns row-axis geometry resolution for interval-backed tensor columns; column value
 *       extraction and `ColumnProviderFn` assembly live in `GatherPipelineExecutor` and `TensorColumnBuilders`.
 */

#ifndef TRANSFORMS_V2_EXTENSION_GATHER_RESULT_ROW_GATHER_GEOMETRY_HPP
#define TRANSFORMS_V2_EXTENSION_GATHER_RESULT_ROW_GATHER_GEOMETRY_HPP

#include "TransformsV2/core/PipelineError.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <string_view>
#include <variant>

class DigitalEventSeries;
class DigitalIntervalSeries;

namespace Neuralyzer::Gather {

using RowPipelineGeometry = std::variant<
        std::shared_ptr<DigitalIntervalSeries const>,
        std::shared_ptr<DigitalEventSeries const>>;

/**
 * @brief Check whether row-pipeline JSON represents identity row geometry.
 *
 * @param row_pipeline_json Embedded row-pipeline JSON string.
 * @return `true` when empty/whitespace or containing no executable steps, or `PipelineError` on malformed JSON.
 */
[[nodiscard]] std::expected<bool, Transforms::V2::PipelineError>
isIdentityRowPipelineJson(std::string_view row_pipeline_json);

/**
 * @brief Resolve interval-row gather windows for a tensor column.
 */
[[nodiscard]] std::expected<std::shared_ptr<DigitalIntervalSeries const>, Transforms::V2::PipelineError>
resolveIntervalGatherWindows(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        std::string_view row_pipeline_json,
        std::size_t expected_row_count);

/**
 * @brief Resolve interval-row pipeline output as gather windows or sample times.
 */
[[nodiscard]] std::expected<RowPipelineGeometry, Transforms::V2::PipelineError>
resolveIntervalRowPipelineGeometry(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        std::string_view row_pipeline_json,
        std::size_t expected_row_count);

}// namespace Neuralyzer::Gather

#endif// TRANSFORMS_V2_EXTENSION_GATHER_RESULT_ROW_GATHER_GEOMETRY_HPP
