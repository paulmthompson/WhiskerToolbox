#include "GatherPipelineExecutor.hpp"

#include "GatherResult/GatherResult.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/utils/ContainerConcepts.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/RangeReductionTypes.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <variant>
#include <vector>

namespace Neuralyzer::Gather {

namespace {

using Neuralyzer::Transforms::V2::PipelineError;
using Neuralyzer::Transforms::V2::PipelineErrorCode;
using RowStores = std::vector<Neuralyzer::Transforms::V2::PipelineValueStore>;

}// namespace

std::optional<std::type_index> reductionElementTypeForContainer(
        std::type_index container_type) noexcept {
    if (container_type == typeid(AnalogTimeSeries) ||
        container_type == typeid(RaggedAnalogTimeSeries)) {
        return std::type_index(typeid(AnalogTimeSeries::TimeValuePoint));
    }
    if (container_type == typeid(DigitalEventSeries)) {
        return std::type_index(typeid(ClockTicksWithId));
    }
    if (container_type == typeid(DigitalIntervalSeries)) {
        return std::type_index(typeid(ClockTicksIntervalWithId));
    }
    return std::nullopt;
}

bool supportsIntervalGather(std::type_index container_type) noexcept {
    if (reductionElementTypeForContainer(container_type).has_value()) {
        return true;
    }
    return container_type == typeid(MaskData) ||
           container_type == typeid(LineData) ||
           container_type == typeid(PointData);
}

bool isFloatCompatibleReductionOutput(std::type_index output_type) noexcept {
    return output_type == typeid(float) ||
           output_type == typeid(double) ||
           output_type == typeid(int) ||
           output_type == typeid(long) ||
           output_type == typeid(long long) ||
           output_type == typeid(unsigned) ||
           output_type == typeid(std::size_t);
}

// ============================================================================
// extractSingleFloat
// ============================================================================

std::expected<float, PipelineError> extractSingleFloat(DataTypeVariant const & output) {
    return std::visit(
            [](auto const & ptr) -> std::expected<float, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::NullContainerOutput,
                            .message = "extractSingleFloat: pipeline output pointer is null"});
                }

                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    auto values = ptr->getAnalogTimeSeries();
                    if (values.empty()) {
                        return NAN;
                    }
                    return values[0];

                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    auto elements = ptr->elements();
                    auto it = elements.begin();
                    if (it == elements.end()) {
                        return NAN;
                    }
                    return (*it).value();

                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::OutputTypeMismatch,
                            .message = "extractSingleFloat: pipeline output is not a float time series "
                                       "(AnalogTimeSeries or RaggedAnalogTimeSeries). "
                                       "Ensure the pipeline ends with a range reduction."});
                }
            },
            output);
}

// ============================================================================
// applyRangeReductionToOutput — apply terminal range reduction to pipeline output
// ============================================================================

namespace {

[[nodiscard]] std::expected<float, PipelineError> castReductionResult(std::any const & result) {
    if (auto const * f = std::any_cast<float>(&result)) return *f;
    if (auto const * d = std::any_cast<double>(&result)) return static_cast<float>(*d);
    if (auto const * i = std::any_cast<int>(&result)) return static_cast<float>(*i);
    if (auto const * l = std::any_cast<long>(&result)) return static_cast<float>(*l);
    if (auto const * ll = std::any_cast<long long>(&result)) return static_cast<float>(*ll);
    if (auto const * u = std::any_cast<unsigned>(&result)) return static_cast<float>(*u);
    if (auto const * sz = std::any_cast<std::size_t>(&result)) return static_cast<float>(*sz);
    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .message = "castReductionResult: unsupported reduction output type"});
}

