/**
 * @file RowSourceExtractor.cpp
 * @brief Implementation of `TimeFrame` and `DataTypeVariant` row-axis extraction
 */
#include "TensorDesign/RowSourceExtractor.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/IPayloadProvider.hpp"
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

#include <optional>
#include <ranges>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorDesign {

namespace {

using Transforms::V2::BatchVariant;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;

}// namespace

std::expected<ExtractedRowAxis, PipelineError> extractTimeFrameRows(
        std::shared_ptr<TimeFrame> const & tf) {
    if (!tf || tf->getTotalFrameCount() <= 0) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .message = "TimeFrame row source is missing or empty"});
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
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "Row source container pointer is null"});
                }
                if constexpr (TypeTraits::EntityTrackedContainer<T>) {
                    auto const collect = [&](auto && range)
                            -> std::expected<ExtractedRowAxis, PipelineError> {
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
                            return std::unexpected(PipelineError{
                                    .code = PipelineErrorCode::ShapeMismatch,
                                    .message = "Row source container is empty"});
                        }
                        RowInputDescriptor const base =
                                Transforms::V2::rowInputDescriptorForContainer(typeid(T))
                                        .value_or(RowInputDescriptor{});
                        std::size_t const n = vals.size();
                        if (all_valid) {
                            auto shared_ids =
                                    std::make_shared<std::vector<EntityId> const>(std::move(ids));
                            return ExtractedRowAxis{
                                    .values = BatchVariant{std::move(vals)},
                                    .entity_ids = shared_ids,
                                    .row_descriptor = RowDescriptor::fromEntityIds(
                                            shared_ids, ptr->getTimeFrame()),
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
                    };
                    if constexpr (requires { ptr->elementsView(); }) {
                        return collect(ptr->elementsView());
                    } else {
                        return collect(ptr->view());
                    }
                } else if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    std::size_t const n = ptr->getNumSamples();
                    auto const ts = ptr->getTimeStorage();
                    auto const tf = ptr->getTimeFrame();
                    if (n == 0U || !ts || ts->size() < n) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::ShapeMismatch,
                                .message = "AnalogTimeSeries row source is empty"});
                    }
                    int const frames = tf ? tf->getTotalFrameCount() : 0;
                    std::vector<ClockTicks> ticks;
                    ticks.reserve(n);
                    for (std::size_t r = 0U; r < n; ++r) {
                        TimeFrameIndex const tfi = ts->getTimeFrameIndexAt(r);
                        ticks.push_back((frames > 0 && tfi.getValue() >= 0 && tfi.getValue() < frames)
                                                ? tf->getTimeAtIndex(tfi)
                                                : ClockTicks{tfi.getValue()});
                    }
                    return ExtractedRowAxis{
                            .values = BatchVariant{std::move(ticks)},
                            .entity_ids = nullptr,
                            .row_descriptor = RowDescriptor::fromTimeIndices(ts, tf),
                            .input_descriptor = {
                                    .entity_kind = std::nullopt,
                                    .dereferenced_value_type = typeid(ClockTicks)},
                            .num_rows = n};
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::InputTypeMismatch,
                            .message = "Unsupported DataContainer row source"});
                }
            },
            payload);
}

void applyRowPipelineSurvivorIds(
        ExtractedRowAxis const & source_rows,
        std::type_index const source_container_type,
        ExtractedRowAxis & derived_rows,
        std::type_index const derived_container_type,
        Entity::Lineage::MappingDescriptor const & mapping) {
    if (source_rows.entity_ids == nullptr || source_container_type != derived_container_type) {
        return;
    }
    auto const & src_ids = *source_rows.entity_ids;
    auto const map_one = [&](std::size_t const dst_idx) -> std::optional<std::size_t> {
        if (auto const * a = std::get_if<Entity::Lineage::AffineBijection1To1>(&mapping)) {
            return a->mapDstToSrc(dst_idx);
        }
        if (auto const * bm = std::get_if<Entity::Lineage::BitmaskSurvivor1To1>(&mapping)) {
            return bm->mapDstToSrc(dst_idx);
        }
        return std::nullopt;
    };

    std::vector<EntityId> mapped;
    mapped.reserve(derived_rows.num_rows);
    for (std::size_t r = 0U; r < derived_rows.num_rows; ++r) {
        auto const src_idx = map_one(r);
        if (!src_idx.has_value() || *src_idx >= src_ids.size() || !src_ids[*src_idx].isValid()) {
            return;
        }
        mapped.push_back(src_ids[*src_idx]);
    }
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(std::move(mapped));
    derived_rows.entity_ids = shared_ids;
    derived_rows.row_descriptor = RowDescriptor::fromEntityIds(
            shared_ids, source_rows.row_descriptor.timeFrame());
    derived_rows.input_descriptor.entity_kind = source_rows.input_descriptor.entity_kind;
}

