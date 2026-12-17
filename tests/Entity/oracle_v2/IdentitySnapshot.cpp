/**
 * @file IdentitySnapshot.cpp
 * @brief Implementation of IdentitySnapshot, SnapshotDiff, and TombstoneLedger
 */
#include "oracle_v2/IdentitySnapshot.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

/**
 * @brief Zero-allocation 0-based per-timestamp ordinal tracker for monotonic time series,
 *        with automatic hash-map fallback if out-of-order timestamps are encountered.
 */
class PerTimeOrdinalTracker {
public:
    [[nodiscard]] std::int32_t next(
            std::int64_t time_value,
            std::vector<ElementIdentityRecord> const & prior_elements) {
        if (m_fallback_counts.has_value()) {
            return (*m_fallback_counts)[time_value]++;
        }
        if (!m_has_prev || time_value > m_prev_time) {
            m_has_prev = true;
            m_prev_time = time_value;
            m_current_ordinal = 0;
            return 0;
        }
        if (time_value == m_prev_time) {
            return ++m_current_ordinal;
        }
        // Out-of-order timestamp: seed fallback map from prior elements once
        auto & map = m_fallback_counts.emplace();
        map.reserve(prior_elements.size() + 1U);
        for (ElementIdentityRecord const & rec: prior_elements) {
            ++map[rec.time_value];
        }
        return map[time_value]++;
    }

private:
    bool m_has_prev{false};
    std::int64_t m_prev_time{std::numeric_limits<std::int64_t>::min()};
    std::int32_t m_current_ordinal{0};
    std::optional<std::unordered_map<std::int64_t, std::int32_t>> m_fallback_counts;
};

void finalizeSortedIds(ContainerIdentitySnapshot & snap) {
    std::size_t non_zero_count = 0;
    snap.sorted_unique_ids.clear();
    snap.sorted_unique_ids.reserve(snap.elements.size());
    for (ElementIdentityRecord const & rec: snap.elements) {
        if (rec.id != EntityId{0}) {
            snap.sorted_unique_ids.push_back(rec.id);
            ++non_zero_count;
        }
    }
    std::ranges::sort(snap.sorted_unique_ids);
    auto const dup_range = std::ranges::unique(snap.sorted_unique_ids);
    snap.sorted_unique_ids.erase(dup_range.begin(), dup_range.end());
    snap.has_duplicate_entity_ids = (snap.sorted_unique_ids.size() < non_zero_count);
}

template<typename RaggedT>
void populateRaggedSnapshot(RaggedT const & series, ContainerIdentitySnapshot & snap) {
    snap.is_owning = series.isStorageContiguous() && !series.isLazy();
    PerTimeOrdinalTracker ordinals;

    auto const & cache = series.getStorageCache();
    if (cache.isValid()) {
        snap.elements.reserve(cache.cache_size);
        for (std::size_t i = 0; i < cache.cache_size; ++i) {
            std::int64_t const t = cache.getTime(i).getValue();
            std::int32_t const ord = ordinals.next(t, snap.elements);
            snap.elements.push_back(ElementIdentityRecord{
                    .id = cache.getEntityId(i),
                    .time_value = t,
                    .end_time_value = t,
                    .local_index = ord,
                    .edit_version = 1});
        }
    } else {
        auto view = series.elementsView();
        snap.elements.reserve(std::ranges::size(view));
        for (auto const elem: view) {
            std::int64_t const t = elem.time().getValue();
            std::int32_t const ord = ordinals.next(t, snap.elements);
            snap.elements.push_back(ElementIdentityRecord{
                    .id = elem.id(),
                    .time_value = t,
                    .end_time_value = t,
                    .local_index = ord,
                    .edit_version = 1});
        }
    }
    snap.element_count = snap.elements.size();
    finalizeSortedIds(snap);
}

