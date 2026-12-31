/**
 * @file RowSourceExtractor.cpp
 * @brief Implementation of `TimeFrame`, `DataTypeVariant`, and `EntityGroup` row-axis extraction
 */
#include "TensorDesign/detail/RowSourceExtractor.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorDesign::detail {

namespace {

using Transforms::V2::BatchVariant;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;

[[nodiscard]] std::unexpected<PipelineError> makeRowError(
        PipelineErrorCode const code,
        std::string message) {
    return std::unexpected(PipelineError{
            .code = code,
            .message = std::move(message)});
}

constexpr std::int64_t kUnresolvedSentinelTick = std::numeric_limits<std::int64_t>::min();

[[nodiscard]] constexpr ClockTicksInterval unresolvedRowInterval() noexcept {
    return ClockTicksInterval{ClockTicks{1}, ClockTicks{0}};
}

[[nodiscard]] ClockTicks resolveBoundFrameTick(
        TimeFrameIndex const tfi,
        TimeFrame const * const tf) noexcept {
    if (tf == nullptr) {
        return ClockTicks{kUnresolvedSentinelTick};
    }
    int const frame_count = tf->getTotalFrameCount();
    if (frame_count <= 0 || tfi.getValue() < 0 || tfi.getValue() >= frame_count) {
        return ClockTicks{kUnresolvedSentinelTick};
    }
    return tf->getTimeAtIndex(tfi);
}

[[nodiscard]] std::vector<ClockTicks> extractTicksFromTimeStorage(
        TimeIndexStorage const & ts,
        TimeFrame const * const tf,
        std::size_t const count) {
    std::vector<ClockTicks> ticks;
    ticks.reserve(count);
    for (std::size_t r = 0U; r < count; ++r) {
        TimeFrameIndex const tfi = ts.getTimeFrameIndexAt(r);
        if (tf == nullptr) {
            ticks.emplace_back(tfi.getValue());
        } else {
            ticks.push_back(resolveBoundFrameTick(tfi, tf));
        }
    }
    return ticks;
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractDigitalEventRows(
        DigitalEventSeries const & series) {
    std::size_t const n = series.size();
    if (n == 0U) {
        return makeRowError(PipelineErrorCode::ShapeMismatch, "Row source container is empty");
    }
    auto const tf = series.getTimeFrame();
    TimeFrame const * const tf_ptr = tf.get();
    bool const relative = series.storesRelativeTimes();

    std::vector<ClockTicks> vals;
    std::vector<EntityId> ids;
    vals.reserve(n);
    ids.reserve(n);
    bool all_valid = true;
    for (std::size_t i = 0U; i < n; ++i) {
        vals.push_back(
                relative ? series.getStoredRelativeEvent(i)
                         : resolveBoundFrameTick(series.getStoredEvent(i), tf_ptr));
        EntityId const eid = series.getStoredEntityId(i);
        all_valid = all_valid && eid.isValid();
        ids.push_back(eid);
    }

    RowInputDescriptor const base =
            Transforms::V2::rowInputDescriptorForContainer(typeid(DigitalEventSeries))
                    .value_or(RowInputDescriptor{});
    if (all_valid) {
        auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(ids));
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(vals)},
                .entity_ids = shared_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(shared_ids, tf),
                .input_descriptor = base,
                .num_rows = n};
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(vals)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::ordinal(n),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = base.dereferenced_value_type},
            .num_rows = n};
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractDigitalIntervalRows(
        DigitalIntervalSeries const & series) {
    std::size_t const n = series.size();
    if (n == 0U) {
        return makeRowError(PipelineErrorCode::ShapeMismatch, "Row source container is empty");
    }
    auto const tf = series.getTimeFrame();
    TimeFrame const * const tf_ptr = tf.get();

    std::vector<ClockTicksInterval> vals;
    std::vector<EntityId> ids;
    vals.reserve(n);
    ids.reserve(n);
    bool all_valid = true;
    for (std::size_t i = 0U; i < n; ++i) {
        TimeFrameInterval const iv = series.getStoredInterval(i);
        ClockTicks const s = resolveBoundFrameTick(iv.start, tf_ptr);
        ClockTicks const e = resolveBoundFrameTick(iv.end, tf_ptr);
        if (s.getValue() == kUnresolvedSentinelTick || e.getValue() == kUnresolvedSentinelTick) {
            vals.push_back(unresolvedRowInterval());
        } else {
            vals.push_back(ClockTicksInterval{s, e});
        }
        EntityId const eid = series.getStoredEntityId(i);
        all_valid = all_valid && eid.isValid();
        ids.push_back(eid);
    }

    RowInputDescriptor const base =
            Transforms::V2::rowInputDescriptorForContainer(typeid(DigitalIntervalSeries))
                    .value_or(RowInputDescriptor{});
    if (all_valid) {
        auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(ids));
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(vals)},
                .entity_ids = shared_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(shared_ids, tf),
                .input_descriptor = base,
                .num_rows = n};
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(vals)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::ordinal(n),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = base.dereferenced_value_type},
            .num_rows = n};
}

