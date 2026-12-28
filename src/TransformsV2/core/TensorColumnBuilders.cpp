#include "TensorColumnBuilders.hpp"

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
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cmath>// NAN
#include <functional>
#include <set>
#include <stdexcept>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorBuilders {

namespace {

// ============================================================================
// Pipeline Validation Helpers
// ============================================================================

/**
 * @brief Extract the ordered transform step names from a pipeline.
 *
 * Used to feed TypeChainResolver::resolveTypeChain() which accepts
 * a span<string const> of step names.
 */
std::vector<std::string> getStepNames(
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    std::vector<std::string> names;
    names.reserve(pipeline.size());
    for (std::size_t i = 0; i < pipeline.size(); ++i) {
        names.push_back(pipeline.getStep(i).transform_name);
    }
    return names;
}

[[nodiscard]] bool isFloatCompatibleReductionOutput(std::type_index output_type) {
    return output_type == typeid(float) || output_type == typeid(double) ||
           output_type == typeid(int);
}

[[nodiscard]] std::type_index resolvePayloadContainerTypeIndex(
        DataTypeVariant const & var,
        std::string const & label) {
    return std::visit(
            [&label](auto const & ptr) -> std::type_index {
                using ContainerT = std::remove_cvref_t<decltype(*ptr)>;
                if (!ptr) {
                    throw std::runtime_error(
                            "TensorColumnBuilders: null payload pointer for source '" + label + "'");
                }
                if constexpr (std::is_same_v<ContainerT, MediaData>) {
                    throw std::runtime_error(
                            "TensorColumnBuilders: MediaData cannot be used as a pipeline source ('" +
                            label + "')");
                } else {
                    return std::type_index(typeid(ContainerT));
                }
            },
            var);
}

[[nodiscard]] EntityId resolveRequiredContainerId(
        DataManager const & dm,
        std::string const & source_key,
        char const * caller_name) {
    EntityId const source_id = dm.resolveDataKey(source_key);
    if (!source_id.isValid() || !dm.hasData(source_id)) {
        throw std::runtime_error(
                std::string(caller_name) + ": source_key '" + source_key +
                "' not found in DataManager");
    }
    return source_id;
}

[[nodiscard]] EntityId resolveRequiredContainerId(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::string const & source_key,
        char const * caller_name) {
    EntityId const source_id = registry.findContainerByKey(source_key);
    if (!source_id.isValid() || !payloads.getLatestPayload(source_id).has_value()) {
        throw std::runtime_error(
                std::string(caller_name) + ": source_key '" + source_key +
                "' not found in payload provider");
    }
    return source_id;
}

std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> buildPipelineValueRowStores(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::vector<PipelineValueBindingRecipe> const & bindings,
        std::size_t row_count) {
    using Neuralyzer::Transforms::V2::executePipeline;
    using Neuralyzer::Transforms::V2::PipelineValueStore;

    if (bindings.empty()) {
        return {};
    }
    std::vector<PipelineValueStore> row_stores(row_count);

    std::set<std::string> store_keys;
    for (auto const & binding: bindings) {
        if (binding.store_key.empty()) {
            throw std::runtime_error("pipeline_value_bindings: store_key must not be empty");
        }
        if (!store_keys.insert(binding.store_key).second) {
            throw std::runtime_error(
                    "pipeline_value_bindings: duplicate store_key '" + binding.store_key + "'");
        }

        EntityId const binding_id = registry.findContainerByKey(binding.source_key);
        auto source_variant = binding_id.isValid()
                                      ? payloads.getLatestPayload(binding_id)
                                      : std::nullopt;
        if (!source_variant) {
            throw std::runtime_error(
                    "pipeline_value_bindings: source_key '" + binding.source_key + "' not found");
        }

        DataTypeVariant binding_variant = *source_variant;
        if (!binding.source_pipeline_json.empty()) {
            auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(
                    binding.source_pipeline_json);
            if (!pipeline_result) {
                throw std::runtime_error(
                        "pipeline_value_bindings: failed to load source_pipeline_json for '" +
                        binding.source_key + "': " + pipeline_result.error().what());
            }
            binding_variant = executePipeline(binding_variant, *pipeline_result);
        }

        auto const * events_ptr = std::get_if<std::shared_ptr<DigitalEventSeries>>(&binding_variant);
        if (!events_ptr || !*events_ptr) {
            throw std::runtime_error(
                    "pipeline_value_bindings: source '" + binding.source_key +
                    "' must resolve to DigitalEventSeries");
        }
        auto const & events = **events_ptr;
        if (events.size() != row_count) {
            throw std::runtime_error(
                    "pipeline_value_bindings: source '" + binding.source_key +
                    "' row count does not match tensor row count");
        }

        std::size_t row = 0;
        for (auto const & event: events.view()) {
            row_stores[row].set(binding.store_key, event.time());
            ++row;
        }
    }

    return row_stores;
}

/**
 * @brief Check whether a pipeline (element steps + optional range reduction)
 *        will produce float output when applied to a source of the given
 *        container type.
 *
 * Validation is entirely data-free — it walks the type chain using
 * TypeChainResolver and checks the range reduction's output_type metadata.
 *
 * Three cases:
 *  1. Element steps present → validate chain via resolveTypeChain().
 *     If a range reduction follows, its output_type must be float-like.
 *     If no reduction, the chain's output_element_type must be float.
 *  2. No element steps but a range reduction → check reduction output_type.
 *  3. Empty pipeline (no steps, no reduction) → source element type must
 *     already be float (AnalogTimeSeries / RaggedAnalogTimeSeries).
 *
 * @param source_container_type  type_index of the source container
 *        (obtained via dmDataTypeToContainerTypeIndex())
 * @param pipeline               The pipeline to validate
 * @return true if the pipeline's final output is a float-compatible scalar
 */
bool pipelineProducesFloat(
        std::type_index source_container_type,
        Neuralyzer::Transforms::V2::TransformPipeline const & pipeline) {
    using Neuralyzer::Transforms::V2::resolveTypeChain;
    using Neuralyzer::TypeTraits::TypeIndexMapper;

    auto const step_names = getStepNames(pipeline);

    if (!step_names.empty()) {
        // Validate the transform chain. TypeChainResolver supports both
        // element-level and container-level steps.
        auto chain = resolveTypeChain(
                source_container_type,
                std::span<std::string const>{step_names});
        if (!chain.all_valid) {
            return false;
        }

        if (auto const & range_reduction = pipeline.getRangeReduction();
            range_reduction.has_value()) {
            // Range reduction follows the element chain —
            // check the reduction's declared scalar output. Input compatibility
            // is intentionally left to execution because some reductions consume
            // API-facing view elements rather than DataTraits element types.
            auto const & red = *range_reduction;
            return isFloatCompatibleReductionOutput(red.output_type);
        }

        // No range reduction: the chain itself must end at float.
        return chain.output_element_type == typeid(float);
    }

    if (auto const & range_reduction = pipeline.getRangeReduction();
        range_reduction.has_value()) {
        // Range-reduction-only (no element steps).
        auto const & red = *range_reduction;
        return isFloatCompatibleReductionOutput(red.output_type);
    }

    // Empty pipeline (identity / passthrough).
    // Only valid when the source's element type is already float.
    auto element_type = TypeIndexMapper::containerToElement(source_container_type);
    return element_type == typeid(float);
}

}// anonymous namespace

