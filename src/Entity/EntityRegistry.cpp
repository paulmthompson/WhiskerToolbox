/**
 * @file EntityRegistry.cpp
 * @brief Flat-arena implementation of EntityRegistry with interned keys, ContainerMeta catalog,
 *        single-lock batch registration, and fresh contiguous range allocation.
 */
#include "EntityRegistry.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <mutex>
#include <utility>

namespace {

void syncContainerVersionCallback(ContainerIdentity const & identity) noexcept {
    LockedEntityRegistry const reg = acquireContainerRegistry(identity);
    if (reg) {
        reg->setEditVersion(identity.container_id, identity.edit_version);
    }
}

void releaseDetachedPreviewCallback(ContainerIdentity & identity) noexcept {
    if (!identity.container_id.isValid()) {
        return;
    }
    LockedEntityRegistry const reg = acquireContainerRegistry(identity);
    if (reg && reg->isAlive(identity.container_id) &&
        reg->containerName(identity.container_id).empty()) {
        reg->markDeleted(identity.container_id, NotifyObservers::No);
    }
}

}// namespace

EntityRegistry::EntityRegistry() {
    resetUnlocked();
}

EntityRegistry::~EntityRegistry() {
    std::scoped_lock const lock(m_mutex);
    if (m_stack_token) {
        *m_stack_token = nullptr;
        m_stack_token.reset();
    }
}

void EntityRegistry::resetUnlocked() {
    m_slots.clear();
    m_slots.push_back(EntitySlot{});// Slot 0 reserved sentinel for EntityId{0}

    m_containers.clear();
    m_containers.push_back(ContainerMeta{});// Meta 0 reserved sentinel

    m_key_names.clear();
    m_key_names.emplace_back("");
    m_key_to_id.clear();
    m_key_to_id.emplace("", DataKeyId{0});

    m_data_key_to_meta.clear();
    m_clock_key_to_meta.clear();
    m_data_key_history.clear();
    m_clock_key_history.clear();

    m_tuple_buckets.clear();
    m_tuple_live_count = 0;
    m_tuple_tombstone_count = 0;
}

std::size_t EntityRegistry::hashTupleKey(CompactTupleKey const & k) noexcept {
    auto h = static_cast<std::uint64_t>(k.time_value);
    std::uint64_t const packed =
            (static_cast<std::uint64_t>(k.owner_meta_idx) << 32U) |
            static_cast<std::uint32_t>(k.local_index);
    h ^= packed + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
    h ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(k.kind)) * 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 30U;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27U;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31U;
    return static_cast<std::size_t>(h);
}

bool EntityRegistry::slotMatchesKey(EntitySlot const & slot, CompactTupleKey const & key) noexcept {
    return slot.owner_or_meta_idx == key.owner_meta_idx &&
           slot.kind == key.kind &&
           slot.local_index == key.local_index &&
           slot.time_value == key.time_value;
}

DataKeyId EntityRegistry::internKeyUnlocked(std::string_view key) {
    if (key.empty()) {
        return DataKeyId{0};
    }
    if (auto const it = m_key_to_id.find(key); it != m_key_to_id.end()) {
        return it->second;
    }
    assert(m_key_names.size() <= static_cast<std::size_t>(std::numeric_limits<DataKeyId>::max()));
    auto const new_id = static_cast<DataKeyId>(m_key_names.size());
    m_key_names.emplace_back(key);
    m_key_to_id.emplace(m_key_names.back(), new_id);
    return new_id;
}

std::optional<DataKeyId> EntityRegistry::findKeyIdUnlocked(std::string_view key) const {
    if (key.empty()) {
        return DataKeyId{0};
    }
    if (auto const it = m_key_to_id.find(key); it != m_key_to_id.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::uint32_t EntityRegistry::ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId key_id, bool is_clock) {
    auto & alias_map = is_clock ? m_clock_key_to_meta : m_data_key_to_meta;
    if (auto const it = alias_map.find(key_id); it != alias_map.end()) {
        return it->second;
    }

    assert(m_containers.size() <= static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()));
    auto const meta_idx = static_cast<std::uint32_t>(m_containers.size());
    m_containers.push_back(ContainerMeta{
            .container_id = EntityId{0},
            .current_key_id = key_id,
            .data_type = is_clock ? DM_DataType::Time : DM_DataType::Unknown,
            .clock_entity_id = EntityId{0},
            .anchor_state = AnchorState::LiveInMemory,
            .head_op_id = 0U,
            .merkle_hash = 0ULL,
            .live_element_count = 0U,
            .container_kind = is_clock ? EntityKind::TimeFrameEntity : EntityKind::ContainerEntity});
    alias_map.emplace(key_id, meta_idx);
    return meta_idx;
}

std::uint32_t EntityRegistry::resolveOwnerMetaForContainerUnlocked(
        EntityId owner_container_id) const noexcept {
    if (owner_container_id.id == 0U || owner_container_id.id >= m_slots.size()) {
        return 0U;
    }
    EntitySlot const & owner_slot = m_slots[owner_container_id.id];
    if (!isContainerLevelEntityKind(owner_slot.kind)) {
        return 0U;
    }
    return owner_slot.owner_or_meta_idx;
}

EntityId EntityRegistry::findTupleUnlocked(CompactTupleKey const & key) const noexcept {
    if (m_tuple_buckets.empty()) {
        return EntityId{0};
    }
    std::size_t const mask = m_tuple_buckets.size() - 1U;
    std::size_t idx = hashTupleKey(key) & mask;
    for (std::size_t step = 1U; step <= m_tuple_buckets.size(); ++step) {
        std::uint32_t const bucket = m_tuple_buckets[idx];
        if (bucket == kEmptyBucket) {
            return EntityId{0};
        }
        if (bucket != kTombstoneBucket && slotMatchesKey(m_slots[bucket], key)) {
            return EntityId{bucket};
        }
        idx = (idx + step) & mask;
    }
    return EntityId{0};
}

void EntityRegistry::rebuildTupleTableUnlocked(std::size_t new_bucket_count) {
    assert((new_bucket_count & (new_bucket_count - 1U)) == 0U && new_bucket_count >= 16U);
    if (m_tuple_live_count == 0U) {
        m_tuple_buckets.assign(new_bucket_count, kEmptyBucket);
        m_tuple_tombstone_count = 0U;
        return;
    }

    std::vector<std::uint32_t> new_buckets(new_bucket_count, kEmptyBucket);
    std::size_t const mask = new_bucket_count - 1U;
    std::size_t reinserted = 0;

    for (std::uint32_t const old_bucket: m_tuple_buckets) {
        if (old_bucket == kEmptyBucket || old_bucket == kTombstoneBucket) {
            continue;
        }
        EntitySlot const & slot = m_slots[old_bucket];
        if (!slot.isAlive()) {
            continue;
        }
        CompactTupleKey const key{
                .time_value = slot.time_value,
                .owner_meta_idx = slot.owner_or_meta_idx,
                .local_index = slot.local_index,
                .kind = slot.kind};
        std::size_t idx = hashTupleKey(key) & mask;
        for (std::size_t step = 1U;; ++step) {
            if (new_buckets[idx] == kEmptyBucket) {
                new_buckets[idx] = old_bucket;
                ++reinserted;
                break;
            }
            idx = (idx + step) & mask;
        }
    }

    m_tuple_buckets = std::move(new_buckets);
    m_tuple_live_count = reinserted;
    m_tuple_tombstone_count = 0;
}

void EntityRegistry::rehashTupleTableIfNeededUnlocked() {
    if (m_tuple_buckets.empty()) {
        m_tuple_buckets.assign(64U, kEmptyBucket);
        return;
    }
    if ((m_tuple_live_count + m_tuple_tombstone_count + 1U) * 2U <= m_tuple_buckets.size()) {
        return;
    }
    // Double capacity if live entries exceed 25% of table; otherwise scrub tombstones in place.
    std::size_t const next_cap =
            ((m_tuple_live_count + 1U) * 4U > m_tuple_buckets.size())
                    ? (m_tuple_buckets.size() * 2U)
                    : m_tuple_buckets.size();
    rebuildTupleTableUnlocked(next_cap);
}

void EntityRegistry::reserveTupleCapacityForAdditionalLiveUnlocked(std::size_t additional_live) {
    if (additional_live == 0U) {
        return;
    }
    std::size_t const required_with_tombstones =
            (m_tuple_live_count + m_tuple_tombstone_count + additional_live) * 2U;
    if (!m_tuple_buckets.empty() && required_with_tombstones <= m_tuple_buckets.size()) {
        return;
    }

    std::size_t const required_live_buckets = (m_tuple_live_count + additional_live) * 2U;
    std::size_t target_cap = m_tuple_buckets.empty() ? 64U : m_tuple_buckets.size();
    while (target_cap < required_live_buckets) {
        target_cap *= 2U;
    }
    rebuildTupleTableUnlocked(target_cap);
}