std::expected<ExtractedRowAxis, PipelineError> extractEntityGroupRows(
        std::shared_ptr<std::vector<EntityId> const> const & entity_ids,
        EntityKind const kind,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry,
        std::span<VersionedEntityId const> const pinned_owner_vids,
        bool const prefer_latest) {
    if (!entity_ids || entity_ids->empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .message = "EntityGroup row source is empty"});
    }
    std::size_t const n = entity_ids->size();
    std::vector<ResolvedEntityRouting> routing(n);
    registry.resolveBatchRouting(*entity_ids, routing);

    EntityId shared_clock_id{0};
    bool has_clock = false;
    bool single_clock = true;
    for (std::size_t r = 0U; r < n; ++r) {
        if (!routing[r].alive || routing[r].kind != kind) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::MissingInputSource,
                    .message = "EntityGroup member is tombstoned or kind-mismatched"});
        }
        if (routing[r].clock_entity_id.isValid()) {
            if (!has_clock) {
                shared_clock_id = routing[r].clock_entity_id;
                has_clock = true;
            } else if (routing[r].clock_entity_id != shared_clock_id) {
                single_clock = false;
            }
        }
    }
    std::shared_ptr<TimeFrame> const shared_tf =
            (has_clock && single_clock) ? payloads.getClock(shared_clock_id) : nullptr;

    if (kind == EntityKind::TimeEntity) {
        std::vector<ClockTicks> ticks;
        ticks.reserve(n);
        for (EntityId const eid: *entity_ids) {
            auto const tick = payloads.resolveEntityClockTicks(eid);
            if (!tick.has_value()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::MissingInputSource,
                        .message = "Failed to resolve TimeEntity ClockTicks"});
            }
            ticks.push_back(*tick);
        }
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(ticks)},
                .entity_ids = entity_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(entity_ids, shared_tf),
                .input_descriptor = {.entity_kind = kind, .dereferenced_value_type = typeid(ClockTicks)},
                .num_rows = n};
    }

    std::unordered_map<EntityId, DataTypeVariant> owner_cache;
    auto const get_owner = [&](EntityId const owner_id) -> DataTypeVariant const * {
        if (auto const it = owner_cache.find(owner_id); it != owner_cache.end()) {
            return &it->second;
        }
        std::optional<DataTypeVariant> p;
        if (!prefer_latest) {
            for (VersionedEntityId const vid: pinned_owner_vids) {
                if (vid.id == owner_id && vid.version != 0U) {
                    p = payloads.getPayload(vid);
                    break;
                }
            }
        }
        if (!p.has_value()) p = payloads.getLatestPayload(owner_id);
        if (!p.has_value()) return nullptr;
        return &owner_cache.emplace(owner_id, std::move(*p)).first->second;
    };

    auto const collect_discrete = [&]<typename ContainerT, typename ValT>(auto const & lookup_fn)
            -> std::expected<ExtractedRowAxis, PipelineError> {
        std::vector<ValT> vals;
        vals.reserve(n);
        for (std::size_t r = 0U; r < n; ++r) {
            auto const * var = get_owner(routing[r].owner_container_id);
            auto const * ptr = (var != nullptr) ? std::get_if<std::shared_ptr<ContainerT>>(var) : nullptr;
            if (ptr == nullptr || !*ptr) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::MissingInputSource,
                        .message = "Owning container unavailable for EntityGroup member"});
            }
            auto val_opt = lookup_fn(**ptr, (*entity_ids)[r]);
            if (!val_opt.has_value()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::MissingInputSource,
                        .message = "EntityGroup member missing from owning container"});
            }
            vals.push_back(*val_opt);
        }
        return ExtractedRowAxis{
                .values = BatchVariant{std::move(vals)},
                .entity_ids = entity_ids,
                .row_descriptor = RowDescriptor::fromEntityIds(entity_ids, shared_tf),
                .input_descriptor = {.entity_kind = kind, .dereferenced_value_type = typeid(ValT)},
                .num_rows = n};
    };

    switch (kind) {
        case EntityKind::PointEntity:
            return collect_discrete.template operator()<PointData, Point2D<float>>(
                    [](PointData const & c, EntityId const id) -> std::optional<Point2D<float>> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::LineEntity:
            return collect_discrete.template operator()<LineData, Line2D>(
                    [](LineData const & c, EntityId const id) -> std::optional<Line2D> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::MaskEntity:
            return collect_discrete.template operator()<MaskData, Mask2D>(
                    [](MaskData const & c, EntityId const id) -> std::optional<Mask2D> {
                        if (auto const ref = c.getDataByEntityId(id)) return ref->get();
                        return std::nullopt;
                    });
        case EntityKind::EventEntity:
            return collect_discrete.template operator()<DigitalEventSeries, ClockTicks>(
                    [](DigitalEventSeries const & c, EntityId const id) { return c.getEventByEntityId(id); });
        case EntityKind::IntervalEntity:
            return collect_discrete.template operator()<DigitalIntervalSeries, ClockTicksInterval>(
                    [](DigitalIntervalSeries const & c, EntityId const id) { return c.getIntervalByEntityId(id); });
        default:
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .message = "Unsupported EntityKind in EntityGroup row source"});
    }
}

}// namespace Neuralyzer::TensorDesign
