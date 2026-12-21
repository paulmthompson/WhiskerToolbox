/**
 * @file DataManager.cpp
 * @brief Implementation of `EntityId`-primary materialized payload/clock storage,
 *        `IPayloadProvider`, and three-mode container writes in `DataManager`.
 */
#include "DataManager.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/LineageRegistry.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "utils/TableView/TableRegistry.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

void syncTimeFrameVersionCallback(ContainerIdentity const & identity) noexcept {
    if (LockedEntityRegistry const reg = acquireContainerRegistry(identity)) {
        reg->setEditVersion(identity.container_id, identity.edit_version);
    }
}

bool isClockHostedCallback(void const * ctx, EntityId clock_id) noexcept {
    auto const * dm = static_cast<DataManager const *>(ctx);
    return dm != nullptr && dm->hasTime(clock_id);
}

bool isContainerHostedCallback(void const * ctx, EntityId container_id) noexcept {
    auto const * dm = static_cast<DataManager const *>(ctx);
    return dm != nullptr && dm->hasData(container_id);
}

struct TimeOrdinalKey {
    std::int64_t time_value{0};
    std::int32_t local_index{0};

    [[nodiscard]] constexpr bool operator==(TimeOrdinalKey const &) const noexcept = default;
};

struct TimeOrdinalKeyHash {
    [[nodiscard]] std::size_t operator()(TimeOrdinalKey const & k) const noexcept {
        std::size_t const h1 = std::hash<std::int64_t>{}(k.time_value);
        std::size_t const h2 = std::hash<std::int32_t>{}(k.local_index);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] bool computeMode2ElementCarryForward(
        std::span<TimeFrameIndex const> old_times,
        std::span<EntityId const> old_ids,
        std::span<TimeFrameIndex const> new_times,
        std::span<std::size_t const> surviving_source_indices,
        std::vector<EntityId> & out_carried_ids,
        std::vector<EntityId> & out_dropped_ids) {
    assert(old_times.size() == old_ids.size());
    std::size_t const n_old = old_ids.size();
    std::size_t const n_new = new_times.size();
    out_carried_ids.assign(n_new, EntityId{0});
    out_dropped_ids.clear();

    if (!surviving_source_indices.empty()) {
        if (surviving_source_indices.size() != n_new) {
            return false;
        }
        std::vector<std::uint8_t> survived(n_old, 0U);
        for (std::size_t dst = 0U; dst < n_new; ++dst) {
            std::size_t const src = surviving_source_indices[dst];
            if (src >= n_old || (dst > 0U && src <= surviving_source_indices[dst - 1U])) {
                return false;
            }
            survived[src] = 1U;
            out_carried_ids[dst] = old_ids[src];
        }
        for (std::size_t src = 0U; src < n_old; ++src) {
            if (survived[src] == 0U && old_ids[src].isValid()) {
                out_dropped_ids.push_back(old_ids[src]);
            }
        }
        return true;
    }

    if (n_new == 0U) {
        out_dropped_ids.reserve(n_old);
        for (EntityId const id: old_ids) {
            if (id.isValid()) {
                out_dropped_ids.push_back(id);
            }
        }
        return true;
    }

    // Fast path: 1:1 AffineBijection1To1 with identical timestamps
    if (n_new == n_old && std::ranges::equal(old_times, new_times)) {
        out_carried_ids.assign(old_ids.begin(), old_ids.end());
        return true;
    }

    // General (time_value, local_index) ordinal carry-forward
    std::unordered_map<TimeOrdinalKey, std::size_t, TimeOrdinalKeyHash> old_by_coord;
    old_by_coord.reserve(n_old);
    std::int64_t prev_t = 0;
    std::int32_t ord = 0;
    for (std::size_t i = 0U; i < n_old; ++i) {
        std::int64_t const curr_t = old_times[i].getValue();
        if (i == 0U || curr_t != prev_t) {
            prev_t = curr_t;
            ord = 0;
        } else {
            ++ord;
        }
        old_by_coord.emplace(TimeOrdinalKey{.time_value = curr_t, .local_index = ord}, i);
    }

    std::vector<std::uint8_t> survived(n_old, 0U);
    prev_t = 0;
    ord = 0;
    for (std::size_t dst = 0U; dst < n_new; ++dst) {
        std::int64_t const curr_t = new_times[dst].getValue();
        if (dst == 0U || curr_t != prev_t) {
            prev_t = curr_t;
            ord = 0;
        } else {
            ++ord;
        }
        auto const it = old_by_coord.find(TimeOrdinalKey{.time_value = curr_t, .local_index = ord});
        if (it != old_by_coord.end()) {
            survived[it->second] = 1U;
            out_carried_ids[dst] = old_ids[it->second];
        }
    }

    for (std::size_t src = 0U; src < n_old; ++src) {
        if (survived[src] == 0U && old_ids[src].isValid()) {
            out_dropped_ids.push_back(old_ids[src]);
        }
    }
    return true;
}

[[nodiscard]] ContainerWriteStatus mapRevisionStatus(RevisionApplyStatus s) noexcept {
    switch (s) {
        case RevisionApplyStatus::Applied:
            return ContainerWriteStatus::Success;
        case RevisionApplyStatus::TargetNotAlive:
            return ContainerWriteStatus::TargetNotFound;
        case RevisionApplyStatus::DataTypeMismatch:
            return ContainerWriteStatus::DataTypeMismatch;
        case RevisionApplyStatus::ProtectedManualOrigin:
            return ContainerWriteStatus::ProtectedManualOrigin;
    }
    return ContainerWriteStatus::InvalidInput;
}

[[nodiscard]] DM_DataType variantDmDataType(DataTypeVariant const & variant) {
    return std::visit(
            [](auto const & ptr) -> DM_DataType {
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, MediaData>) {
                    return ptr ? ptr->dmDataType() : DM_DataType::Video;
                } else {
                    return DataT::DataTraits::dm_data_type;
                }
            },
            variant);
}

}// namespace

namespace {

[[nodiscard]] std::optional<TimeFrameIndex> findDiscreteElementFrameInPayload(
        DataTypeVariant const & payload,
        EntityId element_id,
        std::shared_ptr<TimeFrame> * out_fallback_tf = nullptr) {
    return std::visit(
            [element_id, out_fallback_tf](auto const & ptr) -> std::optional<TimeFrameIndex> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData> ||
                              std::is_same_v<DataT, DigitalEventSeries>) {
                    if (out_fallback_tf != nullptr) {
                        *out_fallback_tf = ptr->getTimeFrame();
                    }
                    return ptr->findTimeByEntityId(element_id);
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (out_fallback_tf != nullptr) {
                        *out_fallback_tf = ptr->getTimeFrame();
                    }
                    return ptr->findStartTimeByEntityId(element_id);
                } else {
                    return std::nullopt;
                }
            },
            payload);
}

}// namespace

