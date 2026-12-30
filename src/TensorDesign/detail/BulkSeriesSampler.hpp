/**
 * @file BulkSeriesSampler.hpp
 * @brief Bulk $O(N)$ row-axis sampling over `AnalogTimeSeries` and `RaggedAnalogTimeSeries` pipeline outputs
 *
 * Evaluates scalar column values across an entire table row axis in a single linear pass over a
 * container-level `AnalogTimeSeries` or `RaggedAnalogTimeSeries` output without constructing per-row
 * `GatherResult` views. Same-clock `RowType::TimeFrameIndex` tables sample directly in storage-index
 * space (or copy contiguous dense buffers 1-to-1), while cross-clock and discrete `ClockTicks` row
 * axes align through physical `ClockTicks` bounded to `[first_tick, last_tick]`, emitting `quiet_NaN`
 * on out-of-bounds queries and missing sparse frames.
 *
 * @note Internal `TensorDesign` read-only sampling helper; mutates zero workspace or `EntityRegistry` state.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_BULK_SERIES_SAMPLER_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_BULK_SERIES_SAMPLER_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "TensorDesign/detail/RowSourceExtractor.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <expected>
#include <memory>
#include <string_view>
#include <vector>

class TimeFrame;

namespace Neuralyzer::TensorDesign::detail {

/**
 * @brief Sample @p series_output (`AnalogTimeSeries` or `RaggedAnalogTimeSeries`) across all rows in @p rows.
 */
[[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
sampleFloatSeriesAtRowAxis(
        DataTypeVariant const & series_output,
        ExtractedRowAxis const & rows,
        std::shared_ptr<TimeFrame const> const & fallback_series_tf,
        std::string_view column_name);

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_BULK_SERIES_SAMPLER_HPP
