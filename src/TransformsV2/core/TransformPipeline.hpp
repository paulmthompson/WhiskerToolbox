/**
 * @file TransformPipeline.hpp
 * @brief Composable multi-step transform pipeline with L1-chunked batch execution and optional provenance capture
 *
 * Compiles ordered sequences of element-wise, time-grouped, container, and reduction steps into
 * fused execution segments with pre-bound parameter executors and `PipelineValueStore` bindings.
 * Pure element-wise segments execute in L1-sized (`512`-element) contiguous batches and assemble
 * output containers via single-pass bulk `PipelineOutputBuilder::finalize()`, returning expected
 * configuration, lookup, type, binding, and cooperative-cancellation failures via
 * `std::expected<..., PipelineError>` without adding wrapper overhead inside inner element loops.
 *
 * @note Owns container-to-container pipeline execution; `DataManager` key lookup and bound
 *       `EntityRegistry::commitOpNode` recording belong to `DataManagerIntegration` and commands.
 */
#ifndef NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
#define NEURALYZER_V2_TRANSFORM_PIPELINE_HPP

#include "ElementRegistry.hpp"
#include "PipelineError.hpp"
#include "PipelineValueStore/PipelineValueStore.hpp"
#include "RangeReductionRegistry.hpp"
#include "RangeReductionStep.hpp"
#include "detail/ExtractElement.hpp"
#include "detail/PipelineOutputBuilder.hpp"
#include "detail/PipelineStep.hpp"
#include "detail/ReductionStep.hpp"
#include "extension/ParameterBinding.hpp"
#include "extension/ValueProjectionTypes.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TransformTypes/TransformTypes.hpp"

#include <algorithm>
#include <any>
#include <cassert>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::ElementFor_t;

/**
 * @brief Step recipes, temporal coupling stencil, and flat-index mapping captured during
 *        a pipeline execution pass when requested by a bound `DataManager` or preview endpoint.
 */
struct PipelineExecutionProvenance {
    Neuralyzer::Entity::Lineage::MappingDescriptor mapping{
            Neuralyzer::Entity::Lineage::AffineBijection1To1{}};
    Neuralyzer::Entity::Lineage::CouplingStencil stencil{
            Neuralyzer::Entity::Lineage::PointwiseCoupling{}};
    std::vector<Neuralyzer::Entity::Lineage::StepRecipe> steps;
};

/**
 * @brief Compose two sequential `CouplingStencil` descriptors along a pipeline chain.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::CouplingStencil composeCouplingStencils(
        Neuralyzer::Entity::Lineage::CouplingStencil const & upstream,
        Neuralyzer::Entity::Lineage::CouplingStencil const & downstream) noexcept;

/**
 * @brief Compose two sequential `MappingDescriptor`s (`first`: A -> B, `second`: B -> C)
 *        into a single A -> C mapping descriptor.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor composeSequentialMappings(
        Neuralyzer::Entity::Lineage::MappingDescriptor const & first,
        Neuralyzer::Entity::Lineage::MappingDescriptor const & second);

/**
 * @brief Derive the flat-index provenance mapping for a single-input container transform step.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor deriveContainerTransformMapping(
        DataTypeVariant const & input,
        DataTypeVariant const & output);

// ============================================================================
// Batch Variant Helpers
// ============================================================================

[[nodiscard]] bool pushToBatch(BatchVariant & batch, ElementVariant const & element);

BatchVariant initBatchFromElement(ElementVariant const & element);

size_t getBatchSize(BatchVariant const & batch);

void clearBatch(BatchVariant & batch);

// ============================================================================
// Transform Pipeline
// ============================================================================

/**
 * @brief Builder and executor for chaining multiple transforms together.
 */
class TransformPipeline {
public:
    TransformPipeline() = default;

    template<typename Params>
    TransformPipeline & addStep(std::string const & transform_name, Params params) {
        steps_.emplace_back(transform_name, std::move(params));
        return *this;
    }

    TransformPipeline & addStep(std::string const & transform_name) {
        steps_.emplace_back(transform_name);
        return *this;
    }

    TransformPipeline & addStep(PipelineStep step) {
        steps_.push_back(std::move(step));
        return *this;
    }

    template<typename Params>
    TransformPipeline & addStepWithBindings(
            std::string const & transform_name,
            Params params,
            std::map<std::string, std::string> bindings) {
        PipelineStep step(transform_name, std::move(params));
        step.param_bindings = std::move(bindings);
        steps_.push_back(std::move(step));
        return *this;
    }