std::shared_ptr<TimeFrame> IPayloadProvider::getClock(VersionedEntityId clock_rev) const {
    auto tf = getClock(clock_rev.id);
    if (!tf) {
        return nullptr;
    }
    if (clock_rev.version != 0U && tf->version() != clock_rev.version) {
        return nullptr;
    }
    return tf;
}

std::optional<DiscreteElementLogicalCoord> IPayloadProvider::describeLiveElement(
        EntityId owner_container_id,
        EntityId element_id) const {
    if (!owner_container_id.isValid() || !element_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }
    return std::visit(
            [element_id](auto const & ptr) -> std::optional<DiscreteElementLogicalCoord> {
                if (!ptr) {
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::int32_t ordinal = 0;
                    for (EntityId const sib_id: ptr->getEntityIdsAtTime(*frame_opt)) {
                        if (sib_id == element_id) {
                            return DiscreteElementLogicalCoord{
                                    .storage_frame_index = *frame_opt,
                                    .local_index = ordinal};
                        }
                        ++ordinal;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    auto const frame_opt = ptr->findTimeByEntityId(element_id);
                    if (!frame_opt.has_value()) {
                        return std::nullopt;
                    }
                    return DiscreteElementLogicalCoord{
                            .storage_frame_index = *frame_opt,
                            .local_index = 0};
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    auto const iv_opt = ptr->findStoredIntervalByEntityId(element_id);
                    if (!iv_opt.has_value()) {
                        return std::nullopt;
                    }
                    std::size_t const n = ptr->size();
                    std::size_t lo = 0U;
                    std::size_t hi = n;
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredInterval(mid).start < iv_opt->start) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    for (std::size_t pos = lo;
                         pos < n && ptr->getStoredInterval(pos).start == iv_opt->start;
                         ++pos) {
                        if (ptr->getStoredEntityId(pos) == element_id) {
                            return DiscreteElementLogicalCoord{
                                    .storage_frame_index = iv_opt->start,
                                    .local_index = static_cast<std::int32_t>(pos - lo)};
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            *payload_opt);
}

EntityId IPayloadProvider::findLiveElementByCoord(
        EntityId owner_container_id,
        EntityKind expected_kind,
        TimeFrameIndex storage_frame_index,
        std::int32_t local_index) const {
    if (!owner_container_id.isValid() ||
        !isDiscreteElementEntityKind(expected_kind) ||
        local_index < 0) {
        return EntityId{0};
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return EntityId{0};
    }
    return std::visit(
            [expected_kind, storage_frame_index, local_index](auto const & ptr) -> EntityId {
                if (!ptr) {
                    return EntityId{0};
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    EntityKind constexpr kKind =
                            std::is_same_v<DataT, PointData>
                                    ? EntityKind::PointEntity
                                    : (std::is_same_v<DataT, LineData> ? EntityKind::LineEntity
                                                                       : EntityKind::MaskEntity);
                    if (expected_kind != kKind) {
                        return EntityId{0};
                    }
                    auto const ids_view = ptr->getEntityIdsAtTime(storage_frame_index);
                    auto const ord = static_cast<std::size_t>(local_index);
                    if (ord >= ids_view.size()) {
                        return EntityId{0};
                    }
                    return ids_view[ord];
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (expected_kind != EntityKind::EventEntity ||
                        local_index != 0 ||
                        ptr->storesRelativeTimes()) {
                        return EntityId{0};
                    }
                    std::size_t lo = 0U;
                    std::size_t hi = ptr->size();
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        TimeFrameIndex const mid_t = ptr->getStoredEvent(mid);
                        if (mid_t < storage_frame_index) {
                            lo = mid + 1U;
                        } else if (mid_t > storage_frame_index) {
                            hi = mid;
                        } else {
                            return ptr->getStoredEntityId(mid);
                        }
                    }
                    return EntityId{0};
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (expected_kind != EntityKind::IntervalEntity) {
                        return EntityId{0};
                    }
                    std::size_t const n = ptr->size();
                    std::size_t lo = 0U;
                    std::size_t hi = n;
                    while (lo < hi) {
                        std::size_t const mid = lo + (hi - lo) / 2U;
                        if (ptr->getStoredInterval(mid).start < storage_frame_index) {
                            lo = mid + 1U;
                        } else {
                            hi = mid;
                        }
                    }
                    std::size_t const pos = lo + static_cast<std::size_t>(local_index);
                    if (pos < n && ptr->getStoredInterval(pos).start == storage_frame_index) {
                        return ptr->getStoredEntityId(pos);
                    }
                    return EntityId{0};
                } else {
                    return EntityId{0};
                }
            },
            *payload_opt);
}

std::optional<TimeFrameIndex> IPayloadProvider::resolveEntityStorageFrameIndex(
        EntityId entity_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !entity_id.isValid()) {
        return std::nullopt;
    }
    auto const own = reg->findLiveOwnership(entity_id);
    if (!own.has_value() || isContainerLevelEntityKind(own->kind)) {
        return std::nullopt;
    }
    if (own->kind == EntityKind::TimeEntity) {
        if (auto const loc = reg->findLiveTimeEntity(entity_id)) {
            return loc->frame_index;
        }
        return std::nullopt;
    }
    if (!own->owner_container_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(own->owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }
    return findDiscreteElementFrameInPayload(*payload_opt, entity_id);
}

void IPayloadProvider::resolveContainerElementFrameIndices(
        EntityId owner_container_id,
        std::span<EntityId const> entity_ids,
        std::span<std::optional<TimeFrameIndex>> out_frames) const {
    assert(entity_ids.size() == out_frames.size());
    std::ranges::fill(out_frames, std::nullopt);
    if (!owner_container_id.isValid() || entity_ids.empty()) {
        return;
    }
    auto const payload_opt = getLatestPayload(owner_container_id);
    if (!payload_opt.has_value()) {
        return;
    }
    std::visit(
            [entity_ids, out_frames](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData> ||
                              std::is_same_v<DataT, DigitalEventSeries>) {
                    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
                        out_frames[i] = ptr->findTimeByEntityId(entity_ids[i]);
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
                        out_frames[i] = ptr->findStartTimeByEntityId(entity_ids[i]);
                    }
                }
            },
            *payload_opt);
}

void IPayloadProvider::resolveEntityStorageFrameIndices(
        std::span<EntityId const> entity_ids,
        std::span<TimeFrameIndex> out_frames,
        TimeFrameIndex unresolved_sentinel) const {
    assert(entity_ids.size() == out_frames.size());
    std::ranges::fill(out_frames, unresolved_sentinel);
    if (entity_ids.empty()) {
        return;
    }

    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr) {
        return;
    }

    std::vector<ResolvedEntityRouting> routing(entity_ids.size());
    reg->resolveBatchRouting(entity_ids, routing);

    EntityId cached_cid{0};
    std::optional<DataTypeVariant> cached_payload;
    std::unordered_map<EntityId, std::optional<DataTypeVariant>> multi_owner_cache;

    auto get_cached_payload = [&](EntityId cid) -> std::optional<DataTypeVariant> const & {
        if (cid == cached_cid) {
            return cached_payload;
        }
        if (!cached_cid.isValid()) {
            cached_cid = cid;
            cached_payload = getLatestPayload(cid);
            return cached_payload;
        }
        auto const [it, inserted] = multi_owner_cache.try_emplace(cid, std::nullopt);
        if (inserted) {
            it->second = getLatestPayload(cid);
        }
        return it->second;
    };

    for (std::size_t i = 0U; i < entity_ids.size(); ++i) {
        ResolvedEntityRouting const & r = routing[i];
        if (!r.alive || isContainerLevelEntityKind(r.kind)) {
            continue;
        }
        if (r.kind == EntityKind::TimeEntity) {
            if (r.time_entity_frame.getValue() >= 0) {
                out_frames[i] = r.time_entity_frame;
            }
            continue;
        }
        if (!r.owner_container_id.isValid()) {
            continue;
        }
        auto const & pay_opt = get_cached_payload(r.owner_container_id);
        if (!pay_opt.has_value()) {
            continue;
        }
        if (auto const frame_opt = findDiscreteElementFrameInPayload(*pay_opt, entity_ids[i]);
            frame_opt.has_value() && frame_opt->getValue() >= 0) {
            out_frames[i] = *frame_opt;
        }
    }
}