void EntityRegistry::insertOrAssignTupleUnlocked(CompactTupleKey const & key, std::uint32_t slot_idx) {
    assert(slot_idx != kEmptyBucket && slot_idx != kTombstoneBucket);
    rehashTupleTableIfNeededUnlocked();

    std::size_t const mask = m_tuple_buckets.size() - 1U;
    std::size_t idx = hashTupleKey(key) & mask;
    std::optional<std::size_t> first_tombstone;

    for (std::size_t step = 1U;; ++step) {
        std::uint32_t const bucket = m_tuple_buckets[idx];
        if (bucket == kEmptyBucket) {
            if (first_tombstone.has_value()) {
                m_tuple_buckets[*first_tombstone] = slot_idx;
                --m_tuple_tombstone_count;
            } else {
                m_tuple_buckets[idx] = slot_idx;
            }
            ++m_tuple_live_count;
            return;
        }
        if (bucket == kTombstoneBucket) {
            if (!first_tombstone.has_value()) {
                first_tombstone = idx;
            }
        } else if (slotMatchesKey(m_slots[bucket], key)) {
            m_tuple_buckets[idx] = slot_idx;
            return;
        }
        idx = (idx + step) & mask;
    }
}

void EntityRegistry::insertFreshUniqueTuplePreallocatedUnlocked(
        CompactTupleKey const & key,
        std::uint32_t slot_idx) noexcept {
    assert(!m_tuple_buckets.empty());
    assert((m_tuple_live_count + m_tuple_tombstone_count + 1U) * 2U <= m_tuple_buckets.size());

    std::size_t const mask = m_tuple_buckets.size() - 1U;
    std::size_t idx = hashTupleKey(key) & mask;
    for (std::size_t step = 1U;; ++step) {
        std::uint32_t const bucket = m_tuple_buckets[idx];
        if (bucket == kEmptyBucket) {
            m_tuple_buckets[idx] = slot_idx;
            ++m_tuple_live_count;
            return;
        }
        if (bucket == kTombstoneBucket) {
            m_tuple_buckets[idx] = slot_idx;
            --m_tuple_tombstone_count;
            ++m_tuple_live_count;
            return;
        }
        idx = (idx + step) & mask;
    }
}

void EntityRegistry::eraseTupleUnlocked(
        CompactTupleKey const & key,
        std::uint32_t expected_slot_idx) noexcept {
    if (m_tuple_buckets.empty()) {
        return;
    }
    std::size_t const mask = m_tuple_buckets.size() - 1U;
    std::size_t idx = hashTupleKey(key) & mask;

    for (std::size_t step = 1U; step <= m_tuple_buckets.size(); ++step) {
        std::uint32_t const bucket = m_tuple_buckets[idx];
        if (bucket == kEmptyBucket) {
            return;
        }
        if (bucket == expected_slot_idx) {
            m_tuple_buckets[idx] = kTombstoneBucket;
            --m_tuple_live_count;
            ++m_tuple_tombstone_count;
            return;
        }
        idx = (idx + step) & mask;
    }
}

EntityId EntityRegistry::ensureIdForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        std::int64_t time_value,
        std::int32_t local_index) {
    assert(local_index >= 0);
    assert(meta_idx > 0U && meta_idx < m_containers.size());

    CompactTupleKey const tuple_key{
            .time_value = time_value,
            .owner_meta_idx = meta_idx,
            .local_index = local_index,
            .kind = kind};
    if (EntityId const existing = findTupleUnlocked(tuple_key); existing.isValid()) {
        return existing;
    }

    assert(m_slots.size() < static_cast<std::size_t>(kTombstoneBucket));
    auto const raw_id = static_cast<std::uint32_t>(m_slots.size());
    EntityId const id{raw_id};

    m_slots.push_back(EntitySlot{
            .time_value = time_value,
            .local_index = local_index,
            .edit_version = 1U,
            .owner_or_meta_idx = meta_idx,
            .kind = kind,
            .flags = EntitySlot::kAliveFlag,
            .reserved = 0U});

    if (isContainerLevelEntityKind(kind)) {
        if (!m_containers[meta_idx].container_id.isValid()) {
            m_containers[meta_idx].container_id = id;
        }
    } else {
        ++m_containers[meta_idx].live_element_count;
    }

    insertOrAssignTupleUnlocked(tuple_key, raw_id);
    return id;
}

void EntityRegistry::ensureIdsForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        std::span<TimeFrameIndex const> times,
        std::span<int const> local_indices,
        std::span<EntityId> out_ids) {
    assert(times.size() == local_indices.size());
    assert(times.size() == out_ids.size());
    std::size_t const n = times.size();
    if (n == 0U) {
        return;
    }

    bool strictly_increasing = true;
    assert(local_indices[0] >= 0);
    for (std::size_t i = 1U; i < n; ++i) {
        assert(local_indices[i] >= 0);
        std::int64_t const prev_t = times[i - 1U].getValue();
        std::int64_t const curr_t = times[i].getValue();
        if (curr_t < prev_t || (curr_t == prev_t && local_indices[i] <= local_indices[i - 1U])) {
            strictly_increasing = false;
        }
    }

    if (strictly_increasing &&
        !isContainerLevelEntityKind(kind) &&
        m_containers[meta_idx].live_element_count == 0U) {
        assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneBucket));
        reserveTupleCapacityForAdditionalLiveUnlocked(n);

        std::size_t const base_idx = m_slots.size();
        m_slots.resize(base_idx + n);

        for (std::size_t i = 0U; i < n; ++i) {
            auto const raw_id = static_cast<std::uint32_t>(base_idx + i);
            std::int64_t const t_val = times[i].getValue();
            std::int32_t const loc_idx = local_indices[i];

            m_slots[base_idx + i] = EntitySlot{
                    .time_value = t_val,
                    .local_index = loc_idx,
                    .edit_version = 1U,
                    .owner_or_meta_idx = meta_idx,
                    .kind = kind,
                    .flags = EntitySlot::kAliveFlag,
                    .reserved = 0U};
            out_ids[i] = EntityId{raw_id};

            insertFreshUniqueTuplePreallocatedUnlocked(
                    CompactTupleKey{
                            .time_value = t_val,
                            .owner_meta_idx = meta_idx,
                            .local_index = loc_idx,
                            .kind = kind},
                    raw_id);
        }
        m_containers[meta_idx].live_element_count += n;
        return;
    }

    for (std::size_t i = 0U; i < n; ++i) {
        out_ids[i] = ensureIdForMetaUnlocked(meta_idx, kind, times[i].getValue(), local_indices[i]);
    }
}

void EntityRegistry::ensureIdsGroupedByTimeForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        std::span<TimeFrameIndex const> grouped_times,
        std::span<EntityId> out_ids) {
    assert(grouped_times.size() == out_ids.size());
    std::size_t const n = grouped_times.size();
    if (n == 0U) {
        return;
    }

    bool monotonic_non_decreasing = true;
    for (std::size_t i = 1U; i < n; ++i) {
        if (grouped_times[i] < grouped_times[i - 1U]) {
            monotonic_non_decreasing = false;
            break;
        }
    }

    if (monotonic_non_decreasing &&
        !isContainerLevelEntityKind(kind) &&
        m_containers[meta_idx].live_element_count == 0U) {
        assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneBucket));
        reserveTupleCapacityForAdditionalLiveUnlocked(n);

        std::size_t const base_idx = m_slots.size();
        m_slots.resize(base_idx + n);

        std::int64_t prev_t = 0;
        std::int32_t local_idx = 0;
        for (std::size_t i = 0U; i < n; ++i) {
            std::int64_t const curr_t = grouped_times[i].getValue();
            if (i == 0U || curr_t != prev_t) {
                prev_t = curr_t;
                local_idx = 0;
            } else {
                ++local_idx;
            }
            auto const raw_id = static_cast<std::uint32_t>(base_idx + i);

            m_slots[base_idx + i] = EntitySlot{
                    .time_value = curr_t,
                    .local_index = local_idx,
                    .edit_version = 1U,
                    .owner_or_meta_idx = meta_idx,
                    .kind = kind,
                    .flags = EntitySlot::kAliveFlag,
                    .reserved = 0U};
            out_ids[i] = EntityId{raw_id};

            insertFreshUniqueTuplePreallocatedUnlocked(
                    CompactTupleKey{
                            .time_value = curr_t,
                            .owner_meta_idx = meta_idx,
                            .local_index = local_idx,
                            .kind = kind},
                    raw_id);
        }
        m_containers[meta_idx].live_element_count += n;
        return;
    }

    std::int64_t prev_t = 0;
    std::int32_t local_idx = 0;
    for (std::size_t i = 0U; i < n; ++i) {
        std::int64_t const curr_t = grouped_times[i].getValue();
        if (i == 0U || curr_t != prev_t) {
            prev_t = curr_t;
            local_idx = 0;
        } else {
            ++local_idx;
        }
        out_ids[i] = ensureIdForMetaUnlocked(meta_idx, kind, curr_t, local_idx);
    }
}