    // ========================================================================
    // Pre-Execution Reductions (V2 Value Store Pattern)
    // ========================================================================

    TransformPipeline & addPreReduction(std::string const & reduction_name,
                                        std::string const & output_key) {
        ReductionStep step(reduction_name, output_key);

        auto & registry = RangeReductionRegistry::instance();
        if (auto const * meta = registry.getMetadata(reduction_name)) {
            step.input_type = meta->input_type;
            step.output_type = meta->output_type;
            step.params_type = meta->params_type;
        }

        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    template<typename Params>
    TransformPipeline & addPreReduction(std::string const & reduction_name,
                                        std::string const & output_key,
                                        Params params) {
        ReductionStep step(reduction_name, output_key, std::move(params));

        auto & registry = RangeReductionRegistry::instance();
        if (auto const * meta = registry.getMetadata(reduction_name)) {
            step.input_type = meta->input_type;
            step.output_type = meta->output_type;
        }

        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    TransformPipeline & addPreReduction(ReductionStep step) {
        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    TransformPipeline & addPreReductions(std::vector<ReductionStep> reductions) {
        for (auto & r: reductions) {
            pre_reductions_.push_back(std::move(r));
        }
        return *this;
    }

    [[nodiscard]] bool hasPreReductions() const noexcept {
        return !pre_reductions_.empty();
    }

    [[nodiscard]] std::vector<ReductionStep> const & getPreReductions() const noexcept {
        return pre_reductions_;
    }

    void clearPreReductions() noexcept {
        pre_reductions_.clear();
    }

    // ========================================================================
    // Terminal Range Reduction
    // ========================================================================

    template<typename IntermediateElement, typename Scalar, typename Params>
    TransformPipeline & setRangeReduction(std::string const & reduction_name, Params params) {
        range_reduction_ = RangeReductionStep{reduction_name, std::move(params)};
        range_reduction_->input_type = typeid(IntermediateElement);
        range_reduction_->output_type = typeid(Scalar);
        return *this;
    }

    template<typename IntermediateElement, typename Scalar>
    TransformPipeline & setRangeReduction(std::string const & reduction_name) {
        return setRangeReduction<IntermediateElement, Scalar, NoReductionParams>(
                reduction_name, NoReductionParams{});
    }

    TransformPipeline & setRangeReductionErased(std::string const & reduction_name,
                                                std::any params) {
        auto & registry = RangeReductionRegistry::instance();
        auto const * meta = registry.getMetadata(reduction_name);

        range_reduction_ = RangeReductionStep{};
        range_reduction_->reduction_name = reduction_name;
        range_reduction_->params = std::move(params);

        if (meta) {
            range_reduction_->input_type = meta->input_type;
            range_reduction_->output_type = meta->output_type;
            range_reduction_->params_type = meta->params_type;
        }

        return *this;
    }

    [[nodiscard]] bool hasRangeReduction() const noexcept {
        return range_reduction_.has_value();
    }

    [[nodiscard]] std::optional<RangeReductionStep> const & getRangeReduction() const noexcept {
        return range_reduction_;
    }

    /**
     * @brief Return a copy with all step parameter bindings applied from @p store.
     */
    [[nodiscard]] std::expected<TransformPipeline, PipelineError>
    withBoundParameters(PipelineValueStore const & store) const;

    void clearRangeReduction() noexcept {
        range_reduction_.reset();
    }

private:
    using CompiledBatchStep = std::pair<std::string, std::shared_ptr<IParamExecutor const>>;
    static constexpr std::size_t kL1BatchChunkSize = 512U;

    struct Segment {
        bool is_element_wise = false;
        std::vector<size_t> step_indices;
        std::type_index input_type = typeid(void);
        std::type_index output_type = typeid(void);

        std::vector<CompiledBatchStep> batch_steps;

        std::function<std::expected<BatchVariant, PipelineError>(BatchVariant const &)> time_grouped_fn;
    };

    template<typename InputContainer>
    [[nodiscard]] static std::size_t estimateInputElementCount(InputContainer const & input) {
        if constexpr (requires { input.getNumSamples(); }) {
            return input.getNumSamples();
        } else if constexpr (requires { input.getTotalEntryCount(); }) {
            return input.getTotalEntryCount();
        } else {
            return 0U;
        }
    }

    /**
     * @brief Internal L1-chunked execution for pure element-wise segments.
     */
    template<typename InputContainer, typename OutputContainer>
    [[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeFusedImpl(
            InputContainer const & input,
            std::vector<CompiledBatchStep> const & batch_steps,
            PipelineExecutionProvenance * out_provenance = nullptr,
            ComputeContext const & ctx = {}) const {

        if (ctx.shouldCancel()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::Cancelled,
                    .message = "Computation cancelled"});
        }

        using InputElement = ElementFor_t<InputContainer>;
        using OutputElement = ElementFor_t<OutputContainer>;

        PipelineOutputBuilder<OutputContainer, OutputElement> builder(
                input.getTimeFrame(),
                estimateInputElementCount(input));

        if constexpr (is_in_variant_v<std::vector<InputElement>, BatchVariant> &&
                      is_in_variant_v<std::vector<OutputElement>, BatchVariant>) {
            std::vector<TimeFrameIndex> chunk_times;
            chunk_times.reserve(kL1BatchChunkSize);

            BatchVariant batch_a = std::vector<InputElement>{};
            std::get<std::vector<InputElement>>(batch_a).reserve(kL1BatchChunkSize);
            BatchVariant batch_b;

            auto flush_chunk = [&]() -> std::expected<void, PipelineError> {
                if (chunk_times.empty()) {
                    return {};
                }
                if (ctx.shouldCancel()) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::Cancelled,
                            .message = "Computation cancelled"});
                }
                BatchVariant * curr = &batch_a;
                BatchVariant * next = &batch_b;
                for (auto const & [step_name, exec_ptr]: batch_steps) {
                    if (auto ok = exec_ptr->executeBatchErased(step_name, *curr, *next, ctx);
                        !ok.has_value()) {
                        return std::unexpected(std::move(ok.error()));
                    }
                    if (ctx.shouldCancel()) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::Cancelled,
                                .operation_name = step_name,
                                .message = "Computation cancelled"});
                    }
                    std::swap(curr, next);
                }
                auto * out_vec = std::get_if<std::vector<OutputElement>>(curr);
                if (out_vec == nullptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::OutputTypeMismatch,
                            .message = "Fused batch execution produced unexpected output type"});
                }
                builder.addBatch(chunk_times, *out_vec);
                chunk_times.clear();
                if (auto * in_vec = std::get_if<std::vector<InputElement>>(&batch_a)) {
                    in_vec->clear();
                } else {
                    auto & restored = batch_a.emplace<std::vector<InputElement>>();
                    restored.reserve(kL1BatchChunkSize);
                }
                return {};
            };

            for (auto const & elem: input.elements()) {
                chunk_times.push_back(extractTime(elem));
                std::get<std::vector<InputElement>>(batch_a).push_back(
                        extractElement<decltype(elem), InputElement>(elem));
                if (chunk_times.size() >= kL1BatchChunkSize) {
                    if (auto ok = flush_chunk(); !ok.has_value()) {
                        return std::unexpected(std::move(ok.error()));
                    }
                }
            }
            if (auto ok = flush_chunk(); !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        } else {
            for (auto const & elem: input.elements()) {
                if (ctx.shouldCancel()) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::Cancelled,
                            .message = "Computation cancelled"});
                }
                auto const time = extractTime(elem);
                InputElement const & data = extractElement<decltype(elem), InputElement>(elem);
                ElementVariant current{data};
                for (auto const & [step_name, exec_ptr]: batch_steps) {
                    auto next_elem = exec_ptr->execute(step_name, current);
                    if (!next_elem.has_value()) {
                        return std::unexpected(std::move(next_elem.error()));
                    }
                    current = std::move(*next_elem);
                }
                if (auto const * result = std::get_if<OutputElement>(&current)) {
                    builder.add(time, *result);
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::OutputTypeMismatch,
                            .message = "Fused execution produced unexpected type"});
                }
            }
        }

        if (out_provenance != nullptr) {
            out_provenance->mapping = builder.buildElementMapping();
        }
        return builder.finalize();
    }

    /**
     * @brief Internal execution logic with known types and time-grouped segment transitions.
     */
    template<typename InputContainer, typename OutputContainer>
    [[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeImpl(
            InputContainer const & input,
            std::vector<Segment> const & segments,
            PipelineExecutionProvenance * out_provenance = nullptr,
            ComputeContext const & ctx = {}) const {
        if (segments.size() == 1 && segments[0].is_element_wise) {
            return executeFusedImpl<InputContainer, OutputContainer>(
                    input, segments[0].batch_steps, out_provenance, ctx);
        }

        if (ctx.shouldCancel()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::Cancelled,
                    .message = "Computation cancelled"});
        }

        PipelineOutputBuilder<OutputContainer, ElementFor_t<OutputContainer>> builder(
                input.getTimeFrame());

        using InputElement = ElementFor_t<InputContainer>;
        using OutputElement = ElementFor_t<OutputContainer>;

        BatchVariant time_buffer;
        bool buffer_initialized = false;

        struct FrameProvenanceRecord {
            TimeFrameIndex time{0};
            std::size_t src_flat_start{0U};
            std::uint32_t src_count{0U};
        };

        TimeFrameIndex current_time{0};
        bool first_element = true;
        std::size_t src_flat_cursor = 0U;
        std::size_t frame_src_start = 0U;
        std::uint32_t frame_input_count = 0U;
        bool all_frames_single_output = true;
        bool frames_strictly_sorted = true;
        bool any_frame_dropped = false;
        std::vector<FrameProvenanceRecord> retained_frames;

        auto process_buffer = [&](TimeFrameIndex t,
                                  std::size_t src_start,
                                  std::uint32_t src_count_at_t) -> std::expected<void, PipelineError> {
            if (!buffer_initialized || getBatchSize(time_buffer) == 0) {
                return {};
            }
            if (ctx.shouldCancel()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::Cancelled,
                        .message = "Computation cancelled"});
            }

            BatchVariant current_batch = std::move(time_buffer);
            buffer_initialized = false;

            for (auto const & seg: segments) {
                if (seg.is_element_wise) {
                    BatchVariant next_batch;
                    BatchVariant * curr = &current_batch;
                    BatchVariant * next = &next_batch;
                    for (auto const & [step_name, exec_ptr]: seg.batch_steps) {
                        if (auto ok = exec_ptr->executeBatchErased(step_name, *curr, *next, ctx);
                            !ok.has_value()) {
                            return std::unexpected(std::move(ok.error()));
                        }
                        if (ctx.shouldCancel()) {
                            return std::unexpected(PipelineError{
                                    .code = PipelineErrorCode::Cancelled,
                                    .operation_name = step_name,
                                    .message = "Computation cancelled"});
                        }
                        std::swap(curr, next);
                    }
                    if (curr != &current_batch) {
                        current_batch = std::move(*curr);
                    }
                } else {
                    auto next_grouped = seg.time_grouped_fn(current_batch);
                    if (!next_grouped.has_value()) {
                        return std::unexpected(std::move(next_grouped.error()));
                    }
                    current_batch = std::move(*next_grouped);
                }
            }

            return std::visit(
                    [&](auto const & vec) -> std::expected<void, PipelineError> {
                        using VecT = std::decay_t<decltype(vec)>;
                        using ValT = typename VecT::value_type;

                        if constexpr (std::is_same_v<ValT, OutputElement>) {
                            std::size_t const before_out = builder.size();
                            for (auto const & val: vec) {
                                builder.add(t, val);
                            }
                            std::size_t const produced = builder.size() - before_out;
                            if (out_provenance != nullptr) {
                                if (produced == 1U) {
                                    if (!retained_frames.empty() && t <= retained_frames.back().time) {
                                        frames_strictly_sorted = false;
                                    }
                                    retained_frames.push_back(FrameProvenanceRecord{
                                            .time = t,
                                            .src_flat_start = src_start,
                                            .src_count = src_count_at_t});
                                } else if (produced == 0U) {
                                    any_frame_dropped = true;
                                } else {
                                    all_frames_single_output = false;
                                }
                            }
                            return {};
                        } else {
                            return std::unexpected(PipelineError{
                                    .code = PipelineErrorCode::OutputTypeMismatch,
                                    .message = "Pipeline output type mismatch"});
                        }
                    },
                    current_batch);
        };

        for (auto const & elem: input.elements()) {
            auto const time = extractTime(elem);

            if (!first_element && time != current_time) {
                if (auto ok = process_buffer(current_time, frame_src_start, frame_input_count);
                    !ok.has_value()) {
                    return std::unexpected(std::move(ok.error()));
                }
                frame_src_start = src_flat_cursor;
                frame_input_count = 0U;
            }

            current_time = time;
            first_element = false;
            ++src_flat_cursor;
            ++frame_input_count;

            InputElement const & data = extractElement<decltype(elem), InputElement>(elem);
            ElementVariant const val{data};

            if (!buffer_initialized) {
                time_buffer = initBatchFromElement(val);
                buffer_initialized = true;
            } else if (!pushToBatch(time_buffer, val)) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::InputTypeMismatch,
                        .message = "Type mismatch in pushToBatch"});
            }
        }

        if (buffer_initialized && getBatchSize(time_buffer) > 0) {
            if (auto ok = process_buffer(current_time, frame_src_start, frame_input_count);
                !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        }

        if (out_provenance != nullptr) {
            if (all_frames_single_output && retained_frames.size() == builder.size()) {
                if (frames_strictly_sorted && !any_frame_dropped) {
                    std::vector<std::pair<TimeFrameIndex, std::uint32_t>> rle_counts;
                    rle_counts.reserve(retained_frames.size());
                    for (auto const & rec: retained_frames) {
                        rle_counts.emplace_back(rec.time, rec.src_count);
                    }
                    out_provenance->mapping = Neuralyzer::Entity::Lineage::TimeGroupedMapping{
                            .kind = Neuralyzer::Entity::Lineage::TimeGroupKind::AllToOneByTime,
                            .retained_src_frame_rle =
                                    Neuralyzer::Entity::Lineage::TimeGroupedMapping::encodeFrameCountsRle(
                                            rle_counts)};
                } else {
                    if constexpr (std::is_same_v<OutputContainer, AnalogTimeSeries>) {
                        if (!frames_strictly_sorted) {
                            std::ranges::stable_sort(
                                    retained_frames,
                                    {},
                                    &FrameProvenanceRecord::time);
                        }
                    }
                    std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
                    dst_src_pairs.reserve(src_flat_cursor);
                    for (std::size_t dst_idx = 0U; dst_idx < retained_frames.size(); ++dst_idx) {
                        auto const & rec = retained_frames[dst_idx];
                        for (std::uint32_t k = 0U; k < rec.src_count; ++k) {
                            dst_src_pairs.emplace_back(
                                    dst_idx,
                                    rec.src_flat_start + static_cast<std::size_t>(k));
                        }
                    }
                    out_provenance->mapping =
                            Neuralyzer::Entity::Lineage::PiecewiseRunMap::fromIndexPairs(
                                    dst_src_pairs);
                }
            } else {
                out_provenance->mapping = Neuralyzer::Entity::Lineage::TimeGroupedMapping{
                        .kind = Neuralyzer::Entity::Lineage::TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }
        }

        return builder.finalize();
    }

public:
    /**
     * @brief Execute pipeline and return variant result without throwing on configuration/type errors.
     */
    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            PipelineExecutionProvenance * out_provenance,
            ComputeContext const & ctx = {}) const;

    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            ComputeContext const & ctx = {}) const {
        return execute<InputContainer>(input, nullptr, ctx);
    }

    /**
     * @brief Execute pipeline with automatic fusion optimization when output type is known at compile time.
     */
    template<typename InputContainer, typename OutputContainer>
    [[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeOptimized(
            InputContainer const & input,
            ComputeContext const & ctx = {}) const {
        if (steps_.empty()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::EmptyPipeline,
                    .message = "Pipeline has no steps"});
        }

        auto & registry = ElementRegistry::instance();

        bool all_element_level = true;
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta || meta->is_time_grouped) {
                all_element_level = false;
                break;
            }
        }

        if (all_element_level) {
            return executeFused<InputContainer, OutputContainer>(input, ctx);
        }

        auto result_variant = execute<InputContainer>(input, nullptr, ctx);
        if (!result_variant.has_value()) {
            return std::unexpected(std::move(result_variant.error()));
        }

        auto const * result = std::get_if<std::shared_ptr<OutputContainer>>(&*result_variant);
        if (result == nullptr) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .message = "Pipeline output container type mismatch"});
        }
        return *result;
    }

    /**
     * @brief Execute a multi-step element-level pipeline with full fusion.
     */
    template<typename InputContainer, typename OutputContainer>
    [[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeFused(
            InputContainer const & input,
            ComputeContext const & ctx = {}) const {
        if (steps_.empty()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::EmptyPipeline,
                    .message = "Pipeline has no steps"});
        }

        auto & registry = ElementRegistry::instance();
        using InputElement = ElementFor_t<InputContainer>;
        using OutputElement = ElementFor_t<OutputContainer>;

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

        std::vector<CompiledBatchStep> batch_steps;
        batch_steps.reserve(steps_.size());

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
            if (meta->is_time_grouped) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "executeFused() does not support time-grouped transforms: " +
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
                    TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                    step.params);
            if (!executor.has_value()) {
                executor.error().step_index = i;
                return std::unexpected(std::move(executor.error()));
            }
            batch_steps.emplace_back(
                    step.transform_name,
                    std::shared_ptr<IParamExecutor const>(std::move(*executor)));
            expected_in_type = meta->output_type;
        }

        if (expected_in_type != typeid(OutputElement)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .message = "Pipeline output element type does not match OutputContainer"});
        }

        return executeFusedImpl<InputContainer, OutputContainer>(input, batch_steps, nullptr, ctx);
    }

    size_t size() const { return steps_.size(); }

    bool empty() const { return steps_.empty(); }

    std::string const & getStepName(size_t index) const {
        return steps_.at(index).transform_name;
    }

    [[nodiscard]] std::vector<std::string> getStepNames() const {
        std::vector<std::string> names;
        names.reserve(steps_.size());
        for (auto const & step: steps_) {
            names.push_back(step.transform_name);
        }
        return names;
    }

    PipelineStep const & getStep(size_t index) const {
        return steps_.at(index);
    }

    [[nodiscard]] bool isElementWiseOnly() const {
        if (steps_.empty()) return true;

        auto & registry = ElementRegistry::instance();
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta || meta->is_time_grouped) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Execute pipeline on a generic view, validating step chain eagerly before returning the view.
     */
    template<typename InputElement, std::ranges::input_range View>
    [[nodiscard]] auto executeFromView(View && view) const {
        using ComposedFn = std::function<ElementVariant(InputElement const &)>;

        auto make_view = [](View && v, ComposedFn fn) {
            return std::forward<View>(v) |
                   std::views::transform([composed_fn = std::move(fn)](auto const & elem) {
                       auto const time = extractTime(elem);
                       InputElement const & input_ref =
                               extractElement<decltype(elem), InputElement>(elem);
                       ElementVariant output_any = composed_fn(input_ref);
                       return std::make_pair(time, std::move(output_any));
                   });
        };
        using ViewResultType = decltype(make_view(std::forward<View>(view), ComposedFn{}));
        using ReturnType = std::expected<ViewResultType, PipelineError>;

        if (steps_.empty()) {
            return ReturnType{std::unexpected(PipelineError{
                    .code = PipelineErrorCode::EmptyPipeline,
                    .message = "Pipeline has no steps"})};
        }

        auto & registry = ElementRegistry::instance();

        std::type_index expected_in_type = typeid(InputElement);
        for (size_t i = 0; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownTransform,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Transform not found: " + step.transform_name})};
            }
            if (meta->is_time_grouped) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "executeFromView() does not support time-grouped transforms. "
                                   "Use execute() instead for pipelines with time-grouped steps."})};
            }
            if (meta->input_type != expected_in_type) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::InputTypeMismatch,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Step input type mismatch in executeFromView(): " +
                                   step.transform_name})};
            }
            expected_in_type = meta->output_type;
        }

        auto const & head_step = steps_.front();
        auto const * head_meta = registry.getMetadata(head_step.transform_name);
        auto head_executor = registry.createTypedExecutor(
                head_step.transform_name,
                TypeTriple{std::type_index(typeid(InputElement)),
                           head_meta->output_type,
                           head_meta->params_type},
                head_step.params);
        if (!head_executor.has_value()) {
            head_executor.error().step_index = 0U;
            return ReturnType{std::unexpected(std::move(head_executor.error()))};
        }
        auto shared_head_executor = std::shared_ptr<IParamExecutor const>(std::move(*head_executor));

        auto head_fn = [executor = std::move(shared_head_executor),
                        name = head_step.transform_name](InputElement const & input) -> ElementVariant {
            std::any input_any{input};
            auto res = executor->executeAny(name, input_any);
            assert(res.has_value());
            return std::move(*res);
        };

        std::vector<std::function<ElementVariant(ElementVariant)>> tail_chain;
        tail_chain.reserve(steps_.size() - 1);

        for (size_t i = 1; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            auto const * meta = registry.getMetadata(step.transform_name);
            auto tail_fn = buildTypeErasedFunction(step, meta);
            if (!tail_fn.has_value()) {
                tail_fn.error().step_index = i;
                return ReturnType{std::unexpected(std::move(tail_fn.error()))};
            }
            tail_chain.push_back(std::move(*tail_fn));
        }

        ComposedFn composed_fn = [head = std::move(head_fn),
                                  tail = std::move(tail_chain)](InputElement const & input) -> ElementVariant {
            ElementVariant current = head(input);
            for (auto const & transform: tail) {
                current = transform(std::move(current));
            }
            return current;
        };

        return ReturnType{make_view(std::forward<View>(view), std::move(composed_fn))};
    }

    /**
     * @brief Execute the pipeline and return a lazy view wrapped in `std::expected`.
     */
    template<typename InputContainer>
        requires requires(InputContainer const & c) { c.elements(); }
    [[nodiscard]] auto executeAsView(InputContainer const & input) const {
        using InputElement = ElementFor_t<InputContainer>;
        return executeFromView<InputElement>(input.elements());
    }

    /**
     * @brief Execute pipeline as view with explicit output type wrapped in `std::expected`.
     */
    template<typename InputContainer, typename OutElement>
        requires requires(InputContainer const & c) { c.elements(); }
    [[nodiscard]] auto executeAsViewTyped(InputContainer const & input) const {
        auto any_view = executeAsView(input);

        auto wrap_typed = [](auto base_view) {
            return std::move(base_view) | std::views::transform([](auto pair) {
                       auto * typed = std::get_if<OutElement>(&pair.second);
                       assert(typed != nullptr);
                       return std::make_pair(pair.first, std::move(*typed));
                   });
        };
        using TypedViewType = decltype(wrap_typed(std::move(*any_view)));
        using ReturnType = std::expected<TypedViewType, PipelineError>;

        if (!any_view.has_value()) {
            return ReturnType{std::unexpected(std::move(any_view.error()))};
        }

        auto const * last_meta =
                ElementRegistry::instance().getMetadata(steps_.back().transform_name);
        if (!last_meta || last_meta->output_type != typeid(OutElement)) {
            return ReturnType{std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .step_index = steps_.size() - 1U,
                    .operation_name = steps_.back().transform_name,
                    .message = "executeAsViewTyped() output element type mismatch"})};
        }

        return ReturnType{wrap_typed(std::move(*any_view))};
    }

