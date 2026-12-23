/**
 * @file TransformPipeline.hpp
 * @brief Composable multi-step transform pipeline with L1-chunked batch execution and optional provenance capture
 *
 * Compiles ordered sequences of element-wise, time-grouped, container, and reduction steps into
 * fused execution segments with pre-bound parameter executors and `PipelineValueStore` bindings.
 * Pure element-wise segments execute in L1-sized (`512`-element) contiguous batches and assemble
 * output containers via single-pass bulk `PipelineOutputBuilder::finalize()`, optionally recording
 * `PipelineExecutionProvenance` (`StepRecipe`s, index mappings, and composed `CouplingStencil`s)
 * without touching `EntityRegistry` on unbound calls.
 *
 * @note Owns container-to-container pipeline execution; `DataManager` key lookup and bound
 *       `EntityRegistry::commitOpNode` recording belong to `DataManagerIntegration` and commands.
 */
#ifndef NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
#define NEURALYZER_V2_TRANSFORM_PIPELINE_HPP

#include "ElementRegistry.hpp"// ElementRegistry
#include "PipelineValueStore/PipelineValueStore.hpp"
#include "RangeReductionRegistry.hpp"        // RangeReductionRegistry
#include "RangeReductionStep.hpp"            // RangeReductionStep
#include "detail/ExtractElement.hpp"         // extractElement
#include "detail/PipelineOutputBuilder.hpp"  // PipelineOutputBuilder
#include "detail/PipelineStep.hpp"           // PipelineStep
#include "detail/ReductionStep.hpp"          // ReductionStep
#include "extension/ParameterBinding.hpp"    // applyBindingsErased
#include "extension/ValueProjectionTypes.hpp"// ValueProjectionFn

//#include "CoreGeometry/lines.hpp"
//#include "CoreGeometry/masks.hpp"
//#include "CoreGeometry/points.hpp"
#include "DataManager/DataManagerTypes.hpp"// DataTypeVariant
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TransformTypes/TransformTypes.hpp"// ElementVariant, BatchVariant

#include <algorithm> // std::ranges::stable_sort
#include <any>       // std::any
#include <functional>// std::function
#include <map>       // std::map
#include <memory>    // std::shared_ptr
#include <optional>  // std::optional
#include <ranges>    // std::ranges::input_range
#include <span>      // std::span
#include <string>    // std::string
#include <type_traits>
#include <typeindex>// std::type_index
#include <utility>  // std::pair
#include <variant>
#include <vector>// std::vector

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
 *
 * When a ragged input container (`PointData`, `LineData`, `MaskData`, `RaggedAnalogTimeSeries`)
 * is reduced to a chronologically sorted `AnalogTimeSeries` with one sample per unique input
 * timestamp block, preserves the exact chronological permutation via `PiecewiseRunMap` whenever
 * the input storage blocks are out of order, and uses compact `AffineBijection1To1` or
 * `TimeGroupedMapping` RLE encodings when already strictly sorted.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor deriveContainerTransformMapping(
        DataTypeVariant const & input,
        DataTypeVariant const & output);

// ============================================================================
// Batch Variant Helpers
// ============================================================================

void pushToBatch(BatchVariant & batch, ElementVariant const & element);

BatchVariant initBatchFromElement(ElementVariant const & element);

size_t getBatchSize(BatchVariant const & batch);

void clearBatch(BatchVariant & batch);

// ============================================================================
// Transform Pipeline
// ============================================================================

/**
 * @brief Builder for chaining multiple transforms together
 * 
 * This class enables composing a sequence of transforms that will be applied
 * in order, with automatic container type transitions.
 * 
 * The pipeline is fully generic and works with any compatible transforms.
 * 
 * Example usage:
 * ```cpp
 * auto pipeline = TransformPipeline()
 *     .addStep("CalculateMaskArea", MaskAreaParams{})
 *     .addStep("SumReduction", SumReductionParams{});
 * 
 * // Execute with correct input/output types
 * std::shared_ptr<AnalogTimeSeries> result = pipeline.execute<MaskData, AnalogTimeSeries>(mask_data);
 * ```
 */
class TransformPipeline {
public:
    TransformPipeline() = default;

    /**
     * @brief Add a transform step to the pipeline
     * 
     * @tparam Params Parameter type for this transform
     * @param transform_name Name of the registered transform
     * @param params Parameters for the transform
     * @return Reference to this pipeline for chaining
     */
    template<typename Params>
    TransformPipeline & addStep(std::string const & transform_name, Params params) {
        steps_.emplace_back(transform_name, std::move(params));
        return *this;
    }

    /**
     * @brief Add a transform step with no parameters
     */
    TransformPipeline & addStep(std::string const & transform_name) {
        steps_.emplace_back(transform_name);
        return *this;
    }

    /**
     * @brief Add a pre-constructed pipeline step
     * 
     * This is useful for loading pipelines from JSON where the step
     * is constructed separately with type-erased parameters.
     * 
     * @param step Pre-constructed pipeline step
     * @return Reference to this pipeline for chaining
     */
    TransformPipeline & addStep(PipelineStep step) {
        steps_.push_back(std::move(step));
        return *this;
    }

