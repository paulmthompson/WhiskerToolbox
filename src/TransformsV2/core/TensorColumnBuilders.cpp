/**
 * @file TensorColumnBuilders.cpp
 * @brief Implementation of lazy `ColumnProviderFn` builders and `ColumnRecipe` dispatch
 */
#include "TensorColumnBuilders.hpp"

#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/extension/gatherResult/RowGatherGeometry.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorBuilders {

namespace {

using Neuralyzer::Transforms::V2::PipelineError;
using Neuralyzer::Transforms::V2::PipelineErrorCode;
using Neuralyzer::Transforms::V2::pipelineProducesFloat;
using Neuralyzer::Transforms::V2::TransformPipeline;

// ============================================================================
// Fault-Tolerant Closure & Payload Resolution Helpers
// ============================================================================

template<typename Fn>
[[nodiscard]] ColumnProviderFn makeFaultTolerantColumnProvider(
        std::size_t num_rows,
        char const * caller_name,
        Fn && eval_fn) {
    return ColumnProviderFn{
            [num_rows, caller_name, fn = std::forward<Fn>(eval_fn)]() -> std::vector<float> {
                auto result = fn();
                if (!result.has_value()) {
                    spdlog::warn("{}: {}; returning NaN column", caller_name, result.error());
                    return std::vector<float>(num_rows, std::numeric_limits<float>::quiet_NaN());
                }
                return std::move(*result);
            }};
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

[[nodiscard]] std::shared_ptr<TimeFrame> extractContainerTimeFrame(DataTypeVariant const & var) {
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

[[nodiscard]] std::expected<std::shared_ptr<TimeFrame>, PipelineError> resolveSourceTimeFrame(
        IPayloadProvider const & payloads,
        EntityRegistry const * registry,
        EntityId source_id,
        std::string const & source_label) {
    auto const source_variant = payloads.getLatestPayload(source_id);
    if (!source_variant) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "TensorColumnBuilders",
                .message = "source '" + source_label + "' not found"});
    }

    if (registry != nullptr) {
        if (auto const meta = registry->containerMeta(source_id);
            meta.has_value() && meta->clock_entity_id.isValid()) {
            if (auto clock = payloads.getClock(meta->clock_entity_id)) {
                return clock;
            }
        }
    }
    return extractContainerTimeFrame(*source_variant);
}

[[nodiscard]] std::expected<TransformPipeline, PipelineError> loadOptionalPipelineFromJson(
        std::string_view pipeline_json,
        char const * caller_name) {
    auto const is_identity = Neuralyzer::Gather::isIdentityRowPipelineJson(pipeline_json);
    if (!is_identity.has_value()) {
        return std::unexpected(is_identity.error());
    }
    if (*is_identity) {
        return TransformPipeline{};
    }

    auto loaded = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(
            std::string{pipeline_json});
    if (!loaded) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = caller_name,
                .message = std::string(caller_name) + ": failed to load pipeline JSON: " +
                           loaded.error().what()});
    }
    return std::move(loaded.value());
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

struct CompiledValueBinding {
    EntityId source_id;
    std::optional<TransformPipeline> source_pipeline;
    std::string store_key;
    std::string source_label;
};

