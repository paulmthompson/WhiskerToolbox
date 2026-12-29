#include "TransformPipeline.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "extension/ParameterBinding.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <optional>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::ElementFor_t;

namespace {

void populatePipelineStepRecipesAndStencil(
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance) {
    using namespace Neuralyzer::Entity::Lineage;
    auto const & registry = ElementRegistry::instance();
    auto const & catalog = TransformCouplingCatalog::instance();

    out_provenance.steps.clear();
    out_provenance.steps.reserve(pipeline.size());
    CouplingStencil composed = pipeline.hasPreReductions()
                                       ? CouplingStencil{GlobalMomentCoupling{.couples_all_times = true}}
                                       : CouplingStencil{PointwiseCoupling{}};

    for (std::size_t i = 0U; i < pipeline.size(); ++i) {
        auto const & step = pipeline.getStep(i);
        std::string const params_json =
                registry.serializeParameters(step.transform_name, step.params);
        CouplingStencil const step_stencil =
                catalog.resolveStencil(step.transform_name, params_json);
        composed = composeCouplingStencils(composed, step_stencil);
        out_provenance.steps.push_back(StepRecipe{
                .operation_name = step.transform_name,
                .params_json = params_json});
    }
    out_provenance.stencil = composed;
}

[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipelineInternal(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) {
    if (pipeline.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    auto & registry = ElementRegistry::instance();

    bool has_container_step = false;
    for (size_t i = 0; i < pipeline.size(); ++i) {
        if (registry.isContainerTransform(pipeline.getStep(i).transform_name)) {
            has_container_step = true;
            break;
        }
    }

    if (has_container_step) {
        DataTypeVariant current = input;
        bool has_composed_mapping = false;
        Neuralyzer::Entity::Lineage::MappingDescriptor composed_mapping{
                Neuralyzer::Entity::Lineage::AffineBijection1To1{}};

        for (size_t i = 0; i < pipeline.size(); ++i) {
            if (ctx.shouldCancel()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::Cancelled,
                        .step_index = i,
                        .message = "Computation cancelled"});
            }
            auto const & step = pipeline.getStep(i);
            if (registry.isContainerTransform(step.transform_name)) {
                std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor> step_emitted_map;
                ComputeContext step_ctx = ctx;
                if (out_provenance != nullptr) {
                    step_ctx.output_mapping = &step_emitted_map;
                }
                auto next_data = registry.executeContainerTransformDynamic(
                        step.transform_name, current, step.params, step_ctx);
                if (!next_data.has_value()) {
                    next_data.error().step_index = i;
                    return std::unexpected(std::move(next_data.error()));
                }
                if (out_provenance != nullptr) {
                    auto step_map = step_emitted_map.has_value()
                                            ? std::move(*step_emitted_map)
                                            : deriveContainerTransformMapping(current, *next_data);
                    composed_mapping = has_composed_mapping
                                               ? composeSequentialMappings(composed_mapping, step_map)
                                               : std::move(step_map);
                    has_composed_mapping = true;
                }
                current = std::move(*next_data);
            } else {
                TransformPipeline single_step_pipeline;
                single_step_pipeline.addStep(step);
                PipelineExecutionProvenance step_prov;
                auto step_res = std::visit(
                        [&](auto const & ptr) -> std::expected<DataTypeVariant, PipelineError> {
                            using T = typename std::remove_reference_t<decltype(*ptr)>;
                            if (!ptr) {
                                return std::unexpected(PipelineError{
                                        .code = PipelineErrorCode::MissingInputSource,
                                        .step_index = i,
                                        .operation_name = step.transform_name,
                                        .message = "Input container pointer is null"});
                            }
                            if constexpr (Neuralyzer::TypeTraits::HasDataTraits<T> &&
                                          requires { ptr->elements(); }) {
                                return single_step_pipeline.execute<T>(
                                        *ptr, out_provenance ? &step_prov : nullptr, ctx);
                            } else {
                                return std::unexpected(PipelineError{
                                        .code = PipelineErrorCode::InputTypeMismatch,
                                        .step_index = i,
                                        .operation_name = step.transform_name,
                                        .message = "Unsupported input container type in variant"});
                            }
                        },
                        current);
                if (!step_res.has_value()) {
                    step_res.error().step_index = i;
                    return std::unexpected(std::move(step_res.error()));
                }
                if (out_provenance != nullptr) {
                    composed_mapping = has_composed_mapping
                                               ? composeSequentialMappings(composed_mapping, step_prov.mapping)
                                               : std::move(step_prov.mapping);
                    has_composed_mapping = true;
                }
                current = std::move(*step_res);
            }
        }
        if (out_provenance != nullptr) {
            out_provenance->mapping = std::move(composed_mapping);
            populatePipelineStepRecipesAndStencil(pipeline, *out_provenance);
        }
        return current;
    }

    auto result = std::visit(
            [&](auto const & ptr) -> std::expected<DataTypeVariant, PipelineError> {
                using T = typename std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "Input container pointer is null"});
                }
                if constexpr (Neuralyzer::TypeTraits::HasDataTraits<T> &&
                              requires { ptr->elements(); }) {
                    return pipeline.execute<T>(*ptr, out_provenance, ctx);
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::InputTypeMismatch,
                            .message = "Unsupported input container type in variant"});
                }
            },
            input);
    if (!result.has_value()) {
        return result;
    }
    if (out_provenance != nullptr) {
        populatePipelineStepRecipesAndStencil(pipeline, *out_provenance);
    }
    return result;
}

}// namespace