// ============================================================================
// buildIntervalPropertyProvider
// ============================================================================

ColumnProviderFn buildIntervalPropertyProvider(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        IntervalProperty property) {
    if (!intervals) {
        throw std::runtime_error(
                "buildIntervalPropertyProvider: intervals must not be null");
    }

    return [ivals = std::move(intervals), property]() -> std::vector<float> {
        std::vector<float> result;
        result.reserve(ivals->size());

        for (auto const & iv: ivals->view()) {
            switch (property) {
                case IntervalProperty::Start:
                    result.push_back(static_cast<float>(iv.interval.start.getValue()));
                    break;
                case IntervalProperty::End:
                    result.push_back(static_cast<float>(iv.interval.end.getValue()));
                    break;
                case IntervalProperty::Duration:
                    result.push_back(static_cast<float>(iv.interval.end.getValue() - iv.interval.start.getValue()));
                    break;
            }
        }
        return result;
    };
}

// ============================================================================
// buildAnalogSampleAtOffsetProvider
// ============================================================================

ColumnProviderFn buildAnalogSampleAtOffsetProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset) {
    auto const initial_var = payloads.getLatestPayload(source_id);
    auto const * initial_src = initial_var
                                       ? std::get_if<std::shared_ptr<AnalogTimeSeries>>(&(*initial_var))
                                       : nullptr;
    if (!initial_src || !(*initial_src)) {
        throw std::runtime_error(
                "buildAnalogSampleAtOffsetProvider: source ContainerEntity #" +
                std::to_string(source_id.id) + " not found or is not AnalogTimeSeries");
    }

    return [payloads_ptr = &payloads,
            source_id,
            times = row_times,
            off = offset]() -> std::vector<float> {
        auto const var = payloads_ptr->getLatestPayload(source_id);
        auto const * src_ptr = var ? std::get_if<std::shared_ptr<AnalogTimeSeries>>(&(*var))
                                   : nullptr;
        if (!src_ptr || !(*src_ptr)) {
            throw std::runtime_error(
                    "buildAnalogSampleAtOffsetProvider: source ContainerEntity #" +
                    std::to_string(source_id.id) + " no longer available");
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
    };
}

ColumnProviderFn buildAnalogSampleAtOffsetProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        int64_t offset) {
    EntityId const source_id =
            resolveRequiredContainerId(dm, source_key, "buildAnalogSampleAtOffsetProvider");
    return buildAnalogSampleAtOffsetProvider(
            static_cast<IPayloadProvider const &>(dm), source_id, row_times, offset);
}