    /**
     * @brief Add a transform step with parameters and value store bindings
     * 
     * This is a convenience method that combines addStep with parameter bindings
     * for the V2 value store pattern. Bindings map value store keys to parameter
     * field names.
     * 
     * @tparam Params Parameter type for this transform
     * @param transform_name Name of the registered transform
     * @param params Parameters for the transform
     * @param bindings Map of param field names to value store keys
     * @return Reference to this pipeline for chaining
     * 
     * @example
     * ```cpp
     * pipeline.addStepWithBindings("ZScoreNormalizeV2", ZScoreParams{},
     *     {{"mean", "computed_mean"}, {"std_dev", "computed_std"}});
     * ```
     */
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

    /**
     * @brief Add a pre-execution reduction that populates the value store
     *
     * Pre-execution reductions compute scalar values from the input data
     * BEFORE transform steps execute. The results are stored in the
     * PipelineValueStore and can be bound to transform parameters.
     *
     * This enables patterns like ZScore normalization where mean and std
     * must be computed first, then used in the transform.
     *
     * @param reduction_name Name of registered range reduction (e.g., "Mean")
     * @param output_key Key to store result under in the value store
     * @return Reference to this pipeline for chaining
     *
     * @example
     * ```cpp
     * auto pipeline = TransformPipeline()
     *     .addPreReduction("Mean", "computed_mean")
     *     .addPreReduction("StandardDeviation", "computed_std")
     *     .addStep("ZScoreNormalize", ZScoreParams{})
     *     .withBindings("ZScoreNormalize", {{"mean", "computed_mean"}, {"std_dev", "computed_std"}});
     * ```
     */
    TransformPipeline & addPreReduction(std::string const & reduction_name,
                                        std::string const & output_key) {
        ReductionStep step(reduction_name, output_key);

        // Populate type info from registry if available
        auto & registry = RangeReductionRegistry::instance();
        if (auto const * meta = registry.getMetadata(reduction_name)) {
            step.input_type = meta->input_type;
            step.output_type = meta->output_type;
            step.params_type = meta->params_type;
        }

        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    /**
     * @brief Add a pre-execution reduction with parameters
     *
     * @tparam Params Parameter type for the reduction
     * @param reduction_name Name of registered range reduction
     * @param output_key Key to store result under
     * @param params Parameters for the reduction
     * @return Reference to this pipeline for chaining
     */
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

    /**
     * @brief Add a pre-constructed reduction step
     *
     * Useful for loading from JSON where the step is constructed separately.
     *
     * @param step Pre-constructed reduction step
     * @return Reference to this pipeline for chaining
     */
    TransformPipeline & addPreReduction(ReductionStep step) {
        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    /**
     * @brief Add multiple pre-execution reductions at once
     *
     * @param reductions Vector of reduction steps
     * @return Reference to this pipeline for chaining
     */
    TransformPipeline & addPreReductions(std::vector<ReductionStep> reductions) {
        for (auto & r: reductions) {
            pre_reductions_.push_back(std::move(r));
        }
        return *this;
    }

    /**
     * @brief Check if the pipeline has pre-execution reductions
     */
    [[nodiscard]] bool hasPreReductions() const noexcept {
        return !pre_reductions_.empty();
    }

    /**
     * @brief Get the pre-execution reduction steps
     */
    [[nodiscard]] std::vector<ReductionStep> const & getPreReductions() const noexcept {
        return pre_reductions_;
    }

    /**
     * @brief Clear all pre-execution reductions
     */
    void clearPreReductions() noexcept {
        pre_reductions_.clear();
    }

    // ========================================================================
    // Terminal Range Reduction
    // ========================================================================

    /**
     * @brief Set a terminal range reduction for the pipeline
     *
     * A range reduction is applied after all element transforms to collapse
     * a range of elements into a scalar. Applied by executePipeline(),
     * gatherAndExecutePipeline(), and TensorColumnBuilders after element transforms.
     *
     * @tparam IntermediateElement Element type after all element transforms
     * @tparam Scalar Output scalar type
     * @tparam Params Parameter type for the reduction
     * @param reduction_name Name of the registered range reduction
     * @param params Parameters for the reduction
     * @return Reference to this pipeline for chaining
     *
     * @example
     * ```cpp
     * auto pipeline = TransformPipeline()
     *     .addStep("NormalizeEventTime", NormalizeTimeParams{})
     *     .setRangeReduction<NormalizedEvent, float>("FirstPositiveLatency",
     *                                                 FirstPositiveLatencyParams{});
     * ```
     */
    template<typename IntermediateElement, typename Scalar, typename Params>
    TransformPipeline & setRangeReduction(std::string const & reduction_name, Params params) {
        range_reduction_ = RangeReductionStep{reduction_name, std::move(params)};
        range_reduction_->input_type = typeid(IntermediateElement);
        range_reduction_->output_type = typeid(Scalar);
        return *this;
    }

    /**
     * @brief Set a stateless terminal range reduction
     */
    template<typename IntermediateElement, typename Scalar>
    TransformPipeline & setRangeReduction(std::string const & reduction_name) {
        return setRangeReduction<IntermediateElement, Scalar, NoReductionParams>(
                reduction_name, NoReductionParams{});
    }

    /**
     * @brief Set a terminal range reduction with type-erased parameters
     *
     * This is used when loading pipelines from JSON where parameter types
     * are resolved at runtime via the registry. The input/output types will
     * be determined from the reduction's metadata.
     *
     * @param reduction_name Name of the registered range reduction
     * @param params Type-erased parameters (must match the reduction's expected type)
     * @return Reference to this pipeline for chaining
     */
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

    /**
     * @brief Check if the pipeline has a terminal range reduction
     */
    [[nodiscard]] bool hasRangeReduction() const noexcept {
        return range_reduction_.has_value();
    }

    /**
     * @brief Get the range reduction step (if set)
     */
    [[nodiscard]] std::optional<RangeReductionStep> const & getRangeReduction() const noexcept {
        return range_reduction_;
    }

    /**
     * @brief Return a copy with all step and reduction parameter bindings applied.
     *
     * @param store Value store used to resolve each `param_bindings` entry
     * @return Bound pipeline copy; the original pipeline is not modified
     */
    [[nodiscard]] TransformPipeline withBoundParameters(PipelineValueStore const & store) const;

    /**
     * @brief Clear the terminal range reduction
     */
    void clearRangeReduction() noexcept {
        range_reduction_.reset();
    }

private:
    using CompiledBatchStep = std::pair<std::string, std::shared_ptr<IParamExecutor const>>;
    static constexpr std::size_t kL1BatchChunkSize = 512U;

    struct Segment {
        bool is_element_wise = false;
        std::vector<size_t> step_indices;// Indices into steps_
        std::type_index input_type = typeid(void);
        std::type_index output_type = typeid(void);

        // Compiled step executors for L1-chunked span execution
        std::vector<CompiledBatchStep> batch_steps;

        // Fallback fused element function
        std::function<ElementVariant(ElementVariant)> fused_fn;

        // For compiled time-grouped segment
        std::function<BatchVariant(BatchVariant const &)> time_grouped_fn;
    };

    template<typename InputContainer>
    [[nodiscard]] static std::size_t estimateInputElementCount(InputContainer const & input) {
        if constexpr (requires { input.getNumSamples(); }) {
            return input.getNumSamples();
        } else if constexpr (requires { input.getTotalEntryCount(); }) {
            return input.getTotalEntryCount();
        } else if constexpr (requires { input.getTotalValueCount(); }) {
            return input.getTotalValueCount();
        } else {
            return 0U;
        }
    }

    /**
     * @brief Internal L1-chunked execution for pure element-wise segments
     */
    template<typename InputContainer, typename OutputContainer>
    std::shared_ptr<OutputContainer> executeFusedImpl(
            InputContainer const & input,
            std::vector<CompiledBatchStep> const & batch_steps,
            PipelineExecutionProvenance * out_provenance = nullptr) const {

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

            auto flush_chunk = [&]() {
                if (chunk_times.empty()) {
                    return;
                }
                BatchVariant * curr = &batch_a;
                BatchVariant * next = &batch_b;
                for (auto const & [step_name, exec_ptr]: batch_steps) {
                    exec_ptr->executeBatchErased(step_name, *curr, *next);
                    std::swap(curr, next);
                }
                auto * out_vec = std::get_if<std::vector<OutputElement>>(curr);
                if (out_vec == nullptr) {
                    throw std::runtime_error("Fused batch execution produced unexpected output type");
                }
                builder.addBatch(chunk_times, *out_vec);
                chunk_times.clear();
                if (auto * in_vec = std::get_if<std::vector<InputElement>>(&batch_a)) {
                    in_vec->clear();
                } else {
                    auto & restored = batch_a.emplace<std::vector<InputElement>>();
                    restored.reserve(kL1BatchChunkSize);
                }
            };

            for (auto const & elem: input.elements()) {
                chunk_times.push_back(extractTime(elem));
                std::get<std::vector<InputElement>>(batch_a).push_back(
                        extractElement<decltype(elem), InputElement>(elem));
                if (chunk_times.size() >= kL1BatchChunkSize) {
                    flush_chunk();
                }
            }
            flush_chunk();
        } else {
            for (auto const & elem: input.elements()) {
                auto const time = extractTime(elem);
                InputElement const & data = extractElement<decltype(elem), InputElement>(elem);
                ElementVariant current{data};
                for (auto const & [step_name, exec_ptr]: batch_steps) {
                    current = exec_ptr->execute(step_name, current);
                }
                if (auto const * result = std::get_if<OutputElement>(&current)) {
                    builder.add(time, *result);
                } else {
                    throw std::runtime_error("Fused execution produced unexpected type");
                }
            }
        }

        if (out_provenance != nullptr) {
            out_provenance->mapping = builder.buildElementMapping();
        }
        return builder.finalize();
    }

    /**
     * @brief Internal execution logic with known types
     */
    template<typename InputContainer, typename OutputContainer>
    std::shared_ptr<OutputContainer> executeImpl(
            InputContainer const & input,
            std::vector<Segment> const & segments,
            PipelineExecutionProvenance * out_provenance = nullptr) const {
        if (segments.size() == 1 && segments[0].is_element_wise) {
            return executeFusedImpl<InputContainer, OutputContainer>(
                    input, segments[0].batch_steps, out_provenance);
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

        auto process_buffer = [&](TimeFrameIndex t, std::size_t src_start, std::uint32_t src_count_at_t) {
            if (!buffer_initialized || getBatchSize(time_buffer) == 0) return;

            BatchVariant current_batch = std::move(time_buffer);
            buffer_initialized = false;

            for (auto const & seg: segments) {
                if (seg.is_element_wise) {
                    BatchVariant next_batch;
                    BatchVariant * curr = &current_batch;
                    BatchVariant * next = &next_batch;
                    for (auto const & [step_name, exec_ptr]: seg.batch_steps) {
                        exec_ptr->executeBatchErased(step_name, *curr, *next);
                        std::swap(curr, next);
                    }
                    if (curr != &current_batch) {
                        current_batch = std::move(*curr);
                    }
                } else {
                    current_batch = seg.time_grouped_fn(current_batch);
                }
            }

            std::visit(
                    [&](auto const & vec) {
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
                        } else {
                            throw std::runtime_error("Pipeline output type mismatch");
                        }
                    },
                    current_batch);
        };

        for (auto const & elem: input.elements()) {
            auto const time = extractTime(elem);

            if (!first_element && time != current_time) {
                process_buffer(current_time, frame_src_start, frame_input_count);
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
            } else {
                pushToBatch(time_buffer, val);
            }
        }

        if (buffer_initialized && getBatchSize(time_buffer) > 0) {
            process_buffer(current_time, frame_src_start, frame_input_count);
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
     * @brief Execute pipeline and return variant result (Generalist)
     * 
     * Determines output container type at runtime based on pipeline steps
     * and input raggedness. This is the primary entry point for runtime-composed
     * pipelines (e.g. from UI) where the output type is not known at compile time.
     * 
     * Uses a buffered execution model that handles transitions between element-wise
     * and time-grouped transforms.
     * 
     * @see executeOptimized For compile-time known types with automatic optimization
     * @see executeFused For high-performance pure element-wise pipelines
     */
    template<typename InputContainer>
    DataTypeVariant execute(
            InputContainer const & input,
            PipelineExecutionProvenance * out_provenance) const;

    template<typename InputContainer>
    DataTypeVariant execute(InputContainer const & input) const {
        return execute<InputContainer>(input, nullptr);
    }

    /**
     * @brief Execute pipeline with automatic fusion optimization (Dispatcher)
     * 
     * Analyzes the pipeline structure and chooses the optimal execution strategy:
     * - Pure element chains: Fused single-pass execution (via executeFused)
     * - Chains with time-grouped: Materialized intermediate execution (via execute)
     * 
     * Use this when the output type is known at compile time.
     * 
     * @tparam InputContainer Input container type
     * @tparam OutputContainer Output container type
     * @param input Input data
     * @return Output container
     * 
     * @see executeFused The specialized implementation for pure element pipelines
     * @see execute The general implementation handling time-grouped transforms
     */
    template<typename InputContainer, typename OutputContainer>
    std::shared_ptr<OutputContainer> executeOptimized(InputContainer const & input) const {
        if (steps_.empty()) {
            throw std::runtime_error("Pipeline has no steps");
        }

        auto & registry = ElementRegistry::instance();

        // Analyze pipeline: check if all steps are element-level (fusible)
        bool all_element_level = true;
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta || meta->is_time_grouped) {
                all_element_level = false;
                break;
            }
        }

        if (all_element_level) {
            // Pure element pipeline - use fusion for maximum performance
            return executeFused<InputContainer, OutputContainer>(input);
        } else {
            // Has time-grouped transforms - use standard execution with variant
            auto result_variant = execute<InputContainer>(input);

            // Unwrap the variant to get the typed result
            auto result = std::get<std::shared_ptr<OutputContainer>>(result_variant);
            return result;
        }
    }

    /**
     * @brief Execute a multi-step element-level pipeline with full fusion (Specialist)
     * 
     * For element→element→element pipelines (no time-grouped transforms),
     * this composes all transforms into a single function and executes in
     * one pass with zero intermediate allocations.
     * 
     * Example: Mask2D → skeletonize → fitLine → resample
     * Results in: for (mask : masks) { output.add(resample(fitLine(skeletonize(mask)))); }
     * 
     * Performance:
     * - Single pass through input data
     * - No intermediate container allocations
     * - Intermediate values stay hot in CPU cache
     * - Type erasure overhead (~1-2 pointer dereferences per element per step)
     * 
     * Implementation:
     * Uses runtime function composition with type-erased intermediate values.
     * This allows arbitrary pipeline lengths determined at runtime (e.g., from UI).
     * 
     * @tparam InputContainer Input container type
     * @tparam OutputContainer Output container type
     * @param input Input data
     * @return Output with composed transformation applied
     * 
     * @see executeOptimized Automatic selection of this method
     * @see executeAsView For lazy evaluation without materialization
     */
    template<typename InputContainer, typename OutputContainer>
    std::shared_ptr<OutputContainer> executeFused(InputContainer const & input) const {
        if (steps_.empty()) {
            throw std::runtime_error("Pipeline has no steps");
        }

        auto & registry = ElementRegistry::instance();

        // V2 Pattern: Execute pre-reductions and apply bindings before transforms
        using InputElement = ElementFor_t<InputContainer>;

        PipelineValueStore store;
        if (hasPreReductions()) {
            // For AnalogTimeSeries, use raw float span directly (no copying)
            // Pre-reductions should use "Raw" variants (MeanValueRaw, StdValueRaw, etc.)
            if constexpr (requires { input.getAnalogTimeSeries(); }) {
                auto data_span = input.getAnalogTimeSeries();
                executePreReductions<float>(data_span, store);
            } else if constexpr (requires { input.getData(); }) {
                // Generic getData() path for other container types
                auto const & data = input.getData();
                std::span<InputElement const> data_span(data.data(), data.size());
                executePreReductions<InputElement>(data_span, store);
            }
            // Apply computed values to step parameters via bindings
            applyBindingsToSteps(store);
        }

        std::vector<CompiledBatchStep> batch_steps;
        batch_steps.reserve(steps_.size());

        // Verify all steps are element-level (not time-grouped)
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta) {
                throw std::runtime_error("Transform not found: " + step.transform_name);
            }
            auto executor = registry.createTypedExecutor(
                    step.transform_name,
                    TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                    step.params);
            batch_steps.emplace_back(
                    step.transform_name,
                    std::shared_ptr<IParamExecutor const>(std::move(executor)));
        }