Neuralyzer::Entity::Lineage::MappingDescriptor deriveContainerTransformMapping(
        DataTypeVariant const & input,
        DataTypeVariant const & output) {
    using namespace Neuralyzer::Entity::Lineage;

    if (auto const * out_analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&output);
        out_analog_ptr != nullptr && *out_analog_ptr != nullptr) {
        auto const & out_analog = **out_analog_ptr;

        struct FrameBlock {
            TimeFrameIndex time{0};
            std::size_t src_flat_start{0U};
            std::uint32_t src_count{0U};
        };

        auto build_ragged_to_analog = [&](auto const & ragged_input) -> MappingDescriptor {
            std::vector<FrameBlock> blocks;
            bool strictly_sorted = true;
            std::size_t src_flat_cursor = 0U;
            for (auto const & elem: ragged_input.elements()) {
                TimeFrameIndex const t = extractTime(elem);
                if (blocks.empty() || t != blocks.back().time) {
                    if (!blocks.empty() && t <= blocks.back().time) {
                        strictly_sorted = false;
                    }
                    blocks.push_back(FrameBlock{
                            .time = t,
                            .src_flat_start = src_flat_cursor,
                            .src_count = 1U});
                } else {
                    ++blocks.back().src_count;
                }
                ++src_flat_cursor;
            }

            std::size_t const out_count = out_analog.getNumSamples();
            if (blocks.size() != out_count) {
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }

            if (!strictly_sorted) {
                std::ranges::stable_sort(blocks, {}, &FrameBlock::time);
            }

            auto const & out_time_storage = out_analog.getTimeStorage();
            if (!out_time_storage) {
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }
            for (std::size_t dst_idx = 0U; dst_idx < out_count; ++dst_idx) {
                if (out_time_storage->getTimeFrameIndexAt(dst_idx) != blocks[dst_idx].time) {
                    return TimeGroupedMapping{
                            .kind = TimeGroupKind::AllToOneByTime,
                            .retained_src_frame_rle = {}};
                }
            }

            if (strictly_sorted) {
                if (src_flat_cursor == out_count) {
                    return AffineBijection1To1{.element_count = out_count, .src_offset = 0};
                }
                std::vector<std::pair<TimeFrameIndex, std::uint32_t>> rle_counts;
                rle_counts.reserve(blocks.size());
                for (auto const & blk: blocks) {
                    rle_counts.emplace_back(blk.time, blk.src_count);
                }
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle =
                                TimeGroupedMapping::encodeFrameCountsRle(rle_counts)};
            }

            std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
            dst_src_pairs.reserve(src_flat_cursor);
            for (std::size_t dst_idx = 0U; dst_idx < blocks.size(); ++dst_idx) {
                auto const & blk = blocks[dst_idx];
                for (std::uint32_t k = 0U; k < blk.src_count; ++k) {
                    dst_src_pairs.emplace_back(
                            dst_idx,
                            blk.src_flat_start + static_cast<std::size_t>(k));
                }
            }
            return PiecewiseRunMap::fromIndexPairs(dst_src_pairs);
        };

        if (auto const * pts = std::get_if<std::shared_ptr<PointData>>(&input);
            pts != nullptr && *pts != nullptr) {
            return build_ragged_to_analog(**pts);
        }
        if (auto const * lines = std::get_if<std::shared_ptr<LineData>>(&input);
            lines != nullptr && *lines != nullptr) {
            return build_ragged_to_analog(**lines);
        }
        if (auto const * masks = std::get_if<std::shared_ptr<MaskData>>(&input);
            masks != nullptr && *masks != nullptr) {
            return build_ragged_to_analog(**masks);
        }
        if (auto const * ragged_analog = std::get_if<std::shared_ptr<RaggedAnalogTimeSeries>>(&input);
            ragged_analog != nullptr && *ragged_analog != nullptr) {
            return build_ragged_to_analog(**ragged_analog);
        }
    }

    auto const in_count = Neuralyzer::TypeTraits::variantElementCount(input);
    auto const out_count = Neuralyzer::TypeTraits::variantElementCount(output);
    if (in_count.has_value() && out_count.has_value() && *in_count == *out_count) {
        return AffineBijection1To1{.element_count = *out_count};
    }
    return TimeGroupedMapping{
            .kind = TimeGroupKind::AllToOneByTime,
            .retained_src_frame_rle = {}};
}