[[nodiscard]] std::expected<std::vector<Neuralyzer::Transforms::V2::PipelineValueStore>, PipelineError>
evaluateCompiledValueBindings(
        IPayloadProvider const & payloads,
        std::span<CompiledValueBinding const> bindings,
        std::size_t row_count) {
    using Neuralyzer::Transforms::V2::executePipeline;
    using Neuralyzer::Transforms::V2::PipelineValueStore;

    if (bindings.empty()) {
        return std::vector<PipelineValueStore>{};
    }
    std::vector<PipelineValueStore> row_stores(row_count);

    for (auto const & binding: bindings) {
        auto source_variant = payloads.getLatestPayload(binding.source_id);
        if (!source_variant) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source '" + binding.source_label +
                               "' not found"});
        }

        DataTypeVariant binding_variant = *source_variant;
        if (binding.source_pipeline.has_value() && !binding.source_pipeline->empty()) {
            auto exec_res = executePipeline(binding_variant, *binding.source_pipeline);
            if (!exec_res.has_value()) {
                return std::unexpected(std::move(exec_res.error()));
            }
            binding_variant = std::move(*exec_res);
        }

        auto const * events_ptr =
                std::get_if<std::shared_ptr<DigitalEventSeries>>(&binding_variant);
        if (!events_ptr || !*events_ptr) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source '" + binding.source_label +
                               "' must resolve to DigitalEventSeries"});
        }
        auto const & events = **events_ptr;
        if (events.size() != row_count) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ShapeMismatch,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source '" + binding.source_label +
                               "' row count does not match tensor row count"});
        }

        if (events.storesRelativeTimes() || events.getTimeFrame() != nullptr) {
            std::size_t row = 0U;
            for (auto const & event: events.view()) {
                row_stores[row].set(binding.store_key, event.time());
                ++row;
            }
        } else {
            for (std::size_t row = 0U; row < row_count; ++row) {
                row_stores[row].set(
                        binding.store_key,
                        ClockTicks{events.getStoredEvent(row).getValue()});
            }
        }
    }

    return row_stores;
}

[[nodiscard]] std::expected<std::vector<CompiledValueBinding>, PipelineError>
compilePipelineValueBindings(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::vector<PipelineValueBindingRecipe> const & bindings,
        std::size_t row_count) {
    if (bindings.empty()) {
        return std::vector<CompiledValueBinding>{};
    }

    std::vector<CompiledValueBinding> compiled;
    compiled.reserve(bindings.size());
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
        if (!binding_id.isValid() || !payloads.getLatestPayload(binding_id).has_value()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .operation_name = "pipeline_value_bindings",
                    .message = "pipeline_value_bindings: source_key '" + binding.source_key +
                               "' not found"});
        }

        std::optional<TransformPipeline> source_pipe;
        if (!binding.source_pipeline_json.empty()) {
            auto loaded = loadOptionalPipelineFromJson(
                    binding.source_pipeline_json, "pipeline_value_bindings");
            if (!loaded.has_value()) {
                return std::unexpected(std::move(loaded.error()));
            }
            if (!loaded->empty()) {
                source_pipe = std::move(*loaded);
            }
        }

        compiled.push_back(CompiledValueBinding{
                .source_id = binding_id,
                .source_pipeline = std::move(source_pipe),
                .store_key = binding.store_key,
                .source_label = binding.source_key});
    }

    // Eagerly validate initial binding evaluation and row count at build time
    auto initial_stores = evaluateCompiledValueBindings(payloads, compiled, row_count);
    if (!initial_stores.has_value()) {
        return std::unexpected(std::move(initial_stores.error()));
    }

    return compiled;
}

// ============================================================================
// Unified `(TimeIndexStorage, TimeFrame)` Bulk Row Sampling Engine
// ============================================================================

struct RowTimeSequence {
    std::shared_ptr<TimeIndexStorage const> sorted_storage;
    std::shared_ptr<std::vector<TimeFrameIndex> const> unsorted_indices;

    [[nodiscard]] static RowTimeSequence fromStorage(
            std::shared_ptr<TimeIndexStorage const> storage) {
        return RowTimeSequence{.sorted_storage = std::move(storage), .unsorted_indices = nullptr};
    }

    [[nodiscard]] static RowTimeSequence fromVector(std::vector<TimeFrameIndex> const & vec) {
        if (vec.empty()) {
            return {};
        }
        if (std::ranges::is_sorted(vec)) {
            return RowTimeSequence{
                    .sorted_storage = TimeIndexStorageFactory::createFromTimeIndices(vec),
                    .unsorted_indices = nullptr};
        }
        return RowTimeSequence{
                .sorted_storage = nullptr,
                .unsorted_indices = std::make_shared<std::vector<TimeFrameIndex> const>(vec)};
    }

    [[nodiscard]] std::size_t size() const noexcept {
        if (sorted_storage) {
            return sorted_storage->size();
        }
        return unsorted_indices ? unsorted_indices->size() : 0U;
    }

