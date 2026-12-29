/**
 * @file FilterInInterval.hpp
 * @brief Payload-bound projection transform slicing a target container over a physical `ClockTicksInterval`
 *
 * Projects a single physical `ClockTicksInterval` window onto a zero-copy `DataTypeVariant` view of
 * a target container resolved via `ComputeContext::payload_provider`. Supports all seven
 * `ClockTicksViewableContainer` types (`AnalogTimeSeries`, `RaggedAnalogTimeSeries`,
 * `DigitalEventSeries`, `DigitalIntervalSeries`, `PointData`, `LineData`, and `MaskData`), optional
 * compile-time `resolved_source_id` binding for `RenameData`- and `OverlayPayloadProvider`-safe
 * execution, and optional `[start, end)` half-open interval boundaries so contiguous bins never
 * double-count boundary events.
 *
 * @note Read-only zero-copy view projection via `IPayloadProvider`; never allocates `EntityRegistry`
 *       slots or mutates source containers.
 */
#ifndef NEURALYZER_V2_FILTER_IN_INTERVAL_HPP
#define NEURALYZER_V2_FILTER_IN_INTERVAL_HPP

#include "DataManagerTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <string>

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

struct ComputeContext;

/**
 * @brief Parameters for `FilterInInterval` (`ClockTicksInterval -> DataTypeVariant`).
 */
struct FilterInIntervalParams {
    /// Session authoring key resolved via `EntityRegistry::findContainerByKey` when `resolved_source_id == 0`.
    std::string source_key;

    /// Optional pre-bound `ContainerEntity` raw ID (`0` = resolve dynamically from `source_key`).
    std::uint64_t resolved_source_id = 0;

    /// When `true`, slices `[window.start, window.end)` (`[start, end - 1]` in integer `ClockTicks`);
    /// when `false`, slices closed `[window.start, window.end]`.
    bool half_open = false;
};

/**
 * @brief Annotate `ParameterSchema` metadata for `FilterInIntervalParams`.
 */
void annotateFilterInIntervalSchema(ParameterSchema & schema);

/**
 * @brief Slice the target container over @p window as a zero-copy `DataTypeVariant` view.
 *
 * When @p window is inverted (`start > end`), carries the unresolved `int64_t::min()` sentinel, or
 * is an empty half-open bin (`half_open && start == end`), returns a valid non-null empty view of
 * the target container type (`T::createView(ptr, ClockTicks{1}, ClockTicks{0})`). Returns a
 * null-holding `DataTypeVariant{}` when `ctx.payload_provider` is null, the target container cannot
 * be found, or the target type does not satisfy `ClockTicksViewableContainer`.
 */
[[nodiscard]] DataTypeVariant filterInInterval(
        ClockTicksInterval const & window,
        FilterInIntervalParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_FILTER_IN_INTERVAL_HPP