Neuralyzer::Entity::Lineage::MappingDescriptor composeSequentialMappings(
        Neuralyzer::Entity::Lineage::MappingDescriptor const & first,
        Neuralyzer::Entity::Lineage::MappingDescriptor const & second) {
    using namespace Neuralyzer::Entity::Lineage;
    auto const * a1 = std::get_if<AffineBijection1To1>(&first);
    auto const * a2 = std::get_if<AffineBijection1To1>(&second);
    if (a1 != nullptr && a2 != nullptr && a1->element_count == a2->element_count) {
        return AffineBijection1To1{
                .element_count = a2->element_count,
                .src_offset = a1->src_offset + a2->src_offset};
    }
    auto const * bm1 = std::get_if<BitmaskSurvivor1To1>(&first);
    if (bm1 != nullptr) {
        if (a2 != nullptr && a2->src_offset == 0 && a2->element_count == bm1->survivorCount()) {
            return *bm1;
        }
        if (auto const * bm2 = std::get_if<BitmaskSurvivor1To1>(&second)) {
            if (bm2->sourceCount() != bm1->survivorCount()) {
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }
            std::vector<std::size_t> composed_survivors;
            composed_survivors.reserve(bm2->survivorCount());
            for (std::size_t dst_idx = 0U; dst_idx < bm2->survivorCount(); ++dst_idx) {
                if (auto const mid_idx = bm2->mapDstToSrc(dst_idx)) {
                    if (auto const src_idx = bm1->mapDstToSrc(*mid_idx)) {
                        composed_survivors.push_back(*src_idx);
                    }
                }
            }
            return BitmaskSurvivor1To1::fromSurvivorIndices(bm1->sourceCount(), composed_survivors);
        }
    }
    if (a1 != nullptr && a1->src_offset == 0) {
        if (auto const * bm2 = std::get_if<BitmaskSurvivor1To1>(&second);
            bm2 != nullptr && bm2->sourceCount() == a1->element_count) {
            return *bm2;
        }
        if (auto const * tg2 = std::get_if<TimeGroupedMapping>(&second)) {
            return *tg2;
        }
    }
    if (a2 != nullptr && a2->src_offset == 0) {
        if (auto const * tg1 = std::get_if<TimeGroupedMapping>(&first);
            tg1 != nullptr && !tg1->retained_src_frame_rle.empty()) {
            std::size_t total_frames = 0U;
            for (auto const & run: tg1->retained_src_frame_rle) {
                total_frames += static_cast<std::size_t>(run.frame_run_length);
            }
            if (total_frames == a2->element_count) {
                return *tg1;
            }
        }
    }
    if ((std::holds_alternative<PiecewiseRunMap>(first) ||
         std::holds_alternative<PiecewiseRunMap>(second)) &&
        !std::holds_alternative<TimeGroupedMapping>(first) &&
        !std::holds_alternative<TimeGroupedMapping>(second)) {
        return composeFlatIndexMappings(first, second);
    }
    return TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime, .retained_src_frame_rle = {}};
}