    [[nodiscard]] bool empty() const noexcept { return size() == 0U; }
    [[nodiscard]] bool isSorted() const noexcept { return sorted_storage != nullptr; }

    [[nodiscard]] TimeFrameIndex at(std::size_t idx) const {
        return sorted_storage ? sorted_storage->getTimeFrameIndexAt(idx)
                              : (*unsorted_indices)[idx];
    }
};

struct RowClockContext {
    std::shared_ptr<TimeFrame const> row_time_frame;
    std::shared_ptr<TimeFrame const> fallback_output_tf;
};

[[nodiscard]] bool sharesTimeFrame(
        std::shared_ptr<TimeFrame const> const & a,
        std::shared_ptr<TimeFrame const> const & b) noexcept {
    if (!a || !b) {
        return false;
    }
    if (a.get() == b.get()) {
        return true;
    }
    return a->containerId().isValid() && a->containerId() == b->containerId();
}

[[nodiscard]] std::optional<TimeFrameIndex> resolvePrecedingFrameIndexInBounds(
        TimeFrame const & tf,
        ClockTicks query_tick,
        ClockTicks first_tick,
        ClockTicks last_tick) {
    if (query_tick < first_tick || query_tick > last_tick) {
        return std::nullopt;
    }
    TimeFrameIndex const candidate = tf.getIndexAtTime(query_tick, /*preceding=*/false);
    if (tf.getTimeAtIndex(candidate) == query_tick) {
        return candidate;
    }
    if (candidate <= TimeFrameIndex{0}) {
        return std::nullopt;
    }
    return TimeFrameIndex{candidate.getValue() - 1};
}

[[nodiscard]] std::vector<float> sampleAnalogInIndexSpace(
        AnalogTimeSeries const & series,
        RowTimeSequence const & rows) {
    std::size_t const n_rows = rows.size();
    auto const & out_ts = series.getTimeStorage();
    std::size_t const n_samples = series.getNumSamples();
    if (!out_ts || n_samples == 0U || out_ts->size() == 0U) {
        return std::vector<float>(n_rows, std::numeric_limits<float>::quiet_NaN());
    }

    auto const span = series.getAnalogTimeSeries();
    bool const has_span = (span.size() == n_samples);

    // Fast path 1: contiguous O(N) copy when dense/shared TimeIndexStorage matches 1:1
    if (has_span && rows.sorted_storage && out_ts->size() == n_rows &&
        (rows.sorted_storage.get() == out_ts.get() ||
         (rows.sorted_storage->isDense() && out_ts->isDense() &&
          rows.sorted_storage->getTimeFrameIndexAt(0) == out_ts->getTimeFrameIndexAt(0)))) {
        return std::vector<float>(span.begin(), span.end());
    }

    auto const vals_view = series.viewValues();
    auto const value_at = [&](std::size_t pos) -> float {
        return has_span ? span[pos] : vals_view[pos];
    };

    std::vector<float> result;
    result.reserve(n_rows);
    std::size_t const valid_count = std::min(n_samples, out_ts->size());

    // Fast path 2: O(1) arithmetic per row when output storage is dense [out_start, out_start + M)
    if (out_ts->isDense()) {
        int64_t const out_start = out_ts->getTimeFrameIndexAt(0).getValue();
        auto const out_len = static_cast<int64_t>(valid_count);
        for (std::size_t i = 0U; i < n_rows; ++i) {
            int64_t const rel = rows.at(i).getValue() - out_start;
            result.push_back((rel >= 0 && rel < out_len)
                                     ? value_at(static_cast<std::size_t>(rel))
                                     : std::numeric_limits<float>::quiet_NaN());
        }
        return result;
    }

    // Fast path 3: O(N + M) sorted two-pointer merge against sparse output storage
    if (rows.isSorted()) {
        std::size_t out_pos = 0U;
        for (std::size_t i = 0U; i < n_rows; ++i) {
            TimeFrameIndex const target = rows.at(i);
            while (out_pos < valid_count && out_ts->getTimeFrameIndexAt(out_pos) < target) {
                ++out_pos;
            }
            if (out_pos < valid_count && out_ts->getTimeFrameIndexAt(out_pos) == target) {
                result.push_back(value_at(out_pos));
            } else {
                result.push_back(std::numeric_limits<float>::quiet_NaN());
            }
        }
        return result;
    }

    for (std::size_t i = 0U; i < n_rows; ++i) {
        auto const pos = out_ts->findArrayPositionForTimeIndex(rows.at(i));
        result.push_back((pos.has_value() && *pos < valid_count)
                                 ? value_at(*pos)
                                 : std::numeric_limits<float>::quiet_NaN());
    }
    return result;
}