        return executeFusedImpl<InputContainer, OutputContainer>(input, batch_steps);
    }

    /**
     * @brief Get the number of steps in the pipeline
     */
    size_t size() const { return steps_.size(); }

    /**
     * @brief Check if the pipeline is empty
     */
    bool empty() const { return steps_.empty(); }

    /**
     * @brief Get information about a specific step
     */
    std::string const & getStepName(size_t index) const {
        return steps_.at(index).transform_name;
    }

    /**
     * @brief Get the step at a specific index
     */
    PipelineStep const & getStep(size_t index) const {
        return steps_.at(index);
    }

    /**
     * @brief Check if the pipeline contains only element-level transforms
     *
     * Returns false if any step is a time-grouped transform.
     */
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
     * @brief Execute pipeline on a generic view (View-Based Entry Point)
     * 
     * Allows executing the pipeline on any range that yields (TimeFrameIndex, InputElement) pairs.
     * This is essential for multi-input pipelines where the input is a zipped view (e.g. RaggedZipView).
     * 
     * @tparam InputElement The type of the data element in the view (e.g. Mask2D, tuple<Line2D, Point2D>)
     * @tparam View The range type
     * @param view The input view
     * @return Lazy range view of (TimeFrameIndex, ElementVariant) pairs
     */
    template<typename InputElement, std::ranges::input_range View>
    auto executeFromView(View && view) const {
        if (steps_.empty()) {
            throw std::runtime_error("Pipeline has no steps");
        }

        auto & registry = ElementRegistry::instance();

        // Note: V2 pattern uses pre-reductions and parameter bindings instead of preprocessing.
        // Statistics should be computed via pre-reductions and bound to parameters.

        // Verify all steps are element-level (not time-grouped)
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta) {
                throw std::runtime_error("Transform not found: " + step.transform_name);
            }
            if (meta->is_time_grouped) {
                throw std::runtime_error(
                        "executeFromView() does not support time-grouped transforms. "
                        "Use execute() instead for pipelines with time-grouped steps.");
            }
        }

        // --- HEAD-TAIL EXECUTION STRATEGY ---
        // We split the pipeline into Head (first step) and Tail (rest).
        // Head handles the conversion from InputElement (which might be a tuple) to ElementVariant.
        // Tail handles the standard ElementVariant -> ElementVariant chain.

        auto const & head_step = steps_.front();
        auto const * head_meta = registry.getMetadata(head_step.transform_name);
        auto head_executor = registry.createTypedExecutor(
                head_step.transform_name,
                TypeTriple{std::type_index(typeid(InputElement)),
                           head_meta->output_type,
                           head_meta->params_type},
                head_step.params);
        auto shared_head_executor = std::shared_ptr<IParamExecutor const>(std::move(head_executor));

        // Build Head Function: InputElement -> ElementVariant
        auto head_fn = [executor = std::move(shared_head_executor),
                        name = head_step.transform_name](InputElement const & input) -> ElementVariant {
            // Wrap input in std::any to pass through the generic interface
            std::any input_any{input};
            return executor->executeAny(name, input_any);
        };

        // Build Tail Chain: ElementVariant -> ElementVariant
        std::vector<std::function<ElementVariant(ElementVariant)>> tail_chain;
        tail_chain.reserve(steps_.size() - 1);

        for (size_t i = 1; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            auto const * meta = registry.getMetadata(step.transform_name);
            tail_chain.push_back(buildTypeErasedFunction(step, meta));
        }

        // Compose Head and Tail
        auto composed_fn = [head = std::move(head_fn), tail = std::move(tail_chain)](InputElement const & input) -> ElementVariant {
            // Execute Head
            ElementVariant current = head(input);

            // Execute Tail
            for (auto const & transform: tail) {
                current = transform(std::move(current));
            }
            return current;
        };

        // Return a lazy view that applies the composed function to each element
        return std::forward<View>(view) | std::views::transform([composed_fn](auto const & elem) {
                   auto const time = extractTime(elem);
                   InputElement const & input_ref =
                           extractElement<decltype(elem), InputElement>(elem);

                   // Apply composed transform chain (Head + Tail)
                   ElementVariant output_any = composed_fn(input_ref);

                   return std::make_pair(time, std::move(output_any));
               });
    }

    /**
     * @brief Execute the pipeline and return a lazy view (Lazy Evaluator)
     * 
     * This method returns a lazy range view that applies all pipeline transforms
     * on-demand as elements are accessed. No intermediate or output containers
     * are materialized until the view is consumed.
     * 
     * This is the key method for view-based pipelines that eliminates all
     * unnecessary materializations. The returned view can be:
     * - Passed to further view transformations
     * - Materialized into a container via range constructor
     * - Consumed element-by-element in a loop
     * 
     * **Requirements:**
     * - All pipeline steps must be element-level transforms (not time-grouped)
     * - Input container must provide an elements() view
     * 
     * **Performance:**
     * - Zero intermediate allocations
     * - Computation happens on-demand (pull-based)
     * - Optimal cache locality (transforms applied in sequence per element)
     * 
     * @tparam InputContainer Input container type (must have elements() view)
     * @param input Input data
     * @return Lazy range view of (TimeFrameIndex, OutputElement) pairs
     * 
     * @throws std::runtime_error if pipeline contains time-grouped transforms
     * 
     * @see executeAsViewTyped For type-safe lazy evaluation
     * @see executeFused For eager evaluation with similar performance characteristics
     * 
     * @example
     * ```cpp
     * // Create pipeline
     * auto pipeline = TransformPipeline()
     *     .addStep("Skeletonize", params1)
     *     .addStep("CalculateMaskArea", params2);
     * 
     * // Get lazy view - no computation yet!
     * auto view = pipeline.executeAsView(mask_data);
     * 
     * // Option 1: Materialize into container
     * auto result = std::make_shared<RaggedAnalogTimeSeries>(view);
     * 
     * // Option 2: Further transform the view
     * auto filtered = view 
     *     | std::views::filter([](auto pair) { return pair.second > 100.0f; });
     * 
     * // Option 3: Process elements on-demand
     * for (auto [time, value] : view) {
     *     // Transforms execute here, one element at a time
     *     processValue(time, value);
     * }
     * ```
     */
    template<typename InputContainer>
        requires requires(InputContainer const & c) { c.elements(); }
    auto executeAsView(InputContainer const & input) const {
        using InputElement = ElementFor_t<InputContainer>;
        return executeFromView<InputElement>(input.elements());
    }

    /**
     * @brief Execute pipeline as view with explicit output type (Type-Safe Lazy Evaluator)
     * 
     * This is a type-safe wrapper around executeAsView() that ensures the output
     * type is known at compile time. The returned view yields (TimeFrameIndex, OutElement)
     * pairs instead of (TimeFrameIndex, std::any).
     * 
     * @tparam InputContainer Input container type
     * @tparam OutElement Expected output element type
     * @param input Input data
     * @return Lazy range view of (TimeFrameIndex, OutElement) pairs
     * 
     * @see executeAsView For the underlying generic implementation
     * 
     * @example
     * ```cpp
     * auto view = pipeline.executeAsViewTyped<MaskData, float>(mask_data);
     * // view is a range of (TimeFrameIndex, float) pairs
     * 
     * auto result = std::make_shared<RaggedAnalogTimeSeries>(view);
     * ```
     */
    template<typename InputContainer, typename OutElement>
        requires requires(InputContainer const & c) { c.elements(); }
    auto executeAsViewTyped(InputContainer const & input) const {
        auto any_view = executeAsView(input);

        // Add a transform that unwraps the variant to the concrete output type
        return any_view | std::views::transform([](auto pair) {
                   return std::make_pair(
                           pair.first,
                           std::get<OutElement>(std::move(pair.second)));
               });
    }