[[nodiscard]] std::expected<float, PipelineError> applyRangeReductionToOutput(
        DataTypeVariant const & output,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    if (!pipeline.hasRangeReduction()) {
        return extractSingleFloat(output);
    }

    auto const & reduction_opt = pipeline.getRangeReduction();
    if (!reduction_opt) {
        return extractSingleFloat(output);
    }
    auto const & reduction = *reduction_opt;
    auto & registry = Neuralyzer::Transforms::V2::RangeReductionRegistry::instance();

    return std::visit(
            [&](auto const & ptr) -> std::expected<float, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::NullContainerOutput,
                            .message = "applyRangeReductionToOutput: intermediate container is null"});
                }

                std::any const params_to_use =
                        reduction.params.has_value()
                                ? reduction.params
                                : std::any{Neuralyzer::Transforms::V2::NoReductionParams{}};

                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    using TimeValuePoint = AnalogTimeSeries::TimeValuePoint;
                    auto view = ptr->view();
                    std::vector<TimeValuePoint> elements(view.begin(), view.end());
                    std::span<TimeValuePoint const> const span{elements};
                    std::any const input_any{span};

                    auto result = registry.executeErased(
                            reduction.reduction_name,
                            typeid(TimeValuePoint),
                            input_any,
                            params_to_use);
                    if (!result.has_value()) {
                        return std::unexpected(std::move(result.error()));
                    }
                    return castReductionResult(result->value);

                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    using TimeValuePoint = AnalogTimeSeries::TimeValuePoint;
                    std::vector<TimeValuePoint> elements;
                    elements.reserve(ptr->getTotalEntryCount());
                    for (auto const elem: ptr->elementsView()) {
                        elements.push_back({elem.time(), elem.value()});
                    }
                    if (elements.empty()) {
                        return NAN;
                    }
                    std::span<TimeValuePoint const> const span{elements};
                    std::any const input_any{span};

                    auto result = registry.executeErased(
                            reduction.reduction_name,
                            typeid(TimeValuePoint),
                            input_any,
                            params_to_use);
                    if (!result.has_value()) {
                        return std::unexpected(std::move(result.error()));
                    }
                    return castReductionResult(result->value);

                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    std::vector<ClockTicksWithId> elements;
                    for (auto const & e: ptr->view()) {
                        elements.push_back(e);
                    }
                    std::span<ClockTicksWithId const> const span{elements};
                    std::any const input_any{span};

                    auto result = registry.executeErased(
                            reduction.reduction_name,
                            typeid(ClockTicksWithId),
                            input_any,
                            params_to_use);
                    if (!result.has_value()) {
                        return std::unexpected(std::move(result.error()));
                    }
                    return castReductionResult(result->value);

                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::vector<ClockTicksIntervalWithId> elements;
                    for (auto const & iv: ptr->view()) {
                        elements.push_back(iv);
                    }
                    std::span<ClockTicksIntervalWithId const> const span{elements};
                    std::any const input_any{span};

                    auto result = registry.executeErased(
                            reduction.reduction_name,
                            typeid(ClockTicksIntervalWithId),
                            input_any,
                            params_to_use);
                    if (!result.has_value()) {
                        return std::unexpected(std::move(result.error()));
                    }
                    return castReductionResult(result->value);

                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::OutputTypeMismatch,
                            .operation_name = reduction.reduction_name,
                            .message = "applyRangeReductionToOutput: pipeline output type cannot be "
                                       "reduced to a float scalar"});
                }
            },
            output);
}

}// anonymous namespace

std::expected<float, PipelineError> executeContainerPipelineToScalar(
        DataTypeVariant const & source,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        Neuralyzer::Transforms::V2::ComputeContext const & ctx) {
    bool const is_null = std::visit([](auto const & ptr) { return ptr == nullptr; }, source);
    if (is_null) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .message = "executeContainerPipelineToScalar: source container pointer is null"});
    }
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    if (!pipeline.empty()) {
        auto output = Neuralyzer::Transforms::V2::executePipeline(source, pipeline, ctx);
        if (!output.has_value()) {
            return std::unexpected(std::move(output.error()));
        }
        return applyRangeReductionToOutput(*output, pipeline);
    }
    return applyRangeReductionToOutput(source, pipeline);
}

// ============================================================================
// gatherAndExecutePipeline
// ============================================================================

