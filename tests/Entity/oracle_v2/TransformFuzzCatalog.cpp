/**
 * @file TransformFuzzCatalog.cpp
 * @brief Default sidecar rules and `ElementRegistry` auto-resolution for `TransformsV2` fuzzing.
 */
#include "oracle_v2/TransformFuzzCatalog.hpp"

#include "TransformsV2/core/ElementRegistry.hpp"

#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

void TransformFuzzCatalog::setRuleOverride(std::string transform_name, TransformFuzzRule rule) {
    _overrides.insert_or_assign(std::move(transform_name), std::move(rule));
}

bool TransformFuzzCatalog::hasExplicitOverride(std::string_view const transform_name) const noexcept {
    return _overrides.contains(transform_name);
}

TransformFuzzRule TransformFuzzCatalog::resolveRule(std::string_view const transform_name) const {
    TransformFuzzRule rule{};
    auto const & reg = Transforms::V2::ElementRegistry::instance();
    std::string const name_str{transform_name};
    bool found_in_registry = false;

    if (auto const * cmeta = reg.getContainerMetadata(name_str)) {
        rule.skip_pipeline_fuzz = cmeta->is_multi_input;
        rule.skip_metamorphic_replay = !cmeta->is_deterministic;
        rule.is_expensive = cmeta->is_expensive;
        found_in_registry = true;
    } else if (auto const * emeta = reg.getMetadata(name_str)) {
        rule.skip_pipeline_fuzz = emeta->is_multi_input;
        rule.skip_metamorphic_replay = !emeta->is_deterministic;
        rule.is_expensive = emeta->is_expensive;
        found_in_registry = true;
    }

    if (auto const it = _overrides.find(transform_name); it != _overrides.end()) {
        if (!found_in_registry) {
            return it->second;
        }
        TransformFuzzRule const & ov = it->second;
        rule.out_of_place_contract = ov.out_of_place_contract;
        rule.mode2_in_place_contract = ov.mode2_in_place_contract;
        rule.skip_pipeline_fuzz = rule.skip_pipeline_fuzz || ov.skip_pipeline_fuzz;
        rule.skip_metamorphic_replay = rule.skip_metamorphic_replay || ov.skip_metamorphic_replay;
        rule.is_expensive = rule.is_expensive || ov.is_expensive;
        return rule;
    }

    if (!found_in_registry) {
        rule.skip_pipeline_fuzz = true;
        rule.skip_metamorphic_replay = true;
    }
    return rule;
}

TransformFuzzCatalog const & defaultTransformFuzzCatalog() {
    static TransformFuzzCatalog const catalog = []() {
        TransformFuzzCatalog c;

        // Transforms requiring external PipelineValueStore pre-reduction bindings cannot execute
        // standalone without value-store injection.
        for (char const * bound_name: {
                     "ZScoreNormalizeV2",
                     "SumReductionWithContext",
                     "IntervalToTick",
                     "TickToInterval",
                     "IntervalMetric",
                     "EntityTimestamp",
                     "SampleAtTick"}) {
            c.setRuleOverride(
                    bound_name,
                    TransformFuzzRule{
                            .skip_pipeline_fuzz = true,
                            .skip_metamorphic_replay = true});
        }

        // Same-type container transforms (or interval/event conversion steps participating in
        // same-type multi-step cycles) whose Mode 2 revisions change sample count or relocate
        // timestamps rather than preserving 1:1 element counts and timestamps.
        for (char const * shifting_name: {
                     "AnalogDifference",
                     "ImputeShortGaps",
                     "TensorImputeShortGaps",
                     "ShiftDigitalEventSeries",
                     "NormalizeDigitalEventSeriesRelative",
                     "EventToInterval",
                     "IntervalToEvent"}) {
            c.setRuleOverride(
                    shifting_name,
                    TransformFuzzRule{
                            .out_of_place_contract = IdentityContract::DerivedTransformMapping,
                            .mode2_in_place_contract = IdentityContract::CoalesceOrBranch});
        }

        c.setRuleOverride(
                "PruneOverlappingIntervals",
                TransformFuzzRule{
                        .out_of_place_contract = IdentityContract::DerivedTransformMapping,
                        .mode2_in_place_contract = IdentityContract::MonotonicTombstone});

        return c;
    }();
    return catalog;
}

}// namespace Neuralyzer::Entity::OracleV2