private:
    /**
     * @brief Execute pre-reductions and populate the value store
     *
     * This helper runs all pre-execution reductions on the input data and
     * stores the results in the provided PipelineValueStore. The store can
     * then be used to apply bindings to transform step parameters.
     *
     * @tparam InputElement The element type of the input data
     * @param input_span Span of input elements to reduce
     * @param store Value store to populate with reduction results
     */
    template<typename InputElement>
    void executePreReductions(std::span<InputElement const> input_span,
                              PipelineValueStore & store) const {
        if (pre_reductions_.empty()) {
            return;
        }

        auto & registry = RangeReductionRegistry::instance();

        for (auto const & reduction: pre_reductions_) {
            // Wrap the input span in std::any for type-erased execution
            std::any input_any{input_span};

            // For stateless reductions, provide NoReductionParams if params is empty
            std::any params_to_use = reduction.params.has_value()
                                             ? reduction.params
                                             : std::any{NoReductionParams{}};

            // Execute the reduction using the registry's type-erased interface
            std::any result_any = registry.executeErased(
                    reduction.reduction_name,
                    reduction.input_type,
                    input_any,
                    params_to_use);

            // Store the result based on output type
            // Try common scalar types and store in the value store
            if (reduction.output_type == std::type_index(typeid(float))) {
                store.set(reduction.output_key, std::any_cast<float>(result_any));
            } else if (reduction.output_type == std::type_index(typeid(double))) {
                store.set(reduction.output_key, static_cast<float>(std::any_cast<double>(result_any)));
            } else if (reduction.output_type == std::type_index(typeid(int))) {
                store.set(reduction.output_key, std::any_cast<int>(result_any));
            } else if (reduction.output_type == std::type_index(typeid(int64_t))) {
                store.set(reduction.output_key, std::any_cast<int64_t>(result_any));
            } else if (reduction.output_type == std::type_index(typeid(std::string))) {
                store.set(reduction.output_key, std::any_cast<std::string>(result_any));
            }
            // Other types are silently ignored - could log warning in the future
        }
    }

    /**
     * @brief Apply value store bindings to all pipeline steps
     *
     * Iterates through all steps and applies any configured bindings
     * from the value store to their parameters.
     *
     * @param store Value store containing bound values
     */
    void applyBindingsToSteps(PipelineValueStore const & store) const {
        for (auto const & step: steps_) {
            if (step.hasBindings()) {
                step.applyBindings(store);
            }
        }
    }

    /**
     * @brief Build a type-erased transform function for runtime composition
     * 
     * Creates a std::function<ElementVariant(ElementVariant)> that:
     * 1. Unpacks the input from variant using metadata-specified type
     * 2. Executes the transform with the correct types
     * 3. Packs the output back into variant
     * 
     * This enables runtime function composition for arbitrary pipeline lengths.
     * 
     * @param step The pipeline step to wrap
     * @param meta Transform metadata (for type information)
     * @return Type-erased function suitable for composition
     */
    std::function<ElementVariant(ElementVariant)> buildTypeErasedFunction(
            PipelineStep const & step,
            TransformMetadata const * meta) const;

    /**
     * @brief Build type-erased function for transforms with parameters
     * 
     * This version extracts parameters from step.params and captures them.
     */
    std::function<ElementVariant(ElementVariant)> buildTypeErasedFunctionWithParams(
            PipelineStep const & step,
            std::type_index input_type,
            std::type_index output_type,
            std::type_index params_type) const;

    /**
     * @brief Execute transform with dynamic parameter type dispatch
     * 
     * Uses typed executors with captured parameters - no per-element dispatch!
     */
    template<typename InputElement, typename OutputElement>
    OutputElement executeWithDynamicParams(
            PipelineStep const & step,
            InputElement const & input,
            std::type_index param_type) const {
        auto & registry = ElementRegistry::instance();

        // Typed executor handles everything - zero dispatch overhead!
        ElementVariant input_var{input};
        ElementVariant result_var = registry.executeWithDynamicParams(
                step.transform_name, input_var, step.params,
                typeid(InputElement), typeid(OutputElement), param_type);

        return std::get<OutputElement>(std::move(result_var));
    }

    /**
     * @brief Execute time-grouped transform with dynamic parameter type dispatch
     * 
     * Uses typed executors with captured parameters - no per-element dispatch!
     */
    template<typename InputElement, typename OutputElement>
    std::vector<OutputElement> executeTimeGroupedWithDynamicParams(
            PipelineStep const & step,
            std::span<InputElement const> inputs,
            std::type_index param_type) const {
        auto & registry = ElementRegistry::instance();

        // Use the registry's dynamic parameter execution for time-grouped transforms
        // This uses the registered factories to create a typed executor on the fly
        std::vector<InputElement> input_vec(inputs.begin(), inputs.end());
        BatchVariant input_batch{std::move(input_vec)};

        BatchVariant result_batch = registry.executeTimeGroupedWithDynamicParams(
                step.transform_name, input_batch, step.params,
                typeid(InputElement), typeid(OutputElement), param_type);

        return std::get<std::vector<OutputElement>>(std::move(result_batch));
    }

    std::vector<PipelineStep> steps_;

    /// Pre-execution reductions that populate the value store (V2 pattern)
    std::vector<ReductionStep> pre_reductions_;

    /// Optional terminal range reduction step
    std::optional<RangeReductionStep> range_reduction_;
};