Neuralyzer::Entity::Lineage::CouplingStencil composeCouplingStencils(
        Neuralyzer::Entity::Lineage::CouplingStencil const & upstream,
        Neuralyzer::Entity::Lineage::CouplingStencil const & downstream) noexcept {
    using namespace Neuralyzer::Entity::Lineage;
    if (std::holds_alternative<PointwiseCoupling>(upstream)) {
        return downstream;
    }
    if (std::holds_alternative<PointwiseCoupling>(downstream)) {
        return upstream;
    }
    if (auto const * g_down = std::get_if<GlobalMomentCoupling>(&downstream)) {
        if (g_down->couples_all_times) {
            return *g_down;
        }
    }
    if (auto const * g_up = std::get_if<GlobalMomentCoupling>(&upstream)) {
        if (g_up->couples_all_times) {
            return *g_up;
        }
    }
    auto const * w1 = std::get_if<WindowStencil>(&upstream);
    auto const * w2 = std::get_if<WindowStencil>(&downstream);
    if (w1 != nullptr && w2 != nullptr && w1->in_clock_ticks == w2->in_clock_ticks) {
        return WindowStencil{
                .past_extent = w1->past_extent + w2->past_extent,
                .future_extent = w1->future_extent + w2->future_extent,
                .in_clock_ticks = w1->in_clock_ticks,
                .noise_variance_gain = std::min(w1->noise_variance_gain, w2->noise_variance_gain),
                .second_moment_h2 = w1->second_moment_h2 + w2->second_moment_h2};
    }
    auto const * iv1 = std::get_if<IntervalWindowCoupling>(&upstream);
    auto const * iv2 = std::get_if<IntervalWindowCoupling>(&downstream);
    if (iv1 != nullptr && iv2 != nullptr) {
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{iv1->pre_offset_ticks.getValue() + iv2->pre_offset_ticks.getValue()},
                .post_offset_ticks = ClockTicks{iv1->post_offset_ticks.getValue() + iv2->post_offset_ticks.getValue()}};
    }
    if (iv1 != nullptr && w2 != nullptr && w2->in_clock_ticks) {
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{iv1->pre_offset_ticks.getValue() + w2->past_extent},
                .post_offset_ticks = ClockTicks{iv1->post_offset_ticks.getValue() + w2->future_extent}};
    }
    if (w1 != nullptr && w1->in_clock_ticks && iv2 != nullptr) {
        return IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{iv2->pre_offset_ticks.getValue() + w1->past_extent},
                .post_offset_ticks = ClockTicks{iv2->post_offset_ticks.getValue() + w1->future_extent}};
    }
    return GlobalMomentCoupling{.couples_all_times = true};
}

// ============================================================================
// Batch Variant Helpers
// ============================================================================

