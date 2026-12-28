#include "TensorColumnBuilders.hpp"

#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/extension/gatherResult/RowGatherGeometry.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "GatherResult/GatherResult.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorBuilders {

namespace {

using Neuralyzer::Transforms::V2::PipelineError;
using Neuralyzer::Transforms::V2::PipelineErrorCode;

// ============================================================================
// Pipeline Validation Helpers
// ============================================================================

std::vector<std::string> getStepNames(
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    std::vector<std::string> names;
    names.reserve(pipeline.size());
    for (std::size_t i = 0; i < pipeline.size(); ++i) {
        names.push_back(pipeline.getStep(i).transform_name);
    }
    return names;
}

[[nodiscard]] bool isFloatCompatibleReductionOutput(std::type_index output_type) noexcept {
    return output_type == typeid(float) ||
           output_type == typeid(double) ||
           output_type == typeid(int) ||
           output_type == typeid(long) ||
           output_type == typeid(long long) ||
           output_type == typeid(unsigned) ||
           output_type == typeid(std::size_t);
}

[[nodiscard]] bool supportsIntervalGather(std::type_index container_type) noexcept {
    return container_type == typeid(AnalogTimeSeries) ||
           container_type == typeid(RaggedAnalogTimeSeries) ||
           container_type == typeid(DigitalEventSeries) ||
           container_type == typeid(DigitalIntervalSeries);
}

[[nodiscard]] std::optional<std::type_index> reductionInputTypeForContainer(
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

[[nodiscard]] std::expected<std::type_index, PipelineError> resolvePayloadContainerTypeIndex(
        DataTypeVariant const & var,
        std::string const & label) {
    return std::visit(
            [&label](auto const & ptr) -> std::expected<std::type_index, PipelineError> {
                using ContainerT = std::remove_cvref_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "TensorColumnBuilders: null payload pointer for source '" +
                                       label + "'"});
                }
                if constexpr (std::is_same_v<ContainerT, MediaData>) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::UnsupportedOperation,
                            .message = "TensorColumnBuilders: MediaData cannot be used as a pipeline source ('" +
                                       label + "')"});
                } else {
                    return std::type_index(typeid(ContainerT));
                }
            },
            var);
}

[[nodiscard]] std::expected<EntityId, PipelineError> resolveRequiredContainerId(
        DataManager const & dm,
        std::string const & source_key,
        char const * caller_name) {
    EntityId const source_id = dm.resolveDataKey(source_key);
    if (!source_id.isValid() || !dm.hasData(source_id)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = caller_name,
                .message = std::string(caller_name) + ": source_key '" + source_key +
                           "' not found in DataManager"});
    }
    return source_id;
}

[[nodiscard]] std::expected<EntityId, PipelineError> resolveRequiredContainerId(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::string const & source_key,
        char const * caller_name) {
    EntityId const source_id = registry.findContainerByKey(source_key);
    if (!source_id.isValid() || !payloads.getLatestPayload(source_id).has_value()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = caller_name,
                .message = std::string(caller_name) + ": source_key '" + source_key +
                           "' not found in payload provider"});
    }
    return source_id;
}