[[nodiscard]] std::vector<float> sampleRaggedAnalogInIndexSpace(
        RaggedAnalogTimeSeries const & series,
        RowTimeSequence const & rows) {
    std::size_t const n_rows = rows.size();
    std::vector<float> result;
    result.reserve(n_rows);

    if (rows.isSorted()) {
        auto elems = series.elementsView();
        auto it = elems.begin();
        auto const end = elems.end();
        for (std::size_t i = 0U; i < n_rows; ++i) {
            TimeFrameIndex const target = rows.at(i);
            while (it != end && (*it).time() < target) {
                ++it;
            }
            if (it != end && (*it).time() == target) {
                result.push_back((*it).value());
            } else {
                result.push_back(std::numeric_limits<float>::quiet_NaN());
            }
        }
        return result;
    }

    auto const tf = series.getTimeFrame();
    int const frame_count = tf ? tf->getTotalFrameCount() : 0;
    for (std::size_t i = 0U; i < n_rows; ++i) {
        TimeFrameIndex const t = rows.at(i);
        if (frame_count > 0) {
            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                result.push_back(std::numeric_limits<float>::quiet_NaN());
                continue;
            }
            auto const span = series.getSpanAtTime(tf->getTimeAtIndex(t), ClockLookupMode::Exact);
            result.push_back(span.empty() ? std::numeric_limits<float>::quiet_NaN() : span[0]);
        } else {
            auto const span =
                    series.getSpanAtTime(ClockTicks{t.getValue()}, ClockLookupMode::Exact);
            result.push_back(span.empty() ? std::numeric_limits<float>::quiet_NaN() : span[0]);
        }
    }
    return result;
}

[[nodiscard]] std::expected<std::vector<float>, std::string> sampleFloatOutputForRows(
        DataTypeVariant const & output,
        RowTimeSequence const & rows,
        RowClockContext const & clocks) {
    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, std::string> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(std::string{"output container pointer is null"});
                }

                if constexpr (std::is_same_v<T, AnalogTimeSeries> ||
                              std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    std::shared_ptr<TimeFrame const> const series_tf = ptr->getTimeFrame();
                    std::shared_ptr<TimeFrame const> const effective_out_tf =
                            series_tf ? series_tf : clocks.fallback_output_tf;

                    bool const use_index_space =
                            !clocks.row_time_frame || !effective_out_tf ||
                            sharesTimeFrame(clocks.row_time_frame, effective_out_tf);

                    if (use_index_space) {
                        if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                            return sampleAnalogInIndexSpace(*ptr, rows);
                        } else {
                            return sampleRaggedAnalogInIndexSpace(*ptr, rows);
                        }
                    }

                    // Cross-clock path: translate row TimeFrameIndex -> physical ClockTicks on the fly
                    int const row_frames = clocks.row_time_frame->getTotalFrameCount();
                    int const out_frames = effective_out_tf->getTotalFrameCount();
                    std::size_t const n_rows = rows.size();
                    if (row_frames <= 0 || out_frames <= 0) {
                        return std::vector<float>(
                                n_rows, std::numeric_limits<float>::quiet_NaN());
                    }

                    ClockTicks const out_first =
                            effective_out_tf->getTimeAtIndex(TimeFrameIndex{0});
                    ClockTicks const out_last = effective_out_tf->getTimeAtIndex(
                            TimeFrameIndex{static_cast<int64_t>(out_frames - 1)});

                    std::vector<TimeFrameIndex> aligned_out_indices;
                    std::vector<std::uint8_t> in_bounds_mask(n_rows, 0U);
                    aligned_out_indices.resize(n_rows, TimeFrameIndex{-1});
                    for (std::size_t i = 0U; i < n_rows; ++i) {
                        TimeFrameIndex const row_tfi = rows.at(i);
                        if (row_tfi.getValue() < 0 || row_tfi.getValue() >= row_frames) {
                            continue;
                        }
                        ClockTicks const query_tick =
                                clocks.row_time_frame->getTimeAtIndex(row_tfi);
                        if (auto const aligned = resolvePrecedingFrameIndexInBounds(
                                    *effective_out_tf, query_tick, out_first, out_last)) {
                            aligned_out_indices[i] = *aligned;
                            in_bounds_mask[i] = 1U;
                        }
                    }

                    auto sampled = [&]() {
                        auto const aligned_seq = RowTimeSequence::fromVector(aligned_out_indices);
                        if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                            return sampleAnalogInIndexSpace(*ptr, aligned_seq);
                        } else {
                            return sampleRaggedAnalogInIndexSpace(*ptr, aligned_seq);
                        }
                    }();
                    for (std::size_t i = 0U; i < n_rows; ++i) {
                        if (in_bounds_mask[i] == 0U) {
                            sampled[i] = std::numeric_limits<float>::quiet_NaN();
                        }
                    }
                    return sampled;
                } else {
                    return std::unexpected(std::string{
                            "pipeline output is not AnalogTimeSeries or RaggedAnalogTimeSeries"});
                }
            },
            output);
}