bool pushToBatch(BatchVariant & batch, ElementVariant const & element) {
    return std::visit(
            [&](auto & vec, auto const & elem) -> bool {
                using VecT = std::decay_t<decltype(vec)>;
                using ElemT = std::decay_t<decltype(elem)>;
                if constexpr (std::is_same_v<typename VecT::value_type, ElemT>) {
                    vec.push_back(elem);
                    return true;
                } else {
                    return false;
                }
            },
            batch, element);
}

BatchVariant initBatchFromElement(ElementVariant const & element) {
    return std::visit(
            [](auto const & elem) -> BatchVariant {
                using ElemT = std::decay_t<decltype(elem)>;
                return std::vector<ElemT>{elem};
            },
            element);
}

size_t getBatchSize(BatchVariant const & batch) {
    return std::visit([](auto const & vec) { return vec.size(); }, batch);
}

void clearBatch(BatchVariant & batch) {
    std::visit([](auto & vec) { vec.clear(); }, batch);
}

// ============================================================================
// Transform Pipeline
// ============================================================================

std::expected<TransformPipeline, PipelineError>
TransformPipeline::withBoundParameters(PipelineValueStore const & store) const {
    TransformPipeline bound = *this;

    for (std::size_t i = 0U; i < bound.steps_.size(); ++i) {
        auto & step = bound.steps_[i];
        if (step.hasBindings()) {
            auto const * element_meta = ElementRegistry::instance().getMetadata(step.transform_name);
            auto const * container_meta = ElementRegistry::instance().getContainerMetadata(step.transform_name);
            auto const params_type = element_meta     ? element_meta->params_type
                                     : container_meta ? container_meta->params_type
                                                      : std::type_index(typeid(void));
            auto bound_params = applyBindingsErased(
                    params_type,
                    step.params,
                    step.param_bindings,
                    store);
            if (!bound_params.has_value()) {
                bound_params.error().step_index = i;
                if (bound_params.error().operation_name.empty()) {
                    bound_params.error().operation_name = step.transform_name;
                }
                return std::unexpected(std::move(bound_params.error()));
            }
            step.params = std::move(bound_params->value);
        }
    }

    return bound;
}

std::expected<TransformPipeline::CompiledElementBatchChain, PipelineError>
TransformPipeline::compileElementBatchSteps(
        std::type_index const initial_input_type,
        std::size_t const begin_step,
        std::size_t const end_step) const {
    if (begin_step > end_step || end_step > steps_.size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .step_index = begin_step,
                .message = "Element batch step slice is out of bounds"});
    }

    auto const & registry = ElementRegistry::instance();
    CompiledElementBatchChain compiled;
    compiled.steps.reserve(end_step - begin_step);

    std::type_index expected_in_type = initial_input_type;
    for (std::size_t i = begin_step; i < end_step; ++i) {
        auto const & step = steps_[i];
        auto const * meta = registry.getMetadata(step.transform_name);
        if (meta == nullptr) {
            if (registry.isContainerTransform(step.transform_name)) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Element batch execution does not support container transforms: " +
                                   step.transform_name});
            }
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Transform not found: " + step.transform_name});
        }
        if (meta->is_time_grouped) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Element batch execution does not support time-grouped transforms: " +
                               step.transform_name});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch for transform: " + step.transform_name});
        }
        auto executor = registry.createTypedExecutor(
                step.transform_name,
                TypeTriple{
                        .input_type = meta->input_type,
                        .output_type = meta->output_type,
                        .params_type = meta->params_type},
                step.params);
        if (!executor.has_value()) {
            executor.error().step_index = i;
            return std::unexpected(std::move(executor.error()));
        }
        compiled.steps.emplace_back(
                step.transform_name,
                std::shared_ptr<IParamExecutor const>(std::move(*executor)));
        expected_in_type = meta->output_type;
    }

    compiled.output_type = expected_in_type;
    return compiled;
}