[[nodiscard]] std::expected<std::vector<Neuralyzer::Transforms::V2::PipelineValueStore>, PipelineError>
buildPipelineValueRowStores(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::vector<PipelineValueBindingRecipe> const & bindings,
        std::size_t row_count) {
    using Neuralyzer::Transforms::V2::executePipeline;
    using Neuralyzer::Transforms::V2::PipelineValueStore;

    if (bindings.empty()) {
        return std::vector<PipelineValueStore>{};
    }
    std::vector<PipelineValueStore> row_stores(row_count);

    std::set<std::string> store_keys;
    for (auto const & binding: bindings) {
        if (binding.store_key.empty()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: store_key must not be empty"});
        }
        if (!store_keys.insert(binding.store_key).second) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: duplicate store_key '" +
                               binding.store_key + "'"});
        }

        EntityId const binding_id = registry.findContainerByKey(binding.source_key);
        auto source_variant = binding_id.isValid()
                                      ? payloads.getLatestPayload(binding_id)
                                      : std::nullopt;
        if (!source_variant) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source_key '" + binding.source_key +
                               "' not found"});
        }

        DataTypeVariant binding_variant = *source_variant;
        if (!binding.source_pipeline_json.empty()) {
            auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(
                    binding.source_pipeline_json);
            if (!pipeline_result) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = "pipeline_value_bindings",
                        .message = "pipeline_value_bindings: failed to load source_pipeline_json for '" +
                                   binding.source_key + "': " + pipeline_result.error().what()});
            }
            auto exec_res = executePipeline(binding_variant, *pipeline_result);
            if (!exec_res.has_value()) {
                return std::unexpected(std::move(exec_res.error()));
            }
            binding_variant = std::move(*exec_res);
        }

        auto const * events_ptr = std::get_if<std::shared_ptr<DigitalEventSeries>>(&binding_variant);
        if (!events_ptr || !*events_ptr) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source '" + binding.source_key +
                               "' must resolve to DigitalEventSeries"});
        }
        auto const & events = **events_ptr;
        if (events.size() != row_count) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ShapeMismatch,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source '" + binding.source_key +
                               "' row count does not match tensor row count"});
        }

        std::size_t row = 0;
        for (auto const & event: events.view()) {
            row_stores[row].set(binding.store_key, event.time());
            ++row;
        }
    }

    return row_stores;
}

[[nodiscard]] bool pipelineProducesFloat(
        std::type_index source_container_type,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    using Neuralyzer::Transforms::V2::RangeReductionRegistry;
    using Neuralyzer::Transforms::V2::resolveTypeChain;
    using Neuralyzer::TypeTraits::TypeIndexMapper;

    auto const step_names = getStepNames(pipeline);

    if (!step_names.empty()) {
        auto chain = resolveTypeChain(
                source_container_type,
                std::span<std::string const>{step_names});
        if (!chain.all_valid) {
            return false;
        }

        if (auto const & range_reduction = pipeline.getRangeReduction();
            range_reduction.has_value()) {
            auto const & red = *range_reduction;
            if (!isFloatCompatibleReductionOutput(red.output_type)) {
                return false;
            }
            auto const red_in = reductionInputTypeForContainer(chain.output_container_type);
            return red_in.has_value() &&
                   RangeReductionRegistry::instance().hasReductionForInputType(
                           red.reduction_name, *red_in);
        }

        return chain.output_element_type == typeid(float);
    }

    if (auto const & range_reduction = pipeline.getRangeReduction();
        range_reduction.has_value()) {
        auto const & red = *range_reduction;
        if (!isFloatCompatibleReductionOutput(red.output_type)) {
            return false;
        }
        auto const red_in = reductionInputTypeForContainer(source_container_type);
        return red_in.has_value() &&
               RangeReductionRegistry::instance().hasReductionForInputType(
                       red.reduction_name, *red_in);
    }

    auto const element_type = TypeIndexMapper::tryContainerToElement(source_container_type);
    return element_type.has_value() && *element_type == typeid(float);
}

[[nodiscard]] std::vector<float> makeNaNColumn(std::size_t num_rows) {
    return std::vector<float>(num_rows, std::numeric_limits<float>::quiet_NaN());
}

[[nodiscard]] std::shared_ptr<TimeFrame> extractPayloadTimeFrame(DataTypeVariant const & var) {
    return std::visit(
            [](auto const & ptr) -> std::shared_ptr<TimeFrame> {
                if (!ptr) {
                    return nullptr;
                }
                if constexpr (requires { ptr->getTimeFrame(); }) {
                    return ptr->getTimeFrame();
                } else {
                    return nullptr;
                }
            },
            var);
}