std::optional<ClockTicks> IPayloadProvider::resolveEntityClockTicks(EntityId entity_id) const {
    EntityRegistry const * reg = entityRegistry();
    if (reg == nullptr || !entity_id.isValid()) {
        return std::nullopt;
    }
    auto const own = reg->findLiveOwnership(entity_id);
    if (!own.has_value() || isContainerLevelEntityKind(own->kind)) {
        return std::nullopt;
    }

    if (own->kind == EntityKind::TimeEntity) {
        auto const loc = reg->findLiveTimeEntity(entity_id);
        if (!loc.has_value() || !loc->clock_entity_id.isValid()) {
            return std::nullopt;
        }
        auto const tf = getClock(loc->clock_entity_id);
        if (!tf) {
            return std::nullopt;
        }
        std::int64_t const idx = loc->frame_index.getValue();
        if (idx < 0 || idx >= static_cast<std::int64_t>(tf->getTotalFrameCount())) {
            return std::nullopt;
        }
        return tf->getTimeAtIndex(loc->frame_index);
    }

    if (!own->owner_container_id.isValid()) {
        return std::nullopt;
    }
    auto const payload_opt = getLatestPayload(own->owner_container_id);
    if (!payload_opt.has_value()) {
        return std::nullopt;
    }

    if (auto const * ev_ptr = std::get_if<std::shared_ptr<DigitalEventSeries>>(&(*payload_opt));
        ev_ptr != nullptr && *ev_ptr != nullptr && (*ev_ptr)->storesRelativeTimes()) {
        return (*ev_ptr)->getEventByEntityId(entity_id);
    }

    std::shared_ptr<TimeFrame> fallback_tf;
    auto const frame_opt =
            findDiscreteElementFrameInPayload(*payload_opt, entity_id, &fallback_tf);
    if (!frame_opt.has_value()) {
        return std::nullopt;
    }

    auto const tf = own->clock_entity_id.isValid() ? getClock(own->clock_entity_id) : fallback_tf;
    if (!tf) {
        return std::nullopt;
    }
    std::int64_t const idx = frame_opt->getValue();
    if (idx < 0 || idx >= static_cast<std::int64_t>(tf->getTotalFrameCount())) {
        return std::nullopt;
    }
    return tf->getTimeAtIndex(*frame_opt);
}

DataManager::DataManager()
    : _entity_registry(std::make_shared<EntityRegistry>()) {
    _createDefaultSessionEntities();
    _output_path = std::filesystem::current_path().string();

    _table_registry = std::make_unique<TableRegistry>(*this);

    _entity_catalog_observer_id = _entity_registry->catalogObservers().addObserver(
            [this]() { _notifyObservers(); },
            "DataManagerEntityCatalogForwarder");

    _entity_group_manager = std::make_unique<EntityGroupManager>();
    _lineage_registry = std::make_unique<Neuralyzer::Entity::Lineage::LineageRegistry>();

    static bool loaders_registered = false;
    if (!loaders_registered) {
        registerAllLoaders();
        loaders_registered = true;
    }
}

DataManager::~DataManager() {
    if (_entity_registry && _entity_catalog_observer_id != -1) {
        _entity_registry->catalogObservers().removeObserver(_entity_catalog_observer_id);
        _entity_catalog_observer_id = -1;
    }

    // Release DataManager's references to hosted DataObjects and TimeFrames before
    // _entity_registry drops; external shared_ptr handles hold only weak_ptr<EntityRegistry>.
    _data_by_id.clear();
    _times_by_id.clear();
}

void DataManager::_createDefaultSessionEntities() {
    if (!_entity_registry) {
        return;
    }

    auto default_tf = std::make_shared<TimeFrame>();
    EntityId const time_clock_id = _entity_registry->registerTimeFrame(
            "time",
            ContainerOrigin::ManualInMemory,
            NotifyObservers::No,
            default_tf->version());
    std::uint32_t const synced_tf_ver = _entity_registry->editVersion(time_clock_id);
    default_tf->bindContainerIdentity(
            _entity_registry,
            time_clock_id,
            synced_tf_ver,
            &syncTimeFrameVersionCallback);
    _times_by_id[time_clock_id] = default_tf;

    auto default_media = std::make_shared<EmptyMediaData>();
    default_media->setTimeFrame(default_tf);
    EntityId const media_cid = _entity_registry->registerContainer(
            "media",
            default_media->dmDataType(),
            time_clock_id,
            NotifyObservers::No,
            default_media->version(),
            ContainerOrigin::ManualInMemory);
    std::uint32_t const synced_media_ver = _entity_registry->editVersion(media_cid);
    default_media->bindContainerIdentity(_entity_registry, media_cid, synced_media_ver);
    _data_by_id[media_cid] = std::move(default_media);
}

std::string DataManager::_containerKeyName(EntityId container_id) const {
    if (!_entity_registry || !container_id.isValid()) {
        return {};
    }
    return _entity_registry->containerName(container_id);
}