void populateEventSnapshot(DigitalEventSeries const & series, ContainerIdentitySnapshot & snap) {
    snap.is_owning = !series.isView() && !series.isLazy() && !series.storesRelativeTimes();
    snap.container_version = series.version();
    snap.element_count = series.size();
    snap.elements.reserve(series.size());

    if (series.storesRelativeTimes()) {
        for (std::size_t i = 0; i < series.size(); ++i) {
            std::int64_t const rel = series.getStoredRelativeEvent(i).getValue();
            snap.elements.push_back(ElementIdentityRecord{
                    .id = series.getStoredEntityId(i),
                    .time_value = rel,
                    .end_time_value = rel,
                    .local_index = 0,
                    .edit_version = 1});
        }
    } else {
        PerTimeOrdinalTracker ordinals;
        for (std::size_t i = 0; i < series.size(); ++i) {
            std::int64_t const t = series.getStoredEvent(i).getValue();
            std::int32_t const ord = ordinals.next(t, snap.elements);
            snap.elements.push_back(ElementIdentityRecord{
                    .id = series.getStoredEntityId(i),
                    .time_value = t,
                    .end_time_value = t,
                    .local_index = ord,
                    .edit_version = 1});
        }
    }
    finalizeSortedIds(snap);
}

void populateIntervalSnapshot(DigitalIntervalSeries const & series, ContainerIdentitySnapshot & snap) {
    snap.is_owning = !series.isView() && !series.isLazy();
    snap.container_version = series.version();
    snap.element_count = series.size();
    snap.elements.reserve(series.size());

    PerTimeOrdinalTracker ordinals;
    for (std::size_t i = 0; i < series.size(); ++i) {
        TimeFrameInterval const iv = series.getStoredInterval(i);
        std::int64_t const s = iv.start.getValue();
        std::int32_t const ord = ordinals.next(s, snap.elements);
        snap.elements.push_back(ElementIdentityRecord{
                .id = series.getStoredEntityId(i),
                .time_value = s,
                .end_time_value = iv.end.getValue(),
                .local_index = ord,
                .edit_version = 1});
    }
    finalizeSortedIds(snap);
}

void appendFormattedIdList(
        std::ostringstream & oss,
        std::vector<EntityId> const & ids,
        std::size_t max_ids) {
    oss << "[";
    std::size_t const shown = std::min(ids.size(), max_ids);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            oss << ", ";
        }
        oss << ids[i].id;
    }
    if (ids.size() > max_ids) {
        oss << ", ... (+" << (ids.size() - max_ids) << " more)";
    }
    oss << "]";
}

bool sameOrderedEntityIdSequence(
        std::vector<ElementIdentityRecord> const & a,
        std::vector<ElementIdentityRecord> const & b) noexcept {
    return std::ranges::equal(a, b, {}, &ElementIdentityRecord::id, &ElementIdentityRecord::id);
}

}// namespace

std::optional<EntityKind> expectedEntityKind(DM_DataType data_type) noexcept {
    switch (data_type) {
        case DM_DataType::Points:
            return EntityKind::PointEntity;
        case DM_DataType::Line:
            return EntityKind::LineEntity;
        case DM_DataType::Mask:
            return EntityKind::MaskEntity;
        case DM_DataType::DigitalEvent:
            return EntityKind::EventEntity;
        case DM_DataType::DigitalInterval:
            return EntityKind::IntervalEntity;
        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Analog:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::Tensor:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            return std::nullopt;
    }
    return std::nullopt;
}

bool isDiscreteEntityBearingType(DM_DataType data_type) noexcept {
    return expectedEntityKind(data_type).has_value();
}

bool ContainerIdentitySnapshot::containsEntity(EntityId id) const noexcept {
    return std::ranges::binary_search(sorted_unique_ids, id);
}

RegistrySlotSnapshot const * IdentitySnapshot::findRegistrySlot(EntityId id) const noexcept {
    if (id.id >= registry_slots_by_id.size()) {
        return nullptr;
    }
    RegistrySlotSnapshot const & slot = registry_slots_by_id[id.id];
    return slot.registered ? &slot : nullptr;
}