private:
    template<typename InputElement>
    [[nodiscard]] std::expected<void, PipelineError> executePreReductions(
            std::span<InputElement const> input_span,
            PipelineValueStore & store) const {
        if (pre_reductions_.empty()) {
            return {};
        }

        auto & registry = RangeReductionRegistry::instance();

        for (size_t i = 0; i < pre_reductions_.size(); ++i) {
            auto const & reduction = pre_reductions_[i];
            std::any input_any{input_span};

            std::any params_to_use = reduction.params.has_value()
                                             ? reduction.params
                                             : std::any{NoReductionParams{}};

            auto result_any = registry.executeErased(
                    reduction.reduction_name,
                    reduction.input_type,
                    input_any,
                    params_to_use);
            if (!result_any.has_value()) {
                result_any.error().step_index = i;
                return std::unexpected(std::move(result_any.error()));
            }

            if (reduction.output_type == std::type_index(typeid(float))) {
                if (auto const * v = std::any_cast<float>(&result_any->value)) {
                    store.set(reduction.output_key, *v);
                }
            } else if (reduction.output_type == std::type_index(typeid(double))) {
                if (auto const * v = std::any_cast<double>(&result_any->value)) {
                    store.set(reduction.output_key, static_cast<float>(*v));
                }
            } else if (reduction.output_type == std::type_index(typeid(int))) {
                if (auto const * v = std::any_cast<int>(&result_any->value)) {
                    store.set(reduction.output_key, *v);
                }
            } else if (reduction.output_type == std::type_index(typeid(int64_t))) {
                if (auto const * v = std::any_cast<int64_t>(&result_any->value)) {
                    store.set(reduction.output_key, *v);
                }
            } else if (reduction.output_type == std::type_index(typeid(std::string))) {
                if (auto const * v = std::any_cast<std::string>(&result_any->value)) {
                    store.set(reduction.output_key, *v);
                }
            }
        }
        return {};
    }

    [[nodiscard]] std::expected<void, PipelineError> applyBindingsToSteps(
            PipelineValueStore const & store) const {
        for (size_t i = 0; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            if (step.hasBindings()) {
                if (auto ok = step.applyBindings(store); !ok.has_value()) {
                    ok.error().step_index = i;
                    return std::unexpected(std::move(ok.error()));
                }
            }
        }
        return {};
    }

    [[nodiscard]] std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
    buildTypeErasedFunction(
            PipelineStep const & step,
            TransformMetadata const * meta) const;

    [[nodiscard]] std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
    buildTypeErasedFunctionWithParams(
            PipelineStep const & step,
            std::type_index input_type,
            std::type_index output_type,
            std::type_index params_type) const;

    std::vector<PipelineStep> steps_;
    std::vector<ReductionStep> pre_reductions_;
    std::optional<RangeReductionStep> range_reduction_;
};