[[nodiscard]] std::expected<ColumnProviderFn, PipelineError> buildTimestampPipelineProviderImpl(
        IPayloadProvider const & payloads,
        EntityRegistry const * registry,
        EntityId source_id,
        RowTimeSequence rows,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        TransformPipeline pipeline) {
    if (rows.empty()) {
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

    if (pipeline.hasRangeReduction()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: terminal range reductions are not "
                           "appropriate for timestamp-row columns"});
    }

    if (!pipelineProducesFloat(*src_type_index, pipeline)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: pipeline does not produce float output "
                           "for source " +
                           label});
    }

    auto fallback_tf_res = resolveSourceTimeFrame(payloads, registry, source_id, label);
    std::shared_ptr<TimeFrame const> fallback_tf =
            fallback_tf_res.has_value() ? std::move(*fallback_tf_res) : nullptr;

    std::size_t const num_rows = rows.size();
    return makeFaultTolerantColumnProvider(
            num_rows,
            "buildPipelineColumnProvider",
            [payloads_ptr = &payloads,
             source_id,
             row_seq = std::move(rows),
             clocks = RowClockContext{
                     .row_time_frame = row_time_frame,
                     .fallback_output_tf = std::move(fallback_tf)},
             pipe = std::move(pipeline)]() -> std::expected<std::vector<float>, std::string> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                if (!var) {
                    return std::unexpected(
                            "source ContainerEntity #" + std::to_string(source_id.id) +
                            " no longer available");
                }
                if (pipe.empty()) {
                    return sampleFloatOutputForRows(*var, row_seq, clocks);
                }
                auto const output = Neuralyzer::Transforms::V2::executePipeline(*var, pipe);
                if (!output.has_value()) {
                    return std::unexpected(
                            Neuralyzer::Transforms::V2::formatPipelineError(output.error()));
                }
                return sampleFloatOutputForRows(*output, row_seq, clocks);
            });
}

[[nodiscard]] std::pair<std::shared_ptr<TimeIndexStorage const>, std::shared_ptr<TimeFrame const>>
extractEventSeriesTimeAxis(
        DigitalEventSeries const & events,
        std::shared_ptr<TimeFrame const> const & fallback_tf) {
    std::vector<TimeFrameIndex> indices;
    indices.reserve(events.size());
    if (events.storesRelativeTimes()) {
        for (std::size_t i = 0U; i < events.size(); ++i) {
            indices.emplace_back(events.getStoredRelativeEvent(i).getValue());
        }
        return {TimeIndexStorageFactory::createFromTimeIndices(std::move(indices)), nullptr};
    }

    for (std::size_t i = 0U; i < events.size(); ++i) {
        indices.push_back(events.getStoredEvent(i));
    }
    std::shared_ptr<TimeFrame const> tf = events.getTimeFrame();
    if (!tf) {
        tf = fallback_tf;
    }
    return {TimeIndexStorageFactory::createFromTimeIndices(std::move(indices)), std::move(tf)};
}