std::string_view IdentitySnapshot::registryOwnerKey(EntityId id) const noexcept {
    RegistrySlotSnapshot const * slot = findRegistrySlot(id);
    if (slot == nullptr || slot->owner_key_index < 0 ||
        static_cast<std::size_t>(slot->owner_key_index) >= interned_registry_keys.size()) {
        return {};
    }
    return interned_registry_keys[static_cast<std::size_t>(slot->owner_key_index)];
}

std::int32_t IdentitySnapshot::internRegistryKey(std::string_view key) {
    for (std::size_t i = 0; i < interned_registry_keys.size(); ++i) {
        if (interned_registry_keys[i] == key) {
            return static_cast<std::int32_t>(i);
        }
    }
    interned_registry_keys.emplace_back(key);
    return static_cast<std::int32_t>(interned_registry_keys.size() - 1U);
}

void IdentitySnapshot::setRegistrySlotOwnerKey(EntityId id, std::string_view new_owner_key) {
    if (id == EntityId{0}) {
        return;
    }
    if (id.id >= registry_slots_by_id.size()) {
        registry_slots_by_id.resize(static_cast<std::size_t>(id.id) + 1U);
    }
    std::int32_t const key_idx = internRegistryKey(new_owner_key);
    RegistrySlotSnapshot & slot = registry_slots_by_id[id.id];
    slot.registered = true;
    slot.owner_key_index = key_idx;
}

void IdentitySnapshot::rebuildDerivedIndexes() {
    std::vector<EntityId> owning_live_accum;
    for (auto & [_, c_snap]: containers_by_key) {
        if (isDiscreteEntityBearingType(c_snap.data_type)) {
            c_snap.element_count = c_snap.elements.size();
        }
        finalizeSortedIds(c_snap);
        if (c_snap.is_owning && !c_snap.sorted_unique_ids.empty()) {
            owning_live_accum.insert(
                    owning_live_accum.end(),
                    c_snap.sorted_unique_ids.begin(),
                    c_snap.sorted_unique_ids.end());
        }
    }
    std::ranges::sort(owning_live_accum);
    auto const uniq_live = std::ranges::unique(owning_live_accum);
    owning_live_accum.erase(uniq_live.begin(), uniq_live.end());
    sorted_owning_container_live_ids = std::move(owning_live_accum);

    for (auto & [_, g_snap]: groups_by_id) {
        std::ranges::sort(g_snap.sorted_member_ids);
        auto const uniq_grp = std::ranges::unique(g_snap.sorted_member_ids);
        g_snap.sorted_member_ids.erase(uniq_grp.begin(), uniq_grp.end());
    }

    if (!registry_slots_by_id.empty()) {
        sorted_registry_live_ids.clear();
        sorted_registry_tombstoned_ids.clear();
        max_allocated_entity_id = EntityId{0};
        for (std::size_t raw = 1; raw < registry_slots_by_id.size(); ++raw) {
            RegistrySlotSnapshot const & slot = registry_slots_by_id[raw];
            if (!slot.registered) {
                continue;
            }
            EntityId const id{static_cast<std::uint64_t>(raw)};
            max_allocated_entity_id = id;
            if (slot.alive) {
                sorted_registry_live_ids.push_back(id);
            } else {
                sorted_registry_tombstoned_ids.push_back(id);
            }
        }
    }
}

bool IdentitySnapshot::operator==(IdentitySnapshot const & other) const noexcept {
    if (containers_by_key != other.containers_by_key ||
        clocks_by_key != other.clocks_by_key ||
        groups_by_id != other.groups_by_id ||
        sorted_owning_container_live_ids != other.sorted_owning_container_live_ids ||
        sorted_registry_live_ids != other.sorted_registry_live_ids ||
        sorted_registry_tombstoned_ids != other.sorted_registry_tombstoned_ids ||
        max_allocated_entity_id != other.max_allocated_entity_id ||
        registry_slots_by_id.size() != other.registry_slots_by_id.size()) {
        return false;
    }
    for (std::size_t raw = 0; raw < registry_slots_by_id.size(); ++raw) {
        RegistrySlotSnapshot const & a = registry_slots_by_id[raw];
        RegistrySlotSnapshot const & b = other.registry_slots_by_id[raw];
        if (a.registered != b.registered) {
            return false;
        }
        if (!a.registered) {
            continue;
        }
        EntityId const id{static_cast<std::uint64_t>(raw)};
        if (a.alive != b.alive ||
            a.kind != b.kind ||
            a.time_value != b.time_value ||
            a.local_index != b.local_index ||
            registryOwnerKey(id) != other.registryOwnerKey(id)) {
            return false;
        }
    }
    return true;
}

