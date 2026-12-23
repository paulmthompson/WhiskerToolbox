/**
 * @file SegmentGapPolicy.cpp
 * @brief `ParameterSchema` UI-hint annotators for `SegmentGapPolicy` and `DerivativeScaling`.
 */
#include "core/SegmentGapPolicy.hpp"

#include "ParameterSchema/ParameterSchema.hpp"

namespace Neuralyzer::Transforms::V2 {

void annotateSegmentGapPolicySchema(
        ParameterSchema & schema,
        std::string const & field_name) {
    using parameter_schema::detail::requireField;

    auto & gap_field = requireField(schema, field_name);
    gap_field.display_name = "Gap Policy";
    gap_field.tooltip =
            "Controls how physical ClockTicks gaps split execution into contiguous segments";
    gap_field.is_advanced = true;

    if (!gap_field.nested_schema) {
        return;
    }

    ParameterSchema & nested = *gap_field.nested_schema;

    auto & respect = requireField(nested, "respect_gaps");
    respect.display_name = "Respect Gaps";
    respect.tooltip =
            "Split execution at physical ClockTicks gaps instead of reading across dropouts or pauses";

    auto & max_gap = requireField(nested, "max_gap_ticks");
    max_gap.display_name = "Max Gap (ClockTicks)";
    max_gap.tooltip =
            "Explicit maximum allowed ClockTicks step between adjacent samples (unset = derive from clock cadence)";
    max_gap.min_value = 0.0;

    auto & mult = requireField(nested, "cadence_multiplier");
    mult.display_name = "Cadence Multiplier";
    mult.tooltip =
            "Multiplier over the TimeFrame nominal step used when Max Gap is unset (clamped >= 1.0)";
    mult.min_value = 1.0;

    auto & short_chunk = requireField(nested, "short_chunk_policy");
    short_chunk.display_name = "Short Chunk Policy";
    short_chunk.tooltip =
            "How to handle contiguous segments shorter than the algorithm's minimum required length";
}

void annotateDerivativeScalingSchema(
        ParameterSchema & schema,
        std::string const & field_name) {
    using parameter_schema::detail::requireField;

    auto & scaling = requireField(schema, field_name);
    scaling.display_name = "Derivative Scaling";
    scaling.tooltip =
            "PerClockTick divides by exact physical ClockTicks delta (T(b) - T(a)); "
            "PerSample computes discrete index-step differences";
}

}// namespace Neuralyzer::Transforms::V2