template<typename Range>
[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractDiscreteRangeRows(
        Range && range,
        std::type_index const container_type,
        std::shared_ptr<TimeFrame> const & tf) {
    using ValT = std::remove_cvref_t<decltype((*std::ranges::begin(range)).value())>;
    std::vector<ValT> vals;
    std::vector<EntityId> ids;
    bool all_valid = true;
    for (auto const & entry: range) {
        vals.push_back(entry.value());
        all_valid = all_valid && entry.id().isValid();
        ids.push_back(entry.id());
    }
    if (vals.empty()) {
        return makeRowError(PipelineErrorCode::ShapeMismatch, "Row source container is empty");
    }

    RowInputDescriptor const base =
            Transforms::V2::rowInputDescriptorForContainer(container_type)
                    .value_or(RowInputDescriptor{});
    std::size_t const n = vals.size();
    if (all_valid) {
        auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(ids));
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(vals)},
                .entity_ids = shared_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(shared_ids, tf),
                .input_descriptor = base,
                .num_rows = n};
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(vals)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::ordinal(n),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = base.dereferenced_value_type},
            .num_rows = n};
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractAnalogRows(
        AnalogTimeSeries const & series) {
    std::size_t const n = series.getNumSamples();
    auto const & ts = series.getTimeStorage();
    auto const tf = series.getTimeFrame();
    if (n == 0U || !ts || ts->size() < n) {
        return makeRowError(
                PipelineErrorCode::ShapeMismatch, "AnalogTimeSeries row source is empty");
    }
    return ExtractedRowAxis{
            .values = BatchVariant{extractTicksFromTimeStorage(*ts, tf.get(), n)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::fromTimeIndices(ts, tf),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = typeid(ClockTicks)},
            .num_rows = n};
}

[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> extractTensorRows(
        TensorData const & tensor) {
    if (tensor.ndim() != 2U || tensor.numRows() == 0U || tensor.numColumns() == 0U) {
        return makeRowError(
                PipelineErrorCode::ShapeMismatch,
                "TensorData row source must be a non-empty 2D matrix");
    }
    std::size_t const n = tensor.numRows();
    RowDescriptor const & rd = tensor.rows();
    if (rd.type() == ::RowType::TimeFrameIndex) {
        auto const ts = rd.timeStoragePtr();
        auto const tf = rd.timeFrame();
        if (!ts || ts->size() < n) {
            return makeRowError(
                    PipelineErrorCode::ShapeMismatch,
                    "TensorData time storage is missing or undersized");
        }
        return ExtractedRowAxis{
                .values = BatchVariant{extractTicksFromTimeStorage(*ts, tf.get(), n)},
                .entity_ids = nullptr,
                .row_descriptor = rd,
                .input_descriptor = {
                        .entity_kind = std::nullopt,
                        .dereferenced_value_type = typeid(ClockTicks)},
                .num_rows = n};
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::vector<float>(n, 0.0f)},
            .entity_ids = (rd.type() == ::RowType::EntityId) ? rd.entityIdsPtr() : nullptr,
            .row_descriptor = rd,
            .input_descriptor = {
                    .entity_kind = EntityKind::ContainerEntity,
                    .dereferenced_value_type = typeid(TensorData)},
            .num_rows = n};
}

[[nodiscard]] std::expected<std::shared_ptr<TimeFrame>, PipelineError> validateRoutingAndResolveClock(
        std::span<ResolvedEntityRouting const> const routing,
        EntityKind const expected_kind,
        IPayloadProvider const & payloads) {
    EntityId shared_clock_id{0};
    bool has_clock = false;
    bool single_clock = true;
    for (ResolvedEntityRouting const & r: routing) {
        if (!r.alive || r.kind != expected_kind) {
            return makeRowError(
                    PipelineErrorCode::MissingInputSource,
                    "EntityGroup member is tombstoned or kind-mismatched");
        }
        if (r.clock_entity_id.isValid()) {
            if (!has_clock) {
                shared_clock_id = r.clock_entity_id;
                has_clock = true;
            } else if (r.clock_entity_id != shared_clock_id) {
                single_clock = false;
            }
        }
    }
    return (has_clock && single_clock) ? payloads.getClock(shared_clock_id) : nullptr;
}

class GroupOwnerPayloadCache {
public:
    GroupOwnerPayloadCache(
            IPayloadProvider const & payloads,
            std::span<VersionedEntityId const> const pinned_owner_vids,
            PayloadResolutionMode const mode) noexcept
        : _payloads(payloads),
          _pinned_owner_vids(pinned_owner_vids),
          _mode(mode) {}