bool SnapshotDiff::isIdentityNoOp() const noexcept {
    if (!added_container_keys.empty() || !removed_container_keys.empty()) {
        return false;
    }
    if (!clocks_unchanged || !groups_unchanged ||
        !registry_live_unchanged || !registry_tombstoned_unchanged) {
        return false;
    }
    return std::ranges::all_of(container_deltas, [](auto const & entry) {
        return entry.second.identity_unchanged;
    });
}

std::vector<std::string> TombstoneLedger::recordSnapshot(IdentitySnapshot const & snapshot) {
    std::vector<std::string> violations;

    EntityId max_id = snapshot.max_allocated_entity_id;
    if (!snapshot.sorted_owning_container_live_ids.empty()) {
        max_id = std::max(max_id, snapshot.sorted_owning_container_live_ids.back());
    }
    if (!snapshot.sorted_registry_live_ids.empty()) {
        max_id = std::max(max_id, snapshot.sorted_registry_live_ids.back());
    }
    if (!snapshot.sorted_registry_tombstoned_ids.empty()) {
        max_id = std::max(max_id, snapshot.sorted_registry_tombstoned_ids.back());
    }
    ensureCapacity(max_id);

    auto mark_live = [&](EntityId id, char const * source_label) {
        if (id == EntityId{0}) {
            return;
        }
        SlotState & slot = m_states[id.id];
        if (slot == SlotState::Tombstoned) {
            std::ostringstream oss;
            oss << "Resurrected tombstoned EntityId " << id.id << " observed as live in "
                << source_label;
            violations.push_back(oss.str());
        } else if (slot == SlotState::Unseen) {
            slot = SlotState::SeenLive;
            ++m_ever_seen_count;
        }
    };

    for (EntityId const id: snapshot.sorted_owning_container_live_ids) {
        mark_live(id, "owning DataObject");
    }
    for (EntityId const id: snapshot.sorted_registry_live_ids) {
        mark_live(id, "EntityRegistry::isAlive()");
    }

    for (EntityId const dead_id: snapshot.sorted_registry_tombstoned_ids) {
        if (dead_id == EntityId{0}) {
            continue;
        }
        if (std::ranges::binary_search(snapshot.sorted_owning_container_live_ids, dead_id)) {
            std::ostringstream oss;
            oss << "Tombstoned EntityId " << dead_id.id
                << " is still resident inside an owning DataObject";
            violations.push_back(oss.str());
        }
        SlotState & slot = m_states[dead_id.id];
        if (slot == SlotState::Unseen) {
            slot = SlotState::Tombstoned;
            ++m_ever_seen_count;
            ++m_tombstoned_count;
        } else if (slot == SlotState::SeenLive) {
            slot = SlotState::Tombstoned;
            ++m_tombstoned_count;
        }
    }

    return violations;
}

TombstoneLedger::SlotState TombstoneLedger::stateOf(EntityId id) const noexcept {
    if (id.id >= m_states.size()) {
        return SlotState::Unseen;
    }
    return m_states[id.id];
}

bool TombstoneLedger::wasEverSeen(EntityId id) const noexcept {
    return stateOf(id) != SlotState::Unseen;
}

bool TombstoneLedger::isTombstoned(EntityId id) const noexcept {
    return stateOf(id) == SlotState::Tombstoned;
}

void TombstoneLedger::reset() noexcept {
    m_states.clear();
    m_ever_seen_count = 0;
    m_tombstoned_count = 0;
}