// ============================================================================
// Value Projection Binding Methods
// ============================================================================

/**
 * @brief Bind a pipeline with parameter bindings to produce a value projection factory
 *
 * Creates a factory function that takes PipelineValueStore and returns a value projection.
 * Values from the store are bound to transform parameters via the param_bindings field.
 *
 * **Primary Use Case: Raster Plots with Value Store**
 * @code
 * // Pipeline with param bindings (loaded from JSON)
 * auto pipeline = loadPipelineFromJson(R"({
 *     "steps": [{
 *         "transform": "NormalizeTimeV2",
 *         "params": {},
 *         "param_bindings": {"alignment_time": "alignment_time"}
 *     }]
 * })");
 *
 * auto factory = bindValueProjectionV2<EventWithId, float>(pipeline);
 *
 * for (size_t i = 0; i < gather_result.size(); ++i) {
 *     auto store = buildGatherRowStore(gather_result, i);
 *     auto projection = factory(store);
 *
 *     for (auto const& event : gather_result[i]->view()) {
 *         float norm_time = projection(event);  // Computed value
 *         EntityId id = event.id();             // From source element
 *         draw(norm_time, i, id);
 *     }
 * }
 * @endcode
 *
 * ## Binding Mechanism
 *
 * 1. Store receives values: `store.set("alignment_time", trial_start);`
 * 2. Pipeline steps have bindings: `{"alignment_time": "alignment_time"}`
 * 3. Factory applies bindings: step.params.alignment_time = store["alignment_time"]
 * 4. Projection uses bound params for transform
 *
 * @tparam InElement Input element type (e.g., EventWithId)
 * @tparam Value Output value type (e.g., float)
 * @param pipeline The transform pipeline with param_bindings
 * @return ValueProjectionFactoryV2 that produces projections from value store
 *
 * @throws std::runtime_error if pipeline is empty or contains unsupported transforms
 *
 * @see PipelineValueStore For value store documentation
 * @see buildGatherRowStore() For populating store with trial values
 */