/// Snapshot an unbound, immutable copy of @p src (`containerId() == EntityId{0}`, `0` EntityRegistry
/// allocations) so lazy column providers preserve fixed row geometry across live upstream edits.
[[nodiscard]] std::shared_ptr<DigitalIntervalSeries const> snapshotImmutableRowIntervals(
        DigitalIntervalSeries const & src,
        std::shared_ptr<TimeFrame> fallback_time_frame = nullptr) {
    std::size_t const n = src.size();
    std::vector<TimeFrameInterval> stored;
    stored.reserve(n);
    for (std::size_t i = 0U; i < n; ++i) {
        stored.push_back(src.getStoredInterval(i));
    }

    std::shared_ptr<TimeFrame> tf = src.getTimeFrame();
    if (!tf) {
        tf = std::move(fallback_time_frame);
    }

    if (src.layout() == IntervalLayout::Disjoint) {
        auto snap = std::make_shared<DigitalIntervalSeries>(stored);
        snap->setTimeFrame(tf);
        if (snap->size() == n) {
            return snap;
        }
    }
    return DigitalIntervalSeries::createOverlapping(std::move(stored), std::move(tf));
}

}// anonymous namespace

// ============================================================================
// buildIntervalPropertyProvider
// ============================================================================

std::expected<ColumnProviderFn, PipelineError> buildIntervalPropertyProvider(
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        IntervalProperty property) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPropertyProvider",
                .message = "buildIntervalPropertyProvider: intervals must not be null"});
    }

    auto frozen_intervals = snapshotImmutableRowIntervals(*intervals);

    return ColumnProviderFn{
            [ivals = std::move(frozen_intervals), property]() -> std::vector<float> {
                std::vector<float> result;
                result.reserve(ivals->size());

                if (ivals->getTimeFrame() != nullptr) {
                    for (auto const & iv: ivals->view()) {
                        switch (property) {
                            case IntervalProperty::Start:
                                result.push_back(static_cast<float>(iv.interval.start.getValue()));
                                break;
                            case IntervalProperty::End:
                                result.push_back(static_cast<float>(iv.interval.end.getValue()));
                                break;
                            case IntervalProperty::Duration:
                                result.push_back(static_cast<float>(
                                        iv.interval.end.getValue() - iv.interval.start.getValue()));
                                break;
                        }
                    }
                } else {
                    for (std::size_t i = 0U; i < ivals->size(); ++i) {
                        TimeFrameInterval const iv = ivals->getStoredInterval(i);
                        switch (property) {
                            case IntervalProperty::Start:
                                result.push_back(static_cast<float>(iv.start.getValue()));
                                break;
                            case IntervalProperty::End:
                                result.push_back(static_cast<float>(iv.end.getValue()));
                                break;
                            case IntervalProperty::Duration:
                                result.push_back(static_cast<float>(
                                        iv.end.getValue() - iv.start.getValue()));
                                break;
                        }
                    }
                }
                return result;
            }};
}

// ============================================================================
// buildAnalogSampleAtOffsetProvider
// ============================================================================