[[nodiscard]] std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProviderImpl(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        TransformPipeline pipeline,
        std::vector<CompiledValueBinding> dynamic_bindings,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> static_row_stores) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: intervals must not be null"});
    }

    if (!static_row_stores.empty() && static_row_stores.size() != intervals->size()) {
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

    if (!Neuralyzer::Gather::supportsIntervalGather(*src_type_index)) {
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
                .message = "buildIntervalPipelineProvider: pipeline must have a range reduction"});
    }

    if (!pipelineProducesFloat(*src_type_index, pipeline)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: pipeline does not produce float output "
                           "for source " +
                           label});
    }

    auto frozen_intervals =
            snapshotImmutableRowIntervals(*intervals, extractContainerTimeFrame(*initial_var));
    if (!frozen_intervals->getTimeFrame()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildIntervalPipelineProvider",
                .message = "buildIntervalPipelineProvider: intervals and source " + label +
                           " lack a TimeFrame"});
    }

    std::size_t const num_rows = frozen_intervals->size();
    return makeFaultTolerantColumnProvider(
            num_rows,
            "buildIntervalPipelineProvider",
            [payloads_ptr = &payloads,
             source_id,
             ivals = std::move(frozen_intervals),
             pipe = std::move(pipeline),
             bindings = std::move(dynamic_bindings),
             stores = std::move(static_row_stores)]() -> std::expected<std::vector<float>, std::string> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                if (!var) {
                    return std::unexpected(
                            "source ContainerEntity #" + std::to_string(source_id.id) +
                            " no longer available");
                }
                if (!bindings.empty()) {
                    auto dynamic_stores =
                            evaluateCompiledValueBindings(*payloads_ptr, bindings, ivals->size());
                    if (!dynamic_stores.has_value()) {
                        return std::unexpected(
                                Neuralyzer::Transforms::V2::formatPipelineError(
                                        dynamic_stores.error()));
                    }
                    auto values = Neuralyzer::Gather::gatherAndExecutePipeline(
                            *var, ivals, pipe, *dynamic_stores);
                    if (!values.has_value()) {
                        return std::unexpected(
                                Neuralyzer::Transforms::V2::formatPipelineError(values.error()));
                    }
                    return std::move(*values);
                }
                auto values = stores.empty()
                                      ? Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe)
                                      : Neuralyzer::Gather::gatherAndExecutePipeline(*var, ivals, pipe, stores);
                if (!values.has_value()) {
                    return std::unexpected(
                            Neuralyzer::Transforms::V2::formatPipelineError(values.error()));
                }
                return std::move(*values);
            });
}

