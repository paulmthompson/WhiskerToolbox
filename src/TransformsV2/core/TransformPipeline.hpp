/**
 * @file TransformPipeline.hpp
 * @brief Composable multi-step transform pipeline supporting container and row-ordered batch execution
 *
 * Compiles ordered sequences of element-wise, time-grouped, container, and reduction steps into
 * fused execution segments with pre-bound parameter executors and `PipelineValueStore` bindings.
 * Pure element-wise chains share a single L1-chunked (`512`-element) `BatchVariant` ping-pong loop
 * across both timestamped container assembly and direct row-ordered batch evaluation, returning
 * expected configuration, lookup, type, binding, and cooperative-cancellation failures via
 * `std::expected<..., PipelineError>`.
 *
 * @note Owns pipeline step composition and execution surfaces (container-to-container and
 *       row-ordered `BatchVariant` batch execution); `DataManager` key lookup and bound
 *       `EntityRegistry::commitOpNode` recording belong to `DataManagerIntegration` and commands.
 */
#ifndef NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
#define NEURALYZER_V2_TRANSFORM_PIPELINE_HPP

#include "ElementRegistry.hpp"
#include "PipelineError.hpp"
#include "PipelineValueStore/PipelineValueStore.hpp"
#include "RangeReductionStep.hpp"
#include "TransformTypes.hpp"
#include "detail/PipelineStep.hpp"
#include "detail/ReductionStep.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <any>
#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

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

// ============================================================================
// Transform Pipeline
// ============================================================================

/**
 * @brief Builder and executor for chaining element-wise, time-grouped, container, and reduction steps.
 *
 * Exposes two execution categories tailored to different ownership and allocation boundaries:
 * 1. **Container-to-Container Execution** (@see execute, @see executePipeline,
 *    @see executePipelineWithProvenance): evaluates a timestamped container (selecting L1-chunked
 *    `BatchVariant` fusion automatically when all steps are element-wise, and supporting
 *    pre-reductions, time-grouped segments, and container transforms via `executePipeline`) and
 *    materializes a new timestamped `OutputContainer` with optional provenance capture.
 * 2. **Row-Ordered Batch Execution** (@see executeElementBatch): evaluates an element-wise step slice
 *    `[begin_step, end_step)` directly over a contiguous `BatchVariant` (`std::vector<In> -> std::vector<Out>`)
 *    using the shared L1-chunked batch loop, forwarding `ComputeContext` and preserving caller
 *    element ordering without allocating an `OutputContainer`.
 */
class TransformPipeline {
public:
    TransformPipeline() = default;

    /// @name Step Construction
    /// @{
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
    /// @}

    /// @name Pre-Execution and Terminal Range Reductions
    /// @{

    /**
     * @brief Append a registered stateless pre-reduction step whose result is stored in
     *        `PipelineValueStore` under @p output_key.
     */
    TransformPipeline & addPreReduction(std::string const & reduction_name,
                                        std::string const & output_key);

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

    /**
     * @brief Set the terminal range reduction by registered name and type-erased parameters.
     */
    TransformPipeline & setRangeReductionErased(std::string const & reduction_name,
                                                std::any params);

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
    /// @}

    /// @name Container-to-Container Execution
    /// @brief Materialize a timestamped `OutputContainer` from a typed `.elements()` container.
    /// @see executePipeline
    /// @see executePipelineWithProvenance
    /// @see executeElementBatch
    /// @{

    /**
     * @brief Execute element-wise and time-grouped segments on @p input and return a boxed
     *        `DataTypeVariant` output container, optionally recording provenance.
     *
     * Automatically selects single-pass L1-chunked (`512`-element) `BatchVariant` fusion whenever
     * all steps are element-wise.
     *
     * @see executePipeline
     * @see executePipelineWithProvenance
     */
    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            PipelineExecutionProvenance * out_provenance,
            ComputeContext const & ctx = {}) const;

    /**
     * @brief Convenience overload of `execute` without provenance capture.
     */
    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            ComputeContext const & ctx = {}) const {
        return execute<InputContainer>(input, nullptr, ctx);
    }
    /// @}

    /// @name Row-Ordered Batch Execution
    /// @brief Execute element-wise step slices directly over contiguous `BatchVariant` buffers.
    /// @see execute
    /// @see executePipeline
    /// @{

    /**
     * @brief Execute element-wise steps `[begin_step, end_step)` over a contiguous `BatchVariant`
     *        without constructing an `OutputContainer`.
     *
     * Reuses the shared L1-chunked (`512`-element) batch loop used by `execute`, preserving caller
     * element order `0..N-1` (including unsorted or overlapping `ClockTicksInterval`, `ClockTicks`,
     * or `EntityId` spans) and forwarding @p ctx (`payload_provider`, cancellation, progress) to
     * every step. When `begin_step == resolved_end`, returns @p input unchanged.
     *
     * @param input Contiguous `std::vector<InElement>` wrapped in `BatchVariant`
     * @param ctx Execution context supplying `payload_provider` and cancellation callbacks
     * @param begin_step Inclusive starting step index (`0 <= begin_step <= end_step`)
     * @param end_step Exclusive ending step index (`std::nullopt` selects `size()`)
     * @return Transformed `BatchVariant` of identical length, or `PipelineError` on out-of-range
     *         indices, container/time-grouped steps in the slice, type mismatch, or cancellation
     *
     * @see execute
     * @see executePipeline
     */
    [[nodiscard]] std::expected<BatchVariant, PipelineError> executeElementBatch(
            BatchVariant input,
            ComputeContext const & ctx = {},
            std::size_t begin_step = 0U,
            std::optional<std::size_t> end_step = std::nullopt) const;
    /// @}

    /// @name Pipeline Inspection
    /// @{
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
     * @brief Compute the sequentially composed `CouplingStencil` across all steps and pre-reductions.
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::CouplingStencil computeCouplingStencil() const;
    /// @}

private:
    std::vector<PipelineStep> steps_;
    std::vector<ReductionStep> pre_reductions_;
    std::optional<RangeReductionStep> range_reduction_;
};

// ============================================================================
// Variant Container-to-Container Execution
// ============================================================================

/// @name Variant Container-to-Container Execution
/// @brief Execute pipelines (including container-level transform steps) over `DataTypeVariant` handles.
/// @see TransformPipeline::execute
/// @see TransformPipeline::executeElementBatch
/// @{

/**
 * @brief Execute @p pipeline (element-wise, time-grouped, and/or container steps) on a
 *        `DataTypeVariant` container without provenance capture.
 *
 * @see executePipelineWithProvenance
 * @see TransformPipeline::execute
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx = {});

/**
 * @brief Execute @p pipeline on a `DataTypeVariant` container and capture provenance recipes,
 *        coupling stencil, and flat-index mapping for bound `OpNode` commitment.
 *
 * @see executePipeline
 * @see TransformPipeline::execute
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx = {});
/// @}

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

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