std::expected<ColumnProviderFn, PipelineError> buildAnalogSampleAtOffsetProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset) {
    auto const initial_var = payloads.getLatestPayload(source_id);
    auto const * initial_src = initial_var
                                       ? std::get_if<std::shared_ptr<AnalogTimeSeries>>(&(*initial_var))
                                       : nullptr;
    if (!initial_src || !(*initial_src)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = "buildAnalogSampleAtOffsetProvider",
                .message = "buildAnalogSampleAtOffsetProvider: source ContainerEntity #" +
                           std::to_string(source_id.id) +
                           " not found or is not AnalogTimeSeries"});
    }

    return ColumnProviderFn{
            [payloads_ptr = &payloads,
             source_id,
             times = row_times,
             off = offset]() -> std::vector<float> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                auto const * src_ptr =
                        var ? std::get_if<std::shared_ptr<AnalogTimeSeries>>(&(*var)) : nullptr;
                if (!src_ptr || !(*src_ptr)) {
                    std::cerr << "buildAnalogSampleAtOffsetProvider: source ContainerEntity #"
                              << source_id.id << " no longer available; returning NaN column\n";
                    return makeNaNColumn(times.size());
                }
                auto const & src = *src_ptr;

                std::vector<float> result;
                result.reserve(times.size());
                auto const src_tf = src->getTimeFrame();
                int const frame_count = src_tf ? src_tf->getTotalFrameCount() : 0;
                for (auto const & t: times) {
                    auto const offset_time = TimeFrameIndex(t.getValue() + off);
                    if (frame_count > 0) {
                        if (offset_time.getValue() < 0 || offset_time.getValue() >= frame_count) {
                            result.push_back(NAN);
                            continue;
                        }
                        auto const val = src->getAtTime(
                                src_tf->getTimeAtIndex(offset_time), ClockLookupMode::Exact);
                        result.push_back(val.value_or(NAN));
                    } else {
                        auto const val = src->getAtTime(
                                ClockTicks{offset_time.getValue()}, ClockLookupMode::Exact);
                        result.push_back(val.value_or(NAN));
                    }
                }
                return result;
            }};
}

std::expected<ColumnProviderFn, PipelineError> buildAnalogSampleAtOffsetProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset) {
    auto const source_id =
            resolveRequiredContainerId(dm, source_key, "buildAnalogSampleAtOffsetProvider");
    if (!source_id.has_value()) {
        return std::unexpected(source_id.error());
    }
    return buildAnalogSampleAtOffsetProvider(
            static_cast<IPayloadProvider const &>(dm), *source_id, row_times, offset);
}

// ============================================================================
// buildPipelineColumnProvider (Pattern A — generic timestamp-row)
// ============================================================================

namespace {

[[nodiscard]] std::expected<std::vector<float>, PipelineError> sampleOutputAtRowTimes(
        DataTypeVariant const & output,
        std::vector<TimeFrameIndex> const & row_times) {
    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::NullContainerOutput,
                            .message = "sampleOutputAtRowTimes: output container pointer is null"});
                }

                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    std::vector<float> result;
                    result.reserve(row_times.size());
                    auto const output_tf = ptr->getTimeFrame();
                    int const frame_count = output_tf ? output_tf->getTotalFrameCount() : 0;
                    for (auto const & t: row_times) {
                        if (frame_count > 0) {
                            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                                result.push_back(NAN);
                                continue;
                            }
                            auto const val = ptr->getAtTime(
                                    output_tf->getTimeAtIndex(t), ClockLookupMode::Exact);
                            result.push_back(val.value_or(NAN));
                        } else {
                            auto const val = ptr->getAtTime(
                                    ClockTicks{t.getValue()}, ClockLookupMode::Exact);
                            result.push_back(val.value_or(NAN));
                        }
                    }
                    return result;

                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    std::vector<float> result;
                    result.reserve(row_times.size());
                    auto const output_tf = ptr->getTimeFrame();
                    int const frame_count = output_tf ? output_tf->getTotalFrameCount() : 0;
                    for (auto const & t: row_times) {
                        if (frame_count > 0) {
                            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                                result.push_back(NAN);
                                continue;
                            }
                            auto const ticks = output_tf->getTimeAtIndex(t);
                            auto const data = ptr->getSpanAtTime(ticks, ClockLookupMode::Exact);
                            result.push_back(data.empty() ? NAN : data[0]);
                        } else {
                            auto const data = ptr->getSpanAtTime(
                                    ClockTicks{t.getValue()}, ClockLookupMode::Exact);
                            result.push_back(data.empty() ? NAN : data[0]);
                        }
                    }
                    return result;

                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::OutputTypeMismatch,
                            .message = "sampleOutputAtRowTimes: pipeline output is not a float time "
                                       "series (AnalogTimeSeries or RaggedAnalogTimeSeries)"});
                }
            },
            output);
}

