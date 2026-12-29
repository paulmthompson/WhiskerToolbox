/**
 * @file SampleAtTick.hpp
 * @brief Payload-bound instant-sample transform evaluating a target `AnalogTimeSeries` at `tick + offset`
 *
 * Samples a target `AnalogTimeSeries` resolved via `ComputeContext::payload_provider` at the
 * physical timestamp `t_query = tick + offset` using a strictly causal preceding lookup
 * (`max { t_k <= t_query }` within `[first_tick, last_tick]`, returning `quiet_NaN` outside
 * `[first_tick, last_tick]` so future samples never leak backward across gaps or sub-sample
 * queries).
 *
 * @note Read-only `AnalogTimeSeries` lookup via `IPayloadProvider`; never allocates
 *       `EntityRegistry` slots or mutates source containers.
 */
#ifndef NEURALYZER_V2_SAMPLE_AT_TICK_HPP
#define NEURALYZER_V2_SAMPLE_AT_TICK_HPP

#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/ClockTicksReflector.hpp"

#include <cstdint>
#include <string>

struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {

struct ComputeContext;

/**
 * @brief Parameters for `SampleAtTick` (`ClockTicks -> float`).
 */
struct SampleAtTickParams {
    /// Session authoring key resolved via `EntityRegistry::findContainerByKey` when `resolved_source_id == 0`.
    std::string source_key;

    /// Optional pre-bound `ContainerEntity` raw ID (`0` = resolve dynamically from `source_key`).
    std::uint64_t resolved_source_id = 0;

    /// Signed physical `ClockTicks` offset added to the input `tick` before sampling.
    ClockTicks offset{0};
};

/**
 * @brief Annotate `ParameterSchema` metadata for `SampleAtTickParams`.
 */
void annotateSampleAtTickSchema(ParameterSchema & schema);

/**
 * @brief Sample a target `AnalogTimeSeries` at `tick + params.offset` using strictly causal
 *        preceding lookup (`upper_bound - 1` over sample timestamps within `[first_tick, last_tick]`).
 *
 * Returns `std::numeric_limits<float>::quiet_NaN()` when `ctx.payload_provider` is null, @p tick or
 * `params.offset` holds the unresolved `int64_t::min()` sentinel, the target is missing or not an
 * `AnalogTimeSeries`, the series is empty, or `tick + params.offset` lies strictly outside
 * `[first_tick, last_tick]`.
 */
[[nodiscard]] float sampleAtTick(
        ClockTicks const & tick,
        SampleAtTickParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_SAMPLE_AT_TICK_HPP