void DataManager::_retireContainerInRegistry(DataTypeVariant const & variant) {
    if (!_entity_registry) {
        return;
    }

    std::visit(
            [this](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                EntityId const cid = ptr->containerId();
                if (!cid.isValid()) {
                    return;
                }

                std::vector<EntityId> ids_to_retire;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (ptr->isStorageContiguous() && !ptr->isLazy()) {
                        auto const & cache = ptr->getStorageCache();
                        if (cache.isValid()) {
                            ids_to_retire.reserve(cache.cache_size + 1U);
                            for (std::size_t i = 0; i < cache.cache_size; ++i) {
                                EntityId const eid = cache.getEntityId(i);
                                if (eid.isValid()) {
                                    ids_to_retire.push_back(eid);
                                }
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (!ptr->isView() && !ptr->isLazy() && !ptr->storesRelativeTimes()) {
                        ids_to_retire.reserve(ptr->size() + 1U);
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (eid.isValid()) {
                                ids_to_retire.push_back(eid);
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (!ptr->isView() && !ptr->isLazy()) {
                        ids_to_retire.reserve(ptr->size() + 1U);
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (eid.isValid()) {
                                ids_to_retire.push_back(eid);
                            }
                        }
                    }
                }

                ids_to_retire.push_back(cid);
                _entity_registry->markDeletedBatch(ids_to_retire, NotifyObservers::No);
                ptr->bindContainerIdentity(nullptr, EntityId{0});
            },
            variant);
}

void DataManager::reset() {
    commands::warnIfOutsideCommand("reset");
    std::cout << "DataManager: Resetting to initial state..." << std::endl;

    for (auto const & [_, variant]: _data_by_id) {
        std::visit(
                [](auto const & ptr) {
                    if (ptr) {
                        ptr->bindContainerIdentity(nullptr, EntityId{0});
                    }
                },
                variant);
    }
    for (auto const & [_, tf]: _times_by_id) {
        if (tf) {
            tf->bindContainerIdentity({}, EntityId{0});
        }
    }

    _data_by_id.clear();
    _times_by_id.clear();

    if (_entity_registry) {
        _entity_registry->clear();
    }
    if (_entity_group_manager) {
        _entity_group_manager->clear();
    }
    if (_lineage_registry) {
        _lineage_registry->clear();
    }

    _createDefaultSessionEntities();
    _notifyObservers();

    std::cout << "DataManager: Reset complete. Default 'time' frame and 'media' data restored." << std::endl;
}

bool DataManager::setTime(
        TimeKey const & key,
        std::shared_ptr<TimeFrame> timeframe,
        bool overwrite,
        ContainerOrigin origin) {
    if (!timeframe) {
        std::cerr << "Error: Cannot register a nullptr TimeFrame for key: " << key << std::endl;
        return false;
    }

    EntityId const existing_clock_id = resolveTimeKey(key);
    bool const existed = existing_clock_id.isValid();
    if (existed && !overwrite) {
        std::cerr << "Error: Time key already exists in DataManager: " << key << std::endl;
        return false;
    }

    bool same_ptr = false;
    if (existed) {
        auto const old_it = _times_by_id.find(existing_clock_id);
        same_ptr = (old_it != _times_by_id.end() && old_it->second == timeframe);
        if (!same_ptr && old_it != _times_by_id.end() && old_it->second) {
            old_it->second->bindContainerIdentity({}, EntityId{0});
        }
    }

    EntityId clock_id{0};
    if (_entity_registry) {
        clock_id = _entity_registry->registerTimeFrame(
                key.str(),
                origin,
                NotifyObservers::No,
                timeframe->version());
        _entity_registry->setContainerOrigin(clock_id, origin, NotifyObservers::No);
        if (existed && !same_ptr) {
            _entity_registry->bumpVersion(clock_id);
        }
        std::uint32_t const synced_ver = _entity_registry->editVersion(clock_id);
        timeframe->bindContainerIdentity(
                _entity_registry,
                clock_id,
                synced_ver,
                &syncTimeFrameVersionCallback);
    }

    _times_by_id[clock_id] = std::move(timeframe);

    if (_entity_registry && clock_id.isValid()) {
        auto const & new_tf = _times_by_id[clock_id];
        for (auto const & [cid, data]: _data_by_id) {
            auto const meta = _entity_registry->containerMeta(cid);
            if (!meta.has_value()) {
                continue;
            }
            bool const matches_clock =
                    (meta->clock_entity_id == clock_id) ||
                    (meta->clock_entity_id.isValid() &&
                     _entity_registry->containerName(meta->clock_entity_id) == key.str());
            if (matches_clock) {
                std::visit(
                        [this, &new_tf, clock_id](auto const & x) {
                            if (!x) {
                                return;
                            }
                            x->setTimeFrame(new_tf);
                            if (x->containerId().isValid() &&
                                !x->containerIdentity().owns_detached_preview_slot) {
                                _entity_registry->setContainerClock(x->containerId(), clock_id);
                            }
                        },
                        data);
            }
        }
    }

    _notifyObservers();
    return true;
}

std::shared_ptr<TimeFrame> DataManager::getTime() const {
    return getTime(TimeKey("time"));
}

std::shared_ptr<TimeFrame> DataManager::getTime(TimeKey const & key) const {
    return getTime(resolveTimeKey(key));
}

std::shared_ptr<TimeFrame> DataManager::getTime(EntityId clock_id) const {
    if (!clock_id.isValid()) {
        return nullptr;
    }
    auto const it = _times_by_id.find(clock_id);
    return it != _times_by_id.end() ? it->second : nullptr;
}

bool DataManager::hasTime(EntityId clock_id) const noexcept {
    return clock_id.isValid() && _times_by_id.contains(clock_id);
}

bool DataManager::hasTime(TimeKey const & key) const {
    return resolveTimeKey(key).isValid();
}

EntityId DataManager::resolveTimeKey(TimeKey const & key) const {
    if (!_entity_registry || key.empty()) {
        return EntityId{0};
    }
    EntityId const clock_id = _entity_registry->findTimeFrameByKey(key.str());
    return (clock_id.isValid() && _times_by_id.contains(clock_id)) ? clock_id : EntityId{0};
}

bool DataManager::removeTime(TimeKey const & key) {
    EntityId const clock_id = resolveTimeKey(key);
    if (!clock_id.isValid()) {
        std::cerr << "Error: could not find time key in DataManager: " << key << std::endl;
        return false;
    }
    return removeTime(clock_id);
}

bool DataManager::removeTime(EntityId clock_id) {
    auto const it = _times_by_id.find(clock_id);
    if (it == _times_by_id.end()) {
        return false;
    }
    if (it->second) {
        if (_entity_registry && clock_id.isValid()) {
            _entity_registry->markDeleted(clock_id, NotifyObservers::No);
        }
        it->second->bindContainerIdentity({}, EntityId{0});
    }
    _times_by_id.erase(it);
    return true;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
bool DataManager::setTimeKey(EntityId container_id, EntityId clock_id) {
    auto const data_it = _data_by_id.find(container_id);
    if (data_it == _data_by_id.end()) {
        return false;
    }
    auto const time_it = _times_by_id.find(clock_id);
    if (time_it == _times_by_id.end()) {
        return false;
    }

    EntityId const prev_clock_id = getClockId(container_id);
    bool const clock_changed = (prev_clock_id != clock_id);

    std::visit(
            [this, &time_it, container_id, clock_id, clock_changed](auto const & x) {
                if (!x) {
                    return;
                }
                x->setTimeFrame(time_it->second);
                if (_entity_registry && !x->containerIdentity().owns_detached_preview_slot) {
                    _entity_registry->setContainerClock(container_id, clock_id);
                    if (clock_changed) {
                        _entity_registry->bumpVersion(container_id);
                        x->bindContainerIdentity(
                                _entity_registry,
                                container_id,
                                _entity_registry->editVersion(container_id));
                    }
                }
                if (clock_changed) {
                    x->notifyObservers();
                }
            },
            data_it->second);

    if (clock_changed) {
        _notifyObservers();
    }
    return true;
}

bool DataManager::setTimeKey(std::string const & data_key, TimeKey const & time_key) {
    EntityId const cid = resolveDataKey(data_key);
    if (!cid.isValid()) {
        std::cerr << "Error: Data key not found in DataManager: " << data_key << std::endl;
        return false;
    }

    EntityId const clock_id = resolveTimeKey(time_key);
    if (!clock_id.isValid()) {
        std::cerr << "Error: Time key not found in DataManager: " << time_key << std::endl;
        return false;
    }

    return setTimeKey(cid, clock_id);
}

EntityId DataManager::getClockId(EntityId container_id) const {
    if (!_entity_registry || !hasData(container_id)) {
        return EntityId{0};
    }
    auto const meta = _entity_registry->containerMeta(container_id);
    return meta.has_value() ? meta->clock_entity_id : EntityId{0};
}

TimeKey DataManager::getTimeKey(EntityId container_id) const {
    EntityId const clock_id = getClockId(container_id);
    if (!clock_id.isValid() || !_entity_registry) {
        return TimeKey("");
    }
    return TimeKey(_entity_registry->containerName(clock_id));
}

TimeKey DataManager::getTimeKey(std::string const & data_key) const {
    EntityId const cid = resolveDataKey(data_key);
    if (!cid.isValid()) {
        std::cerr << "Error: Data key not found in DataManager: " << data_key << std::endl;
        return TimeKey("");
    }

    TimeKey tk = getTimeKey(cid);
    if (tk.empty()) {
        std::cerr << "Error: Data key " << data_key
                  << " exists, but not assigned to a TimeFrame" << std::endl;
        return TimeKey("");
    }

    return tk;
}

std::vector<EntityId> DataManager::getTimeFrameIds() const {
    std::vector<EntityId> ids;
    if (!_entity_registry) {
        return ids;
    }
    auto const live = _entity_registry->liveTimeFrames();
    ids.reserve(live.size());
    for (EntityId const clock_id: live) {
        if (_times_by_id.contains(clock_id)) {
            ids.push_back(clock_id);
        }
    }
    return ids;
}

std::vector<TimeKey> DataManager::getTimeFrameKeys() {
    std::vector<TimeKey> keys;
    if (!_entity_registry) {
        return keys;
    }
    auto const ids = getTimeFrameIds();
    keys.reserve(ids.size());
    for (EntityId const clock_id: ids) {
        std::string name = _entity_registry->containerName(clock_id);
        if (!name.empty()) {
            keys.emplace_back(std::move(name));
        }
    }
    return keys;
}

int DataManager::addCallbackToData(EntityId container_id, ObserverCallback callback) {
    auto const it = _data_by_id.find(container_id);
    if (it == _data_by_id.end()) {
        return -1;
    }
    return std::visit(
            [&callback](auto const & x) -> int { return x ? x->addObserver(callback) : -1; },
            it->second);
}

int DataManager::addCallbackToData(std::string const & key, ObserverCallback callback) {
    return addCallbackToData(resolveDataKey(key), std::move(callback));
}

bool DataManager::removeCallbackFromData(EntityId container_id, int callback_id) {
    auto const it = _data_by_id.find(container_id);
    if (it == _data_by_id.end()) {
        return false;
    }
    std::visit(
            [callback_id](auto const & x) {
                if (x) {
                    x->removeObserver(callback_id);
                }
            },
            it->second);
    return true;
}

bool DataManager::removeCallbackFromData(std::string const & key, int callback_id) {
    return removeCallbackFromData(resolveDataKey(key), callback_id);
}

int DataManager::addObserver(ObserverCallback callback, std::string name) {
    return _manager_observers.addObserver(std::move(callback), std::move(name));
}

void DataManager::removeObserver(int callback_id) {
    _manager_observers.removeObserver(callback_id);
}

void DataManager::_notifyObservers() {
    _manager_observers.notifyObservers();
}

void DataManager::_removeLineageForKey(std::string const & key) {
    if (_lineage_registry) {
        _lineage_registry->removeLineage(key);
    }
}

TableRegistry * DataManager::getTableRegistry() {
    return _table_registry.get();
}

TableRegistry const * DataManager::getTableRegistry() const {
    return _table_registry.get();
}

int DataManager::addTableObserver(TableObserver callback) {
    if (!callback) {
        return -1;
    }
    int const id = _next_table_observer_id++;
    _table_observers[id] = std::move(callback);
    return id;
}

bool DataManager::removeTableObserver(int callback_id) {
    return _table_observers.erase(callback_id) > 0;
}

void DataManager::notifyTableObservers(TableEvent const & ev) {
    for (auto const & [id, cb]: _table_observers) {
        (void) id;
        cb(ev);
    }
}

void DataManager_NotifyTableObservers(DataManager & dm, TableEvent const & ev) {
    dm.notifyTableObservers(ev);
}

bool DataManager::hasData(EntityId container_id) const noexcept {
    return container_id.isValid() && _data_by_id.contains(container_id);
}

bool DataManager::hasData(std::string_view key) const {
    return resolveDataKey(key).isValid();
}

EntityId DataManager::resolveDataKey(std::string_view key) const {
    if (!_entity_registry || key.empty()) {
        return EntityId{0};
    }
    EntityId const cid = _entity_registry->findContainerByKey(key);
    return (cid.isValid() && _data_by_id.contains(cid)) ? cid : EntityId{0};
}

std::vector<EntityId> DataManager::getAllContainerIds() const {
    std::vector<EntityId> ids;
    if (!_entity_registry) {
        return ids;
    }
    auto const live = _entity_registry->liveContainers();
    ids.reserve(live.size());
    for (EntityId const cid: live) {
        if (_data_by_id.contains(cid)) {
            ids.push_back(cid);
        }
    }
    return ids;
}

std::vector<std::string> DataManager::getAllKeys() const {
    std::vector<std::string> keys;
    if (!_entity_registry) {
        return keys;
    }
    auto const ids = getAllContainerIds();
    keys.reserve(ids.size());
    for (EntityId const cid: ids) {
        std::string name = _entity_registry->containerName(cid);
        if (!name.empty()) {
            keys.push_back(std::move(name));
        }
    }
    return keys;
}

std::optional<DataTypeVariant> DataManager::getDataVariant(EntityId container_id) const {
    if (!container_id.isValid()) {
        return std::nullopt;
    }
    auto const it = _data_by_id.find(container_id);
    return it != _data_by_id.end() ? std::optional<DataTypeVariant>{it->second} : std::nullopt;
}

std::optional<DataTypeVariant> DataManager::getDataVariant(std::string const & key) const {
    return getDataVariant(resolveDataKey(key));
}

std::optional<DataTypeVariant> DataManager::getPayload(VersionedEntityId id) const {
    if (!id.id.isValid()) {
        return std::nullopt;
    }
    auto const it = _data_by_id.find(id.id);
    if (it == _data_by_id.end()) {
        return std::nullopt;
    }
    if (id.version == 0U) {
        return it->second;
    }
    std::uint32_t const cur_ver = std::visit(
            [](auto const & ptr) -> std::uint32_t { return ptr ? ptr->version() : 0U; },
            it->second);
    return (cur_ver == id.version) ? std::optional<DataTypeVariant>{it->second} : std::nullopt;
}

std::shared_ptr<TimeFrame> DataManager::getClock(EntityId clock_id) const {
    return getTime(clock_id);
}

DM_DataType DataManager::getType(EntityId container_id) const {
    if (!container_id.isValid()) {
        return DM_DataType::Unknown;
    }
    auto const it = _data_by_id.find(container_id);
    if (it == _data_by_id.end()) {
        return DM_DataType::Unknown;
    }
    return variantDmDataType(it->second);
}

DM_DataType DataManager::getType(std::string const & key) const {
    return getType(resolveDataKey(key));
}

ContainerWriteResult DataManager::_reviseHostedContainerInPlace(
        EntityId container_id,
        DataTypeVariant revised_data,
        EntityId override_clock_id,
        ContainerWriteOptions const & options) {
    if (!_entity_registry || !container_id.isValid()) {
        return {.status = ContainerWriteStatus::TargetNotFound};
    }

    auto const existing_it = _data_by_id.find(container_id);
    if (existing_it == _data_by_id.end()) {
        return {.status = ContainerWriteStatus::TargetNotFound};
    }

    bool const incoming_null = std::visit(
            [](auto const & ptr) -> bool { return !static_cast<bool>(ptr); }, revised_data);
    if (incoming_null) {
        return {.status = ContainerWriteStatus::InvalidInput};
    }

    if (revised_data.index() != existing_it->second.index()) {
        return {.status = ContainerWriteStatus::DataTypeMismatch,
                .container_id = container_id,
                .version = _entity_registry->editVersion(container_id)};
    }

    for (auto const & [other_cid, other_variant]: _data_by_id) {
        if (other_cid == container_id) {
            continue;
        }
        bool const duplicate = std::visit(
                [&revised_data](auto const & other_ptr) -> bool {
                    using PtrT = std::decay_t<decltype(other_ptr)>;
                    if (auto const * in_ptr = std::get_if<PtrT>(&revised_data)) {
                        return other_ptr == *in_ptr;
                    }
                    return false;
                },
                other_variant);
        if (duplicate) {
            return {.status = ContainerWriteStatus::DuplicateObjectPointer,
                    .container_id = other_cid};
        }
    }

    EntityId const target_clock_id =
            override_clock_id.isValid() ? override_clock_id : getClockId(container_id);
    if (target_clock_id.isValid() && !_times_by_id.contains(target_clock_id)) {
        return {.status = ContainerWriteStatus::ClockNotFound, .container_id = container_id};
    }
    std::shared_ptr<TimeFrame> const target_tf =
            target_clock_id.isValid() ? _times_by_id.at(target_clock_id) : nullptr;

    ContainerWriteResult write_res{};
    bool applied_ok = false;
    std::shared_ptr<ObserverData> replaced_observer_target;

    std::visit(
            [&](auto & new_ptr) {
                using DataT = std::decay_t<decltype(*new_ptr)>;
                auto & old_ptr = std::get<std::shared_ptr<DataT>>(existing_it->second);
                if (new_ptr != old_ptr) {
                    replaced_observer_target = std::static_pointer_cast<ObserverData>(old_ptr);
                }

                DM_DataType expected_dt = DM_DataType::Unknown;
                if constexpr (std::is_same_v<DataT, MediaData>) {
                    expected_dt = new_ptr->dmDataType();
                } else {
                    expected_dt = DataT::DataTraits::dm_data_type;
                }

                if (new_ptr == old_ptr) {
                    RevisionApplyResult const rev = _entity_registry->applyContainerRevision(
                            container_id,
                            expected_dt,
                            target_clock_id,
                            options.allow_destructive_manual_overwrite,
                            false,
                            EntityKind::ContainerEntity,
                            {},
                            {});
                    write_res.status = mapRevisionStatus(rev.status);
                    write_res.container_id = container_id;
                    write_res.version = rev.new_version;
                    if (rev.status != RevisionApplyStatus::Applied) {
                        return;
                    }
                    old_ptr->bindContainerIdentity(
                            _entity_registry, container_id, rev.new_version);
                    if (target_tf) {
                        old_ptr->setTimeFrame(target_tf);
                    }
                    applied_ok = true;
                    return;
                }

                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (!new_ptr->isStorageContiguous() || new_ptr->isLazy()) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }
                    EntityKind constexpr kElemKind =
                            std::is_same_v<DataT, PointData>
                                    ? EntityKind::PointEntity
                                    : (std::is_same_v<DataT, LineData> ? EntityKind::LineEntity
                                                                       : EntityKind::MaskEntity);
                    auto const old_times = old_ptr->owningGroupedTimesSpan();
                    auto const old_ids = old_ptr->owningEntityIdsSpan();
                    auto const new_times = new_ptr->owningGroupedTimesSpan();

                    std::vector<EntityId> carried_ids;
                    std::vector<EntityId> dropped_ids;
                    if (!computeMode2ElementCarryForward(
                                old_times,
                                old_ids,
                                new_times,
                                options.surviving_source_indices,
                                carried_ids,
                                dropped_ids)) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }

                    RevisionApplyResult const rev = _entity_registry->applyContainerRevision(
                            container_id,
                            expected_dt,
                            target_clock_id,
                            options.allow_destructive_manual_overwrite,
                            true,
                            kElemKind,
                            dropped_ids,
                            carried_ids);
                    write_res.status = mapRevisionStatus(rev.status);
                    write_res.container_id = container_id;
                    write_res.version = rev.new_version;
                    if (rev.status != RevisionApplyStatus::Applied) {
                        return;
                    }
                    new_ptr->assignRevisionEntityIds(
                            _entity_registry, container_id, rev.new_version, carried_ids);
                    old_ptr->bindContainerIdentity(nullptr, EntityId{0});
                    if (target_tf) {
                        new_ptr->setTimeFrame(target_tf);
                    }
                    applied_ok = true;
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (new_ptr->isView() || new_ptr->isLazy() || new_ptr->storesRelativeTimes()) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }
                    std::vector<TimeFrameIndex> old_times;
                    std::vector<EntityId> old_ids;
                    if (!old_ptr->isView() && !old_ptr->isLazy() &&
                        !old_ptr->storesRelativeTimes()) {
                        old_times.reserve(old_ptr->size());
                        old_ids.reserve(old_ptr->size());
                        for (std::size_t i = 0U; i < old_ptr->size(); ++i) {
                            old_times.push_back(old_ptr->getStoredEvent(i));
                            old_ids.push_back(old_ptr->getStoredEntityId(i));
                        }
                    }
                    std::vector<TimeFrameIndex> new_times;
                    new_times.reserve(new_ptr->size());
                    for (std::size_t i = 0U; i < new_ptr->size(); ++i) {
                        new_times.push_back(new_ptr->getStoredEvent(i));
                    }

                    std::vector<EntityId> carried_ids;
                    std::vector<EntityId> dropped_ids;
                    if (!computeMode2ElementCarryForward(
                                old_times,
                                old_ids,
                                new_times,
                                options.surviving_source_indices,
                                carried_ids,
                                dropped_ids)) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }

                    RevisionApplyResult const rev = _entity_registry->applyContainerRevision(
                            container_id,
                            expected_dt,
                            target_clock_id,
                            options.allow_destructive_manual_overwrite,
                            true,
                            EntityKind::EventEntity,
                            dropped_ids,
                            carried_ids);
                    write_res.status = mapRevisionStatus(rev.status);
                    write_res.container_id = container_id;
                    write_res.version = rev.new_version;
                    if (rev.status != RevisionApplyStatus::Applied) {
                        return;
                    }
                    new_ptr->assignRevisionEntityIds(
                            _entity_registry,
                            container_id,
                            rev.new_version,
                            std::move(carried_ids));
                    old_ptr->bindContainerIdentity(nullptr, EntityId{0});
                    if (target_tf) {
                        new_ptr->setTimeFrame(target_tf);
                    }
                    applied_ok = true;
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (new_ptr->isView() || new_ptr->isLazy()) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }
                    std::vector<TimeFrameIndex> old_times;
                    std::vector<EntityId> old_ids;
                    if (!old_ptr->isView() && !old_ptr->isLazy()) {
                        old_times.reserve(old_ptr->size());
                        old_ids.reserve(old_ptr->size());
                        for (std::size_t i = 0U; i < old_ptr->size(); ++i) {
                            old_times.push_back(old_ptr->getStoredInterval(i).start);
                            old_ids.push_back(old_ptr->getStoredEntityId(i));
                        }
                    }
                    std::vector<TimeFrameIndex> new_times;
                    new_times.reserve(new_ptr->size());
                    for (std::size_t i = 0U; i < new_ptr->size(); ++i) {
                        new_times.push_back(new_ptr->getStoredInterval(i).start);
                    }

                    std::vector<EntityId> carried_ids;
                    std::vector<EntityId> dropped_ids;
                    if (!computeMode2ElementCarryForward(
                                old_times,
                                old_ids,
                                new_times,
                                options.surviving_source_indices,
                                carried_ids,
                                dropped_ids)) {
                        write_res.status = ContainerWriteStatus::InvalidInput;
                        return;
                    }

                    RevisionApplyResult const rev = _entity_registry->applyContainerRevision(
                            container_id,
                            expected_dt,
                            target_clock_id,
                            options.allow_destructive_manual_overwrite,
                            true,
                            EntityKind::IntervalEntity,
                            dropped_ids,
                            carried_ids);
                    write_res.status = mapRevisionStatus(rev.status);
                    write_res.container_id = container_id;
                    write_res.version = rev.new_version;
                    if (rev.status != RevisionApplyStatus::Applied) {
                        return;
                    }
                    new_ptr->assignRevisionEntityIds(
                            _entity_registry,
                            container_id,
                            rev.new_version,
                            std::move(carried_ids));
                    old_ptr->bindContainerIdentity(nullptr, EntityId{0});
                    if (target_tf) {
                        new_ptr->setTimeFrame(target_tf);
                    }
                    applied_ok = true;
                } else {
                    RevisionApplyResult const rev = _entity_registry->applyContainerRevision(
                            container_id,
                            expected_dt,
                            target_clock_id,
                            options.allow_destructive_manual_overwrite,
                            false,
                            EntityKind::ContainerEntity,
                            {},
                            {});
                    write_res.status = mapRevisionStatus(rev.status);
                    write_res.container_id = container_id;
                    write_res.version = rev.new_version;
                    if (rev.status != RevisionApplyStatus::Applied) {
                        return;
                    }
                    old_ptr->bindContainerIdentity(nullptr, EntityId{0});
                    new_ptr->bindContainerIdentity(
                            _entity_registry, container_id, rev.new_version);
                    if (target_tf) {
                        new_ptr->setTimeFrame(target_tf);
                    }
                    applied_ok = true;
                }
            },
            revised_data);

    if (applied_ok) {
        existing_it->second = std::move(revised_data);
        if (replaced_observer_target) {
            replaced_observer_target->notifyObservers();
        }
        _notifyObservers();
    }
    return write_res;
}