void TombstoneLedger::ensureCapacity(EntityId max_id) {
    if (max_id.id >= m_states.size()) {
        m_states.resize(static_cast<std::size_t>(max_id.id) + 1U, SlotState::Unseen);
    }
}

IdentitySnapshot captureIdentitySnapshot(
        DataManager & dm,
        SnapshotCaptureOptions const & options) {
    IdentitySnapshot snap;

    // 1. Capture registered TimeFrame clocks
    for (TimeKey const & tk: dm.getTimeFrameKeys()) {
        auto const tf = dm.getTime(tk);
        ClockIdentitySnapshot clock_snap{
                .clock_entity_id = EntityId{0},
                .time_key = tk.str(),
                .frame_count = tf ? static_cast<std::size_t>(tf->getTotalFrameCount()) : 0U,
                .edit_version = 1,
                .registered_time_entities = {}};
        snap.clocks_by_key.emplace(tk.str(), std::move(clock_snap));
    }

    // 2. Capture all hosted DataObjects without mutating DataManager or EntityRegistry
    std::vector<EntityId> owning_live_accum;
    for (std::string const & key: dm.getAllKeys()) {
        ContainerIdentitySnapshot c_snap;
        c_snap.current_key = key;
        c_snap.data_type = dm.getType(key);
        c_snap.time_key = dm.getTimeKey(key).str();

        if (auto const pts = dm.getData<PointData>(key)) {
            populateRaggedSnapshot(*pts, c_snap);
        } else if (auto const lines = dm.getData<LineData>(key)) {
            populateRaggedSnapshot(*lines, c_snap);
        } else if (auto const masks = dm.getData<MaskData>(key)) {
            populateRaggedSnapshot(*masks, c_snap);
        } else if (auto const events = dm.getData<DigitalEventSeries>(key)) {
            populateEventSnapshot(*events, c_snap);
        } else if (auto const intervals = dm.getData<DigitalIntervalSeries>(key)) {
            populateIntervalSnapshot(*intervals, c_snap);
        } else if (auto const analog = dm.getData<AnalogTimeSeries>(key)) {
            c_snap.element_count = analog->getNumSamples();
            c_snap.container_version = analog->version();
        } else if (auto const tensor = dm.getData<TensorData>(key)) {
            c_snap.element_count = tensor->numRows();
            c_snap.container_version = tensor->version();
        }

        if (c_snap.is_owning && !c_snap.sorted_unique_ids.empty()) {
            owning_live_accum.insert(
                    owning_live_accum.end(),
                    c_snap.sorted_unique_ids.begin(),
                    c_snap.sorted_unique_ids.end());
        }
        snap.containers_by_key.emplace(key, std::move(c_snap));
    }

    std::ranges::sort(owning_live_accum);
    auto const uniq_live = std::ranges::unique(owning_live_accum);
    owning_live_accum.erase(uniq_live.begin(), uniq_live.end());
    snap.sorted_owning_container_live_ids = std::move(owning_live_accum);

    // 3. Capture EntityGroupManager groups
    if (EntityGroupManager const * gm = dm.getEntityGroupManager()) {
        for (GroupDescriptor const & desc: gm->getAllGroupDescriptors()) {
            GroupIdentitySnapshot g_snap{
                    .group_id = desc.id,
                    .name = desc.name,
                    .edit_version = 1,
                    .sorted_member_ids = gm->getEntitiesInGroup(desc.id)};
            std::ranges::sort(g_snap.sorted_member_ids);
            snap.groups_by_id.emplace(desc.id, std::move(g_snap));
        }
    }

    // 4. Read-only scan of allocated EntityRegistry slots 1..M (monotonic gap-free ID counter)
    if (options.scan_registry_history) {
        if (EntityRegistry const * reg = dm.getEntityRegistry()) {
            std::size_t const reserve_hint =
                    snap.sorted_owning_container_live_ids.empty()
                            ? 16U
                            : static_cast<std::size_t>(snap.sorted_owning_container_live_ids.back().id) + 8U;
            snap.registry_slots_by_id.reserve(reserve_hint);
            snap.registry_slots_by_id.push_back(RegistrySlotSnapshot{});// Slot 0 sentinel

            for (std::uint64_t raw = 1;; ++raw) {
                EntityId const id{raw};
                auto const desc_opt = reg->get(id);
                if (!desc_opt.has_value()) {
                    break;
                }
                bool const alive = reg->isAlive(id);
                std::int32_t const key_idx = snap.internRegistryKey(desc_opt->data_key);
                snap.registry_slots_by_id.push_back(RegistrySlotSnapshot{
                        .registered = true,
                        .alive = alive,
                        .kind = desc_opt->kind,
                        .owner_key_index = key_idx,
                        .time_value = desc_opt->time_value,
                        .local_index = desc_opt->local_index});

                snap.max_allocated_entity_id = id;
                if (alive) {
                    snap.sorted_registry_live_ids.push_back(id);
                    if (desc_opt->kind == EntityKind::TimeEntity) {
                        if (auto const clock_it = snap.clocks_by_key.find(desc_opt->data_key);
                            clock_it != snap.clocks_by_key.end()) {
                            clock_it->second.registered_time_entities.push_back(
                                    ElementIdentityRecord{
                                            .id = id,
                                            .time_value = desc_opt->time_value,
                                            .end_time_value = desc_opt->time_value,
                                            .local_index = desc_opt->local_index,
                                            .edit_version = 1});
                        }
                    }
                } else {
                    snap.sorted_registry_tombstoned_ids.push_back(id);
                }
            }

            if (snap.max_allocated_entity_id == EntityId{0}) {
                snap.registry_slots_by_id.clear();
            }

            for (auto & [_, clock_snap]: snap.clocks_by_key) {
                std::ranges::sort(
                        clock_snap.registered_time_entities,
                        [](ElementIdentityRecord const & a, ElementIdentityRecord const & b) {
                            if (a.time_value != b.time_value) {
                                return a.time_value < b.time_value;
                            }
                            return a.id < b.id;
                        });
            }
        }
    }

    return snap;
}