void EntityRegistry::ensureIdsAtTimeForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        TimeFrameIndex time,
        std::int32_t start_local_index,
        std::span<EntityId> out_ids) {
    assert(start_local_index >= 0);
    std::size_t const n = out_ids.size();
    if (n == 0U) {
        return;
    }

    std::int64_t const time_value = time.getValue();

    if (!isContainerLevelEntityKind(kind) && m_containers[meta_idx].live_element_count == 0U) {
        assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneBucket));
        reserveTupleCapacityForAdditionalLiveUnlocked(n);

        std::size_t const base_idx = m_slots.size();
        m_slots.resize(base_idx + n);

        for (std::size_t i = 0U; i < n; ++i) {
            auto const raw_id = static_cast<std::uint32_t>(base_idx + i);
            auto const loc_idx = start_local_index + static_cast<std::int32_t>(i);

            m_slots[base_idx + i] = EntitySlot{
                    .time_value = time_value,
                    .local_index = loc_idx,
                    .edit_version = 1U,
                    .owner_or_meta_idx = meta_idx,
                    .kind = kind,
                    .flags = EntitySlot::kAliveFlag,
                    .reserved = 0U};
            out_ids[i] = EntityId{raw_id};

            insertFreshUniqueTuplePreallocatedUnlocked(
                    CompactTupleKey{
                            .time_value = time_value,
                            .owner_meta_idx = meta_idx,
                            .local_index = loc_idx,
                            .kind = kind},
                    raw_id);
        }
        m_containers[meta_idx].live_element_count += n;
        return;
    }

    for (std::size_t i = 0U; i < n; ++i) {
        auto const loc_idx = start_local_index + static_cast<std::int32_t>(i);
        out_ids[i] = ensureIdForMetaUnlocked(meta_idx, kind, time_value, loc_idx);
    }
}

EntityId EntityRegistry::ensureId(std::string_view data_key,
                                  EntityKind kind,
                                  TimeFrameIndex const & time,
                                  int local_index) {
    assert(local_index >= 0);

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    bool const is_clock = (kind == EntityKind::TimeEntity || kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, is_clock);
    return ensureIdForMetaUnlocked(meta_idx, kind, time.getValue(), local_index);
}

EntityId EntityRegistry::ensureId(EntityId owner_container_id,
                                  EntityKind kind,
                                  TimeFrameIndex const & time,
                                  int local_index) {
    assert(local_index >= 0);

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    assert(meta_idx != 0U && "ensureId(owner_container_id, ...): invalid container/clock EntityId");
    if (meta_idx == 0U) {
        return EntityId{0};
    }
    return ensureIdForMetaUnlocked(meta_idx, kind, time.getValue(), local_index);
}