ContainerWriteResult DataManager::reviseDataInPlace(
        EntityId container_id,
        DataTypeVariant revised_data,
        ContainerWriteOptions const & options) {
    commands::warnIfOutsideCommand("reviseDataInPlace");
    return _reviseHostedContainerInPlace(
            container_id, std::move(revised_data), EntityId{0}, options);
}

ContainerWriteResult DataManager::writeData(
        std::string const & key,
        DataTypeVariant data,
        TimeKey const & time_key,
        ContainerWriteOptions const & options) {
    commands::warnIfOutsideCommand("setData");
    if (!_entity_registry || key.empty()) {
        return {.status = ContainerWriteStatus::InvalidInput};
    }

    bool const incoming_null = std::visit(
            [](auto const & ptr) -> bool { return !static_cast<bool>(ptr); }, data);
    if (incoming_null) {
        return {.status = ContainerWriteStatus::InvalidInput};
    }

    if (options.mode == ContainerWriteMode::InPlaceRevision) {
        EntityId const clock_id = resolveTimeKey(time_key);
        if (!clock_id.isValid()) {
            std::cerr << "Error: Time key not found in DataManager: " << time_key << std::endl;
            return {.status = ContainerWriteStatus::ClockNotFound};
        }
        EntityId const target_cid = resolveDataKey(key);
        if (!target_cid.isValid()) {
            return {.status = ContainerWriteStatus::TargetNotFound};
        }
        return _reviseHostedContainerInPlace(target_cid, std::move(data), clock_id, options);
    }

    for (auto const & [existing_cid, existing_variant]: _data_by_id) {
        bool const found = std::visit(
                [&data](auto const & existing_ptr) -> bool {
                    using PtrT = std::decay_t<decltype(existing_ptr)>;
                    if (auto const * incoming_ptr = std::get_if<PtrT>(&data)) {
                        return existing_ptr == *incoming_ptr;
                    }
                    return false;
                },
                existing_variant);

        if (found) {
            std::uint32_t const existing_ver = std::visit(
                    [](auto const & ptr) -> std::uint32_t { return ptr ? ptr->version() : 0U; },
                    existing_variant);
            std::cerr << "Data with key '" << _containerKeyName(existing_cid)
                      << "' already exists; not setting duplicate under key '" << key << "'."
                      << std::endl;
            return {.status = ContainerWriteStatus::DuplicateObjectPointer,
                    .container_id = existing_cid,
                    .version = existing_ver};
        }
    }

    FreshContainerBindRequest const bind_request{
            .data_key = key,
            .time_key = time_key.str(),
            .origin = options.origin,
            .is_clock_resident = &isClockHostedCallback,
            .is_container_resident = &isContainerHostedCallback,
            .host_ctx = this};

    auto try_register_once = [&]() -> FreshContainerBindResult {
        return std::visit(
                [&](auto & ptr) -> FreshContainerBindResult {
                    using DataT = std::decay_t<decltype(*ptr)>;
                    if constexpr (std::is_same_v<DataT, PointData> ||
                                  std::is_same_v<DataT, LineData> ||
                                  std::is_same_v<DataT, MaskData> ||
                                  std::is_same_v<DataT, DigitalEventSeries> ||
                                  std::is_same_v<DataT, DigitalIntervalSeries>) {
                        return ptr->tryBindFreshContainer(_entity_registry, bind_request);
                    } else {
                        DM_DataType expected_dt = DM_DataType::Unknown;
                        if constexpr (std::is_same_v<DataT, MediaData>) {
                            expected_dt = ptr->dmDataType();
                        } else {
                            expected_dt = DataT::DataTraits::dm_data_type;
                        }
                        EntityId const preview_cid =
                                (ptr->containerIdentity().owns_detached_preview_slot &&
                                 ptr->containerId().isValid())
                                        ? ptr->containerId()
                                        : EntityId{0};
                        FreshContainerBindResult const r =
                                _entity_registry->tryRegisterFreshContainer(
                                        bind_request,
                                        expected_dt,
                                        ptr->version(),
                                        preview_cid,
                                        false,
                                        EntityKind::ContainerEntity,
                                        {},
                                        NotifyObservers::No);
                        if (r.status == FreshContainerBindStatus::RegisteredFresh) {
                            ptr->bindContainerIdentity(
                                    _entity_registry, r.container_id, r.synced_version);
                        }
                        return r;
                    }
                },
                data);
    };

    FreshContainerBindResult reg_res = try_register_once();
    if (reg_res.status == FreshContainerBindStatus::TimeFrameNotFound) {
        std::cerr << "Error: Time key not found in DataManager: " << time_key << std::endl;
        return {.status = ContainerWriteStatus::ClockNotFound};
    }

    if (reg_res.status == FreshContainerBindStatus::KeyAlreadyExists) {
        if (options.mode == ContainerWriteMode::NewContainer) {
            return {.status = ContainerWriteStatus::KeyAlreadyExists,
                    .container_id = reg_res.container_id,
                    .version = reg_res.synced_version};
        }

        if (auto const old_it = _data_by_id.find(reg_res.container_id);
            old_it != _data_by_id.end()) {
            _retireContainerInRegistry(old_it->second);
            _data_by_id.erase(old_it);
        }
        _removeLineageForKey(key);
        _notifyObservers();

        reg_res = try_register_once();
        if (reg_res.status != FreshContainerBindStatus::RegisteredFresh) {
            return {.status = ContainerWriteStatus::InvalidInput};
        }
    }

    auto const & tf = _times_by_id.at(reg_res.clock_id);
    std::visit([&tf](auto & ptr) { ptr->setTimeFrame(tf); }, data);
    _data_by_id[reg_res.container_id] = std::move(data);
    _notifyObservers();

    return {.status = ContainerWriteStatus::Success,
            .container_id = reg_res.container_id,
            .version = reg_res.synced_version};
}