std::vector<TimeFrameIndex> sampleTimesToTimeFrameIndices(
        DigitalEventSeries const & sample_times,
        TimeFrame const & target_time_frame) {
    std::vector<TimeFrameIndex> result;
    result.reserve(sample_times.size());
    for (auto const & event: sample_times.view()) {
        result.push_back(target_time_frame.getIndexAtTime(event.time(), false));
    }
    return result;
}

[[nodiscard]] std::expected<std::shared_ptr<TimeFrame>, PipelineError>
getSourceTimeFrameForSampling(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityId source_id,
        std::string const & source_label) {
    auto const source_variant = payloads.getLatestPayload(source_id);
    if (!source_variant) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: source '" + source_label + "' not found"});
    }

    if (auto const meta = registry.containerMeta(source_id);
        meta.has_value() && meta->clock_entity_id.isValid()) {
        if (auto clock = payloads.getClock(meta->clock_entity_id)) {
            return clock;
        }
    }

    return std::visit(
            [](auto const & ptr) -> std::shared_ptr<TimeFrame> {
                if (!ptr) {
                    return nullptr;
                }
                if constexpr (requires { ptr->getTimeFrame(); }) {
                    return ptr->getTimeFrame();
                } else {
                    return nullptr;
                }
            },
            *source_variant);
}

}// anonymous namespace

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    if (row_times.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: row_times must not be empty"});
    }

    auto const initial_var = payloads.getLatestPayload(source_id);
    if (!initial_var) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: source ContainerEntity #" +
                           std::to_string(source_id.id) + " not found"});
    }

    std::string const label = "#" + std::to_string(source_id.id);
    auto const src_type_index = resolvePayloadContainerTypeIndex(*initial_var, label);
    if (!src_type_index.has_value()) {
        return std::unexpected(src_type_index.error());
    }

    bool const is_empty_pipeline = pipeline.empty() && !pipeline.hasRangeReduction();

    if (pipeline.hasRangeReduction()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: terminal range reductions are not "
                           "appropriate for timestamp-row columns (they collapse the entire "
                           "series to a single scalar). Use buildIntervalPipelineProvider() "
                           "for interval-row columns instead."});
    }

    if (!pipelineProducesFloat(*src_type_index, pipeline)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: pipeline does not produce float "
                           "output for source " +
                           label});
    }

    if (is_empty_pipeline) {
        return ColumnProviderFn{
                [payloads_ptr = &payloads,
                 source_id,
                 times = row_times]() -> std::vector<float> {
                    auto const var = payloads_ptr->getLatestPayload(source_id);
                    if (!var) {
                        std::cerr << "buildPipelineColumnProvider(passthrough): source ContainerEntity #"
                                  << source_id.id << " no longer available; returning NaN column\n";
                        return makeNaNColumn(times.size());
                    }
                    auto sampled = sampleOutputAtRowTimes(*var, times);
                    if (!sampled.has_value()) {
                        std::cerr << "buildPipelineColumnProvider(passthrough): "
                                  << sampled.error().message << "; returning NaN column\n";
                        return makeNaNColumn(times.size());
                    }
                    return std::move(*sampled);
                }};
    }

    return ColumnProviderFn{
            [payloads_ptr = &payloads,
             source_id,
             times = row_times,
             pipe = std::move(pipeline)]() -> std::vector<float> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                if (!var) {
                    std::cerr << "buildPipelineColumnProvider: source ContainerEntity #"
                              << source_id.id << " no longer available; returning NaN column\n";
                    return makeNaNColumn(times.size());
                }

                auto const output = Neuralyzer::Transforms::V2::executePipeline(*var, pipe);
                if (!output.has_value()) {
                    std::cerr << "buildPipelineColumnProvider: "
                              << Neuralyzer::Transforms::V2::formatPipelineError(output.error())
                              << "; returning NaN column\n";
                    return makeNaNColumn(times.size());
                }

                auto sampled = sampleOutputAtRowTimes(*output, times);
                if (!sampled.has_value()) {
                    std::cerr << "buildPipelineColumnProvider: "
                              << sampled.error().message << "; returning NaN column\n";
                    return makeNaNColumn(times.size());
                }
                return std::move(*sampled);
            }};
}

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    if (row_times.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: row_times must not be empty"});
    }
    auto const source_id =
            resolveRequiredContainerId(dm, source_key, "buildPipelineColumnProvider");
    if (!source_id.has_value()) {
        return std::unexpected(source_id.error());
    }
    return buildPipelineColumnProvider(
            static_cast<IPayloadProvider const &>(dm),
            *source_id,
            row_times,
            std::move(pipeline));
}