[[nodiscard]] std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipeImpl(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        RowTimeSequence rows,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    if (recipe.interval_property.has_value()) {
        if (!intervals) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .operation_name = "buildProviderFromRecipe",
                    .message = "buildProviderFromRecipe: interval_property column requires intervals"});
        }
        return buildIntervalPropertyProvider(intervals, *recipe.interval_property);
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

    auto pipeline = loadOptionalPipelineFromJson(recipe.pipeline_json, "buildProviderFromRecipe");
    if (!pipeline.has_value()) {
        return std::unexpected(std::move(pipeline.error()));
    }

    if (intervals) {
        auto const frozen_intervals = snapshotImmutableRowIntervals(*intervals);
        auto row_geometry = Neuralyzer::Gather::resolveIntervalRowPipelineGeometry(
                frozen_intervals, recipe.row_pipeline_json, frozen_intervals->size());
        if (!row_geometry.has_value()) {
            return std::unexpected(std::move(row_geometry.error()));
        }

        if (auto const * sample_times =
                    std::get_if<std::shared_ptr<DigitalEventSeries const>>(&*row_geometry)) {
            if (pipeline->hasRangeReduction()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .operation_name = "buildProviderFromRecipe",
                        .message = "buildProviderFromRecipe: DigitalEventSeries row_pipeline_json output "
                                   "selects sample times and cannot be combined with a range reduction"});
            }
            auto const source_tf =
                    resolveSourceTimeFrame(payloads, &registry, *source_id, recipe.source_key);
            if (!source_tf.has_value()) {
                return std::unexpected(source_tf.error());
            }
            if (!*source_tf) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::MissingInputSource,
                        .operation_name = "buildProviderFromRecipe",
                        .message = "buildProviderFromRecipe: source '" + recipe.source_key +
                                   "' has no TimeFrame for sample-time row pipeline output"});
            }
            auto [sample_storage, sample_tf] =
                    extractEventSeriesTimeAxis(**sample_times, frozen_intervals->getTimeFrame());
            return buildTimestampPipelineProviderImpl(
                    payloads,
                    &registry,
                    *source_id,
                    RowTimeSequence::fromStorage(std::move(sample_storage)),
                    sample_tf,
                    std::move(*pipeline));
        }

        auto gather_windows =
                std::get<std::shared_ptr<DigitalIntervalSeries const>>(std::move(*row_geometry));

        if (pipeline->empty() && !pipeline->hasRangeReduction()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .operation_name = "buildProviderFromRecipe",
                    .message = "buildProviderFromRecipe: interval-row gather columns require a pipeline "
                               "with a range reduction"});
        }

        auto compiled_bindings = compilePipelineValueBindings(
                payloads, registry, recipe.pipeline_value_bindings, gather_windows->size());
        if (!compiled_bindings.has_value()) {
            return std::unexpected(std::move(compiled_bindings.error()));
        }

        return buildIntervalPipelineProviderImpl(
                payloads,
                *source_id,
                gather_windows,
                std::move(*pipeline),
                std::move(*compiled_bindings),
                {});
    }

    if (rows.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: timestamp-row column requires non-empty row_times"});
    }

    return buildTimestampPipelineProviderImpl(
            payloads,
            &registry,
            *source_id,
            std::move(rows),
            row_time_frame,
            std::move(*pipeline));
}

}// namespace

// ============================================================================
// Public Builder Implementations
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

                auto const extract = [property](int64_t start, int64_t end) -> float {
                    switch (property) {
                        case IntervalProperty::Start:
                            return static_cast<float>(start);
                        case IntervalProperty::End:
                            return static_cast<float>(end);
                        case IntervalProperty::Duration:
                            return static_cast<float>(end - start);
                    }
                    return std::numeric_limits<float>::quiet_NaN();
                };

                if (ivals->getTimeFrame() != nullptr) {
                    for (auto const & iv: ivals->view()) {
                        result.push_back(extract(
                                iv.interval.start.getValue(), iv.interval.end.getValue()));
                    }
                } else {
                    for (std::size_t i = 0U; i < ivals->size(); ++i) {
                        TimeFrameInterval const iv = ivals->getStoredInterval(i);
                        result.push_back(extract(iv.start.getValue(), iv.end.getValue()));
                    }
                }
                return result;
            }};
}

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

    std::vector<TimeFrameIndex> shifted_times;
    shifted_times.reserve(row_times.size());
    for (TimeFrameIndex const t: row_times) {
        int64_t shifted = 0;
        if (__builtin_add_overflow(t.getValue(), offset, &shifted)) {
            shifted = std::numeric_limits<int64_t>::min();
        }
        shifted_times.emplace_back(shifted);
    }

    auto row_seq = RowTimeSequence::fromVector(shifted_times);
    std::size_t const num_rows = row_seq.size();
    return makeFaultTolerantColumnProvider(
            num_rows,
            "buildAnalogSampleAtOffsetProvider",
            [payloads_ptr = &payloads,
             source_id,
             rows = std::move(row_seq)]() -> std::expected<std::vector<float>, std::string> {
                auto const var = payloads_ptr->getLatestPayload(source_id);
                auto const * src_ptr =
                        var ? std::get_if<std::shared_ptr<AnalogTimeSeries>>(&(*var)) : nullptr;
                if (!src_ptr || !(*src_ptr)) {
                    return std::unexpected(
                            "source ContainerEntity #" + std::to_string(source_id.id) +
                            " no longer available");
                }
                return sampleAnalogInIndexSpace(**src_ptr, rows);
            });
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

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        EntityId source_id,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        TransformPipeline pipeline) {
    return buildTimestampPipelineProviderImpl(
            payloads,
            &registry,
            source_id,
            RowTimeSequence::fromStorage(row_time_storage),
            row_time_frame,
            std::move(pipeline));
}

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        TransformPipeline pipeline) {
    if (!row_time_storage || row_time_storage->size() == 0U) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "buildPipelineColumnProvider",
                .message = "buildPipelineColumnProvider: row_time_storage must not be empty"});
    }
    auto const source_id =
            resolveRequiredContainerId(dm, source_key, "buildPipelineColumnProvider");
    if (!source_id.has_value()) {
        return std::unexpected(source_id.error());
    }
    return buildTimestampPipelineProviderImpl(
            static_cast<IPayloadProvider const &>(dm),
            dm.getEntityRegistry(),
            *source_id,
            RowTimeSequence::fromStorage(row_time_storage),
            row_time_frame,
            std::move(pipeline));
}

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::vector<TimeFrameIndex> const & row_times,
        TransformPipeline pipeline,
        std::shared_ptr<TimeFrame const> const & row_time_frame) {
    return buildTimestampPipelineProviderImpl(
            payloads,
            nullptr,
            source_id,
            RowTimeSequence::fromVector(row_times),
            row_time_frame,
            std::move(pipeline));
}