// ============================================================================
// buildPipelineColumnProvider (Pattern A — generic timestamp-row)
// ============================================================================

namespace {

/**
 * @brief Sample an AnalogTimeSeries or RaggedAnalogTimeSeries output at the
 *        given row timestamps, returning one float per row.
 *
 * Dispatches via std::visit on DataTypeVariant.  Any other variant
 * alternative (MediaData, MaskData, etc.) triggers an exception — callers
 * must ensure the pipeline produces float output before calling this.
 */
std::vector<float> sampleOutputAtRowTimes(
        DataTypeVariant const & output,
        std::vector<TimeFrameIndex> const & row_times) {
    return std::visit([&](auto const & ptr) -> std::vector<float> {
        using T = std::remove_reference_t<decltype(*ptr)>;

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
            throw std::runtime_error(
                    "sampleOutputAtRowTimes: pipeline output is not a float time "
                    "series (AnalogTimeSeries or RaggedAnalogTimeSeries)");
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

std::shared_ptr<TimeFrame> getSourceTimeFrameForSampling(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityId source_id,
        std::string const & source_label) {
    auto const source_variant = payloads.getLatestPayload(source_id);
    if (!source_variant) {
        throw std::runtime_error(
                "buildProviderFromRecipe: source '" + source_label + "' not found");
    }

    if (auto const meta = registry.containerMeta(source_id);
        meta.has_value() && meta->clock_entity_id.isValid()) {
        if (auto clock = payloads.getClock(meta->clock_entity_id)) {
            return clock;
        }
    }

    return std::visit([](auto const & ptr) -> std::shared_ptr<TimeFrame> {
        if constexpr (requires { ptr->getTimeFrame(); }) {
            return ptr->getTimeFrame();
        } else {
            return nullptr;
        }
    },
                      *source_variant);
}

}// anonymous namespace

ColumnProviderFn buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    if (row_times.empty()) {
        throw std::runtime_error(
                "buildPipelineColumnProvider: row_times must not be empty");
    }

    auto const initial_var = payloads.getLatestPayload(source_id);
    if (!initial_var) {
        throw std::runtime_error(
                "buildPipelineColumnProvider: source ContainerEntity #" +
                std::to_string(source_id.id) + " not found");
    }

    std::string const label = "#" + std::to_string(source_id.id);
    auto const src_type_index = resolvePayloadContainerTypeIndex(*initial_var, label);

    bool const is_empty_pipeline = pipeline.empty() && !pipeline.hasRangeReduction();

    if (pipeline.hasRangeReduction()) {
        throw std::runtime_error(
                "buildPipelineColumnProvider: terminal range reductions are not "
                "appropriate for timestamp-row columns (they collapse the entire "
                "series to a single scalar). Use buildIntervalPipelineProvider() "
                "for interval-row columns instead.");
    }

    if (!pipelineProducesFloat(src_type_index, pipeline)) {
        throw std::runtime_error(
                "buildPipelineColumnProvider: pipeline does not produce float "
                "output for source " +
                label);
    }

    if (is_empty_pipeline) {
        return [payloads_ptr = &payloads,
                source_id,
                times = row_times]() -> std::vector<float> {
            auto const var = payloads_ptr->getLatestPayload(source_id);
            if (!var) {
                throw std::runtime_error(
                        "buildPipelineColumnProvider(passthrough): source ContainerEntity #" +
                        std::to_string(source_id.id) + " no longer available");
            }
            return sampleOutputAtRowTimes(*var, times);
        };
    }

    return [payloads_ptr = &payloads,
            source_id,
            times = row_times,
            pipe = std::move(pipeline)]() -> std::vector<float> {
        auto const var = payloads_ptr->getLatestPayload(source_id);
        if (!var) {
            throw std::runtime_error(
                    "buildPipelineColumnProvider: source ContainerEntity #" +
                    std::to_string(source_id.id) + " no longer available");
        }

        DataTypeVariant const output =
                Neuralyzer::Transforms::V2::executePipeline(*var, pipe);

        return sampleOutputAtRowTimes(output, times);
    };
}

ColumnProviderFn buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    if (row_times.empty()) {
        throw std::runtime_error(
                "buildPipelineColumnProvider: row_times must not be empty");
    }
    EntityId const source_id =
            resolveRequiredContainerId(dm, source_key, "buildPipelineColumnProvider");
    return buildPipelineColumnProvider(
            static_cast<IPayloadProvider const &>(dm),
            source_id,
            row_times,
            std::move(pipeline));
}

// ============================================================================
// buildIntervalPipelineProvider (Pattern B — generic interval-row)
// ============================================================================

ColumnProviderFn buildIntervalPipelineProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores) {
    if (!intervals) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: intervals must not be null");
    }

    if (!row_stores.empty() && row_stores.size() != intervals->size()) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: row store count must match interval count");
    }

    auto const initial_var = payloads.getLatestPayload(source_id);
    if (!initial_var) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: source ContainerEntity #" +
                std::to_string(source_id.id) + " not found");
    }

    std::string const label = "#" + std::to_string(source_id.id);
    auto const src_type_index = resolvePayloadContainerTypeIndex(*initial_var, label);

    if (!pipeline.hasRangeReduction()) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: pipeline must have a range "
                "reduction set (interval rows require collapsing each gathered "
                "view to a single scalar)");
    }

    if (!pipelineProducesFloat(src_type_index, pipeline)) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: pipeline does not produce float "
                "output for source " +
                label);
    }

    return [payloads_ptr = &payloads,
            source_id,
            ivals = std::move(intervals),
            pipe = std::move(pipeline),
            stores = std::move(row_stores)]() -> std::vector<float> {
        auto const var = payloads_ptr->getLatestPayload(source_id);
        if (!var) {
            throw std::runtime_error(
                    "buildIntervalPipelineProvider: source ContainerEntity #" +
                    std::to_string(source_id.id) + " no longer available");
        }
        if (stores.empty()) {
            return Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe);
        }
        return Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe, stores);
    };
}