void DataManager::setData(std::string const & key, DataTypeVariant data, TimeKey const & time_key) {
    static_cast<void>(writeData(
            key,
            std::move(data),
            time_key,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::WholesaleReplacement,
                    .origin = ContainerOrigin::ManualInMemory}));
}

bool DataManager::deleteData(EntityId container_id) {
    commands::warnIfOutsideCommand("deleteData");
    auto const it = _data_by_id.find(container_id);
    if (it == _data_by_id.end()) {
        return false;
    }

    std::string const key = _containerKeyName(container_id);
    _retireContainerInRegistry(it->second);
    if (!key.empty()) {
        _removeLineageForKey(key);
    }

    _data_by_id.erase(it);
    _notifyObservers();

    std::cout << "DataManager: Successfully deleted data with key: " << key << std::endl;
    return true;
}

bool DataManager::deleteData(std::string const & key) {
    commands::warnIfOutsideCommand("deleteData");
    EntityId const cid = resolveDataKey(key);
    if (!cid.isValid()) {
        std::cerr << "Error: Data key not found in DataManager: " << key << std::endl;
        return false;
    }
    return deleteData(cid);
}

template std::shared_ptr<AnalogTimeSeries> DataManager::getData<AnalogTimeSeries>(std::string const & key);
template void DataManager::setData<AnalogTimeSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<AnalogTimeSeries>(std::string const & key, std::shared_ptr<AnalogTimeSeries> data, TimeKey const & time_key);