// ============================================================================
// buildIntervalPipelineProvider (Pattern B — generic interval-row)
// ============================================================================

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: intervals must not be null"});
    }

    if (!row_stores.empty() && row_stores.size() != intervals->size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: row store count must match interval count"});
    }

    auto const initial_var = payloads.getLatestPayload(source_id);
    if (!initial_var) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: source ContainerEntity #" +
                           std::to_string(source_id.id) + " not found"});
    }

    std::string const label = "#" + std::to_string(source_id.id);
    auto const src_type_index = resolvePayloadContainerTypeIndex(*initial_var, label);
    if (!src_type_index.has_value()) {
        return std::unexpected(src_type_index.error());
    }

    if (!supportsIntervalGather(*src_type_index)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: source " + label +
                           " container type does not support interval gather"});
    }

    if (!pipeline.hasRangeReduction()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: pipeline must have a range "
                           "reduction set (interval rows require collapsing each gathered "
                           "view to a single scalar)"});
    }

    if (!pipelineProducesFloat(*src_type_index, pipeline)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: pipeline does not produce float "
                           "output for source " +
                           label});
    }

    auto frozen_intervals =
            snapshotImmutableRowIntervals(*intervals, extractPayloadTimeFrame(*initial_var));
    if (!frozen_intervals->getTimeFrame()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: intervals and source " + label +
                           " lack a TimeFrame"});
    }

    return ColumnProviderFn{
            [payloads_ptr = &payloads,
             source_id,
             ivals = std::move(frozen_intervals),
             pipe = std::move(pipeline),
             stores = std::move(row_stores)]() -> std::vector<float> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                if (!var) {
                    std::cerr << "buildIntervalPipelineProvider: source ContainerEntity #"
                              << source_id.id << " no longer available; returning NaN column\n";
                    return makeNaNColumn(ivals->size());
                }
                auto values = stores.empty()
                                      ? Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe)
                                      : Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe, stores);
                if (!values.has_value()) {
                    std::cerr << "buildIntervalPipelineProvider: "
                              << Neuralyzer::Transforms::V2::formatPipelineError(values.error())
                              << "; returning NaN column\n";
                    return makeNaNColumn(ivals->size());
                }
                return std::move(*values);
            }};
}

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    return buildIntervalPipelineProvider(
            dm, source_key, intervals, std::move(pipeline), {});
}

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: intervals must not be null"});
    }
    auto const source_id =
            resolveRequiredContainerId(dm, source_key, "buildIntervalPipelineProvider");
    if (!source_id.has_value()) {
        return std::unexpected(source_id.error());
    }
    return buildIntervalPipelineProvider(
            static_cast<IPayloadProvider const &>(dm),
            *source_id,
            intervals,
            std::move(pipeline),
            std::move(row_stores));
}

// ============================================================================
// buildProviderFromRecipe
// ============================================================================

