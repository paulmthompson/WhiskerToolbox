/**
 * @file IdentitySnapshot.cpp
 * @brief Implementation of IdentitySnapshot, SnapshotDiff, and TombstoneLedger
 */
#include "oracle_v2/IdentitySnapshot.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <array>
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
    snap.container_id = series.containerId();
    snap.is_owning = series.isStorageContiguous() && !series.isLazy();
    snap.container_version = series.version();
    snap.merkle_hash = series.containerIdentity().merkle_hash;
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
    snap.container_id = series.containerId();
    snap.is_owning = !series.isView() && !series.isLazy() && !series.storesRelativeTimes();
    snap.container_version = series.version();
    snap.merkle_hash = series.containerIdentity().merkle_hash;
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
    snap.container_id = series.containerId();
    snap.is_owning = !series.isView() && !series.isLazy();
    snap.container_version = series.version();
    snap.merkle_hash = series.containerIdentity().merkle_hash;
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
            a.edit_version != b.edit_version ||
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

void captureIdentitySnapshotInto(
        DataManager & dm,
        IdentitySnapshot & snap,
        SnapshotCaptureOptions const & options) {
    // 1. Capture registered TimeFrame clocks (reusing existing map nodes & vector capacities)
    auto const tf_keys = dm.getTimeFrameKeys();
    for (auto it = snap.clocks_by_key.begin(); it != snap.clocks_by_key.end();) {
        bool const still_exists = std::ranges::any_of(
                tf_keys, [&](TimeKey const & tk) { return tk.str() == it->first; });
        if (!still_exists) {
            it = snap.clocks_by_key.erase(it);
        } else {
            ++it;
        }
    }
    for (TimeKey const & tk: tf_keys) {
        auto const tf = dm.getTime(tk);
        ClockIdentitySnapshot & clock_snap = snap.clocks_by_key[tk.str()];
        clock_snap.clock_entity_id = tf ? tf->containerId() : EntityId{0};
        clock_snap.time_key = tk.str();
        clock_snap.frame_count = tf ? static_cast<std::size_t>(tf->getTotalFrameCount()) : 0U;
        clock_snap.edit_version = tf ? tf->version() : 1U;
        clock_snap.registered_time_entities.clear();
    }

    // 2. Capture all hosted DataObjects (reusing existing map nodes & element vector capacities)
    auto all_keys = dm.getAllKeys();
    std::ranges::sort(all_keys);
    {
        std::size_t ki = 0;
        for (auto it = snap.containers_by_key.begin(); it != snap.containers_by_key.end();) {
            while (ki < all_keys.size() && all_keys[ki] < it->first) {
                ++ki;
            }
            if (ki >= all_keys.size() || all_keys[ki] != it->first) {
                it = snap.containers_by_key.erase(it);
            } else {
                ++it;
                ++ki;
            }
        }
    }

    snap.sorted_owning_container_live_ids.clear();
    for (std::string const & key: all_keys) {
        ContainerIdentitySnapshot & c_snap = snap.containers_by_key[key];
        c_snap.container_id = EntityId{0};
        c_snap.current_key = key;
        c_snap.data_type = dm.getType(key);
        c_snap.time_key = dm.getTimeKey(key).str();
        c_snap.is_owning = true;
        c_snap.element_count = 0;
        c_snap.container_version = 1U;
        c_snap.merkle_hash = 0;
        c_snap.has_duplicate_entity_ids = false;
        c_snap.elements.clear();
        c_snap.sorted_unique_ids.clear();

        switch (c_snap.data_type) {
            case DM_DataType::Points:
                if (auto const pts = dm.getData<PointData>(key)) {
                    populateRaggedSnapshot(*pts, c_snap);
                }
                break;
            case DM_DataType::Line:
                if (auto const lines = dm.getData<LineData>(key)) {
                    populateRaggedSnapshot(*lines, c_snap);
                }
                break;
            case DM_DataType::Mask:
                if (auto const masks = dm.getData<MaskData>(key)) {
                    populateRaggedSnapshot(*masks, c_snap);
                }
                break;
            case DM_DataType::DigitalEvent:
                if (auto const events = dm.getData<DigitalEventSeries>(key)) {
                    populateEventSnapshot(*events, c_snap);
                }
                break;
            case DM_DataType::DigitalInterval:
                if (auto const intervals = dm.getData<DigitalIntervalSeries>(key)) {
                    populateIntervalSnapshot(*intervals, c_snap);
                }
                break;
            case DM_DataType::Analog:
                if (auto const analog = dm.getData<AnalogTimeSeries>(key)) {
                    c_snap.container_id = analog->containerId();
                    c_snap.element_count = analog->getNumSamples();
                    c_snap.container_version = analog->version();
                    c_snap.merkle_hash = analog->containerIdentity().merkle_hash;
                }
                break;
            case DM_DataType::Tensor:
                if (auto const tensor = dm.getData<TensorData>(key)) {
                    c_snap.container_id = tensor->containerId();
                    c_snap.element_count = tensor->numRows();
                    c_snap.container_version = tensor->version();
                    c_snap.merkle_hash = tensor->containerIdentity().merkle_hash;
                }
                break;
            case DM_DataType::Video:
            case DM_DataType::Images:
            case DM_DataType::Media:
                if (auto const media = dm.getData<MediaData>(key)) {
                    c_snap.container_id = media->containerId();
                    c_snap.element_count =
                            static_cast<std::size_t>(std::max(0, media->getTotalFrameCount()));
                    c_snap.container_version = media->version();
                    c_snap.merkle_hash = media->containerIdentity().merkle_hash;
                }
                break;
            case DM_DataType::RaggedAnalog:
                if (auto const ragged_analog = dm.getData<RaggedAnalogTimeSeries>(key)) {
                    c_snap.container_id = ragged_analog->containerId();
                    c_snap.element_count = ragged_analog->getTotalEntryCount();
                    c_snap.container_version = ragged_analog->version();
                    c_snap.merkle_hash = ragged_analog->containerIdentity().merkle_hash;
                }
                break;
            case DM_DataType::Time:
            case DM_DataType::Unknown:
                break;
        }

        if (c_snap.is_owning && !c_snap.sorted_unique_ids.empty()) {
            snap.sorted_owning_container_live_ids.insert(
                    snap.sorted_owning_container_live_ids.end(),
                    c_snap.sorted_unique_ids.begin(),
                    c_snap.sorted_unique_ids.end());
        }
    }

    std::ranges::sort(snap.sorted_owning_container_live_ids);
    auto const uniq_live = std::ranges::unique(snap.sorted_owning_container_live_ids);
    snap.sorted_owning_container_live_ids.erase(
            uniq_live.begin(), uniq_live.end());

    // 3. Capture EntityGroupManager groups
    if (EntityGroupManager const * gm = dm.getEntityGroupManager()) {
        auto const group_descs = gm->getAllGroupDescriptors();
        for (auto it = snap.groups_by_id.begin(); it != snap.groups_by_id.end();) {
            bool const still_exists = std::ranges::any_of(
                    group_descs, [&](GroupDescriptor const & d) { return d.id == it->first; });
            if (!still_exists) {
                it = snap.groups_by_id.erase(it);
            } else {
                ++it;
            }
        }
        for (GroupDescriptor const & desc: group_descs) {
            GroupIdentitySnapshot & g_snap = snap.groups_by_id[desc.id];
            g_snap.group_id = desc.id;
            g_snap.name = desc.name;
            g_snap.edit_version = desc.edit_version;
            g_snap.sorted_member_ids = gm->getEntitiesInGroup(desc.id);
            std::ranges::sort(g_snap.sorted_member_ids);
        }
    } else {
        snap.groups_by_id.clear();
    }

    // 4. Read-only scan of allocated EntityRegistry slots 1..M (zero per-slot std::string copies)
    snap.sorted_registry_live_ids.clear();
    snap.sorted_registry_tombstoned_ids.clear();
    snap.max_allocated_entity_id = EntityId{0};
    snap.interned_registry_keys.clear();
    snap.registry_slots_by_id.clear();

    if (options.scan_registry_history) {
        if (EntityRegistry const * reg = dm.getEntityRegistry()) {
            std::size_t const slot_count = reg->slotCount();
            if (slot_count > 0U) {
                snap.registry_slots_by_id.reserve(slot_count + 1U);
                snap.registry_slots_by_id.push_back(RegistrySlotSnapshot{});// Slot 0 sentinel
                snap.sorted_registry_live_ids.reserve(slot_count);

                std::array<std::int32_t, 32> stack_meta_to_key{};
                stack_meta_to_key.fill(-2);
                std::vector<std::int32_t> overflow_meta_to_key;

                for (std::size_t raw = 1U; raw <= slot_count; ++raw) {
                    EntityId const id{static_cast<std::uint64_t>(raw)};
                    auto const slot_opt = reg->getSlot(id);
                    if (!slot_opt.has_value()) {
                        break;
                    }

                    std::uint32_t const meta_idx = slot_opt->owner_or_meta_idx;
                    std::int32_t key_idx = -2;
                    if (meta_idx < stack_meta_to_key.size()) {
                        key_idx = stack_meta_to_key[meta_idx];
                    } else {
                        std::size_t const ov_idx = meta_idx - stack_meta_to_key.size();
                        if (ov_idx >= overflow_meta_to_key.size()) {
                            overflow_meta_to_key.resize(ov_idx + 8U, -2);
                        }
                        key_idx = overflow_meta_to_key[ov_idx];
                    }

                    if (key_idx == -2) {
                        std::string const owner_name = reg->containerName(id);
                        key_idx = snap.internRegistryKey(owner_name);
                        if (meta_idx < stack_meta_to_key.size()) {
                            stack_meta_to_key[meta_idx] = key_idx;
                        } else {
                            overflow_meta_to_key[meta_idx - stack_meta_to_key.size()] = key_idx;
                        }
                    }

                    bool const alive = slot_opt->isAlive();
                    std::int64_t time_entity_val = 0;
                    if (slot_opt->kind == EntityKind::TimeEntity) {
                        if (auto const hist = reg->getHistorical(id);
                            hist.has_value() && hist->time_entity_frame.has_value()) {
                            time_entity_val = hist->time_entity_frame->getValue();
                        }
                    }
                    snap.registry_slots_by_id.push_back(RegistrySlotSnapshot{
                            .registered = true,
                            .alive = alive,
                            .kind = slot_opt->kind,
                            .owner_key_index = key_idx,
                            .time_value = time_entity_val,
                            .local_index = 0,
                            .edit_version = slot_opt->edit_version});

                    snap.max_allocated_entity_id = id;
                    if (alive) {
                        snap.sorted_registry_live_ids.push_back(id);
                        if (slot_opt->kind == EntityKind::TimeEntity && key_idx >= 0) {
                            std::string const & clock_key =
                                    snap.interned_registry_keys[static_cast<std::size_t>(key_idx)];
                            if (auto const clock_it = snap.clocks_by_key.find(clock_key);
                                clock_it != snap.clocks_by_key.end()) {
                                clock_it->second.registered_time_entities.push_back(
                                        ElementIdentityRecord{
                                                .id = id,
                                                .time_value = time_entity_val,
                                                .end_time_value = time_entity_val,
                                                .local_index = 0,
                                                .edit_version = slot_opt->edit_version});
                            }
                        }
                    } else {
                        snap.sorted_registry_tombstoned_ids.push_back(id);
                    }
                }

                if (snap.max_allocated_entity_id == EntityId{0}) {
                    snap.registry_slots_by_id.clear();
                } else {
                    for (auto & [_, c_snap]: snap.containers_by_key) {
                        if (!c_snap.is_owning) {
                            continue;
                        }
                        for (ElementIdentityRecord & rec: c_snap.elements) {
                            if (rec.id.id > 0U && rec.id.id < snap.registry_slots_by_id.size()) {
                                RegistrySlotSnapshot const & slot = snap.registry_slots_by_id[rec.id.id];
                                if (slot.registered) {
                                    rec.edit_version = slot.edit_version;
                                }
                            }
                        }
                    }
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
    }
}

IdentitySnapshot captureIdentitySnapshot(
        DataManager & dm,
        SnapshotCaptureOptions const & options) {
    IdentitySnapshot snap;
    captureIdentitySnapshotInto(dm, snap, options);
    return snap;
}

void diffIdentitySnapshotsInto(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff & diff) {
    diff.added_container_keys.clear();
    diff.removed_container_keys.clear();
    diff.newly_present_in_owning_containers.clear();
    diff.vanished_from_owning_containers.clear();
    diff.newly_tombstoned_in_registry.clear();
    diff.resurrected_in_registry.clear();

    // Remove any stale delta entries not shared by both snapshots
    for (auto it = diff.container_deltas.begin(); it != diff.container_deltas.end();) {
        if (!before.containers_by_key.contains(it->first) ||
            !after.containers_by_key.contains(it->first)) {
            it = diff.container_deltas.erase(it);
        } else {
            ++it;
        }
    }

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

            ContainerSnapshotDelta & delta = diff.container_deltas[it_b->first];
            delta.key = it_b->first;
            delta.identity_unchanged = (cb == ca);
            delta.version_incremented = (ca.container_version > cb.container_version);
            delta.count_before = cb.element_count;
            delta.count_after = ca.element_count;
            delta.version_before = cb.container_version;
            delta.version_after = ca.container_version;
            delta.gained_ids.clear();
            delta.lost_ids.clear();
            delta.retained_ids.clear();

            if (delta.identity_unchanged) {
                delta.element_id_sequence_unchanged = true;
                delta.retained_ids.assign(cb.sorted_unique_ids.begin(), cb.sorted_unique_ids.end());
            } else {
                delta.element_id_sequence_unchanged =
                        sameOrderedEntityIdSequence(cb.elements, ca.elements);
                std::ranges::set_difference(
                        ca.sorted_unique_ids,
                        cb.sorted_unique_ids,
                        std::back_inserter(delta.gained_ids));
                std::ranges::set_difference(
                        cb.sorted_unique_ids,
                        ca.sorted_unique_ids,
                        std::back_inserter(delta.lost_ids));
                std::ranges::set_intersection(
                        cb.sorted_unique_ids,
                        ca.sorted_unique_ids,
                        std::back_inserter(delta.retained_ids));
            }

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
}

SnapshotDiff diffIdentitySnapshots(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after) {
    SnapshotDiff diff;
    diffIdentitySnapshotsInto(before, after, diff);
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