std::expected<BatchVariant *, PipelineError> TransformPipeline::runCompiledBatchSteps(
        std::span<CompiledBatchStep const> const batch_steps,
        BatchVariant & primary,
        ComputeContext const & ctx,
        BatchVariant & scratch,
        std::size_t const base_step_index) {
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .step_index = base_step_index,
                .message = "Computation cancelled"});
    }

    BatchVariant * curr = &primary;
    BatchVariant * next = &scratch;
    for (std::size_t idx = 0U; idx < batch_steps.size(); ++idx) {
        auto const & [step_name, exec_ptr] = batch_steps[idx];
        if (auto ok = exec_ptr->executeBatchErased(step_name, *curr, *next, ctx);
            !ok.has_value()) {
            if (!ok.error().step_index.has_value()) {
                ok.error().step_index = base_step_index + idx;
            }
            return std::unexpected(std::move(ok.error()));
        }
        if (ctx.shouldCancel()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::Cancelled,
                    .step_index = base_step_index + idx,
                    .operation_name = step_name,
                    .message = "Computation cancelled"});
        }
        std::swap(curr, next);
    }
    return curr;
}

std::expected<BatchVariant, PipelineError> TransformPipeline::executeElementBatch(
        BatchVariant input,
        ComputeContext const & ctx,
        std::size_t const begin_step,
        std::optional<std::size_t> const end_step) const {
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .step_index = begin_step,
                .message = "Computation cancelled"});
    }

    std::size_t const resolved_end = end_step.value_or(steps_.size());
    if (begin_step > resolved_end || resolved_end > steps_.size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .step_index = begin_step,
                .message = "Element batch step slice is out of bounds"});
    }
    if (begin_step == resolved_end) {
        return input;
    }

    if (hasPreReductions()) {
        if (begin_step != 0U) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .step_index = begin_step,
                    .message = "executeElementBatch() cannot apply pre-reductions when begin_step > 0"});
        }
        PipelineValueStore store;
        auto pre_ok = std::visit(
                [&](auto const & vec) -> std::expected<void, PipelineError> {
                    using ElemT = typename std::decay_t<decltype(vec)>::value_type;
                    return executePreReductions<ElemT>(std::span<ElemT const>{vec}, store);
                },
                input);
        if (!pre_ok.has_value()) {
            return std::unexpected(std::move(pre_ok.error()));
        }
        if (auto bind_ok = applyBindingsToSteps(store); !bind_ok.has_value()) {
            return std::unexpected(std::move(bind_ok.error()));
        }
    }

    std::type_index const initial_type = std::visit(
            [](auto const & vec) -> std::type_index {
                using ElemT = typename std::decay_t<decltype(vec)>::value_type;
                return std::type_index(typeid(ElemT));
            },
            input);

    auto compiled = compileElementBatchSteps(initial_type, begin_step, resolved_end);
    if (!compiled.has_value()) {
        return std::unexpected(std::move(compiled.error()));
    }

    if (compiled->steps.empty()) {
        return input;
    }

    if (getBatchSize(input) <= kL1BatchChunkSize) {
        BatchVariant scratch;
        auto final_batch =
                runCompiledBatchSteps(compiled->steps, input, ctx, scratch, begin_step);
        if (!final_batch.has_value()) {
            return std::unexpected(std::move(final_batch.error()));
        }
        return std::move(**final_batch);
    }

    return std::visit(
            [&](auto const & full_in_vec) -> std::expected<BatchVariant, PipelineError> {
                using InElem = typename std::decay_t<decltype(full_in_vec)>::value_type;
                std::size_t const total_count = full_in_vec.size();

                std::vector<InElem> init_chunk;
                init_chunk.reserve(kL1BatchChunkSize);
                BatchVariant chunk_a = std::move(init_chunk);
                BatchVariant chunk_b;

                BatchVariant accumulated_out;
                bool out_initialized = false;

                for (std::size_t offset = 0U; offset < total_count; offset += kL1BatchChunkSize) {
                    std::size_t const chunk_end = std::min(offset + kL1BatchChunkSize, total_count);
                    auto * in_chunk = std::get_if<std::vector<InElem>>(&chunk_a);
                    if (in_chunk == nullptr) {
                        in_chunk = &chunk_a.emplace<std::vector<InElem>>();
                        in_chunk->reserve(kL1BatchChunkSize);
                    } else {
                        in_chunk->clear();
                    }
                    in_chunk->insert(
                            in_chunk->end(),
                            full_in_vec.begin() + static_cast<std::ptrdiff_t>(offset),
                            full_in_vec.begin() + static_cast<std::ptrdiff_t>(chunk_end));

                    auto final_chunk = runCompiledBatchSteps(
                            compiled->steps, chunk_a, ctx, chunk_b, begin_step);
                    if (!final_chunk.has_value()) {
                        return std::unexpected(std::move(final_chunk.error()));
                    }

                    auto append_ok = std::visit(
                            [&](auto & out_chunk_vec) -> std::expected<void, PipelineError> {
                                using OutElem = typename std::decay_t<decltype(out_chunk_vec)>::value_type;
                                if (!out_initialized) {
                                    auto & dst = accumulated_out.emplace<std::vector<OutElem>>();
                                    dst.reserve(total_count);
                                    out_initialized = true;
                                }
                                auto * dst = std::get_if<std::vector<OutElem>>(&accumulated_out);
                                if (dst == nullptr) {
                                    return std::unexpected(PipelineError{
                                            .code = PipelineErrorCode::OutputTypeMismatch,
                                            .message = "Chunked batch execution changed output type across chunks"});
                                }
                                dst->insert(
                                        dst->end(),
                                        std::make_move_iterator(out_chunk_vec.begin()),
                                        std::make_move_iterator(out_chunk_vec.end()));
                                return {};
                            },
                            **final_chunk);
                    if (!append_ok.has_value()) {
                        return std::unexpected(std::move(append_ok.error()));
                    }
                }
                return accumulated_out;
            },
            input);
}