template<typename InElement, typename Value>
ValueProjectionFactoryV2<InElement, Value> bindValueProjectionV2(TransformPipeline const & pipeline);


/**
 * @brief Execute pipeline on variant input
 */
DataTypeVariant executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx = {});

/**
 * @brief Execute pipeline on variant input and capture provenance recipes, coupling stencil,
 *        and flat-index mapping for bound `OpNode` commitment.
 */
DataTypeVariant executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx = {});


extern template DataTypeVariant TransformPipeline::execute<RaggedAnalogTimeSeries>(RaggedAnalogTimeSeries const &, PipelineExecutionProvenance *) const;
extern template DataTypeVariant TransformPipeline::execute<AnalogTimeSeries>(AnalogTimeSeries const &, PipelineExecutionProvenance *) const;
extern template DataTypeVariant TransformPipeline::execute<MaskData>(MaskData const &, PipelineExecutionProvenance *) const;
extern template DataTypeVariant TransformPipeline::execute<LineData>(LineData const &, PipelineExecutionProvenance *) const;
extern template DataTypeVariant TransformPipeline::execute<PointData>(PointData const &, PipelineExecutionProvenance *) const;

// ============================================================================
// Template Implementations: Value Projection Binding
// ============================================================================

template<typename InElement, typename Value>
ValueProjectionFactoryV2<InElement, Value> bindValueProjectionV2(TransformPipeline const & pipeline) {
    if (pipeline.empty()) {
        throw std::runtime_error("Pipeline has no steps");
    }

    // Capture a copy of the pipeline that we can modify per-store
    return [pipeline](PipelineValueStore const & store) -> ValueProjectionFn<InElement, Value> {
        auto & registry = ElementRegistry::instance();

        // Verify all steps are element-level
        for (size_t i = 0; i < pipeline.size(); ++i) {
            auto const & step = pipeline.getStep(i);
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta) {
                throw std::runtime_error("Transform not found: " + step.transform_name);
            }
            if (meta->is_time_grouped) {
                throw std::runtime_error(
                        "bindValueProjectionV2 does not support time-grouped transforms. "
                        "Step '" +
                        step.transform_name + "' is time-grouped.");
            }
        }

        // Build chain with store-bound parameters
        std::vector<std::function<ElementVariant(ElementVariant const &)>> chain;
        chain.reserve(pipeline.size());

        for (size_t i = 0; i < pipeline.size(); ++i) {
            auto const & step = pipeline.getStep(i);
            auto const * meta = registry.getMetadata(step.transform_name);

            // Apply bindings from store to parameters
            std::any params_copy = step.params;
            if (!step.param_bindings.empty()) {
                params_copy = applyBindingsErased(
                        meta->params_type,
                        step.params,
                        step.param_bindings,
                        store);
            }

            auto executor = registry.createTypedExecutor(
                    step.transform_name,
                    TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                    params_copy);
            auto shared_executor = std::shared_ptr<IParamExecutor const>(std::move(executor));

            // Capture the compiled executor for the returned projection closure.
            chain.push_back([executor = std::move(shared_executor),
                             name = step.transform_name](
                                    ElementVariant const & input) -> ElementVariant {
                return executor->execute(name, input);
            });
        }

        // Return projection function that applies all transforms and extracts Value
        return [chain = std::move(chain)](InElement const & input) -> Value {
            // Convert input to ElementVariant. If InElement is directly in the variant, use it.
            // Otherwise extract .time() (TimeFrameIndex for EventWithId, ClockTicks for ClockTicksWithId).
            ElementVariant current = [&]() -> ElementVariant {
                if constexpr (std::is_constructible_v<ElementVariant, InElement>) {
                    return ElementVariant{input};
                } else {
                    return ElementVariant{input.time()};
                }
            }();
            for (auto const & fn: chain) {
                current = fn(current);
            }
            return std::get<Value>(current);
        };
    };
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