namespace {

template<typename T>
[[nodiscard]] std::expected<std::vector<float>, PipelineError> executeGatheredRows(
        GatherResult<T> const & gather,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        RowStores const * row_stores,
        Neuralyzer::Transforms::V2::ComputeContext const & ctx) {
    std::vector<float> result;
    result.reserve(gather.size());

    for (std::size_t i = 0; i < gather.size(); ++i) {
        DataTypeVariant const segment_var{gather[i]};

        std::optional<Neuralyzer::Transforms::V2::TransformPipeline> bound_copy;
        if (row_stores != nullptr) {
            auto bound_res = pipeline.withBoundParameters((*row_stores)[i]);
            if (!bound_res.has_value()) {
                return std::unexpected(std::move(bound_res.error()));
            }
            bound_copy = std::move(*bound_res);
        }
        auto const & row_pipeline = bound_copy.has_value() ? *bound_copy : pipeline;

        auto scalar = executeContainerPipelineToScalar(segment_var, row_pipeline, ctx);
        if (!scalar.has_value()) {
            if (scalar.error().code == PipelineErrorCode::NullContainerOutput) {
                result.push_back(std::numeric_limits<float>::quiet_NaN());
                continue;
            }
            return std::unexpected(std::move(scalar.error()));
        }
        result.push_back(*scalar);
    }

    return result;
}

[[nodiscard]] std::expected<std::vector<float>, PipelineError> gatherAndExecutePipelineImpl(
        DataTypeVariant const & source,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        RowStores const * row_stores) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .message = "gatherAndExecutePipeline: intervals must not be null"});
    }

    if (row_stores && row_stores->size() != intervals->size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .message = "gatherAndExecutePipeline: row store count must match interval count"});
    }

    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "gatherAndExecutePipeline: source container pointer is null"});
                }

                if constexpr (Neuralyzer::Concepts::ClockTicksViewableContainer<T>) {
                    if (!ptr->getTimeFrame() || !intervals->getTimeFrame()) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::MissingInputSource,
                                .message = "gatherAndExecutePipeline: source and intervals must carry non-null TimeFrames"});
                    }
                    auto const gather = GatherResult<T>::create(ptr, intervals);
                    Neuralyzer::Transforms::V2::ComputeContext const default_ctx;
                    return executeGatheredRows(gather, pipeline, row_stores, default_ctx);
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::UnsupportedOperation,
                            .message = "gatherAndExecutePipeline: source container type does not "
                                       "support interval gather (view or time-range copy)"});
                }
            },
            source);
}

}// namespace

std::expected<std::vector<float>, PipelineError> gatherAndExecutePipeline(
        DataTypeVariant const & source,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    return gatherAndExecutePipelineImpl(source, std::move(intervals), pipeline, nullptr);
}

std::expected<std::vector<float>, PipelineError> gatherAndExecutePipeline(
        DataTypeVariant const & source,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        RowStores const & row_stores) {
    return gatherAndExecutePipelineImpl(source, std::move(intervals), pipeline, &row_stores);
}

std::expected<std::vector<float>, PipelineError> gatherAndExecutePipelineOnClockWindows(
        DataTypeVariant const & source,
        std::span<ClockTicksInterval const> row_windows,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline,
        bool const half_open,
        Neuralyzer::Transforms::V2::ComputeContext const & ctx) {
    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "gatherAndExecutePipelineOnClockWindows: source container pointer is null"});
                }
                if constexpr (Neuralyzer::Concepts::ClockTicksViewableContainer<T>) {
                    auto const gather = GatherResult<T>::createFromClockTicksWindows(
                            ptr, row_windows, {}, half_open);
                    return executeGatheredRows(gather, pipeline, nullptr, ctx);
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::UnsupportedOperation,
                            .message = "gatherAndExecutePipelineOnClockWindows: source container type does not "
                                       "satisfy ClockTicksViewableContainer"});
                }
            },
            source);
}

}// namespace Neuralyzer::Gather