std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    if (recipe.interval_property.has_value()) {
        if (!intervals) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .operation_name = "buildProviderFromRecipe",
                    .message = "buildProviderFromRecipe: interval_property column requires intervals"});
        }
        return buildIntervalPropertyProvider(intervals, recipe.interval_property.value());
    }

    if (recipe.source_key.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: source_key is empty and no interval_property set"});
    }

    auto const source_id =
            resolveRequiredContainerId(payloads, registry, recipe.source_key, "buildProviderFromRecipe");
    if (!source_id.has_value()) {
        return std::unexpected(source_id.error());
    }

    if (intervals) {
        auto const frozen_intervals = snapshotImmutableRowIntervals(*intervals);

        Neuralyzer::Transforms::V2::TransformPipeline pipeline;
        auto const identity_pipeline =
                Neuralyzer::Gather::isIdentityRowPipelineJson(recipe.pipeline_json);
        if (!identity_pipeline.has_value()) {
            return std::unexpected(identity_pipeline.error());
        }
        if (!*identity_pipeline) {
            auto pipeline_result =
                    Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(recipe.pipeline_json);
            if (!pipeline_result) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = "buildProviderFromRecipe",
                        .message = "buildProviderFromRecipe: failed to load pipeline from JSON: " +
                                   pipeline_result.error().what()});
            }
            pipeline = std::move(pipeline_result.value());
        }

        auto row_geometry = Neuralyzer::Gather::resolveIntervalRowPipelineGeometry(
                frozen_intervals, recipe.row_pipeline_json, frozen_intervals->size());
        if (!row_geometry.has_value()) {
            return std::unexpected(std::move(row_geometry.error()));
        }

        if (auto const * sample_times =
                    std::get_if<std::shared_ptr<DigitalEventSeries const>>(&*row_geometry)) {
            if (pipeline.hasRangeReduction()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .operation_name = "buildProviderFromRecipe",
                        .message = "buildProviderFromRecipe: DigitalEventSeries row_pipeline_json output "
                                   "selects sample times and cannot be combined with a range reduction"});
            }
            auto source_time_frame =
                    getSourceTimeFrameForSampling(payloads, registry, *source_id, recipe.source_key);
            if (!source_time_frame.has_value()) {
                return std::unexpected(source_time_frame.error());
            }
            if (!*source_time_frame) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::MissingInputSource,
                        .operation_name = "buildProviderFromRecipe",
                        .message = "buildProviderFromRecipe: source '" + recipe.source_key +
                                   "' has no TimeFrame for sample-time row pipeline output"});
            }
            return buildPipelineColumnProvider(
                    payloads,
                    *source_id,
                    sampleTimesToTimeFrameIndices(**sample_times, **source_time_frame),
                    std::move(pipeline));
        }

        auto gather_windows =
                std::get<std::shared_ptr<DigitalIntervalSeries const>>(std::move(*row_geometry));

        if (*identity_pipeline) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .operation_name = "buildProviderFromRecipe",
                    .message = "buildProviderFromRecipe: interval-row gather columns require a pipeline "
                               "with a range reduction"});
        }

        auto row_stores = buildPipelineValueRowStores(
                payloads, registry, recipe.pipeline_value_bindings, gather_windows->size());
        if (!row_stores.has_value()) {
            return std::unexpected(std::move(row_stores.error()));
        }

        return buildIntervalPipelineProvider(
                payloads,
                *source_id,
                gather_windows,
                std::move(pipeline),
                std::move(*row_stores));
    }

    if (row_times.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: timestamp-row column requires non-empty row_times"});
    }

    Neuralyzer::Transforms::V2::TransformPipeline pipeline;
    auto const identity_pipeline =
            Neuralyzer::Gather::isIdentityRowPipelineJson(recipe.pipeline_json);
    if (!identity_pipeline.has_value()) {
        return std::unexpected(identity_pipeline.error());
    }
    if (!*identity_pipeline) {
        auto pipeline_result =
                Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(recipe.pipeline_json);
        if (!pipeline_result) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .operation_name = "buildProviderFromRecipe",
                    .message = "buildProviderFromRecipe: failed to load pipeline from JSON: " +
                               pipeline_result.error().what()});
        }
        pipeline = std::move(pipeline_result.value());
    }

    return buildPipelineColumnProvider(
            payloads, *source_id, row_times, std::move(pipeline));
}