SnapshotDiff diffIdentitySnapshots(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after) {
    SnapshotDiff diff;

    // 1. Compare container key sets and per-container transitions
    auto it_b = before.containers_by_key.begin();
    auto it_a = after.containers_by_key.begin();
    while (it_b != before.containers_by_key.end() || it_a != after.containers_by_key.end()) {
        if (it_a == after.containers_by_key.end() ||
            (it_b != before.containers_by_key.end() && it_b->first < it_a->first)) {
            diff.removed_container_keys.push_back(it_b->first);
            ++it_b;
        } else if (it_b == before.containers_by_key.end() || it_a->first < it_b->first) {
            diff.added_container_keys.push_back(it_a->first);
            ++it_a;
        } else {
            ContainerIdentitySnapshot const & cb = it_b->second;
            ContainerIdentitySnapshot const & ca = it_a->second;

            ContainerSnapshotDelta delta;
            delta.key = it_b->first;
            delta.identity_unchanged = (cb == ca);
            delta.element_id_sequence_unchanged = sameOrderedEntityIdSequence(cb.elements, ca.elements);
            delta.version_incremented = (ca.container_version > cb.container_version);
            delta.count_before = cb.element_count;
            delta.count_after = ca.element_count;
            delta.version_before = cb.container_version;
            delta.version_after = ca.container_version;

            std::ranges::set_difference(
                    ca.sorted_unique_ids, cb.sorted_unique_ids, std::back_inserter(delta.gained_ids));
            std::ranges::set_difference(
                    cb.sorted_unique_ids, ca.sorted_unique_ids, std::back_inserter(delta.lost_ids));
            std::ranges::set_intersection(
                    cb.sorted_unique_ids, ca.sorted_unique_ids, std::back_inserter(delta.retained_ids));

            diff.container_deltas.emplace(delta.key, std::move(delta));
            ++it_b;
            ++it_a;
        }
    }

    // 2. Global owning-container and registry set differences
    std::ranges::set_difference(
            after.sorted_owning_container_live_ids,
            before.sorted_owning_container_live_ids,
            std::back_inserter(diff.newly_present_in_owning_containers));
    std::ranges::set_difference(
            before.sorted_owning_container_live_ids,
            after.sorted_owning_container_live_ids,
            std::back_inserter(diff.vanished_from_owning_containers));
    std::ranges::set_difference(
            after.sorted_registry_tombstoned_ids,
            before.sorted_registry_tombstoned_ids,
            std::back_inserter(diff.newly_tombstoned_in_registry));
    std::ranges::set_difference(
            before.sorted_registry_tombstoned_ids,
            after.sorted_registry_tombstoned_ids,
            std::back_inserter(diff.resurrected_in_registry));

    diff.clocks_unchanged = (before.clocks_by_key == after.clocks_by_key);
    diff.groups_unchanged = (before.groups_by_id == after.groups_by_id);
    diff.registry_live_unchanged = (before.sorted_registry_live_ids == after.sorted_registry_live_ids);
    diff.registry_tombstoned_unchanged =
            (before.sorted_registry_tombstoned_ids == after.sorted_registry_tombstoned_ids);

    return diff;
}