void EntityRegistry::ensureIds(std::string_view data_key,
                               EntityKind kind,
                               std::span<TimeFrameIndex const> times,
                               std::span<int const> local_indices,
                               std::span<EntityId> out_ids) {
    assert(times.size() == local_indices.size());
    assert(times.size() == out_ids.size());
    if (times.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    bool const is_clock = (kind == EntityKind::TimeEntity || kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, is_clock);
    ensureIdsForMetaUnlocked(meta_idx, kind, times, local_indices, out_ids);
}

void EntityRegistry::ensureIds(EntityId owner_container_id,
                               EntityKind kind,
                               std::span<TimeFrameIndex const> times,
                               std::span<int const> local_indices,
                               std::span<EntityId> out_ids) {
    assert(times.size() == local_indices.size());
    assert(times.size() == out_ids.size());
    if (times.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    assert(meta_idx != 0U && "ensureIds(owner_container_id, ...): invalid container/clock EntityId");
    if (meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    ensureIdsForMetaUnlocked(meta_idx, kind, times, local_indices, out_ids);
}

void EntityRegistry::ensureIdsGroupedByTime(std::string_view data_key,
                                            EntityKind kind,
                                            std::span<TimeFrameIndex const> grouped_times,
                                            std::span<EntityId> out_ids) {
    assert(grouped_times.size() == out_ids.size());
    if (grouped_times.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    bool const is_clock = (kind == EntityKind::TimeEntity || kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, is_clock);
    ensureIdsGroupedByTimeForMetaUnlocked(meta_idx, kind, grouped_times, out_ids);
}

void EntityRegistry::ensureIdsGroupedByTime(EntityId owner_container_id,
                                            EntityKind kind,
                                            std::span<TimeFrameIndex const> grouped_times,
                                            std::span<EntityId> out_ids) {
    assert(grouped_times.size() == out_ids.size());
    if (grouped_times.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    assert(meta_idx != 0U &&
           "ensureIdsGroupedByTime(owner_container_id, ...): invalid container/clock EntityId");
    if (meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    ensureIdsGroupedByTimeForMetaUnlocked(meta_idx, kind, grouped_times, out_ids);
}

void EntityRegistry::ensureIdsAtTime(std::string_view data_key,
                                     EntityKind kind,
                                     TimeFrameIndex time,
                                     int start_local_index,
                                     std::span<EntityId> out_ids) {
    assert(start_local_index >= 0);
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    bool const is_clock = (kind == EntityKind::TimeEntity || kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, is_clock);
    ensureIdsAtTimeForMetaUnlocked(meta_idx, kind, time, start_local_index, out_ids);
}

void EntityRegistry::ensureIdsAtTime(EntityId owner_container_id,
                                     EntityKind kind,
                                     TimeFrameIndex time,
                                     int start_local_index,
                                     std::span<EntityId> out_ids) {
    assert(start_local_index >= 0);
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    assert(meta_idx != 0U &&
           "ensureIdsAtTime(owner_container_id, ...): invalid container/clock EntityId");
    if (meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    ensureIdsAtTimeForMetaUnlocked(meta_idx, kind, time, start_local_index, out_ids);
}

void EntityRegistry::ensureSequentialIdsForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        TimeFrameIndex start_time,
        std::span<EntityId> out_ids) {
    std::size_t const n = out_ids.size();
    if (n == 0U) {
        return;
    }

    std::int64_t const base_time = start_time.getValue();
    if (!isContainerLevelEntityKind(kind) && m_containers[meta_idx].live_element_count == 0U) {
        assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneBucket));
        reserveTupleCapacityForAdditionalLiveUnlocked(n);

        std::size_t const base_idx = m_slots.size();
        m_slots.resize(base_idx + n);

        for (std::size_t i = 0U; i < n; ++i) {
            auto const raw_id = static_cast<std::uint32_t>(base_idx + i);
            std::int64_t const curr_t = base_time + static_cast<std::int64_t>(i);

            m_slots[base_idx + i] = EntitySlot{
                    .time_value = curr_t,
                    .local_index = 0,
                    .edit_version = 1U,
                    .owner_or_meta_idx = meta_idx,
                    .kind = kind,
                    .flags = EntitySlot::kAliveFlag,
                    .reserved = 0U};
            out_ids[i] = EntityId{raw_id};

            insertFreshUniqueTuplePreallocatedUnlocked(
                    CompactTupleKey{
                            .time_value = curr_t,
                            .owner_meta_idx = meta_idx,
                            .local_index = 0,
                            .kind = kind},
                    raw_id);
        }
        m_containers[meta_idx].live_element_count += n;
        return;
    }

    for (std::size_t i = 0U; i < n; ++i) {
        std::int64_t const curr_t = base_time + static_cast<std::int64_t>(i);
        out_ids[i] = ensureIdForMetaUnlocked(meta_idx, kind, curr_t, 0);
    }
}

void EntityRegistry::ensureSequentialIds(std::string_view key,
                                         EntityKind kind,
                                         TimeFrameIndex start_time,
                                         std::span<EntityId> out_ids) {
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    bool const is_clock = (kind == EntityKind::TimeEntity || kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, is_clock);
    ensureSequentialIdsForMetaUnlocked(meta_idx, kind, start_time, out_ids);
}

void EntityRegistry::ensureSequentialIds(EntityId owner_container_id,
                                         EntityKind kind,
                                         TimeFrameIndex start_time,
                                         std::span<EntityId> out_ids) {
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    assert(meta_idx != 0U &&
           "ensureSequentialIds(owner_container_id, ...): invalid container/clock EntityId");
    if (meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    ensureSequentialIdsForMetaUnlocked(meta_idx, kind, start_time, out_ids);
}

void EntityRegistry::recordKeyHistoryUnlocked(
        DataKeyId key_id,
        EntityId container_id,
        bool is_clock) {
    if (key_id == 0U || !container_id.isValid()) {
        return;
    }
    auto & hist = (is_clock ? m_clock_key_history : m_data_key_history)[key_id];
    if (auto const existing_it = std::ranges::find(hist, container_id); existing_it != hist.end()) {
        if (std::next(existing_it) != hist.end()) {
            hist.erase(existing_it);
            hist.push_back(container_id);
        }
        return;
    }
    hist.push_back(container_id);
}

EntityId EntityRegistry::registerContainerOrClockUnlocked(
        std::string_view key,
        EntityKind container_kind,
        DM_DataType data_type,
        EntityId clock_entity_id,
        AnchorState anchor_state,
        std::uint32_t initial_version,
        bool & out_catalog_changed) {
    assert(isContainerLevelEntityKind(container_kind));
    out_catalog_changed = false;
    bool const is_clock = (container_kind == EntityKind::TimeFrameEntity);
    DataKeyId const key_id = internKeyUnlocked(key);
    auto & alias_map = is_clock ? m_clock_key_to_meta : m_data_key_to_meta;

    std::uint32_t meta_idx = 0U;
    if (key_id != 0U) {
        if (auto const it = alias_map.find(key_id); it != alias_map.end()) {
            ContainerMeta & existing_meta = m_containers[it->second];
            if (existing_meta.container_id.isValid() &&
                existing_meta.container_id.id < m_slots.size() &&
                m_slots[existing_meta.container_id.id].isAlive()) {
                EntityId const target_clock =
                        clock_entity_id.isValid() ? clock_entity_id : existing_meta.clock_entity_id;
                if (existing_meta.data_type != data_type ||
                    existing_meta.clock_entity_id != target_clock ||
                    existing_meta.anchor_state != anchor_state) {
                    existing_meta.data_type = data_type;
                    existing_meta.clock_entity_id = target_clock;
                    existing_meta.anchor_state = anchor_state;
                    out_catalog_changed = true;
                }
                recordKeyHistoryUnlocked(key_id, existing_meta.container_id, is_clock);
                return existing_meta.container_id;
            }
            if (!existing_meta.container_id.isValid()) {
                // Promote existing implicit key-only ContainerMeta in place
                meta_idx = it->second;
            }
        }
    }

    if (meta_idx == 0U) {
        assert(m_containers.size() <= static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()));
        meta_idx = static_cast<std::uint32_t>(m_containers.size());
        m_containers.push_back(ContainerMeta{
                .container_id = EntityId{0},
                .current_key_id = key_id,
                .data_type = data_type,
                .clock_entity_id = clock_entity_id,
                .anchor_state = anchor_state,
                .head_op_id = 0U,
                .merkle_hash = 0ULL,
                .live_element_count = 0U,
                .container_kind = container_kind});
        if (key_id != 0U) {
            alias_map[key_id] = meta_idx;
        }
    } else {
        ContainerMeta & promoted = m_containers[meta_idx];
        promoted.data_type = data_type;
        promoted.clock_entity_id = clock_entity_id;
        promoted.anchor_state = anchor_state;
        promoted.container_kind = container_kind;
    }

    assert(m_slots.size() < static_cast<std::size_t>(kTombstoneBucket));
    auto const raw_id = static_cast<std::uint32_t>(m_slots.size());
    EntityId const id{raw_id};

    m_slots.push_back(EntitySlot{
            .time_value = 0,
            .local_index = 0,
            .edit_version = std::max(1U, initial_version),
            .owner_or_meta_idx = meta_idx,
            .kind = container_kind,
            .flags = EntitySlot::kAliveFlag,
            .reserved = 0U});
    m_containers[meta_idx].container_id = id;
    recordKeyHistoryUnlocked(key_id, id, is_clock);
    out_catalog_changed = true;

    CompactTupleKey const tuple_key{
            .time_value = 0,
            .owner_meta_idx = meta_idx,
            .local_index = 0,
            .kind = container_kind};
    insertOrAssignTupleUnlocked(tuple_key, raw_id);
    return id;
}

EntityId EntityRegistry::registerContainer(std::string_view data_key,
                                           DM_DataType data_type,
                                           EntityId clock_entity_id,
                                           AnchorState anchor_state,
                                           NotifyObservers notify,
                                           std::uint32_t initial_version) {
    bool catalog_changed = false;
    EntityId id{0};
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        id = registerContainerOrClockUnlocked(
                data_key,
                EntityKind::ContainerEntity,
                data_type,
                clock_entity_id,
                anchor_state,
                initial_version,
                catalog_changed);
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

EntityId EntityRegistry::registerContainerWithGroupedElements(
        std::string_view data_key,
        DM_DataType data_type,
        EntityId clock_entity_id,
        AnchorState anchor_state,
        std::uint32_t initial_version,
        EntityKind element_kind,
        std::span<TimeFrameIndex const> grouped_times,
        std::span<EntityId> out_element_ids,
        NotifyObservers notify) {
    assert(grouped_times.size() == out_element_ids.size());
    assert(isDiscreteElementEntityKind(element_kind));

    bool catalog_changed = false;
    EntityId id{0};
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        id = registerContainerOrClockUnlocked(
                data_key,
                EntityKind::ContainerEntity,
                data_type,
                clock_entity_id,
                anchor_state,
                initial_version,
                catalog_changed);
        if (id.isValid() && id.id < m_slots.size() && m_slots[id.id].isAlive()) {
            m_slots[id.id].edit_version = std::max(1U, initial_version);
            if (!grouped_times.empty()) {
                std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
                ensureIdsGroupedByTimeForMetaUnlocked(
                        meta_idx, element_kind, grouped_times, out_element_ids);
            }
        }
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

EntityId EntityRegistry::registerTimeFrame(std::string_view time_key,
                                           AnchorState anchor_state,
                                           NotifyObservers notify,
                                           std::uint32_t initial_version) {
    bool catalog_changed = false;
    EntityId id{0};
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        id = registerContainerOrClockUnlocked(
                time_key,
                EntityKind::TimeFrameEntity,
                DM_DataType::Time,
                EntityId{0},
                anchor_state,
                initial_version,
                catalog_changed);
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

std::optional<EntitySlot> EntityRegistry::getSlotIfAlive(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (!slot.isAlive()) {
        return std::nullopt;
    }
    return slot;
}

std::optional<ClockScopedStorageLocation>
EntityRegistry::findLiveStorageLocation(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (!slot.isAlive() || isContainerLevelEntityKind(slot.kind)) {
        return std::nullopt;
    }
    ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
    EntityId const clock_id = (slot.kind == EntityKind::TimeEntity)
                                      ? meta.container_id
                                      : meta.clock_entity_id;
    return ClockScopedStorageLocation{
            .owner_container_id = meta.container_id,
            .clock_entity_id = clock_id,
            .owner_key_id = meta.current_key_id,
            .kind = slot.kind,
            .storage_frame_index = TimeFrameIndex{slot.time_value},
            .local_index = slot.local_index,
            .edit_version = slot.edit_version};
}

std::optional<HistoricalEntityRecord> EntityRegistry::getHistorical(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
    EntityId const clock_id = (slot.kind == EntityKind::TimeEntity ||
                               slot.kind == EntityKind::TimeFrameEntity)
                                      ? meta.container_id
                                      : meta.clock_entity_id;
    std::optional<TimeFrameIndex> const frame_opt =
            isContainerLevelEntityKind(slot.kind)
                    ? std::nullopt
                    : std::optional<TimeFrameIndex>{TimeFrameIndex{slot.time_value}};
    return HistoricalEntityRecord{
            .owner_container_id = meta.container_id,
            .clock_entity_id = clock_id,
            .current_owner_key_id = meta.current_key_id,
            .kind = slot.kind,
            .is_alive = slot.isAlive(),
            .storage_frame_index = frame_opt,
            .local_index = slot.local_index,
            .edit_version = slot.edit_version};
}

EntityId EntityRegistry::findId(
        EntityId owner_container_id,
        EntityKind kind,
        TimeFrameIndex const & time,
        int local_index) const {
    if (local_index < 0 || !owner_container_id.isValid() || isContainerLevelEntityKind(kind)) {
        return EntityId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    if (owner_container_id.id >= m_slots.size() || !m_slots[owner_container_id.id].isAlive()) {
        return EntityId{0};
    }
    std::uint32_t const meta_idx = resolveOwnerMetaForContainerUnlocked(owner_container_id);
    if (meta_idx == 0U) {
        return EntityId{0};
    }
    return findTupleUnlocked(CompactTupleKey{
            .owner_meta_idx = meta_idx,
            .time_value = time.getValue(),
            .local_index = static_cast<std::int32_t>(local_index),
            .kind = kind});
}

EntityId EntityRegistry::findId(
        std::string_view key,
        EntityKind kind,
        TimeFrameIndex const & time,
        int local_index) const {
    if (local_index < 0 || key.empty() || isContainerLevelEntityKind(kind)) {
        return EntityId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    auto const key_id_opt = findKeyIdUnlocked(key);
    if (!key_id_opt.has_value()) {
        return EntityId{0};
    }
    bool const is_clock = (kind == EntityKind::TimeEntity);
    auto const & alias_map = is_clock ? m_clock_key_to_meta : m_data_key_to_meta;
    auto const meta_it = alias_map.find(*key_id_opt);
    if (meta_it == alias_map.end()) {
        return EntityId{0};
    }
    return findTupleUnlocked(CompactTupleKey{
            .owner_meta_idx = meta_it->second,
            .time_value = time.getValue(),
            .local_index = static_cast<std::int32_t>(local_index),
            .kind = kind});
}

std::optional<EntitySlot> EntityRegistry::getSlot(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    return m_slots[id.id];
}

std::optional<ContainerMeta> EntityRegistry::containerMeta(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return std::nullopt;
    }
    return m_containers[meta_idx];
}

EntityId EntityRegistry::ownerContainer(EntityId element_id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (element_id.id == 0U || element_id.id >= m_slots.size()) {
        return EntityId{0};
    }
    std::uint32_t const meta_idx = m_slots[element_id.id].owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return EntityId{0};
    }
    return m_containers[meta_idx].container_id;
}

std::string EntityRegistry::containerName(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return {};
    }
    std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return {};
    }
    DataKeyId const key_id = m_containers[meta_idx].current_key_id;
    return m_key_names[key_id];
}

std::optional<DataKeyId> EntityRegistry::findInternedKeyId(std::string_view key) const {
    if (key.empty()) {
        return DataKeyId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    return findKeyIdUnlocked(key);
}

std::optional<DataKeyId> EntityRegistry::findLiveOwnerKeyId(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (!slot.isAlive()) {
        return std::nullopt;
    }
    std::uint32_t const meta_idx = slot.owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return DataKeyId{0};
    }
    return m_containers[meta_idx].current_key_id;
}

std::string EntityRegistry::keyName(DataKeyId key_id) const {
    if (key_id == 0U) {
        return {};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    if (key_id >= m_key_names.size()) {
        return {};
    }
    return m_key_names[key_id];
}

EntityId EntityRegistry::findContainerByKey(std::string_view data_key) const {
    if (data_key.empty()) {
        return EntityId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const key_id = findKeyIdUnlocked(data_key);
    if (!key_id.has_value()) {
        return EntityId{0};
    }
    auto const it = m_data_key_to_meta.find(*key_id);
    if (it == m_data_key_to_meta.end()) {
        return EntityId{0};
    }
    EntityId const cid = m_containers[it->second].container_id;
    if (!cid.isValid() || cid.id >= m_slots.size() || !m_slots[cid.id].isAlive()) {
        return EntityId{0};
    }
    return cid;
}

EntityId EntityRegistry::findTimeFrameByKey(std::string_view time_key) const {
    if (time_key.empty()) {
        return EntityId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const key_id = findKeyIdUnlocked(time_key);
    if (!key_id.has_value()) {
        return EntityId{0};
    }
    auto const it = m_clock_key_to_meta.find(*key_id);
    if (it == m_clock_key_to_meta.end()) {
        return EntityId{0};
    }
    EntityId const cid = m_containers[it->second].container_id;
    if (!cid.isValid() || cid.id >= m_slots.size() || !m_slots[cid.id].isAlive()) {
        return EntityId{0};
    }
    return cid;
}

EntityId EntityRegistry::findTimeFrameByKeyId(DataKeyId key_id) const {
    if (key_id == 0U) {
        return EntityId{0};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const it = m_clock_key_to_meta.find(key_id);
    if (it == m_clock_key_to_meta.end()) {
        return EntityId{0};
    }
    EntityId const cid = m_containers[it->second].container_id;
    if (!cid.isValid() || cid.id >= m_slots.size() || !m_slots[cid.id].isAlive()) {
        return EntityId{0};
    }
    return cid;
}

std::vector<EntityId> EntityRegistry::historicalContainersForKey(std::string_view data_key) const {
    if (data_key.empty()) {
        return {};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const key_id = findKeyIdUnlocked(data_key);
    if (!key_id.has_value()) {
        return {};
    }
    auto const it = m_data_key_history.find(*key_id);
    if (it == m_data_key_history.end()) {
        return {};
    }
    return it->second;
}

std::vector<EntityId> EntityRegistry::historicalTimeFramesForKey(std::string_view time_key) const {
    if (time_key.empty()) {
        return {};
    }
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const key_id = findKeyIdUnlocked(time_key);
    if (!key_id.has_value()) {
        return {};
    }
    auto const it = m_clock_key_history.find(*key_id);
    if (it == m_clock_key_history.end()) {
        return {};
    }
    return it->second;
}

std::vector<EntityId> EntityRegistry::liveContainers(
        std::optional<DM_DataType> filter_type) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::vector<EntityId> result;
    result.reserve(m_containers.size());
    for (std::size_t meta_idx = 1U; meta_idx < m_containers.size(); ++meta_idx) {
        ContainerMeta const & meta = m_containers[meta_idx];
        if (meta.container_kind != EntityKind::ContainerEntity || !meta.container_id.isValid()) {
            continue;
        }
        if (meta.container_id.id >= m_slots.size() || !m_slots[meta.container_id.id].isAlive()) {
            continue;
        }
        if (filter_type.has_value() && meta.data_type != *filter_type) {
            continue;
        }
        result.push_back(meta.container_id);
    }
    return result;
}

std::vector<EntityId> EntityRegistry::liveTimeFrames() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::vector<EntityId> result;
    result.reserve(m_containers.size());
    for (std::size_t meta_idx = 1U; meta_idx < m_containers.size(); ++meta_idx) {
        ContainerMeta const & meta = m_containers[meta_idx];
        if (meta.container_kind != EntityKind::TimeFrameEntity || !meta.container_id.isValid()) {
            continue;
        }
        if (meta.container_id.id >= m_slots.size() || !m_slots[meta.container_id.id].isAlive()) {
            continue;
        }
        result.push_back(meta.container_id);
    }
    return result;
}

void EntityRegistry::rebindElementUnlocked(
        EntityId id,
        std::uint32_t new_meta_idx,
        std::int64_t new_time_value,
        std::int32_t new_local_index) {
    if (id.id == 0U || id.id >= m_slots.size()) {
        return;
    }
    EntitySlot & slot = m_slots[id.id];
    if (slot.owner_or_meta_idx == new_meta_idx &&
        slot.time_value == new_time_value &&
        slot.local_index == new_local_index) {
        return;
    }

    auto const raw_id = static_cast<std::uint32_t>(id.id);
    CompactTupleKey const old_key{
            .time_value = slot.time_value,
            .owner_meta_idx = slot.owner_or_meta_idx,
            .local_index = slot.local_index,
            .kind = slot.kind};
    eraseTupleUnlocked(old_key, raw_id);

    if (slot.isAlive() &&
        !isContainerLevelEntityKind(slot.kind) &&
        slot.owner_or_meta_idx != new_meta_idx) {
        assert(m_containers[slot.owner_or_meta_idx].live_element_count > 0U);
        --m_containers[slot.owner_or_meta_idx].live_element_count;
        ++m_containers[new_meta_idx].live_element_count;
    }

    slot.owner_or_meta_idx = new_meta_idx;
    slot.time_value = new_time_value;
    slot.local_index = new_local_index;

    if (slot.isAlive()) {
        CompactTupleKey const new_key{
                .time_value = slot.time_value,
                .owner_meta_idx = slot.owner_or_meta_idx,
                .local_index = slot.local_index,
                .kind = slot.kind};
        insertOrAssignTupleUnlocked(new_key, raw_id);
    }
}

void EntityRegistry::rebindKey(EntityId id, TimeFrameIndex const & time, int local_index) {
    assert(local_index >= 0);

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    if (id.id == 0U || id.id >= m_slots.size()) {
        return;
    }
    rebindElementUnlocked(id, m_slots[id.id].owner_or_meta_idx, time.getValue(), local_index);
}

void EntityRegistry::rebindDataKey(EntityId id, std::string_view new_data_key) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (isContainerLevelEntityKind(slot.kind)) {
        return;
    }
    bool const is_clock = (slot.kind == EntityKind::TimeEntity);
    DataKeyId const new_key_id = internKeyUnlocked(new_data_key);
    std::uint32_t const new_meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(new_key_id, is_clock);
    rebindElementUnlocked(id, new_meta_idx, slot.time_value, slot.local_index);
}

void EntityRegistry::rebindOwnerAndIndex(
        EntityId id,
        std::string_view new_data_key,
        TimeFrameIndex const & time,
        int new_local_index) {
    assert(new_local_index >= 0);

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    if (id.id == 0U || id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (isContainerLevelEntityKind(slot.kind)) {
        return;
    }
    bool const is_clock = (slot.kind == EntityKind::TimeEntity);
    DataKeyId const new_key_id = internKeyUnlocked(new_data_key);
    std::uint32_t const new_meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(new_key_id, is_clock);
    rebindElementUnlocked(id, new_meta_idx, time.getValue(), new_local_index);
}

void EntityRegistry::rebindOwnerAndIndex(
        EntityId id,
        EntityId new_owner_container_id,
        TimeFrameIndex const & time,
        int new_local_index) {
    assert(new_local_index >= 0);

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    if (id.id == 0U || id.id >= m_slots.size() ||
        new_owner_container_id.id == 0U || new_owner_container_id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & elem_slot = m_slots[id.id];
    EntitySlot const & owner_slot = m_slots[new_owner_container_id.id];
    if (isContainerLevelEntityKind(elem_slot.kind) || !isContainerLevelEntityKind(owner_slot.kind)) {
        return;
    }
    rebindElementUnlocked(id, owner_slot.owner_or_meta_idx, time.getValue(), new_local_index);
}

bool EntityRegistry::renameContainer(
        EntityId container_id,
        std::string_view new_key,
        NotifyObservers notify) {
    bool catalog_changed = false;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        if (container_id.id == 0U || container_id.id >= m_slots.size()) {
            return false;
        }
        EntitySlot const & slot = m_slots[container_id.id];
        if (!isContainerLevelEntityKind(slot.kind) || !slot.isAlive()) {
            return false;
        }

        std::uint32_t const self_meta_idx = slot.owner_or_meta_idx;
        ContainerMeta & meta = m_containers[self_meta_idx];
        if (m_key_names[meta.current_key_id] == new_key) {
            return true;
        }

        bool const is_clock = (slot.kind == EntityKind::TimeFrameEntity);
        auto & alias_map = is_clock ? m_clock_key_to_meta : m_data_key_to_meta;

        // Collision check before interning new_key so rejected renames never pollute m_key_names
        if (!new_key.empty()) {
            if (auto const existing_key_id = findKeyIdUnlocked(new_key);
                existing_key_id.has_value()) {
                if (auto const coll_it = alias_map.find(*existing_key_id);
                    coll_it != alias_map.end() && coll_it->second != self_meta_idx) {
                    ContainerMeta & other_meta = m_containers[coll_it->second];
                    bool const other_has_live_container =
                            other_meta.container_id.isValid() &&
                            other_meta.container_id.id < m_slots.size() &&
                            m_slots[other_meta.container_id.id].isAlive();
                    bool const other_has_live_implicit_elements =
                            !other_meta.container_id.isValid() &&
                            other_meta.live_element_count > 0U;
                    if (other_has_live_container || other_has_live_implicit_elements) {
                        return false;
                    }
                    // Empty dead implicit shell: detach its stale key id before rebinding
                    other_meta.current_key_id = DataKeyId{0};
                }
            }
        }

        DataKeyId const new_key_id = internKeyUnlocked(new_key);
        if (meta.current_key_id != 0U) {
            if (auto const old_it = alias_map.find(meta.current_key_id);
                old_it != alias_map.end() && old_it->second == self_meta_idx) {
                alias_map.erase(old_it);
            }
        }
        meta.current_key_id = new_key_id;
        if (new_key_id != 0U) {
            alias_map[new_key_id] = self_meta_idx;
            recordKeyHistoryUnlocked(new_key_id, container_id, is_clock);
        }
        catalog_changed = true;
    }

    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return true;
}

bool EntityRegistry::rebindContainerKey(
        EntityId container_id,
        std::string_view new_key,
        NotifyObservers notify) {
    return renameContainer(container_id, new_key, notify);
}

bool EntityRegistry::markDeletedSingleUnlocked(EntityId id) {
    if (id.id == 0U || id.id >= m_slots.size()) {
        return false;
    }
    EntitySlot & slot = m_slots[id.id];
    if (!slot.isAlive()) {
        return false;
    }

    slot.flags = static_cast<std::uint8_t>(slot.flags & ~EntitySlot::kAliveFlag);

    CompactTupleKey const key{
            .time_value = slot.time_value,
            .owner_meta_idx = slot.owner_or_meta_idx,
            .local_index = slot.local_index,
            .kind = slot.kind};
    eraseTupleUnlocked(key, static_cast<std::uint32_t>(id.id));

    if (isContainerLevelEntityKind(slot.kind)) {
        ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
        auto & alias_map = (slot.kind == EntityKind::TimeFrameEntity)
                                   ? m_clock_key_to_meta
                                   : m_data_key_to_meta;
        if (meta.current_key_id != 0U) {
            if (auto const it = alias_map.find(meta.current_key_id);
                it != alias_map.end() && it->second == slot.owner_or_meta_idx) {
                alias_map.erase(it);
            }
        }
        return true;
    }

    assert(m_containers[slot.owner_or_meta_idx].live_element_count > 0U);
    --m_containers[slot.owner_or_meta_idx].live_element_count;
    return false;
}

void EntityRegistry::markDeleted(EntityId id, NotifyObservers notify) {
    bool notify_catalog = false;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        notify_catalog = markDeletedSingleUnlocked(id);
    }

    if (notify_catalog && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
}

void EntityRegistry::markDeletedBatch(
        std::span<EntityId const> ids,
        NotifyObservers notify) {
    if (ids.empty()) {
        return;
    }
    bool notify_catalog = false;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        for (EntityId const id: ids) {
            if (markDeletedSingleUnlocked(id)) {
                notify_catalog = true;
            }
        }
    }
    if (notify_catalog && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void EntityRegistry::setContainerClock(EntityId container_id, EntityId clock_entity_id) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (container_id.id == 0U || container_id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & slot = m_slots[container_id.id];
    if (slot.kind != EntityKind::ContainerEntity || !slot.isAlive()) {
        return;
    }
    m_containers[slot.owner_or_meta_idx].clock_entity_id = clock_entity_id;
}

std::optional<AnchorState> EntityRegistry::anchorState(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return std::nullopt;
    }
    return m_containers[meta_idx].anchor_state;
}

void EntityRegistry::setAnchorState(
        EntityId container_id,
        AnchorState anchor_state,
        NotifyObservers notify) {
    bool catalog_changed = false;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        if (container_id.id > 0U && container_id.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[container_id.id];
            if (isContainerLevelEntityKind(slot.kind) && slot.isAlive()) {
                ContainerMeta & meta = m_containers[slot.owner_or_meta_idx];
                if (meta.anchor_state != anchor_state) {
                    meta.anchor_state = anchor_state;
                    catalog_changed = true;
                }
            }
        }
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
HostedRegistrationResult EntityRegistry::tryRegisterFreshHostedContainer(
        std::string_view data_key,
        std::string_view time_key,
        DM_DataType data_type,
        AnchorState anchor_state,
        std::uint32_t initial_version,
        EntityId detached_preview_id,
        bool has_discrete_elements,
        EntityKind element_kind,
        std::span<TimeFrameIndex const> grouped_times,
        std::span<EntityId> out_element_ids,
        bool (*is_clock_hosted)(void const *, EntityId) noexcept,
        bool (*is_container_hosted)(void const *, EntityId) noexcept,
        void const * host_ctx,
        NotifyObservers notify) {
    assert(grouped_times.size() == out_element_ids.size());

    bool catalog_changed = false;
    HostedRegistrationResult result{};
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        // 1. Resolve and validate hosted TimeFrameEntity clock
        auto const tk_id = findKeyIdUnlocked(time_key);
        if (!tk_id.has_value()) {
            return result;
        }
        auto const clk_it = m_clock_key_to_meta.find(*tk_id);
        if (clk_it == m_clock_key_to_meta.end()) {
            return result;
        }
        EntityId const clock_id = m_containers[clk_it->second].container_id;
        if (!clock_id.isValid() || clock_id.id >= m_slots.size() ||
            !m_slots[clock_id.id].isAlive() ||
            (is_clock_hosted != nullptr && !is_clock_hosted(host_ctx, clock_id))) {
            return result;
        }
        result.clock_id = clock_id;

        // 2. Check whether data_key already maps to a live hosted ContainerEntity
        if (!data_key.empty()) {
            if (auto const dk_id = findKeyIdUnlocked(data_key); dk_id.has_value()) {
                if (auto const c_it = m_data_key_to_meta.find(*dk_id);
                    c_it != m_data_key_to_meta.end()) {
                    EntityId const existing_cid = m_containers[c_it->second].container_id;
                    if (existing_cid.isValid() && existing_cid.id < m_slots.size() &&
                        m_slots[existing_cid.id].isAlive() &&
                        is_container_hosted != nullptr &&
                        is_container_hosted(host_ctx, existing_cid)) {
                        result.outcome = HostedRegistrationOutcome::ExistingHostedKey;
                        result.container_id = existing_cid;
                        result.synced_version = m_slots[existing_cid.id].edit_version;
                        return result;
                    }
                }
            }
        }

        // 3. Detached preview in-place promotion fast path
        if (detached_preview_id.isValid() && detached_preview_id.id < m_slots.size()) {
            EntitySlot & pslot = m_slots[detached_preview_id.id];
            if (pslot.isAlive() && pslot.kind == EntityKind::ContainerEntity) {
                std::uint32_t const pmeta_idx = pslot.owner_or_meta_idx;
                ContainerMeta & pmeta = m_containers[pmeta_idx];
                if (pmeta.current_key_id == 0U) {
                    DataKeyId const target_key_id = internKeyUnlocked(data_key);
                    if (target_key_id == 0U || !m_data_key_to_meta.contains(target_key_id)) {
                        pmeta.current_key_id = target_key_id;
                        pmeta.data_type = data_type;
                        pmeta.clock_entity_id = clock_id;
                        if (target_key_id != 0U) {
                            m_data_key_to_meta[target_key_id] = pmeta_idx;
                            recordKeyHistoryUnlocked(target_key_id, detached_preview_id, false);
                        }
                        if (has_discrete_elements && !grouped_times.empty()) {
                            pslot.edit_version = std::max(1U, initial_version);
                            ensureIdsGroupedByTimeForMetaUnlocked(
                                    pmeta_idx, element_kind, grouped_times, out_element_ids);
                        }
                        catalog_changed = true;
                        result.outcome = HostedRegistrationOutcome::RegisteredFresh;
                        result.container_id = detached_preview_id;
                        result.synced_version = m_slots[detached_preview_id.id].edit_version;
                    }
                }
            }
        }

        // 4. Standard fresh container registration + single-lock batch element allocation
        if (result.outcome != HostedRegistrationOutcome::RegisteredFresh) {
            EntityId const cid = registerContainerOrClockUnlocked(
                    data_key,
                    EntityKind::ContainerEntity,
                    data_type,
                    clock_id,
                    anchor_state,
                    initial_version,
                    catalog_changed);
            if (cid.isValid() && cid.id < m_slots.size() && m_slots[cid.id].isAlive()) {
                m_slots[cid.id].edit_version = std::max(1U, initial_version);
                std::uint32_t const meta_idx = m_slots[cid.id].owner_or_meta_idx;
                m_containers[meta_idx].clock_entity_id = clock_id;
                m_containers[meta_idx].anchor_state = anchor_state;
                if (has_discrete_elements && !grouped_times.empty()) {
                    ensureIdsGroupedByTimeForMetaUnlocked(
                            meta_idx, element_kind, grouped_times, out_element_ids);
                }
                result.outcome = HostedRegistrationOutcome::RegisteredFresh;
                result.container_id = cid;
                result.synced_version = m_slots[cid.id].edit_version;
            }
        }
    }

    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return result;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
RevisionApplyResult EntityRegistry::applyContainerRevision(
        EntityId container_id,
        DM_DataType expected_data_type,
        EntityId new_clock_id,
        bool allow_destructive_in_memory_root_overwrite,
        bool has_discrete_elements,
        EntityKind element_kind,
        std::span<EntityId const> dropped_element_ids,
        std::span<TimeFrameIndex const> revised_grouped_times,
        std::span<EntityId> in_out_element_ids) {
    assert(revised_grouped_times.size() == in_out_element_ids.size());

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    RevisionApplyResult result{};
    if (container_id.id == 0U || container_id.id >= m_slots.size()) {
        return result;
    }
    EntitySlot const & cslot_check = m_slots[container_id.id];
    if (!cslot_check.isAlive() || cslot_check.kind != EntityKind::ContainerEntity) {
        return result;
    }

    std::uint32_t const meta_idx = cslot_check.owner_or_meta_idx;
    ContainerMeta & meta = m_containers[meta_idx];
    if (meta.data_type != expected_data_type) {
        result.status = RevisionApplyStatus::DataTypeMismatch;
        result.new_version = cslot_check.edit_version;
        result.effective_anchor_state = meta.anchor_state;
        return result;
    }

    if (meta.anchor_state == AnchorState::InMemoryRoot &&
        !allow_destructive_in_memory_root_overwrite) {
        result.status = RevisionApplyStatus::ProtectedInMemoryRoot;
        result.new_version = cslot_check.edit_version;
        result.effective_anchor_state = meta.anchor_state;
        return result;
    }

    AnchorState effective_anchor = AnchorState::LiveInMemory;
    if (meta.anchor_state == AnchorState::InMemoryRoot) {
        effective_anchor = AnchorState::InMemoryRoot;
    } else if (meta.anchor_state == AnchorState::PinnedByConsumer) {
        effective_anchor = AnchorState::PinnedByConsumer;
    }
    meta.anchor_state = effective_anchor;
    if (new_clock_id.isValid()) {
        meta.clock_entity_id = new_clock_id;
    }

    if (has_discrete_elements) {
        for (EntityId const dead_id: dropped_element_ids) {
            static_cast<void>(markDeletedSingleUnlocked(dead_id));
        }

        std::size_t const n = revised_grouped_times.size();
        std::vector<std::uint8_t> tuple_needs_reinsert(n, 0U);

        // Pass 1: erase old reverse-tuple entries for any surviving IDs whose coordinates changed
        std::int64_t prev_t = 0;
        std::int32_t local_idx = 0;
        for (std::size_t i = 0U; i < n; ++i) {
            std::int64_t const curr_t = revised_grouped_times[i].getValue();
            if (i == 0U || curr_t != prev_t) {
                prev_t = curr_t;
                local_idx = 0;
            } else {
                ++local_idx;
            }

            EntityId const eid = in_out_element_ids[i];
            if (!eid.isValid() || eid.id >= m_slots.size() || !m_slots[eid.id].isAlive()) {
                in_out_element_ids[i] = EntityId{0};
                continue;
            }
            EntitySlot const & eslot = m_slots[eid.id];
            if (isContainerLevelEntityKind(eslot.kind)) {
                in_out_element_ids[i] = EntityId{0};
                continue;
            }
            if (eslot.owner_or_meta_idx != meta_idx ||
                eslot.time_value != curr_t ||
                eslot.local_index != local_idx) {
                eraseTupleUnlocked(
                        CompactTupleKey{
                                .time_value = eslot.time_value,
                                .owner_meta_idx = eslot.owner_or_meta_idx,
                                .local_index = eslot.local_index,
                                .kind = eslot.kind},
                        static_cast<std::uint32_t>(eid.id));
                if (eslot.owner_or_meta_idx != meta_idx) {
                    assert(m_containers[eslot.owner_or_meta_idx].live_element_count > 0U);
                    --m_containers[eslot.owner_or_meta_idx].live_element_count;
                    ++m_containers[meta_idx].live_element_count;
                }
                tuple_needs_reinsert[i] = 1U;
            }
        }

        // Pass 2: update surviving slots (bump edit_version & reinsert tuple if shifted) and mint fresh IDs
        prev_t = 0;
        local_idx = 0;
        for (std::size_t i = 0U; i < n; ++i) {
            std::int64_t const curr_t = revised_grouped_times[i].getValue();
            if (i == 0U || curr_t != prev_t) {
                prev_t = curr_t;
                local_idx = 0;
            } else {
                ++local_idx;
            }

            EntityId const eid = in_out_element_ids[i];
            if (eid.isValid()) {
                EntitySlot & eslot = m_slots[eid.id];
                eslot.owner_or_meta_idx = meta_idx;
                eslot.time_value = curr_t;
                eslot.local_index = local_idx;
                ++eslot.edit_version;
                if (tuple_needs_reinsert[i] != 0U) {
                    insertOrAssignTupleUnlocked(
                            CompactTupleKey{
                                    .time_value = curr_t,
                                    .owner_meta_idx = meta_idx,
                                    .local_index = local_idx,
                                    .kind = eslot.kind},
                            static_cast<std::uint32_t>(eid.id));
                }
            } else {
                in_out_element_ids[i] =
                        ensureIdForMetaUnlocked(meta_idx, element_kind, curr_t, local_idx);
            }
        }
    }

    std::uint32_t const next_ver = ++m_slots[container_id.id].edit_version;
    result.status = RevisionApplyStatus::Applied;
    result.new_version = next_ver;
    result.effective_anchor_state = effective_anchor;
    return result;
}

void EntityRegistry::setEditVersion(EntityId id, std::uint32_t version) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id > 0U && id.id < m_slots.size() && m_slots[id.id].isAlive()) {
        m_slots[id.id].edit_version = std::max(1U, version);
    }
}

bool EntityRegistry::isAlive(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    return id.id > 0U && id.id < m_slots.size() && m_slots[id.id].isAlive();
}

std::uint32_t EntityRegistry::editVersion(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return 0U;
    }
    return m_slots[id.id].edit_version;
}

VersionedEntityId EntityRegistry::versionedId(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return VersionedEntityId{};
    }
    return VersionedEntityId{.id = id, .version = m_slots[id.id].edit_version};
}

void EntityRegistry::bumpVersion(EntityId id) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id > 0U && id.id < m_slots.size() && m_slots[id.id].isAlive()) {
        ++m_slots[id.id].edit_version;
    }
}

void EntityRegistry::bumpVersions(std::span<EntityId const> ids) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    for (EntityId const id: ids) {
        if (id.id > 0U && id.id < m_slots.size() && m_slots[id.id].isAlive()) {
            ++m_slots[id.id].edit_version;
        }
    }
}

std::size_t EntityRegistry::slotCount() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    return m_slots.size() > 1U ? (m_slots.size() - 1U) : 0U;
}

std::size_t EntityRegistry::memoryUsageBytes() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::size_t bytes = 0U;
    bytes += m_slots.capacity() * sizeof(EntitySlot);
    bytes += m_containers.capacity() * sizeof(ContainerMeta);
    bytes += m_tuple_buckets.capacity() * sizeof(std::uint32_t);
    bytes += m_key_names.capacity() * sizeof(std::string);
    for (std::string const & s: m_key_names) {
        if (s.capacity() > 15U) {
            bytes += s.capacity() + 1U;
        }
    }
    bytes += m_key_to_id.bucket_count() * sizeof(void *) +
             m_key_to_id.size() * (sizeof(std::pair<std::string const, DataKeyId>) + 16U);
    bytes += m_data_key_to_meta.bucket_count() * sizeof(void *) +
             m_data_key_to_meta.size() * (sizeof(std::pair<DataKeyId const, std::uint32_t>) + 16U);
    bytes += m_clock_key_to_meta.bucket_count() * sizeof(void *) +
             m_clock_key_to_meta.size() * (sizeof(std::pair<DataKeyId const, std::uint32_t>) + 16U);
    bytes += m_data_key_history.bucket_count() * sizeof(void *);
    for (auto const & [_, vec]: m_data_key_history) {
        bytes += sizeof(std::pair<DataKeyId const, std::vector<EntityId>>) + 16U +
                 vec.capacity() * sizeof(EntityId);
    }
    bytes += m_clock_key_history.bucket_count() * sizeof(void *);
    for (auto const & [_, vec]: m_clock_key_history) {
        bytes += sizeof(std::pair<DataKeyId const, std::vector<EntityId>>) + 16U +
                 vec.capacity() * sizeof(EntityId);
    }
    return bytes;
}