ColumnProviderFn buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline) {
    return buildIntervalPipelineProvider(
            dm, source_key, std::move(intervals), std::move(pipeline), {});
}

ColumnProviderFn buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        Neuralyzer::Transforms::V2::TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores) {
    if (!intervals) {
        throw std::runtime_error(
                "buildIntervalPipelineProvider: intervals must not be null");
    }
    EntityId const source_id =
            resolveRequiredContainerId(dm, source_key, "buildIntervalPipelineProvider");
    return buildIntervalPipelineProvider(
            static_cast<IPayloadProvider const &>(dm),
            source_id,
            std::move(intervals),
            std::move(pipeline),
            std::move(row_stores));
}

// ============================================================================
// buildProviderFromRecipe
// ============================================================================

ColumnProviderFn buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    // 1. Interval-property column (no data source needed)
    if (recipe.interval_property.has_value()) {
        if (!intervals) {
            throw std::runtime_error(
                    "buildProviderFromRecipe: interval_property column requires intervals");
        }
        return buildIntervalPropertyProvider(intervals, recipe.interval_property.value());
    }

    // 2. source_key must be set for all non-interval-property columns
    if (recipe.source_key.empty()) {
        throw std::runtime_error(
                "buildProviderFromRecipe: source_key is empty and no interval_property set");
    }

    EntityId const source_id =
            resolveRequiredContainerId(payloads, registry, recipe.source_key, "buildProviderFromRecipe");

    // 3. Interval-row columns → Pattern B (generic gather + pipeline)
    if (intervals) {
        Neuralyzer::Transforms::V2::TransformPipeline pipeline;
        bool const identity_pipeline = Neuralyzer::Gather::isIdentityRowPipelineJson(recipe.pipeline_json);
        if (!identity_pipeline) {
            auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(recipe.pipeline_json);
            if (!pipeline_result) {
                throw std::runtime_error(
                        "buildProviderFromRecipe: failed to load pipeline from JSON: " +
                        pipeline_result.error().what());
            }
            pipeline = std::move(pipeline_result.value());
        }

        auto row_geometry = Neuralyzer::Gather::resolveIntervalRowPipelineGeometry(
                intervals, recipe.row_pipeline_json, intervals->size());

        if (auto const * sample_times = std::get_if<std::shared_ptr<DigitalEventSeries const>>(&row_geometry)) {
            if (pipeline.hasRangeReduction()) {
                throw std::runtime_error(
                        "buildProviderFromRecipe: DigitalEventSeries row_pipeline_json output "
                        "selects sample times and cannot be combined with a range reduction");
            }
            auto source_time_frame =
                    getSourceTimeFrameForSampling(payloads, registry, source_id, recipe.source_key);
            if (!source_time_frame) {
                throw std::runtime_error(
                        "buildProviderFromRecipe: source '" + recipe.source_key +
                        "' has no TimeFrame for sample-time row pipeline output");
            }
            return buildPipelineColumnProvider(
                    payloads,
                    source_id,
                    sampleTimesToTimeFrameIndices(**sample_times, *source_time_frame),
                    std::move(pipeline));
        }

        auto gather_windows = std::get<std::shared_ptr<DigitalIntervalSeries const>>(std::move(row_geometry));

        if (identity_pipeline) {
            throw std::runtime_error(
                    "buildProviderFromRecipe: interval-row gather columns require a pipeline "
                    "with a range reduction");
        }

        auto row_stores = buildPipelineValueRowStores(
                payloads, registry, recipe.pipeline_value_bindings, gather_windows->size());

        return buildIntervalPipelineProvider(
                payloads,
                source_id,
                std::move(gather_windows),
                std::move(pipeline),
                std::move(row_stores));
    }

    // 4. Timestamp-row columns → Pattern A (generic pipeline + sample)
    if (row_times.empty()) {
        throw std::runtime_error(
                "buildProviderFromRecipe: timestamp-row column requires non-empty row_times");
    }

    Neuralyzer::Transforms::V2::TransformPipeline pipeline;
    if (!Neuralyzer::Gather::isIdentityRowPipelineJson(recipe.pipeline_json)) {
        auto pipeline_result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(recipe.pipeline_json);
        if (!pipeline_result) {
            throw std::runtime_error(
                    "buildProviderFromRecipe: failed to load pipeline from JSON: " +
                    pipeline_result.error().what());
        }
        pipeline = std::move(pipeline_result.value());
    }

    return buildPipelineColumnProvider(
            payloads, source_id, row_times, std::move(pipeline));
}

ColumnProviderFn buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    EntityRegistry const * registry = dm.getEntityRegistry();
    if (registry == nullptr) {
        throw std::runtime_error("buildProviderFromRecipe: DataManager has no EntityRegistry");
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
        // If Mode 2 InPlaceRevision swapped a new DataObject instance onto the same ContainerEntity ID,
        // seamlessly migrate this column's observer subscription to the revised instance.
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
                continue;// no source dependency for this column (e.g., interval_property)
            }

            auto obs_target = resolveObserverTarget(dm, src_id);
            if (!obs_target) {
                continue;
            }

            auto sub_state = std::make_shared<ColumnSubscriptionState>();
            attachColumnObserver(dm, src_id, col, weak_relay, sub_state, obs_target);

            if (sub_state->cb_id >= 0) {
                relay->addCleanup([sub_state]() {
                    if (auto live_target = sub_state->target.lock()) {
                        if (sub_state->cb_id >= 0) {
                            live_target->removeObserver(sub_state->cb_id);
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