std::string formatSnapshotDiff(
        SnapshotDiff const & diff,
        std::size_t max_ids_per_list) {
    if (diff.isIdentityNoOp()) {
        return "SnapshotDiff: <no identity changes>";
    }

    std::ostringstream oss;
    oss << "SnapshotDiff:\n";

    if (!diff.added_container_keys.empty()) {
        oss << "  + Added containers:";
        for (std::string const & k: diff.added_container_keys) {
            oss << " '" << k << "'";
        }
        oss << "\n";
    }
    if (!diff.removed_container_keys.empty()) {
        oss << "  - Removed containers:";
        for (std::string const & k: diff.removed_container_keys) {
            oss << " '" << k << "'";
        }
        oss << "\n";
    }

    for (auto const & [key, cd]: diff.container_deltas) {
        if (cd.identity_unchanged) {
            continue;
        }
        oss << "  * Container '" << key << "' (count " << cd.count_before << " -> " << cd.count_after
            << ", ver " << cd.version_before << " -> " << cd.version_after
            << ", seq_same=" << (cd.element_id_sequence_unchanged ? "yes" : "no") << "):";
        if (!cd.gained_ids.empty()) {
            oss << " gained=";
            appendFormattedIdList(oss, cd.gained_ids, max_ids_per_list);
        }
        if (!cd.lost_ids.empty()) {
            oss << " lost=";
            appendFormattedIdList(oss, cd.lost_ids, max_ids_per_list);
        }
        oss << "\n";
    }

    if (!diff.newly_present_in_owning_containers.empty()) {
        oss << "  + Newly in owning containers: ";
        appendFormattedIdList(oss, diff.newly_present_in_owning_containers, max_ids_per_list);
        oss << "\n";
    }
    if (!diff.vanished_from_owning_containers.empty()) {
        oss << "  - Vanished from owning containers: ";
        appendFormattedIdList(oss, diff.vanished_from_owning_containers, max_ids_per_list);
        oss << "\n";
    }
    if (!diff.newly_tombstoned_in_registry.empty()) {
        oss << "  x Newly tombstoned in registry: ";
        appendFormattedIdList(oss, diff.newly_tombstoned_in_registry, max_ids_per_list);
        oss << "\n";
    }
    if (!diff.resurrected_in_registry.empty()) {
        oss << "  ! RESURRECTED in registry: ";
        appendFormattedIdList(oss, diff.resurrected_in_registry, max_ids_per_list);
        oss << "\n";
    }
    if (!diff.clocks_unchanged) {
        oss << "  * Clocks / registered TimeEntities changed\n";
    }
    if (!diff.groups_unchanged) {
        oss << "  * EntityGroupManager memberships changed\n";
    }

    return oss.str();
}

}// namespace Neuralyzer::Entity::OracleV2
