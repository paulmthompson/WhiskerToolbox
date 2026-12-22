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
    if (auto const it = _overrides.find(transform_name); it != _overrides.end()) {
        return it->second;
    }

    TransformFuzzRule rule{};
    auto const & reg = Transforms::V2::ElementRegistry::instance();
    std::string const name_str{transform_name};

    if (auto const * cmeta = reg.getContainerMetadata(name_str)) {
        rule.skip_pipeline_fuzz = cmeta->is_multi_input;
        rule.skip_metamorphic_replay = !cmeta->is_deterministic;
        rule.is_expensive = cmeta->is_expensive;
        return rule;
    }

    if (auto const * emeta = reg.getMetadata(name_str)) {
        rule.skip_pipeline_fuzz = emeta->is_multi_input;
        rule.skip_metamorphic_replay = !emeta->is_deterministic;
        rule.is_expensive = emeta->is_expensive;
        return rule;
    }

    rule.skip_pipeline_fuzz = true;
    rule.skip_metamorphic_replay = true;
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
                     "NormalizeTimeValueV2",
                     "NormalizeEventTimeValueV2",
                     "NormalizeClockTicksValueV2",
                     "NormalizeSampleTimeValueV2"}) {
            c.setRuleOverride(
                    bound_name,
                    TransformFuzzRule{
                            .skip_pipeline_fuzz = true,
                            .skip_metamorphic_replay = true});
        }

        // Same-type container transforms whose Mode 2 revisions change sample count or relocate
        // timestamps rather than preserving 1:1 element counts and timestamps.
        for (char const * shifting_name: {
                     "AnalogDifference",
                     "ShiftDigitalEventSeries",
                     "NormalizeDigitalEventSeriesRelative"}) {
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

        // Stateful run-merging / greedy-lockout detectors whose TransformCouplingCatalog stencil
        // reports local lockout/duration extents rather than whole-session cascading coupling:
        // still verified under Mode 1 / Mode 2 IdentityContracts, but skip local-window Laws M1/M2.
        c.setRuleOverride(
                "AnalogIntervalThreshold",
                TransformFuzzRule{
                        .skip_pipeline_fuzz = false,
                        .skip_metamorphic_replay = true,
                        .out_of_place_contract = IdentityContract::DerivedTransformMapping,
                        .mode2_in_place_contract = IdentityContract::CoalesceOrBranch});

        c.setRuleOverride(
                "AnalogEventThreshold",
                TransformFuzzRule{
                        .skip_pipeline_fuzz = false,
                        .skip_metamorphic_replay = true,
                        .out_of_place_contract = IdentityContract::DerivedTransformMapping,
                        .mode2_in_place_contract = IdentityContract::CoalesceOrBranch});

        return c;
    }();
    return catalog;
}

}// namespace Neuralyzer::Entity::OracleV2