// ============================================================================
// Value Projection Binding & Variant Pipeline Execution
// ============================================================================

/**
 * @brief Bind a pipeline with parameter bindings to produce a value projection factory without throwing.
 */
template<typename InElement, typename Value>
[[nodiscard]] std::expected<ValueProjectionFactoryV2<InElement, Value>, PipelineError>
bindValueProjectionV2(TransformPipeline const & pipeline);

/**
 * @brief Execute pipeline on variant input without throwing on expected configuration/type errors.
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx = {});

/**
 * @brief Execute pipeline on variant input and capture provenance recipes, coupling stencil,
 *        and flat-index mapping for bound `OpNode` commitment.
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx = {});

extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<RaggedAnalogTimeSeries>(
        RaggedAnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<AnalogTimeSeries>(
        AnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<MaskData>(
        MaskData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<LineData>(
        LineData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<PointData>(
        PointData const &, PipelineExecutionProvenance *, ComputeContext const &) const;

// ============================================================================
// Template Implementations: Value Projection Binding
// ============================================================================

namespace detail {

template<typename InElement>
[[nodiscard]] auto extractProjectionInitialVariant(InElement const & input) -> ElementVariant {
    if constexpr (std::is_constructible_v<ElementVariant, InElement>) {
        return ElementVariant{input};
    } else {
        return ElementVariant{input.time()};
    }
}

template<typename InElement>
[[nodiscard]] std::type_index projectionInitialElementType() noexcept {
    if constexpr (std::is_constructible_v<ElementVariant, InElement>) {
        return std::type_index(typeid(InElement));
    } else {
        using TimeT = std::remove_cvref_t<decltype(std::declval<InElement const &>().time())>;
        return std::type_index(typeid(TimeT));
    }
}

}// namespace detail

template<typename InElement, typename Value>
std::expected<ValueProjectionFactoryV2<InElement, Value>, PipelineError>
bindValueProjectionV2(TransformPipeline const & pipeline) {
    if (pipeline.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    auto & registry = ElementRegistry::instance();
    std::type_index expected_in_type = detail::projectionInitialElementType<InElement>();

    for (size_t i = 0; i < pipeline.size(); ++i) {
        auto const & step = pipeline.getStep(i);
        auto const * meta = registry.getMetadata(step.transform_name);
        if (!meta) {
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
                    .message = "bindValueProjectionV2 does not support time-grouped transforms. "
                               "Step '" +
                               step.transform_name + "' is time-grouped."});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch in bindValueProjectionV2: " +
                               step.transform_name});
        }
        if (!step.param_bindings.empty() && !hasBindingApplicator(meta->params_type)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "No binding applicator registered for step parameters: " +
                               step.transform_name});
        }
        auto base_exec = registry.createTypedExecutor(
                step.transform_name,
                TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                step.params);
        if (!base_exec.has_value()) {
            base_exec.error().step_index = i;
            return std::unexpected(std::move(base_exec.error()));
        }
        expected_in_type = meta->output_type;
    }

    if (expected_in_type != std::type_index(typeid(Value))) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .message = "bindValueProjectionV2 output element type does not match requested Value type"});
    }

    return ValueProjectionFactoryV2<InElement, Value>{
            [pipeline](PipelineValueStore const & store) -> ValueProjectionFn<InElement, Value> {
                auto & reg = ElementRegistry::instance();

                std::vector<std::function<ElementVariant(ElementVariant const &)>> chain;
                chain.reserve(pipeline.size());

                for (size_t i = 0; i < pipeline.size(); ++i) {
                    auto const & step = pipeline.getStep(i);
                    auto const * meta = reg.getMetadata(step.transform_name);
                    assert(meta != nullptr);

                    std::any params_copy = step.params;
                    if (!step.param_bindings.empty()) {
                        params_copy = tryApplyBindingsErased(
                                meta->params_type,
                                step.params,
                                step.param_bindings,
                                store);
                    }

                    auto executor = reg.createTypedExecutor(
                            step.transform_name,
                            TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                            params_copy);
                    assert(executor.has_value());
                    auto shared_executor = std::shared_ptr<IParamExecutor const>(std::move(*executor));

                    chain.push_back([exec = std::move(shared_executor),
                                     name = step.transform_name](
                                            ElementVariant const & input) -> ElementVariant {
                        auto res = exec->execute(name, input);
                        assert(res.has_value());
                        return std::move(*res);
                    });
                }

                return [chain = std::move(chain)](InElement const & input) -> Value {
                    ElementVariant current = detail::extractProjectionInitialVariant(input);
                    for (auto const & fn: chain) {
                        current = fn(current);
                    }
                    auto const * val = std::get_if<Value>(&current);
                    assert(val != nullptr);
                    return *val;
                };
            }};
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