    [[nodiscard]] DataTypeVariant const * get(EntityId const owner_id) {
        if (auto const it = _cache.find(owner_id); it != _cache.end()) {
            return &it->second;
        }
        std::optional<DataTypeVariant> resolved;
        if (_mode == PayloadResolutionMode::PinnedRevision) {
            bool found_pinned = false;
            for (VersionedEntityId const vid: _pinned_owner_vids) {
                if (vid.id == owner_id && vid.version != 0U) {
                    found_pinned = true;
                    resolved = _payloads.getPayload(vid);
                    break;
                }
            }
            if (found_pinned) {
                if (!resolved.has_value()) {
                    return nullptr;
                }
                return &_cache.emplace(owner_id, std::move(*resolved)).first->second;
            }
        }
        resolved = _payloads.getLatestPayload(owner_id);
        if (!resolved.has_value()) {
            return nullptr;
        }
        return &_cache.emplace(owner_id, std::move(*resolved)).first->second;
    }

private:
    IPayloadProvider const & _payloads;
    std::span<VersionedEntityId const> _pinned_owner_vids;
    PayloadResolutionMode _mode = PayloadResolutionMode::LiveLatest;
    std::unordered_map<EntityId, DataTypeVariant> _cache;
};

template<typename ContainerT, typename ValT, typename LookupFn>
[[nodiscard]] std::expected<ExtractedRowAxis, PipelineError> collectDiscreteGroupRows(
        std::shared_ptr<std::vector<EntityId> const> const & entity_ids,
        std::span<ResolvedEntityRouting const> const routing,
        EntityKind const kind,
        std::shared_ptr<TimeFrame> const & shared_tf,
        GroupOwnerPayloadCache & owners,
        LookupFn const & lookup_fn) {
    std::size_t const n = entity_ids->size();
    std::vector<ValT> vals;
    vals.reserve(n);
    for (std::size_t r = 0U; r < n; ++r) {
        DataTypeVariant const * var = owners.get(routing[r].owner_container_id);
        auto const * ptr = (var != nullptr) ? std::get_if<std::shared_ptr<ContainerT>>(var) : nullptr;
        if (ptr == nullptr || !*ptr) {
            return makeRowError(
                    PipelineErrorCode::MissingInputSource,
                    "Owning container unavailable for EntityGroup member");
        }
        auto val_opt = lookup_fn(**ptr, (*entity_ids)[r]);
        if (!val_opt.has_value()) {
            return makeRowError(
                    PipelineErrorCode::MissingInputSource,
                    "EntityGroup member missing from owning container");
        }
        vals.push_back(*val_opt);
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(vals)},
            .entity_ids = entity_ids,
            .row_descriptor = RowDescriptor::fromEntityIds(entity_ids, shared_tf),
            .input_descriptor = {.entity_kind = kind, .dereferenced_value_type = typeid(ValT)},
            .num_rows = n};
}

}// namespace

std::expected<ExtractedRowAxis, PipelineError> extractTimeFrameRows(
        std::shared_ptr<TimeFrame> const & tf) {
    if (!tf || tf->getTotalFrameCount() <= 0) {
        return makeRowError(
                PipelineErrorCode::MissingInputSource,
                "TimeFrame row source is missing or empty");
    }
    auto const n = static_cast<std::size_t>(tf->getTotalFrameCount());
    std::vector<ClockTicks> ticks;
    ticks.reserve(n);
    for (std::size_t r = 0U; r < n; ++r) {
        ticks.push_back(tf->getTimeAtIndex(TimeFrameIndex{static_cast<std::int64_t>(r)}));
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(ticks)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::fromTimeIndices(
                    TimeIndexStorageFactory::createDenseFromZero(n), tf),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = typeid(ClockTicks)},
            .num_rows = n};
}

std::expected<ExtractedRowAxis, PipelineError> extractContainerRows(DataTypeVariant const & payload) {
    return std::visit(
            [](auto const & ptr) -> std::expected<ExtractedRowAxis, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return makeRowError(
                            PipelineErrorCode::MissingInputSource,
                            "Row source container pointer is null");
                }
                if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    return extractDigitalEventRows(*ptr);
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    return extractDigitalIntervalRows(*ptr);
                } else if constexpr (TypeTraits::EntityTrackedContainer<T>) {
                    return extractDiscreteRangeRows(
                            ptr->elementsView(), typeid(T), ptr->getTimeFrame());
                } else if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return extractAnalogRows(*ptr);
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    return extractTensorRows(*ptr);
                } else {
                    return makeRowError(
                            PipelineErrorCode::InputTypeMismatch,
                            "Unsupported DataContainer row source");
                }
            },
            payload);
}