template std::shared_ptr<DigitalEventSeries> DataManager::getData<DigitalEventSeries>(std::string const & key);
template void DataManager::setData<DigitalEventSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<DigitalEventSeries>(std::string const & key, std::shared_ptr<DigitalEventSeries> data, TimeKey const & time_key);

template std::shared_ptr<DigitalIntervalSeries> DataManager::getData<DigitalIntervalSeries>(std::string const & key);
template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, std::shared_ptr<DigitalIntervalSeries> data, TimeKey const & time_key);

template std::shared_ptr<LineData> DataManager::getData<LineData>(std::string const & key);
template void DataManager::setData<LineData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<LineData>(std::string const & key, std::shared_ptr<LineData> data, TimeKey const & time_key);

template std::shared_ptr<MaskData> DataManager::getData<MaskData>(std::string const & key);
template void DataManager::setData<MaskData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<MaskData>(std::string const & key, std::shared_ptr<MaskData> data, TimeKey const & time_key);

template std::shared_ptr<MediaData> DataManager::getData<MediaData>(std::string const & key);

template std::shared_ptr<PointData> DataManager::getData<PointData>(std::string const & key);
template void DataManager::setData<PointData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<PointData>(std::string const & key, std::shared_ptr<PointData> data, TimeKey const & time_key);

template std::shared_ptr<TensorData> DataManager::getData<TensorData>(std::string const & key);
template void DataManager::setData<TensorData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<TensorData>(std::string const & key, std::shared_ptr<TensorData> data, TimeKey const & time_key);