std::expected<ColumnProviderFn, PipelineError> buildPipelineColumnProvider(
        DataManager & dm,
        std::string const & source_key,
        std::vector<TimeFrameIndex> const & row_times,
        TransformPipeline pipeline,
        std::shared_ptr<TimeFrame const> const & row_time_frame) {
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
    return buildTimestampPipelineProviderImpl(
            static_cast<IPayloadProvider const &>(dm),
            dm.getEntityRegistry(),
            *source_id,
            RowTimeSequence::fromVector(row_times),
            row_time_frame,
            std::move(pipeline));
}

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        IPayloadProvider const & payloads,
        EntityId source_id,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        TransformPipeline pipeline,
        std::vector<Neuralyzer::Transforms::V2::PipelineValueStore> row_stores) {
    return buildIntervalPipelineProviderImpl(
            payloads, source_id, intervals, std::move(pipeline), {}, std::move(row_stores));
}

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        TransformPipeline pipeline) {
    return buildIntervalPipelineProvider(dm, source_key, intervals, std::move(pipeline), {});
}

std::expected<ColumnProviderFn, PipelineError> buildIntervalPipelineProvider(
        DataManager & dm,
        std::string const & source_key,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals,
        TransformPipeline pipeline,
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

std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    return buildProviderFromRecipeImpl(
            payloads,
            registry,
            recipe,
            RowTimeSequence::fromStorage(row_time_storage),
            row_time_frame,
            intervals);
}

std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipe(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    EntityRegistry const * registry = dm.getEntityRegistry();
    if (registry == nullptr) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "buildProviderFromRecipe",
                .message = "buildProviderFromRecipe: DataManager has no EntityRegistry"});
    }
    return buildProviderFromRecipeImpl(
            static_cast<IPayloadProvider const &>(dm),
            *registry,
            recipe,
            RowTimeSequence::fromStorage(row_time_storage),
            row_time_frame,
            intervals);
}

std::expected<ColumnProviderFn, PipelineError> buildProviderFromRecipe(
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        ColumnRecipe const & recipe,
        std::vector<TimeFrameIndex> const & row_times,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    return buildProviderFromRecipeImpl(
            payloads,
            registry,
            recipe,
            RowTimeSequence::fromVector(row_times),
            nullptr,
            intervals);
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
    return buildProviderFromRecipeImpl(
            static_cast<IPayloadProvider const &>(dm),
            *registry,
            recipe,
            RowTimeSequence::fromVector(row_times),
            nullptr,
            intervals);
}

}// namespace Neuralyzer::TensorBuilders