std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
TransformPipeline::buildTypeErasedFunction(
        PipelineStep const & step,
        TransformMetadata const * meta) {
    if (meta == nullptr) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnknownTransform,
                .operation_name = step.transform_name,
                .message = "Transform not found: " + step.transform_name});
    }
    return buildTypeErasedFunctionWithParams(
            step, meta->input_type, meta->output_type, meta->params_type);
}

std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
TransformPipeline::buildTypeErasedFunctionWithParams(
        PipelineStep const & step,
        std::type_index input_type,
        std::type_index output_type,
        std::type_index params_type) {
    auto & registry = ElementRegistry::instance();

    auto executor = registry.createTypedExecutor(
            step.transform_name,
            TypeTriple{.input_type = input_type, .output_type = output_type, .params_type = params_type},
            step.params);
    if (!executor.has_value()) {
        return std::unexpected(std::move(executor.error()));
    }
    auto shared_executor = std::shared_ptr<IParamExecutor const>(std::move(*executor));

    return std::function<ElementVariant(ElementVariant)>{
            [exec = std::move(shared_executor),
             name = step.transform_name](ElementVariant const & input) -> ElementVariant {
                auto res = exec->execute(name, input);
                assert(res.has_value());
                return std::move(*res);
            }};
}

std::expected<DataTypeVariant, PipelineError> executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx) {
    return executePipelineInternal(input, pipeline, nullptr, ctx);
}

std::expected<DataTypeVariant, PipelineError> executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx) {
    return executePipelineInternal(input, pipeline, &out_provenance, ctx);
}