std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    EntityRegistry const * registry = dm.getEntityRegistry();
    if (registry == nullptr) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: DataManager has no EntityRegistry"});
    }
    return buildProviderFromRecipe(
            static_cast<IPayloadProvider const &>(dm),
            *registry,
            recipe,
            row_times,
            intervals);
}

// ============================================================================
// buildInvalidationWiringFn
// ============================================================================

namespace {

[[nodiscard]] std::shared_ptr<ObserverData> resolveObserverTarget(
        DataManager const & dm,
        EntityId source_id) {
    if (!source_id.isValid()) {
        return nullptr;
    }
    auto const var = dm.getDataVariant(source_id);
    if (!var) {
        return nullptr;
    }
    return std::visit(
            [](auto const & ptr) -> std::shared_ptr<ObserverData> {
                return std::static_pointer_cast<ObserverData>(ptr);
            },
            *var);
}

struct ColumnSubscriptionState {
    std::weak_ptr<ObserverData> target;
    int cb_id = -1;
};

void attachColumnObserver(
        DataManager & dm,
        EntityId src_id,
        std::size_t col,
        std::weak_ptr<LazyInvalidationRelay> const & weak_relay,
        std::shared_ptr<ColumnSubscriptionState> const & sub_state,
        std::shared_ptr<ObserverData> const & obs_target) {
    if (!obs_target || !sub_state) {
        return;
    }
    if (auto prev = sub_state->target.lock()) {
        if (sub_state->cb_id >= 0) {
            prev->removeObserver(sub_state->cb_id);
        }
    }
    sub_state->target = obs_target;
    sub_state->cb_id = obs_target->addObserver([&dm, src_id, col, weak_relay, sub_state]() {
        auto live_relay = weak_relay.lock();
        if (!live_relay) {
            return;
        }
        live_relay->triggerColumnInvalidation(col);
        auto latest_target = resolveObserverTarget(dm, src_id);
        if (latest_target && latest_target != sub_state->target.lock()) {
            attachColumnObserver(dm, src_id, col, weak_relay, sub_state, latest_target);
        }
    });
}

}// anonymous namespace

InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids) {
    std::vector<EntityId> owned_ids(source_ids.begin(), source_ids.end());
    return [&dm, ids = std::move(owned_ids)](
                   LazyColumnTensorStorage & /*storage*/,
                   TensorData & tensor) {
        auto relay = tensor.ensureLazyInvalidationRelay();
        if (!relay) {
            return;
        }
        std::weak_ptr<LazyInvalidationRelay> const weak_relay = relay;

        for (std::size_t col = 0; col < ids.size(); ++col) {
            EntityId const src_id = ids[col];
            if (!src_id.isValid()) {
                continue;
            }
            auto obs_target = resolveObserverTarget(dm, src_id);
            if (!obs_target) {
                continue;
            }

            auto sub_state = std::make_shared<ColumnSubscriptionState>();
            attachColumnObserver(dm, src_id, col, weak_relay, sub_state, obs_target);
            if (sub_state->cb_id >= 0) {
                relay->addCleanup([sub_state]() {
                    if (auto live = sub_state->target.lock()) {
                        if (sub_state->cb_id >= 0) {
                            live->removeObserver(sub_state->cb_id);
                            sub_state->cb_id = -1;
                        }
                    }
                });
            }
        }
    };
}

InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys) {
    std::vector<EntityId> source_ids;
    source_ids.reserve(source_keys.size());
    for (auto const & key: source_keys) {
        source_ids.push_back(key.empty() ? EntityId{0} : dm.resolveDataKey(key));
    }
    return buildInvalidationWiringFnForEntities(dm, source_ids);
}

}// namespace Neuralyzer::TensorBuilders