Transforms::V2::BatchVariant ExtractedRowAxis::step0Batch(bool const wants_entity_ids) const {
    if (wants_entity_ids && entity_ids != nullptr) {
        return Transforms::V2::BatchVariant{*entity_ids};
    }
    return values;
}

std::expected<ExtractedRowAxis, PipelineError> extractEntityGroupRows(
        std::shared_ptr<std::vector<EntityId> const> const & entity_ids,
        EntityKind const kind,
        IPayloadProvider const & payloads,
        std::span<VersionedEntityId const> const pinned_owner_vids,
        PayloadResolutionMode const mode) {
    EntityRegistry const * const registry = payloads.entityRegistry();
    if (registry == nullptr) {
        return makeRowError(PipelineErrorCode::MissingInputSource, "EntityRegistry unavailable on payload provider");
    }
    if (!entity_ids || entity_ids->empty()) {
        return makeRowError(PipelineErrorCode::ShapeMismatch, "EntityGroup row source is empty");
    }
    std::size_t const n = entity_ids->size();
    std::vector<ResolvedEntityRouting> routing(n);
    registry->resolveBatchRouting(*entity_ids, routing);

    auto shared_tf = validateRoutingAndResolveClock(routing, kind, payloads);
    if (!shared_tf.has_value()) {
        return std::unexpected(std::move(shared_tf.error()));
    }

    if (kind == EntityKind::TimeEntity) {
        std::vector<ClockTicks> ticks;
        ticks.reserve(n);
        for (EntityId const eid: *entity_ids) {
            auto const tick = payloads.resolveEntityClockTicks(eid);
            if (!tick.has_value()) {
                return makeRowError(
                        PipelineErrorCode::MissingInputSource,
                        "Failed to resolve TimeEntity ClockTicks");
            }
            ticks.push_back(*tick);
        }
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(ticks)},
                .entity_ids = entity_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(entity_ids, *shared_tf),
                .input_descriptor = {.entity_kind = kind, .dereferenced_value_type = typeid(ClockTicks)},
                .num_rows = n};
    }

    GroupOwnerPayloadCache owners(payloads, pinned_owner_vids, mode);
    switch (kind) {
        case EntityKind::PointEntity:
            return collectDiscreteGroupRows<PointData, Point2D<float>>(
                    entity_ids, routing, kind, *shared_tf, owners,
                    [](PointData const & c, EntityId const id) -> std::optional<Point2D<float>> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::LineEntity:
            return collectDiscreteGroupRows<LineData, Line2D>(
                    entity_ids, routing, kind, *shared_tf, owners,
                    [](LineData const & c, EntityId const id) -> std::optional<Line2D> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::MaskEntity:
            return collectDiscreteGroupRows<MaskData, Mask2D>(
                    entity_ids, routing, kind, *shared_tf, owners,
                    [](MaskData const & c, EntityId const id) -> std::optional<Mask2D> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::EventEntity:
            return collectDiscreteGroupRows<DigitalEventSeries, ClockTicks>(
                    entity_ids, routing, kind, *shared_tf, owners,
                    [](DigitalEventSeries const & c, EntityId const id) -> std::optional<ClockTicks> {
                        if (c.storesRelativeTimes()) {
                            return c.getEventByEntityId(id);
                        }
                        auto const tfi = c.findTimeByEntityId(id);
                        if (!tfi.has_value()) {
                            return std::nullopt;
                        }
                        return resolveBoundFrameTick(*tfi, c.getTimeFrame().get());
                    });
        case EntityKind::IntervalEntity:
            return collectDiscreteGroupRows<DigitalIntervalSeries, ClockTicksInterval>(
                    entity_ids, routing, kind, *shared_tf, owners,
                    [](DigitalIntervalSeries const & c,
                       EntityId const id) -> std::optional<ClockTicksInterval> {
                        auto const iv = c.findStoredIntervalByEntityId(id);
                        if (!iv.has_value()) {
                            return std::nullopt;
                        }
                        TimeFrame const * const tf_ptr = c.getTimeFrame().get();
                        ClockTicks const s = resolveBoundFrameTick(iv->start, tf_ptr);
                        ClockTicks const e = resolveBoundFrameTick(iv->end, tf_ptr);
                        if (s.getValue() == kUnresolvedSentinelTick ||
                            e.getValue() == kUnresolvedSentinelTick) {
                            return unresolvedRowInterval();
                        }
                        return ClockTicksInterval{s, e};
                    });
        default:
            return makeRowError(
                    PipelineErrorCode::InputTypeMismatch,
                    "Unsupported EntityKind in EntityGroup row source");
    }
}

}// namespace Neuralyzer::TensorDesign::detail
