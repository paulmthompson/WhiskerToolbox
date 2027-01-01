/**
 * @file PipelineFuzzFixtures.cpp
 * @brief Implementation of shared `TransformsV2` typed pipeline decoders, seed collectors,
 *        and framework-agnostic output/provenance verifiers.
 */

#include "stochastic/PipelineFuzzFixtures.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityId.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"
#include "TransformsV2/algorithms/TickToInterval/TickToInterval.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::TestStochastic {

namespace {

using Entity::Lineage::AffineBijection1To1;
using Entity::Lineage::BitmaskSurvivor1To1;
using Entity::Lineage::PiecewiseRunMap;
using Entity::Lineage::TimeGroupedMapping;
using Transforms::V2::ElementRegistry;
using Transforms::V2::makePipelineStepDescriptor;
using Transforms::V2::makeRangeReductionDescriptor;
using Transforms::V2::NoReductionParams;
using Transforms::V2::PipelineExecutionProvenance;
using Transforms::V2::RangeReductionRegistry;
using Transforms::V2::resolveTypeChain;
using Transforms::V2::RowInputDescriptor;
using Transforms::V2::Examples::loadPipelineFromDescriptor;
using Transforms::V2::Examples::loadStepFromDescriptor;
using Transforms::V2::Examples::PipelineDescriptor;
using Transforms::V2::Examples::PipelineMetadata;
using Transforms::V2::Examples::PipelineStepDescriptor;
using Transforms::V2::Examples::PreReductionStepDescriptor;
using Transforms::V2::Examples::savePipelineToJson;
using TypeTraits::tryDmDataTypeToContainerTypeIndex;
using TypeTraits::TypeIndexMapper;
using TypeTraits::variantContainerTypeIndex;
using TypeTraits::variantElementCount;

[[nodiscard]] std::vector<std::string> collectNumericFieldNames(ParameterSchema const * schema) {
    std::vector<std::string> names;
    if (schema == nullptr) {
        return names;
    }
    for (ParameterFieldDescriptor const & f: schema->fields) {
        if (!f.is_vector && !f.is_variant &&
            (f.type_name == "float" || f.type_name == "double" ||
             f.type_name == "int" || f.type_name == "int64_t")) {
            names.push_back(f.name);
        }
    }
    return names;
}

[[nodiscard]] PipelineStepDescriptor synthesizeStepFromSchema(
        ElementRegistry const & reg,
        std::string const & transform_name,
        FuzzStepSpec const & step_spec,
        std::size_t const step_idx,
        std::span<std::string const> const sample_target_keys = {}) {
    std::string const step_id = "step_" + std::to_string(step_idx);

    if (transform_name == "SampleAtTick" && !sample_target_keys.empty()) {
        std::int64_t offset = static_cast<std::int64_t>(step_spec.transform_selector % 9U) - 4;
        if (!step_spec.numeric_knobs.empty() && std::isfinite(step_spec.numeric_knobs[0])) {
            offset = clampFiniteToInt64(step_spec.numeric_knobs[0], -50, 50, offset);
        }
        Transforms::V2::SampleAtTickParams const params{
                .source_key = sample_target_keys[step_spec.transform_selector % sample_target_keys.size()],
                .resolved_source_id = 0U,
                .offset = ClockTicks{offset}};
        if (auto built = makePipelineStepDescriptor(
                    transform_name, rfl::json::write(params), step_id)) {
            return std::move(*built);
        }
    }

    if (transform_name == "TickToInterval" && !step_spec.allow_out_of_range_params) {
        auto clamp_window = [](std::span<double const> const knobs,
                               std::size_t const idx,
                               ClockTicks const default_ticks) {
            if (idx < knobs.size() && std::isfinite(knobs[idx])) {
                return ClockTicks{static_cast<std::int64_t>(finiteAbsModUint32(knobs[idx], 41U))};
            }
            return default_ticks;
        };
        Transforms::V2::TickToIntervalParams const params{
                .pre = clamp_window(step_spec.numeric_knobs, 0U, ClockTicks{10}),
                .post = clamp_window(step_spec.numeric_knobs, 1U, ClockTicks{20})};
        if (auto built = makePipelineStepDescriptor(
                    transform_name, rfl::json::write(params), step_id)) {
            return std::move(*built);
        }
    }

    if (ParameterSchema const * schema = reg.getParameterSchema(transform_name);
        schema != nullptr && !schema->fields.empty() &&
        (!step_spec.numeric_knobs.empty() || !step_spec.choice_knobs.empty())) {
        std::string const params_json = SchemaParamSynthesizer::synthesizeJsonFromKnobs(
                *schema,
                DeterministicKnobSlice{
                        .numeric_knobs = step_spec.numeric_knobs,
                        .choice_knobs = step_spec.choice_knobs,
                        .fallback_seed = step_spec.transform_selector,
                        .allow_out_of_range = step_spec.allow_out_of_range_params});
        if (auto built = makePipelineStepDescriptor(transform_name, params_json, step_id)) {
            if (step_spec.allow_out_of_range_params || loadStepFromDescriptor(*built)) {
                return std::move(*built);
            }
        }
    }

    return makePipelineStepDescriptor(transform_name, "{}", step_id)
            .value_or(PipelineStepDescriptor{.step_id = step_id, .transform_name = transform_name});
}

[[nodiscard]] std::vector<std::string> floatReductionsForContainer(
        std::type_index const container_type) {
    auto const red_elem = Gather::reductionElementTypeForContainer(container_type);
    if (!red_elem.has_value()) {
        return {};
    }
    auto const & red_reg = RangeReductionRegistry::instance();
    std::vector<std::string> out;
    for (std::string const & name: red_reg.getReductionsForInputType(*red_elem)) {
        auto const * meta = red_reg.getMetadata(name);
        if (meta != nullptr && Gather::isFloatCompatibleReductionOutput(meta->output_type)) {
            out.push_back(name);
        }
    }
    std::ranges::sort(out);
    return out;
}

[[nodiscard]] bool isDeterministicFastElementTransform(
        ElementRegistry const & reg,
        std::string const & name,
        bool const has_sample_targets) {
    if (name == "SumReductionWithContext" ||
        (name == "SampleAtTick" && !has_sample_targets)) {
        return false;
    }
    auto const * meta = reg.getMetadata(name);
    return meta != nullptr && !meta->is_multi_input && !meta->is_time_grouped &&
           meta->is_deterministic && !meta->is_expensive;
}

[[nodiscard]] std::vector<std::string> sortedDirectElementTransforms(
        ElementRegistry const & reg,
        std::type_index const input_type,
        bool const has_sample_targets) {
    std::vector<std::string> out;
    for (std::string const & name: reg.getTransformsForInputType(input_type)) {
        if (isDeterministicFastElementTransform(reg, name, has_sample_targets)) {
            out.push_back(name);
        }
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

}// namespace

TypedTransformChain buildTypedTransformChain(
        std::type_index const start_container,
        TypedTransformChainOptions const & options) {
    TypedTransformChain result;
    if (options.max_steps == 0U) {
        return result;
    }

    auto const & reg = ElementRegistry::instance();
    std::type_index running_container = start_container;
    result.step_names.reserve(options.max_steps);
    bool used_expensive_step = false;

    auto const is_valid_output = [&](std::type_index const out_type) -> bool {
        if (out_type == std::type_index(typeid(void))) {
            return false;
        }
        if (options.require_dm_data_type_output) {
            return TypeTraits::containerTypeIndexToDmDataType(out_type).has_value();
        }
        return true;
    };

    for (std::size_t step_idx = 0U; step_idx < options.max_steps; ++step_idx) {
        auto candidates = reg.getCompatibleTransformsForContainer(
                running_container, /*include_multi_input=*/false);
        if (options.eligibility_predicate) {
            std::erase_if(candidates, [&](std::string const & name) {
                return !options.eligibility_predicate(name);
            });
        }
        if (options.allow_at_most_one_expensive_step && used_expensive_step) {
            std::erase_if(candidates, [&](std::string const & name) {
                return reg.isExpensiveTransform(name);
            });
        }
        if (candidates.empty()) {
            break;
        }

        std::vector<std::string> preferred;
        if (options.preferred_output_predicate) {
            for (std::string const & cand: candidates) {
                result.step_names.push_back(cand);
                auto const chain = resolveTypeChain(start_container, result.step_names);
                result.step_names.pop_back();
                if (chain.all_valid && is_valid_output(chain.output_container_type) &&
                    options.preferred_output_predicate(chain.output_container_type)) {
                    preferred.push_back(cand);
                }
            }
        }
        auto const & pool = !preferred.empty() ? preferred : candidates;

        std::size_t const start_pick =
                options.pick_start_index
                        ? (options.pick_start_index(step_idx, pool.size()) % pool.size())
                        : 0U;
        bool appended = false;
        for (std::size_t offset = 0U; offset < pool.size(); ++offset) {
            std::string const & cand = pool[(start_pick + offset) % pool.size()];
            result.step_names.push_back(cand);
            auto const chain = resolveTypeChain(start_container, result.step_names);
            if (chain.all_valid && is_valid_output(chain.output_container_type)) {
                running_container = chain.output_container_type;
                result.output_container_type = chain.output_container_type;
                if (reg.isExpensiveTransform(cand)) {
                    used_expensive_step = true;
                }
                appended = true;
                break;
            }
            result.step_names.pop_back();
        }
        if (!appended) {
            break;
        }
    }

    return result;
}

std::optional<PipelineDescriptor> decodeTypedPipelineDescriptorForContainerType(
        std::type_index const start_container,
        std::span<FuzzStepSpec const> const step_specs,
        std::span<FuzzPreReductionSpec const> const pre_reduction_specs) {
    if (step_specs.empty()) {
        return std::nullopt;
    }

    auto const & reg = ElementRegistry::instance();
    auto const chain = buildTypedTransformChain(
            start_container,
            TypedTransformChainOptions{
                    .max_steps = step_specs.size(),
                    .allow_at_most_one_expensive_step = true,
                    .pick_start_index =
                            [&](std::size_t const step_idx, std::size_t const pool_size) {
                                return static_cast<std::size_t>(
                                               step_specs[step_idx].transform_selector) %
                                       pool_size;
                            }});
    auto const & chosen_names = chain.step_names;

    if (chosen_names.empty()) {
        return std::nullopt;
    }

    PipelineDescriptor descriptor;
    descriptor.metadata = PipelineMetadata{
            .name = "FuzzTypedTransformsV2Pipeline",
            .version = "1.0"};

    for (std::size_t s = 0U; s < chosen_names.size(); ++s) {
        descriptor.steps.push_back(synthesizeStepFromSchema(reg, chosen_names[s], step_specs[s], s));
    }

    if (!pre_reduction_specs.empty() &&
        start_container != std::type_index(typeid(DigitalEventSeries))) {
        if (auto const red_elem_opt = TypeIndexMapper::tryContainerToElement(start_container)) {
            auto const & red_reg = RangeReductionRegistry::instance();
            auto red_names = red_reg.getReductionsForInputType(*red_elem_opt);
            std::ranges::sort(red_names);
            if (!red_names.empty()) {
                std::vector<PreReductionStepDescriptor> pre_steps;
                std::map<std::string, std::string> step0_bindings;
                auto const bindable_fields =
                        collectNumericFieldNames(reg.getParameterSchema(chosen_names[0]));

                for (std::size_t r = 0U; r < pre_reduction_specs.size(); ++r) {
                    auto const & rg = pre_reduction_specs[r];
                    std::string const & r_name =
                            red_names[static_cast<std::size_t>(rg.reduction_selector) %
                                      red_names.size()];
                    std::string const store_key = "fuzz_val_" + std::to_string(r);

                    PreReductionStepDescriptor pre_desc;
                    pre_desc.reduction_name = r_name;
                    pre_desc.output_key = store_key;
                    if (!rg.reduction_knobs.empty()) {
                        auto const * red_meta = red_reg.getMetadata(r_name);
                        bool const has_custom_params =
                                red_meta != nullptr &&
                                red_meta->params_type != std::type_index(typeid(NoReductionParams));
                        if (has_custom_params || step_specs[0].allow_out_of_range_params) {
                            double const k0 =
                                    std::isfinite(rg.reduction_knobs[0])
                                            ? std::clamp(rg.reduction_knobs[0], -100.0, 100.0)
                                            : 0.0;
                            rfl::Generic::Object red_obj;
                            red_obj["threshold"] = rfl::Generic{k0};
                            std::string const cand_json = rfl::json::write(rfl::Generic{red_obj});
                            if (step_specs[0].allow_out_of_range_params ||
                                !red_reg.validateParametersJson(r_name, cand_json).has_value()) {
                                pre_desc.parameters = rfl::Generic{std::move(red_obj)};
                            }
                        }
                    }
                    pre_steps.push_back(std::move(pre_desc));

                    if (!bindable_fields.empty()) {
                        std::string const & field_name =
                                bindable_fields[static_cast<std::size_t>(rg.target_field_selector) %
                                                bindable_fields.size()];
                        step0_bindings[field_name] = store_key;
                    }
                }
                descriptor.pre_reductions = std::move(pre_steps);
                if (!step0_bindings.empty()) {
                    descriptor.steps[0].param_bindings = std::move(step0_bindings);
                }
            }
        }
    }

    return descriptor;
}

std::optional<PipelineDescriptor> decodeTypedPipelineDescriptor(
        DataTypeVariant const & input,
        std::vector<FuzzStepSpec> const & step_specs,
        std::vector<FuzzPreReductionSpec> const & pre_reduction_specs) {
    return decodeTypedPipelineDescriptorForContainerType(
            variantContainerTypeIndex(input), step_specs, pre_reduction_specs);
}

std::optional<PipelineDescriptor> decodeTypedContainerToScalarDescriptor(
        std::type_index const start_container,
        std::span<FuzzStepSpec const> const step_specs,
        std::uint16_t const reduction_selector) {
    auto const & reg = ElementRegistry::instance();
    PipelineDescriptor desc;
    std::type_index terminal_container = start_container;

    auto direct_reds = floatReductionsForContainer(start_container);
    bool const want_pre_step =
            direct_reds.empty() || (!step_specs.empty() && (reduction_selector % 2U == 1U));

    if (want_pre_step) {
        auto candidates =
                reg.getCompatibleTransformsForContainer(start_container, /*include_multi_input=*/false);
        std::erase_if(candidates, [&](std::string const & name) {
            if (name == "SumReductionWithContext" || reg.isExpensiveTransform(name)) {
                return true;
            }
            if (auto const * cm = reg.getContainerMetadata(name)) {
                return !cm->is_deterministic;
            }
            if (auto const * em = reg.getMetadata(name)) {
                return !em->is_deterministic;
            }
            return true;
        });

        std::vector<std::pair<std::string, std::type_index>> reducible_steps;
        for (std::string const & cand: candidates) {
            std::vector<std::string> const one{cand};
            auto const chain = resolveTypeChain(start_container, one);
            if (chain.all_valid && !floatReductionsForContainer(chain.output_container_type).empty()) {
                reducible_steps.emplace_back(cand, chain.output_container_type);
            }
        }
        if (!reducible_steps.empty()) {
            FuzzStepSpec const s0 =
                    step_specs.empty() ? FuzzStepSpec{.transform_selector = reduction_selector}
                                       : step_specs[0];
            auto const & [chosen_name, out_ctype] =
                    reducible_steps[static_cast<std::size_t>(s0.transform_selector) %
                                    reducible_steps.size()];
            desc.steps.push_back(synthesizeStepFromSchema(reg, chosen_name, s0, 0U));
            terminal_container = out_ctype;
            direct_reds = floatReductionsForContainer(terminal_container);
        }
    }

    if (direct_reds.empty()) {
        return std::nullopt;
    }
    std::string const & chosen_red =
            direct_reds[static_cast<std::size_t>(reduction_selector) % direct_reds.size()];
    desc.range_reduction = makeRangeReductionDescriptor(chosen_red);

    auto loaded = loadPipelineFromDescriptor(desc);
    if (!loaded || !Transforms::V2::pipelineProducesFloat(start_container, loaded.value())) {
        return std::nullopt;
    }
    return desc;
}

std::optional<PipelineDescriptor> decodeTypedRowPipelineDescriptor(
        RowInputDescriptor const & row_input,
        std::span<FuzzStepSpec const> const step_specs,
        std::type_index const target_output_type,
        std::span<std::string const> const sample_target_keys) {
    std::uint16_t const sel = step_specs.empty() ? 0U : step_specs[0].transform_selector;
    auto const & reg = ElementRegistry::instance();

    // 1. ContainerCohort row domain -> container-to-scalar reduction
    if (row_input.entity_kind == EntityKind::ContainerEntity &&
        row_input.dereferenced_value_type != std::type_index(typeid(TensorData))) {
        if (target_output_type != std::type_index(typeid(float))) {
            return std::nullopt;
        }
        return decodeTypedContainerToScalarDescriptor(
                row_input.dereferenced_value_type, step_specs, sel);
    }

    // 2. 2D TensorData block row domain -> deterministic TensorData -> TensorData container transform
    if (row_input.dereferenced_value_type == std::type_index(typeid(TensorData))) {
        if (target_output_type != std::type_index(typeid(TensorData))) {
            return std::nullopt;
        }
        auto cands = reg.getContainerTransformsForInputType(typeid(TensorData));
        std::erase_if(cands, [&](std::string const & name) {
            auto const * cm = reg.getContainerMetadata(name);
            return cm == nullptr || cm->is_multi_input || !cm->is_deterministic ||
                   cm->is_expensive ||
                   cm->output_container_type != std::type_index(typeid(TensorData));
        });
        std::ranges::sort(cands);
        if (cands.empty()) {
            return std::nullopt;
        }
        FuzzStepSpec const s0 =
                step_specs.empty() ? FuzzStepSpec{.transform_selector = sel} : step_specs[0];
        PipelineDescriptor desc;
        desc.steps.push_back(synthesizeStepFromSchema(
                reg, cands[static_cast<std::size_t>(sel) % cands.size()], s0, 0U));
        return desc;
    }

    // 3. Element-level 1..2-step chains from row_input -> target_output_type
    bool const has_sample = !sample_target_keys.empty();
    std::vector<std::string> step0_cands =
            sortedDirectElementTransforms(reg, row_input.dereferenced_value_type, has_sample);
    if (row_input.entity_kind.has_value() &&
        *row_input.entity_kind != EntityKind::ContainerEntity) {
        auto const eid_cands = sortedDirectElementTransforms(reg, typeid(EntityId), has_sample);
        step0_cands.insert(step0_cands.end(), eid_cands.begin(), eid_cands.end());
        std::ranges::sort(step0_cands);
        step0_cands.erase(std::ranges::unique(step0_cands).begin(), step0_cands.end());
    }

    std::vector<std::vector<std::string>> one_step_paths;
    std::vector<std::vector<std::string>> two_step_paths;
    for (std::string const & t0: step0_cands) {
        auto const * m0 = reg.getMetadata(t0);
        if (m0 == nullptr) {
            continue;
        }
        if (m0->output_type == target_output_type) {
            one_step_paths.push_back({t0});
        }
        for (std::string const & t1:
             sortedDirectElementTransforms(reg, m0->output_type, has_sample)) {
            auto const * m1 = reg.getMetadata(t1);
            if (m1 != nullptr && m1->output_type == target_output_type) {
                two_step_paths.push_back({t0, t1});
            }
        }
    }

    bool const prefer_two =
            !two_step_paths.empty() &&
            (one_step_paths.empty() || (step_specs.size() >= 2U && (sel % 2U == 1U)));
    auto const & pool = prefer_two ? two_step_paths : one_step_paths;
    if (pool.empty()) {
        return std::nullopt;
    }

    auto const & chosen_path = pool[static_cast<std::size_t>(sel) % pool.size()];
    PipelineDescriptor desc;
    for (std::size_t i = 0U; i < chosen_path.size(); ++i) {
        FuzzStepSpec const s_spec =
                (i < step_specs.size()) ? step_specs[i]
                                        : FuzzStepSpec{.transform_selector = static_cast<std::uint16_t>(sel + i)};
        desc.steps.push_back(
                synthesizeStepFromSchema(reg, chosen_path[i], s_spec, i, sample_target_keys));
    }
    return desc;
}

std::vector<std::tuple<std::string, FuzzContainerSpec>> collectRegisteredUnaryPipelineJsonSeeds() {
    std::vector<std::tuple<std::string, FuzzContainerSpec>> seeds;
    auto const & reg = ElementRegistry::instance();

    auto const make_default_root = [](DM_DataType const dt) {
        return FuzzContainerSpec{
                .data_type = dt,
                .clock_mode = 0U,
                .tensor_cols = 2U,
                .samples = {
                        FuzzSamplePayload{.time_offset = 0, .primary = 1.0f, .secondary = 2.0f, .sub_count = 3},
                        FuzzSamplePayload{.time_offset = 5, .primary = 3.5f, .secondary = 1.5f, .sub_count = 4},
                        FuzzSamplePayload{.time_offset = 12, .primary = -2.0f, .secondary = 4.0f, .sub_count = 3},
                        FuzzSamplePayload{.time_offset = 20, .primary = 6.0f, .secondary = 0.5f, .sub_count = 2}}};
    };

    std::set<std::string> emitted;
    for (DM_DataType const dt: kSynthesizableContainerDataTypes) {
        auto const ctype_opt = tryDmDataTypeToContainerTypeIndex(dt);
        if (!ctype_opt.has_value()) {
            continue;
        }
        for (std::string const & tname:
             reg.getCompatibleTransformsForContainer(*ctype_opt, /*include_multi_input=*/false)) {
            std::vector<std::string> const one_step{tname};
            auto const chain = resolveTypeChain(*ctype_opt, one_step);
            if (!chain.all_valid || !emitted.insert(tname).second) {
                continue;
            }
            PipelineDescriptor desc;
            if (auto step = makePipelineStepDescriptor(tname, "{}", "seed_0")) {
                desc.steps.push_back(std::move(*step));
                seeds.emplace_back(savePipelineToJson(desc), make_default_root(dt));
            }
        }
    }

    if (reg.hasTransform("ZScoreNormalizeV2")) {
        PipelineDescriptor bound_desc;
        bound_desc.pre_reductions = {
                PreReductionStepDescriptor{
                        .reduction_name = "MeanValueRaw",
                        .output_key = "computed_mean"},
                PreReductionStepDescriptor{
                        .reduction_name = "StdValueRaw",
                        .output_key = "computed_std"}};
        bound_desc.steps = {
                PipelineStepDescriptor{
                        .step_id = "zscore",
                        .transform_name = "ZScoreNormalizeV2",
                        .param_bindings = std::map<std::string, std::string>{
                                {"mean", "computed_mean"},
                                {"std_dev", "computed_std"}}}};
        seeds.emplace_back(savePipelineToJson(bound_desc), make_default_root(DM_DataType::Analog));
    }

    return seeds;
}

std::optional<std::string> verifyPipelineOutputAndProvenance(
        DataTypeVariant const & input,
        DataTypeVariant const & output,
        PipelineExecutionProvenance const & provenance) {
    auto struct_err = std::visit(
            [](auto const & ptr) -> std::optional<std::string> {
                if (!ptr) {
                    return "Output container shared_ptr is null";
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    if (!ptr->getTimeStorage()) {
                        return "AnalogTimeSeries output has null TimeIndexStorage";
                    }
                    if (ptr->getTimeStorage()->size() != ptr->getNumSamples()) {
                        return "AnalogTimeSeries TimeIndexStorage size mismatch";
                    }
                    auto const & ts = *ptr->getTimeStorage();
                    for (std::size_t i = 1U; i < ts.size(); ++i) {
                        if (ts.getTimeFrameIndexAt(i - 1U) > ts.getTimeFrameIndexAt(i)) {
                            return "AnalogTimeSeries timestamps are not sorted";
                        }
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    std::size_t const n = ptr->size();
                    bool const rel = ptr->storesRelativeTimes();
                    for (std::size_t i = 1U; i < n; ++i) {
                        bool const ordered =
                                rel ? (ptr->getStoredRelativeEvent(i - 1U) <=
                                       ptr->getStoredRelativeEvent(i))
                                    : (ptr->getStoredEvent(i - 1U) <= ptr->getStoredEvent(i));
                        if (!ordered) {
                            return "DigitalEventSeries events are not sorted";
                        }
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::size_t const n = ptr->size();
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(i);
                        if (iv.start > iv.end) {
                            return "DigitalIntervalSeries interval has start > end";
                        }
                        if (ptr->layout() == IntervalLayout::Disjoint && i > 0U) {
                            TimeFrameInterval const prev = ptr->getStoredInterval(i - 1U);
                            if (prev.end > iv.start) {
                                return "Disjoint DigitalIntervalSeries contains overlapping intervals";
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    if (!ptr->isEmpty()) {
                        if (ptr->ndim() < 1U) {
                            return "Non-empty TensorData has ndim < 1";
                        }
                        if (ptr->numRows() != ptr->rows().count()) {
                            return "TensorData numRows() != RowDescriptor::count()";
                        }
                    }
                }
                return std::nullopt;
            },
            output);
    if (struct_err.has_value()) {
        return struct_err;
    }

    if (provenance.steps.empty()) {
        return "PipelineExecutionProvenance::steps is empty";
    }

    std::size_t const in_count = variantElementCount(input).value_or(0U);
    std::size_t const out_count = variantElementCount(output).value_or(0U);

    return std::visit(
            [&](auto const & m) -> std::optional<std::string> {
                using M = std::decay_t<decltype(m)>;
                if constexpr (std::is_same_v<M, AffineBijection1To1>) {
                    if (m.element_count != out_count) {
                        return "AffineBijection1To1::element_count != output count";
                    }
                    if (out_count > 0U) {
                        auto const first_src = m.mapDstToSrc(0U);
                        auto const last_src = m.mapDstToSrc(out_count - 1U);
                        if (!first_src.has_value() || !last_src.has_value() ||
                            *first_src >= in_count || *last_src >= in_count) {
                            return "AffineBijection1To1 maps output index outside [0, input_count)";
                        }
                    }
                } else if constexpr (std::is_same_v<M, BitmaskSurvivor1To1>) {
                    if (m.sourceCount() != in_count || m.survivorCount() != out_count) {
                        return "BitmaskSurvivor1To1 source/survivor counts mismatch container sizes";
                    }
                } else if constexpr (std::is_same_v<M, PiecewiseRunMap>) {
                    for (auto const & run: m.runs()) {
                        if (run.count > 0U &&
                            (run.dst_start + run.count > out_count ||
                             run.src_start + run.count > in_count)) {
                            return "PiecewiseRunMap run exceeds input/output bounds";
                        }
                    }
                    for (auto const & outlier: m.outliers()) {
                        if (outlier.dst_idx >= out_count || outlier.src_idx >= in_count) {
                            return "PiecewiseRunMap outlier exceeds input/output bounds";
                        }
                    }
                } else if constexpr (std::is_same_v<M, TimeGroupedMapping>) {
                    std::size_t rle_total = 0U;
                    for (std::size_t i = 0U; i < m.retained_src_frame_rle.size(); ++i) {
                        auto const & blk = m.retained_src_frame_rle[i];
                        rle_total += static_cast<std::size_t>(blk.frame_run_length) *
                                     static_cast<std::size_t>(blk.elements_per_frame);
                        if (i > 0U) {
                            auto const & prev = m.retained_src_frame_rle[i - 1U];
                            if (prev.start_frame.getValue() +
                                        static_cast<std::int64_t>(prev.frame_run_length) >
                                blk.start_frame.getValue()) {
                                return "TimeGroupedMapping RLE blocks are not ascending";
                            }
                        }
                    }
                    if (rle_total > in_count) {
                        return "TimeGroupedMapping RLE element total exceeds input count";
                    }
                }
                return std::nullopt;
            },
            provenance.mapping);
}

}// namespace Neuralyzer::TestStochastic