template<typename InputContainer>
std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute(
        InputContainer const & input,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) const {
    if (steps_.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    auto & registry = ElementRegistry::instance();
    using InputElement = ElementFor_t<InputContainer>;

    PipelineValueStore store;
    if (hasPreReductions()) {
        if constexpr (requires { input.getAnalogTimeSeries(); }) {
            auto data_span = input.getAnalogTimeSeries();
            if (auto ok = executePreReductions<float>(data_span, store); !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        } else if constexpr (requires { input.getData(); }) {
            auto const & data = input.getData();
            std::span<InputElement const> data_span(data.data(), data.size());
            if (auto ok = executePreReductions<InputElement>(data_span, store); !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        }
        if (auto ok = applyBindingsToSteps(store); !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }
    }

    std::vector<Segment> segments;
    bool is_ragged = InputContainer::DataTraits::is_ragged;
    std::type_index expected_in_type = typeid(InputElement);

    for (size_t i = 0; i < steps_.size(); ++i) {
        auto const & step = steps_[i];
        auto const * meta = registry.getMetadata(step.transform_name);
        if (!meta) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Transform not found: " + step.transform_name});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch for transform: " + step.transform_name});
        }

        if (meta->is_time_grouped) {
            Segment seg;
            seg.is_element_wise = false;
            seg.step_indices = {i};
            seg.input_type = meta->input_type;
            seg.output_type = meta->output_type;
            auto executor = registry.createTimeGroupedExecutor(
                    step.transform_name,
                    TypeTriple{.input_type = meta->input_type, .output_type = meta->output_type, .params_type = meta->params_type},
                    step.params);
            if (!executor.has_value()) {
                executor.error().step_index = i;
                return std::unexpected(std::move(executor.error()));
            }
            auto shared_executor = std::shared_ptr<ITimeGroupedParamExecutor const>(std::move(*executor));
            seg.time_grouped_fn = [exec = std::move(shared_executor),
                                   name = step.transform_name](BatchVariant const & input_batch)
                    -> std::expected<BatchVariant, PipelineError> {
                return exec->execute(name, input_batch);
            };
            segments.push_back(std::move(seg));

            is_ragged = !meta->produces_single_output;
        } else {
            if (!segments.empty() && segments.back().is_element_wise) {
                segments.back().step_indices.push_back(i);
                segments.back().output_type = meta->output_type;
            } else {
                Segment seg;
                seg.is_element_wise = true;
                seg.step_indices = {i};
                seg.input_type = meta->input_type;
                seg.output_type = meta->output_type;
                segments.push_back(std::move(seg));
            }
        }
        expected_in_type = meta->output_type;
    }

    for (auto & seg: segments) {
        if (seg.is_element_wise) {
            std::size_t const seg_begin = seg.step_indices.front();
            std::size_t const seg_end = seg.step_indices.back() + 1U;
            auto compiled = compileElementBatchSteps(seg.input_type, seg_begin, seg_end);
            if (!compiled.has_value()) {
                return std::unexpected(std::move(compiled.error()));
            }
            seg.batch_steps = std::move(compiled->steps);
        }
    }

    auto wrap_out = [](auto expected_ptr) -> std::expected<DataTypeVariant, PipelineError> {
        if (!expected_ptr.has_value()) {
            return std::unexpected(std::move(expected_ptr.error()));
        }
        return DataTypeVariant{std::move(*expected_ptr)};
    };

    std::type_index const final_type = segments.back().output_type;

    if (final_type == typeid(float)) {
        if (is_ragged) {
            return wrap_out(executeImpl<InputContainer, RaggedAnalogTimeSeries>(
                    input, segments, out_provenance, ctx));
        }
        return wrap_out(executeImpl<InputContainer, AnalogTimeSeries>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Mask2D)) {
        return wrap_out(executeImpl<InputContainer, MaskData>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Line2D)) {
        return wrap_out(executeImpl<InputContainer, LineData>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Point2D<float>)) {
        return wrap_out(executeImpl<InputContainer, PointData>(
                input, segments, out_provenance, ctx));
    }
    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .message = "Unsupported output element type: " + std::string(final_type.name())});
}

template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<RaggedAnalogTimeSeries>(
        RaggedAnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<AnalogTimeSeries>(
        AnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<MaskData>(
        MaskData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<LineData>(
        LineData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<PointData>(
        PointData const &, PipelineExecutionProvenance *, ComputeContext const &) const;

}// namespace Neuralyzer::Transforms::V2