void EntityRegistry::clear() {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    resetUnlocked();
}

std::weak_ptr<EntityRegistry *> EntityRegistry::stackLifetimeToken() {
    std::scoped_lock const lock(m_mutex);
    if (!m_stack_token) {
        m_stack_token = std::make_shared<EntityRegistry *>(this);
    }
    return m_stack_token;
}

LockedEntityRegistry acquireContainerRegistry(ContainerIdentity const & identity) noexcept {
    if (!identity.container_id.isValid()) {
        return {};
    }
    if (auto sp = identity.registry.lock()) {
        EntityRegistry * const raw = sp.get();
        return LockedEntityRegistry{
                .shared_owner = std::move(sp),
                .stack_token = {},
                .ptr = raw};
    }
    if (auto tok = identity.stack_registry_token.lock()) {
        EntityRegistry * const raw = *tok;
        if (raw != nullptr) {
            return LockedEntityRegistry{
                    .shared_owner = {},
                    .stack_token = std::move(tok),
                    .ptr = raw};
        }
    }
    return {};
}

void bindContainerIdentityToRegistry(
        ContainerIdentity & identity,
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        bool owns_detached_preview_slot,
        std::uint32_t synced_version) noexcept {
    if (!registry || !container_id.isValid()) {
        identity.unbindPreservingVersion();
        return;
    }
    if (identity.owns_detached_preview_slot && identity.container_id != container_id) {
        identity.unbindPreservingVersion();
    }
    identity.registry = registry;
    identity.stack_registry_token.reset();
    identity.container_id = container_id;
    if (synced_version > 0U) {
        identity.edit_version = synced_version;
    }
    identity.sync_version_fn = &syncContainerVersionCallback;
    identity.release_preview_fn =
            owns_detached_preview_slot ? &releaseDetachedPreviewCallback : nullptr;
    identity.owns_detached_preview_slot = owns_detached_preview_slot;
}

void bindContainerIdentityToRawRegistry(
        ContainerIdentity & identity,
        EntityRegistry * registry,
        EntityId container_id,
        bool owns_detached_preview_slot) noexcept {
    if (registry == nullptr || !container_id.isValid()) {
        identity.unbindPreservingVersion();
        return;
    }
    if (auto weak_self = registry->weak_from_this(); !weak_self.expired()) {
        if (auto sp = weak_self.lock()) {
            bindContainerIdentityToRegistry(
                    identity, sp, container_id, owns_detached_preview_slot);
            return;
        }
    }
    if (identity.owns_detached_preview_slot && identity.container_id != container_id) {
        identity.unbindPreservingVersion();
    }
    identity.registry.reset();
    identity.stack_registry_token = registry->stackLifetimeToken();
    identity.container_id = container_id;
    identity.sync_version_fn = &syncContainerVersionCallback;
    identity.release_preview_fn =
            owns_detached_preview_slot ? &releaseDetachedPreviewCallback : nullptr;
    identity.owns_detached_preview_slot = owns_detached_preview_slot;
}

EntityId registerDetachedPreviewContainer(
        ContainerIdentity & identity,
        std::shared_ptr<EntityRegistry> const & registry,
        DM_DataType data_type,
        EntityId clock_entity_id) {
    if (!registry) {
        identity.unbindPreservingVersion();
        return EntityId{0};
    }

    // Single-slot reuse across 60 FPS preview updates: if already holding a live unnamed
    // preview slot on this exact registry, update in place with zero new arena allocations.
    if (identity.owns_detached_preview_slot && identity.container_id.isValid()) {
        if (auto const existing_reg = identity.registry.lock();
            existing_reg.get() == registry.get() &&
            registry->isAlive(identity.container_id) &&
            registry->containerName(identity.container_id).empty()) {
            if (clock_entity_id.isValid()) {
                registry->setContainerClock(identity.container_id, clock_entity_id);
            }
            identity.bumpVersion();
            return identity.container_id;
        }
    }

    EntityId const cid = registry->registerContainer(
            "",
            data_type,
            clock_entity_id,
            AnchorState::LiveInMemory,
            NotifyObservers::No,
            identity.edit_version);
    bindContainerIdentityToRegistry(identity, registry, cid, /*owns_detached_preview_slot=*/true);
    return cid;
}
