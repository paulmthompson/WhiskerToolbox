/**
 * @file EntityRegistry.cpp
 * @brief Flat-arena implementation of EntityRegistry with 12-byte coordinate-free EntitySlots,
 *        interned keys, ContainerMeta catalog, zero-hash-insert batch element minting, and a
 *        dedicated sparse TimeEntity bidirectional index.
 */
#include "EntityRegistry.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <mutex>
#include <ranges>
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

    m_time_forward_buckets.clear();
    m_time_forward_live_count = 0U;
    m_time_forward_tombstone_count = 0U;

    m_time_slot_buckets.clear();
    m_time_slot_count = 0U;
}

std::size_t EntityRegistry::hashTimeEntityForward(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex frame_index) noexcept {
    auto h = static_cast<std::uint64_t>(frame_index.getValue());
    h ^= (static_cast<std::uint64_t>(clock_meta_idx) * 0x9e3779b97f4a7c15ULL) +
         (h << 6U) + (h >> 2U);
    h ^= h >> 30U;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27U;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31U;
    return static_cast<std::size_t>(h);
}

std::size_t EntityRegistry::hashSlotIndex(std::uint32_t slot_idx) noexcept {
    auto h = static_cast<std::uint64_t>(slot_idx) * 0x9e3779b97f4a7c15ULL;
    h ^= h >> 30U;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27U;
    return static_cast<std::size_t>(h);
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
            .origin = ContainerOrigin::ManualInMemory,
            .head_op_id = 0U,
            .merkle_hash = 0ULL,
            .live_element_count = 0U,
            .container_kind = is_clock ? EntityKind::TimeFrameEntity : EntityKind::ContainerEntity});
    alias_map.emplace(key_id, meta_idx);
    return meta_idx;
}

std::uint32_t EntityRegistry::resolveOwnerMetaForContainerUnlocked(
        EntityId owner_container_id,
        EntityKind required_container_kind) const noexcept {
    if (owner_container_id.id == 0U || owner_container_id.id >= m_slots.size()) {
        return 0U;
    }
    EntitySlot const & owner_slot = m_slots[owner_container_id.id];
    if (owner_slot.kind != required_container_kind || !owner_slot.isAlive()) {
        return 0U;
    }
    return owner_slot.owner_or_meta_idx;
}

// ============================================================================
// Coordinate-Free Discrete Element Minting (0 Hash Table Inserts)
// ============================================================================

EntityId EntityRegistry::mintElementIdForMetaUnlocked(std::uint32_t meta_idx, EntityKind kind) {
    assert(isDiscreteElementEntityKind(kind));
    assert(meta_idx > 0U && meta_idx < m_containers.size());
    assert(m_slots.size() < static_cast<std::size_t>(kTombstoneSlot));

    auto const raw_id = static_cast<std::uint32_t>(m_slots.size());
    m_slots.push_back(EntitySlot{
            .edit_version = 1U,
            .owner_or_meta_idx = meta_idx,
            .kind = kind,
            .flags = EntitySlot::kAliveFlag,
            .reserved = 0U});
    ++m_containers[meta_idx].live_element_count;
    return EntityId{raw_id};
}

void EntityRegistry::mintElementIdsForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        std::span<EntityId> out_ids) {
    assert(isDiscreteElementEntityKind(kind));
    assert(meta_idx > 0U && meta_idx < m_containers.size());
    std::size_t const n = out_ids.size();
    if (n == 0U) {
        return;
    }
    assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneSlot));

    std::size_t const base_idx = m_slots.size();
    m_slots.resize(
            base_idx + n,
            EntitySlot{
                    .edit_version = 1U,
                    .owner_or_meta_idx = meta_idx,
                    .kind = kind,
                    .flags = EntitySlot::kAliveFlag,
                    .reserved = 0U});
    for (std::size_t i = 0U; i < n; ++i) {
        out_ids[i] = EntityId{base_idx + i};
    }
    m_containers[meta_idx].live_element_count += n;
}

void EntityRegistry::ensureContainerElementIdsForMetaUnlocked(
        std::uint32_t meta_idx,
        EntityKind kind,
        std::span<EntityId> in_out_ids) {
    assert(isDiscreteElementEntityKind(kind));
    assert(meta_idx > 0U && meta_idx < m_containers.size());
    std::size_t const n = in_out_ids.size();
    if (n == 0U) {
        return;
    }

    // Fast path: if zero entries are already live & owned by this container, mint contiguous [base, base + N)
    bool any_already_owned = false;
    for (EntityId const eid: in_out_ids) {
        if (eid.id > 0U && eid.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[eid.id];
            if (slot.isAlive() && slot.owner_or_meta_idx == meta_idx && slot.kind == kind) {
                any_already_owned = true;
                break;
            }
        }
    }
    if (!any_already_owned) {
        mintElementIdsForMetaUnlocked(meta_idx, kind, in_out_ids);
        return;
    }

    for (EntityId & eid: in_out_ids) {
        if (eid.id > 0U && eid.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[eid.id];
            if (slot.isAlive() && slot.owner_or_meta_idx == meta_idx && slot.kind == kind) {
                continue;
            }
        }
        eid = mintElementIdForMetaUnlocked(meta_idx, kind);
    }
}

EntityId EntityRegistry::mintElementId(EntityId owner_container_id, EntityKind kind) {
    assert(isDiscreteElementEntityKind(kind));

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx =
            resolveOwnerMetaForContainerUnlocked(owner_container_id, EntityKind::ContainerEntity);
    assert(meta_idx != 0U && "mintElementId(owner_container_id, ...): invalid live ContainerEntity");
    if (meta_idx == 0U) {
        return EntityId{0};
    }
    return mintElementIdForMetaUnlocked(meta_idx, kind);
}

EntityId EntityRegistry::mintElementId(std::string_view data_key, EntityKind kind) {
    assert(isDiscreteElementEntityKind(kind));

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, /*is_clock=*/false);
    return mintElementIdForMetaUnlocked(meta_idx, kind);
}

void EntityRegistry::mintElementIds(
        EntityId owner_container_id,
        EntityKind kind,
        std::span<EntityId> out_ids) {
    assert(isDiscreteElementEntityKind(kind));
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx =
            resolveOwnerMetaForContainerUnlocked(owner_container_id, EntityKind::ContainerEntity);
    assert(meta_idx != 0U && "mintElementIds(owner_container_id, ...): invalid live ContainerEntity");
    if (meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    mintElementIdsForMetaUnlocked(meta_idx, kind, out_ids);
}

void EntityRegistry::mintElementIds(
        std::string_view data_key,
        EntityKind kind,
        std::span<EntityId> out_ids) {
    assert(isDiscreteElementEntityKind(kind));
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    DataKeyId const key_id = internKeyUnlocked(data_key);
    std::uint32_t const meta_idx = ensureOrGetOwnerMetaForKeyUnlocked(key_id, /*is_clock=*/false);
    mintElementIdsForMetaUnlocked(meta_idx, kind, out_ids);
}

void EntityRegistry::ensureContainerElementIds(
        EntityId owner_container_id,
        EntityKind kind,
        std::span<EntityId> in_out_ids) {
    assert(isDiscreteElementEntityKind(kind));
    if (in_out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const meta_idx =
            resolveOwnerMetaForContainerUnlocked(owner_container_id, EntityKind::ContainerEntity);
    assert(meta_idx != 0U &&
           "ensureContainerElementIds(owner_container_id, ...): invalid live ContainerEntity");
    if (meta_idx == 0U) {
        std::ranges::fill(in_out_ids, EntityId{0});
        return;
    }
    ensureContainerElementIdsForMetaUnlocked(meta_idx, kind, in_out_ids);
}

// ============================================================================
// Dedicated Sparse TimeEntity Bidirectional Tables
// ============================================================================

EntityId EntityRegistry::findTimeEntityUnlocked(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex frame_index) const noexcept {
    if (m_time_forward_buckets.empty()) {
        return EntityId{0};
    }
    std::int64_t const frame_value = frame_index.getValue();
    std::size_t const mask = m_time_forward_buckets.size() - 1U;
    std::size_t idx = hashTimeEntityForward(clock_meta_idx, frame_index) & mask;
    for (std::size_t step = 1U; step <= m_time_forward_buckets.size(); ++step) {
        TimeEntityForwardBucket const & b = m_time_forward_buckets[idx];
        if (b.slot_idx == kEmptySlot) {
            return EntityId{0};
        }
        if (b.slot_idx != kTombstoneSlot &&
            b.clock_meta_idx == clock_meta_idx &&
            b.frame_value == frame_value &&
            m_slots[b.slot_idx].isAlive()) {
            return EntityId{b.slot_idx};
        }
        idx = (idx + step) & mask;
    }
    return EntityId{0};
}

void EntityRegistry::rebuildTimeForwardTableUnlocked(std::size_t new_bucket_count) {
    assert((new_bucket_count & (new_bucket_count - 1U)) == 0U && new_bucket_count >= 16U);
    if (m_time_forward_live_count == 0U) {
        m_time_forward_buckets.assign(new_bucket_count, TimeEntityForwardBucket{});
        m_time_forward_tombstone_count = 0U;
        return;
    }

    std::vector<TimeEntityForwardBucket> next(new_bucket_count);
    std::size_t const mask = new_bucket_count - 1U;
    std::size_t reinserted = 0U;

    for (TimeEntityForwardBucket const & old_b: m_time_forward_buckets) {
        if (old_b.slot_idx == kEmptySlot || old_b.slot_idx == kTombstoneSlot) {
            continue;
        }
        if (!m_slots[old_b.slot_idx].isAlive()) {
            continue;
        }
        std::size_t idx = hashTimeEntityForward(
                                  old_b.clock_meta_idx,
                                  TimeFrameIndex{old_b.frame_value}) &
                          mask;
        for (std::size_t step = 1U;; ++step) {
            if (next[idx].slot_idx == kEmptySlot) {
                next[idx] = old_b;
                ++reinserted;
                break;
            }
            idx = (idx + step) & mask;
        }
    }

    m_time_forward_buckets = std::move(next);
    m_time_forward_live_count = reinserted;
    m_time_forward_tombstone_count = 0U;
}

void EntityRegistry::rehashTimeForwardIfNeededUnlocked(std::size_t additional_live) {
    if (additional_live == 0U) {
        return;
    }
    std::size_t const needed_with_tombstones =
            (m_time_forward_live_count + m_time_forward_tombstone_count + additional_live) * 2U;
    if (!m_time_forward_buckets.empty() && needed_with_tombstones <= m_time_forward_buckets.size()) {
        return;
    }
    std::size_t const needed_live = (m_time_forward_live_count + additional_live) * 2U;
    std::size_t next_cap = m_time_forward_buckets.empty() ? 64U : m_time_forward_buckets.size();
    if (!m_time_forward_buckets.empty() &&
        (m_time_forward_live_count + additional_live) * 4U > m_time_forward_buckets.size()) {
        next_cap *= 2U;
    }
    while (next_cap < needed_live) {
        next_cap *= 2U;
    }
    rebuildTimeForwardTableUnlocked(next_cap);
}

void EntityRegistry::insertTimeEntityForwardUnlocked(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex frame_index,
        std::uint32_t slot_idx) {
    assert(slot_idx != kEmptySlot && slot_idx != kTombstoneSlot);
    rehashTimeForwardIfNeededUnlocked(1U);

    std::int64_t const frame_value = frame_index.getValue();
    std::size_t const mask = m_time_forward_buckets.size() - 1U;
    std::size_t idx = hashTimeEntityForward(clock_meta_idx, frame_index) & mask;
    std::optional<std::size_t> first_tombstone;

    for (std::size_t step = 1U;; ++step) {
        TimeEntityForwardBucket & b = m_time_forward_buckets[idx];
        if (b.slot_idx == kEmptySlot) {
            std::size_t const dst = first_tombstone.value_or(idx);
            m_time_forward_buckets[dst] = TimeEntityForwardBucket{
                    .frame_value = frame_value,
                    .clock_meta_idx = clock_meta_idx,
                    .slot_idx = slot_idx};
            if (first_tombstone.has_value()) {
                --m_time_forward_tombstone_count;
            }
            ++m_time_forward_live_count;
            return;
        }
        if (b.slot_idx == kTombstoneSlot) {
            if (!first_tombstone.has_value()) {
                first_tombstone = idx;
            }
        } else if (b.clock_meta_idx == clock_meta_idx && b.frame_value == frame_value) {
            b.slot_idx = slot_idx;
            return;
        }
        idx = (idx + step) & mask;
    }
}

void EntityRegistry::eraseTimeEntityForwardUnlocked(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex frame_index,
        std::uint32_t expected_slot_idx) noexcept {
    if (m_time_forward_buckets.empty()) {
        return;
    }
    std::size_t const mask = m_time_forward_buckets.size() - 1U;
    std::size_t idx = hashTimeEntityForward(clock_meta_idx, frame_index) & mask;

    for (std::size_t step = 1U; step <= m_time_forward_buckets.size(); ++step) {
        TimeEntityForwardBucket & b = m_time_forward_buckets[idx];
        if (b.slot_idx == kEmptySlot) {
            return;
        }
        if (b.slot_idx == expected_slot_idx) {
            b.slot_idx = kTombstoneSlot;
            --m_time_forward_live_count;
            ++m_time_forward_tombstone_count;
            return;
        }
        idx = (idx + step) & mask;
    }
}

void EntityRegistry::reserveTimeSlotFramesUnlocked(std::size_t additional_entries) {
    if (additional_entries == 0U) {
        return;
    }
    std::size_t const required = (m_time_slot_count + additional_entries) * 2U;
    if (!m_time_slot_buckets.empty() && required <= m_time_slot_buckets.size()) {
        return;
    }
    std::size_t next_cap = m_time_slot_buckets.empty() ? 64U : m_time_slot_buckets.size() * 2U;
    while (next_cap < required) {
        next_cap *= 2U;
    }

    std::vector<TimeEntitySlotBucket> next(next_cap);
    std::size_t const mask = next_cap - 1U;
    for (TimeEntitySlotBucket const & old_b: m_time_slot_buckets) {
        if (old_b.slot_idx == kEmptySlot) {
            continue;
        }
        std::size_t idx = hashSlotIndex(old_b.slot_idx) & mask;
        for (std::size_t step = 1U;; ++step) {
            if (next[idx].slot_idx == kEmptySlot) {
                next[idx] = old_b;
                break;
            }
            idx = (idx + step) & mask;
        }
    }
    m_time_slot_buckets = std::move(next);
}

void EntityRegistry::recordTimeSlotFrameUnlocked(
        std::uint32_t slot_idx,
        TimeFrameIndex frame_index) {
    reserveTimeSlotFramesUnlocked(1U);
    std::int64_t const frame_value = frame_index.getValue();
    std::size_t const mask = m_time_slot_buckets.size() - 1U;
    std::size_t idx = hashSlotIndex(slot_idx) & mask;
    for (std::size_t step = 1U;; ++step) {
        TimeEntitySlotBucket & b = m_time_slot_buckets[idx];
        if (b.slot_idx == kEmptySlot) {
            b.slot_idx = slot_idx;
            b.frame_value = frame_value;
            ++m_time_slot_count;
            return;
        }
        if (b.slot_idx == slot_idx) {
            b.frame_value = frame_value;
            return;
        }
        idx = (idx + step) & mask;
    }
}

std::optional<TimeFrameIndex> EntityRegistry::findTimeSlotFrameUnlocked(
        std::uint32_t slot_idx) const noexcept {
    if (slot_idx == kEmptySlot || m_time_slot_buckets.empty()) {
        return std::nullopt;
    }
    std::size_t const mask = m_time_slot_buckets.size() - 1U;
    std::size_t idx = hashSlotIndex(slot_idx) & mask;
    for (std::size_t step = 1U; step <= m_time_slot_buckets.size(); ++step) {
        TimeEntitySlotBucket const & b = m_time_slot_buckets[idx];
        if (b.slot_idx == kEmptySlot) {
            return std::nullopt;
        }
        if (b.slot_idx == slot_idx) {
            return TimeFrameIndex{b.frame_value};
        }
        idx = (idx + step) & mask;
    }
    return std::nullopt;
}

EntityId EntityRegistry::ensureTimeEntityForMetaUnlocked(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex frame_index) {
    assert(clock_meta_idx > 0U && clock_meta_idx < m_containers.size());
    assert(m_containers[clock_meta_idx].container_kind == EntityKind::TimeFrameEntity);

    if (EntityId const existing = findTimeEntityUnlocked(clock_meta_idx, frame_index);
        existing.isValid()) {
        return existing;
    }

    assert(m_slots.size() < static_cast<std::size_t>(kTombstoneSlot));
    auto const raw_id = static_cast<std::uint32_t>(m_slots.size());
    m_slots.push_back(EntitySlot{
            .edit_version = 1U,
            .owner_or_meta_idx = clock_meta_idx,
            .kind = EntityKind::TimeEntity,
            .flags = EntitySlot::kAliveFlag,
            .reserved = 0U});
    ++m_containers[clock_meta_idx].live_element_count;

    insertTimeEntityForwardUnlocked(clock_meta_idx, frame_index, raw_id);
    recordTimeSlotFrameUnlocked(raw_id, frame_index);
    return EntityId{raw_id};
}

void EntityRegistry::ensureSequentialTimeEntitiesForMetaUnlocked(
        std::uint32_t clock_meta_idx,
        TimeFrameIndex start_frame,
        std::span<EntityId> out_ids) {
    std::size_t const n = out_ids.size();
    if (n == 0U) {
        return;
    }

    std::int64_t const base_frame = start_frame.getValue();
    if (m_containers[clock_meta_idx].live_element_count == 0U) {
        assert(m_slots.size() + n <= static_cast<std::size_t>(kTombstoneSlot));
        rehashTimeForwardIfNeededUnlocked(n);
        reserveTimeSlotFramesUnlocked(n);

        std::size_t const base_idx = m_slots.size();
        m_slots.resize(
                base_idx + n,
                EntitySlot{
                        .edit_version = 1U,
                        .owner_or_meta_idx = clock_meta_idx,
                        .kind = EntityKind::TimeEntity,
                        .flags = EntitySlot::kAliveFlag,
                        .reserved = 0U});

        for (std::size_t i = 0U; i < n; ++i) {
            auto const raw_id = static_cast<std::uint32_t>(base_idx + i);
            TimeFrameIndex const curr_frame{base_frame + static_cast<std::int64_t>(i)};
            out_ids[i] = EntityId{raw_id};
            insertTimeEntityForwardUnlocked(clock_meta_idx, curr_frame, raw_id);
            recordTimeSlotFrameUnlocked(raw_id, curr_frame);
        }
        m_containers[clock_meta_idx].live_element_count += n;
        return;
    }

    for (std::size_t i = 0U; i < n; ++i) {
        TimeFrameIndex const curr_frame{base_frame + static_cast<std::int64_t>(i)};
        out_ids[i] = ensureTimeEntityForMetaUnlocked(clock_meta_idx, curr_frame);
    }
}

EntityId EntityRegistry::ensureTimeEntityId(EntityId clock_entity_id, TimeFrameIndex frame_index) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const clock_meta_idx =
            resolveOwnerMetaForContainerUnlocked(clock_entity_id, EntityKind::TimeFrameEntity);
    assert(clock_meta_idx != 0U &&
           "ensureTimeEntityId(clock_entity_id, ...): invalid live TimeFrameEntity");
    if (clock_meta_idx == 0U) {
        return EntityId{0};
    }
    return ensureTimeEntityForMetaUnlocked(clock_meta_idx, frame_index);
}

EntityId EntityRegistry::ensureTimeEntityId(std::string_view time_key, TimeFrameIndex frame_index) {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    DataKeyId const key_id = internKeyUnlocked(time_key);
    std::uint32_t const clock_meta_idx =
            ensureOrGetOwnerMetaForKeyUnlocked(key_id, /*is_clock=*/true);
    return ensureTimeEntityForMetaUnlocked(clock_meta_idx, frame_index);
}

void EntityRegistry::ensureSequentialTimeEntityIds(
        EntityId clock_entity_id,
        TimeFrameIndex start_frame,
        std::span<EntityId> out_ids) {
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const clock_meta_idx =
            resolveOwnerMetaForContainerUnlocked(clock_entity_id, EntityKind::TimeFrameEntity);
    assert(clock_meta_idx != 0U &&
           "ensureSequentialTimeEntityIds(clock_entity_id, ...): invalid live TimeFrameEntity");
    if (clock_meta_idx == 0U) {
        std::ranges::fill(out_ids, EntityId{0});
        return;
    }
    ensureSequentialTimeEntitiesForMetaUnlocked(clock_meta_idx, start_frame, out_ids);
}

void EntityRegistry::ensureSequentialTimeEntityIds(
        std::string_view time_key,
        TimeFrameIndex start_frame,
        std::span<EntityId> out_ids) {
    if (out_ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    DataKeyId const key_id = internKeyUnlocked(time_key);
    std::uint32_t const clock_meta_idx =
            ensureOrGetOwnerMetaForKeyUnlocked(key_id, /*is_clock=*/true);
    ensureSequentialTimeEntitiesForMetaUnlocked(clock_meta_idx, start_frame, out_ids);
}

EntityId EntityRegistry::findTimeEntityId(
        EntityId clock_entity_id,
        TimeFrameIndex frame_index) const {
    if (!clock_entity_id.isValid()) {
        return EntityId{0};
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const clock_meta_idx =
            resolveOwnerMetaForContainerUnlocked(clock_entity_id, EntityKind::TimeFrameEntity);
    if (clock_meta_idx == 0U) {
        return EntityId{0};
    }
    return findTimeEntityUnlocked(clock_meta_idx, frame_index);
}

EntityId EntityRegistry::findTimeEntityId(
        std::string_view time_key,
        TimeFrameIndex frame_index) const {
    if (time_key.empty()) {
        return EntityId{0};
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    auto const key_id_opt = findKeyIdUnlocked(time_key);
    if (!key_id_opt.has_value()) {
        return EntityId{0};
    }
    auto const meta_it = m_clock_key_to_meta.find(*key_id_opt);
    if (meta_it == m_clock_key_to_meta.end()) {
        return EntityId{0};
    }
    return findTimeEntityUnlocked(meta_it->second, frame_index);
}

// ============================================================================
// Container & TimeFrame Catalog Registration
// ============================================================================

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
        ContainerOrigin origin,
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
                    existing_meta.origin != origin) {
                    existing_meta.data_type = data_type;
                    existing_meta.clock_entity_id = target_clock;
                    existing_meta.origin = origin;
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
                .origin = origin,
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
        promoted.origin = origin;
        promoted.container_kind = container_kind;
    }

    assert(m_slots.size() < static_cast<std::size_t>(kTombstoneSlot));
    auto const raw_id = static_cast<std::uint32_t>(m_slots.size());
    EntityId const id{raw_id};

    m_slots.push_back(EntitySlot{
            .edit_version = std::max(1U, initial_version),
            .owner_or_meta_idx = meta_idx,
            .kind = container_kind,
            .flags = EntitySlot::kAliveFlag,
            .reserved = 0U});
    m_containers[meta_idx].container_id = id;
    recordKeyHistoryUnlocked(key_id, id, is_clock);
    out_catalog_changed = true;
    return id;
}

EntityId EntityRegistry::registerContainer(std::string_view data_key,
                                           DM_DataType data_type,
                                           EntityId clock_entity_id,
                                           NotifyObservers notify,
                                           std::uint32_t initial_version,
                                           ContainerOrigin origin) {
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
                origin,
                initial_version,
                catalog_changed);
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

EntityId EntityRegistry::registerContainerWithElements(
        std::string_view data_key,
        DM_DataType data_type,
        EntityId clock_entity_id,
        std::uint32_t initial_version,
        EntityKind element_kind,
        std::span<EntityId> out_element_ids,
        NotifyObservers notify,
        ContainerOrigin origin) {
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
                origin,
                initial_version,
                catalog_changed);
        if (id.isValid() && id.id < m_slots.size() && m_slots[id.id].isAlive()) {
            m_slots[id.id].edit_version = std::max(1U, initial_version);
            if (!out_element_ids.empty()) {
                std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
                mintElementIdsForMetaUnlocked(meta_idx, element_kind, out_element_ids);
            }
        }
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

EntityId EntityRegistry::registerTimeFrame(std::string_view time_key,
                                           ContainerOrigin origin,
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
                origin,
                initial_version,
                catalog_changed);
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
    return id;
}

// ============================================================================
// Lookups & Ownership Introspection
// ============================================================================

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

std::optional<LiveEntityOwnership> EntityRegistry::findLiveOwnership(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (!slot.isAlive()) {
        return std::nullopt;
    }
    ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
    EntityId const clock_id =
            (slot.kind == EntityKind::TimeEntity || slot.kind == EntityKind::TimeFrameEntity)
                    ? meta.container_id
                    : meta.clock_entity_id;
    return LiveEntityOwnership{
            .owner_container_id = meta.container_id,
            .clock_entity_id = clock_id,
            .owner_key_id = meta.current_key_id,
            .kind = slot.kind,
            .edit_version = slot.edit_version};
}

std::optional<TimeEntityLocation> EntityRegistry::findLiveTimeEntity(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    EntitySlot const & slot = m_slots[id.id];
    if (!slot.isAlive() || slot.kind != EntityKind::TimeEntity) {
        return std::nullopt;
    }
    auto const frame_opt = findTimeSlotFrameUnlocked(static_cast<std::uint32_t>(id.id));
    if (!frame_opt.has_value()) {
        return std::nullopt;
    }
    ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
    return TimeEntityLocation{
            .clock_entity_id = meta.container_id,
            .clock_key_id = meta.current_key_id,
            .frame_index = *frame_opt,
            .edit_version = slot.edit_version};
}

void EntityRegistry::resolveBatchRouting(
        std::span<EntityId const> ids,
        std::span<ResolvedEntityRouting> out_routing) const {
    assert(ids.size() == out_routing.size());
    if (ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    for (std::size_t i = 0U; i < ids.size(); ++i) {
        EntityId const id = ids[i];
        if (id.id == 0U || id.id >= m_slots.size()) {
            out_routing[i] = ResolvedEntityRouting{};
            continue;
        }
        EntitySlot const & slot = m_slots[id.id];
        if (!slot.isAlive()) {
            out_routing[i] = ResolvedEntityRouting{.kind = slot.kind, .alive = false};
            continue;
        }
        ContainerMeta const & meta = m_containers[slot.owner_or_meta_idx];
        EntityId const clock_id =
                (slot.kind == EntityKind::TimeEntity || slot.kind == EntityKind::TimeFrameEntity)
                        ? meta.container_id
                        : meta.clock_entity_id;
        TimeFrameIndex tf_frame{-1};
        if (slot.kind == EntityKind::TimeEntity) {
            if (auto const frame_opt =
                        findTimeSlotFrameUnlocked(static_cast<std::uint32_t>(id.id))) {
                tf_frame = *frame_opt;
            }
        }
        out_routing[i] = ResolvedEntityRouting{
                .owner_container_id = meta.container_id,
                .clock_entity_id = clock_id,
                .kind = slot.kind,
                .alive = true,
                .time_entity_frame = tf_frame};
    }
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
    std::optional<TimeFrameIndex> frame_opt;
    if (slot.kind == EntityKind::TimeEntity) {
        frame_opt = findTimeSlotFrameUnlocked(static_cast<std::uint32_t>(id.id));
    }
    return HistoricalEntityRecord{
            .owner_container_id = meta.container_id,
            .clock_entity_id = clock_id,
            .current_owner_key_id = meta.current_key_id,
            .kind = slot.kind,
            .is_alive = slot.isAlive(),
            .time_entity_frame = frame_opt,
            .edit_version = slot.edit_version};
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

// ============================================================================
// Pure Ownership Transfer & Container Naming
// ============================================================================

void EntityRegistry::rebindElementOwnerUnlocked(
        EntityId id,
        std::uint32_t new_meta_idx) noexcept {
    if (id.id == 0U || id.id >= m_slots.size() || new_meta_idx == 0U) {
        return;
    }
    EntitySlot & slot = m_slots[id.id];
    if (!isDiscreteElementEntityKind(slot.kind) || slot.owner_or_meta_idx == new_meta_idx) {
        return;
    }
    if (slot.isAlive()) {
        assert(m_containers[slot.owner_or_meta_idx].live_element_count > 0U);
        --m_containers[slot.owner_or_meta_idx].live_element_count;
        ++m_containers[new_meta_idx].live_element_count;
    }
    slot.owner_or_meta_idx = new_meta_idx;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void EntityRegistry::rebindOwner(EntityId id, EntityId new_owner_container_id) {
    if (!id.isValid()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const target_meta_idx =
            new_owner_container_id.isValid()
                    ? resolveOwnerMetaForContainerUnlocked(
                              new_owner_container_id, EntityKind::ContainerEntity)
                    : ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId{0}, /*is_clock=*/false);
    if (target_meta_idx == 0U) {
        return;
    }
    rebindElementOwnerUnlocked(id, target_meta_idx);
}

void EntityRegistry::rebindOwners(
        std::span<EntityId const> ids,
        EntityId new_owner_container_id) {
    if (ids.empty()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::uint32_t const target_meta_idx =
            new_owner_container_id.isValid()
                    ? resolveOwnerMetaForContainerUnlocked(
                              new_owner_container_id, EntityKind::ContainerEntity)
                    : ensureOrGetOwnerMetaForKeyUnlocked(DataKeyId{0}, /*is_clock=*/false);
    if (target_meta_idx == 0U) {
        return;
    }
    for (EntityId const id: ids) {
        rebindElementOwnerUnlocked(id, target_meta_idx);
    }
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

// ============================================================================
// Tombstoning, Revisions, & Diagnostics
// ============================================================================

bool EntityRegistry::markDeletedSingleUnlocked(EntityId id) {
    if (id.id == 0U || id.id >= m_slots.size()) {
        return false;
    }
    EntitySlot & slot = m_slots[id.id];
    if (!slot.isAlive()) {
        return false;
    }

    slot.flags = static_cast<std::uint8_t>(slot.flags & ~EntitySlot::kAliveFlag);

    if (slot.kind == EntityKind::TimeEntity) {
        auto const raw_id = static_cast<std::uint32_t>(id.id);
        if (auto const frame_opt = findTimeSlotFrameUnlocked(raw_id)) {
            eraseTimeEntityForwardUnlocked(slot.owner_or_meta_idx, *frame_opt, raw_id);
        }
    }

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

std::optional<ContainerOrigin> EntityRegistry::containerOrigin(EntityId id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (id.id == 0U || id.id >= m_slots.size()) {
        return std::nullopt;
    }
    std::uint32_t const meta_idx = m_slots[id.id].owner_or_meta_idx;
    if (meta_idx == 0U || meta_idx >= m_containers.size()) {
        return std::nullopt;
    }
    return m_containers[meta_idx].origin;
}

void EntityRegistry::setContainerOrigin(
        EntityId container_id,
        ContainerOrigin origin,
        NotifyObservers notify) {
    bool catalog_changed = false;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        if (container_id.id > 0U && container_id.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[container_id.id];
            if (isContainerLevelEntityKind(slot.kind) && slot.isAlive()) {
                ContainerMeta & meta = m_containers[slot.owner_or_meta_idx];
                if (meta.origin != origin) {
                    meta.origin = origin;
                    catalog_changed = true;
                }
            }
        }
    }
    if (catalog_changed && notify == NotifyObservers::Yes) {
        m_catalog_observers.notifyObservers();
    }
}

FreshContainerBindResult EntityRegistry::tryRegisterFreshContainer(
        FreshContainerBindRequest const & request,
        DM_DataType data_type,
        std::uint32_t initial_version,
        EntityId detached_preview_id,
        bool has_discrete_elements,
        EntityKind element_kind,
        std::span<EntityId> out_element_ids,
        NotifyObservers notify) {
    bool catalog_changed = false;
    FreshContainerBindResult result{};
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        // 1. Resolve and validate resident TimeFrameEntity clock
        auto const tk_id = findKeyIdUnlocked(request.time_key);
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
            (request.is_clock_resident != nullptr &&
             !request.is_clock_resident(request.host_ctx, clock_id))) {
            return result;
        }
        result.clock_id = clock_id;

        // 2. Check whether data_key already maps to a live resident ContainerEntity
        if (!request.data_key.empty()) {
            if (auto const dk_id = findKeyIdUnlocked(request.data_key); dk_id.has_value()) {
                if (auto const c_it = m_data_key_to_meta.find(*dk_id);
                    c_it != m_data_key_to_meta.end()) {
                    EntityId const existing_cid = m_containers[c_it->second].container_id;
                    if (existing_cid.isValid() && existing_cid.id < m_slots.size() &&
                        m_slots[existing_cid.id].isAlive() &&
                        request.is_container_resident != nullptr &&
                        request.is_container_resident(request.host_ctx, existing_cid)) {
                        result.status = FreshContainerBindStatus::KeyAlreadyExists;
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
                    DataKeyId const target_key_id = internKeyUnlocked(request.data_key);
                    if (target_key_id == 0U || !m_data_key_to_meta.contains(target_key_id)) {
                        pmeta.current_key_id = target_key_id;
                        pmeta.data_type = data_type;
                        pmeta.clock_entity_id = clock_id;
                        pmeta.origin = request.origin;
                        if (target_key_id != 0U) {
                            m_data_key_to_meta[target_key_id] = pmeta_idx;
                            recordKeyHistoryUnlocked(target_key_id, detached_preview_id, false);
                        }
                        if (has_discrete_elements && !out_element_ids.empty()) {
                            pslot.edit_version = std::max(1U, initial_version);
                            mintElementIdsForMetaUnlocked(pmeta_idx, element_kind, out_element_ids);
                        }
                        catalog_changed = true;
                        result.status = FreshContainerBindStatus::RegisteredFresh;
                        result.container_id = detached_preview_id;
                        result.synced_version = m_slots[detached_preview_id.id].edit_version;
                    }
                }
            }
        }

        // 4. Standard fresh container registration + single-lock zero-hash batch element minting
        if (result.status != FreshContainerBindStatus::RegisteredFresh) {
            EntityId const cid = registerContainerOrClockUnlocked(
                    request.data_key,
                    EntityKind::ContainerEntity,
                    data_type,
                    clock_id,
                    request.origin,
                    initial_version,
                    catalog_changed);
            if (cid.isValid() && cid.id < m_slots.size() && m_slots[cid.id].isAlive()) {
                m_slots[cid.id].edit_version = std::max(1U, initial_version);
                std::uint32_t const meta_idx = m_slots[cid.id].owner_or_meta_idx;
                m_containers[meta_idx].clock_entity_id = clock_id;
                m_containers[meta_idx].origin = request.origin;
                if (has_discrete_elements && !out_element_ids.empty()) {
                    mintElementIdsForMetaUnlocked(meta_idx, element_kind, out_element_ids);
                }
                result.status = FreshContainerBindStatus::RegisteredFresh;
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
        bool allow_destructive_manual_overwrite,
        bool has_discrete_elements,
        EntityKind element_kind,
        std::span<EntityId const> dropped_element_ids,
        std::span<EntityId> in_out_element_ids) {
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
        result.effective_origin = meta.origin;
        return result;
    }

    if (meta.origin == ContainerOrigin::ManualInMemory &&
        !allow_destructive_manual_overwrite) {
        result.status = RevisionApplyStatus::ProtectedManualOrigin;
        result.new_version = cslot_check.edit_version;
        result.effective_origin = meta.origin;
        return result;
    }

    ContainerOrigin const effective_origin =
            (meta.origin == ContainerOrigin::ManualInMemory)
                    ? ContainerOrigin::ManualInMemory
                    : ContainerOrigin::Derived;
    meta.origin = effective_origin;
    if (new_clock_id.isValid()) {
        meta.clock_entity_id = new_clock_id;
    }

    if (has_discrete_elements) {
        for (EntityId const dead_id: dropped_element_ids) {
            static_cast<void>(markDeletedSingleUnlocked(dead_id));
        }

        for (EntityId & eid: in_out_element_ids) {
            if (eid.id > 0U && eid.id < m_slots.size()) {
                EntitySlot & eslot = m_slots[eid.id];
                if (eslot.isAlive() && isDiscreteElementEntityKind(eslot.kind)) {
                    if (eslot.owner_or_meta_idx != meta_idx) {
                        assert(m_containers[eslot.owner_or_meta_idx].live_element_count > 0U);
                        --m_containers[eslot.owner_or_meta_idx].live_element_count;
                        ++m_containers[meta_idx].live_element_count;
                        eslot.owner_or_meta_idx = meta_idx;
                    }
                    ++eslot.edit_version;
                    continue;
                }
            }
            eid = mintElementIdForMetaUnlocked(meta_idx, element_kind);
        }
    }

    std::uint32_t const next_ver = ++m_slots[container_id.id].edit_version;
    result.status = RevisionApplyStatus::Applied;
    result.new_version = next_ver;
    result.effective_origin = effective_origin;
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

std::size_t EntityRegistry::timeEntityTableBucketCount() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    return m_time_forward_buckets.size();
}

std::size_t EntityRegistry::memoryUsageBytes() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::size_t bytes = 0U;
    bytes += m_slots.capacity() * sizeof(EntitySlot);
    bytes += m_containers.capacity() * sizeof(ContainerMeta);
    bytes += m_time_forward_buckets.capacity() * sizeof(TimeEntityForwardBucket);
    bytes += m_time_slot_buckets.capacity() * sizeof(TimeEntitySlotBucket);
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
            NotifyObservers::No,
            identity.edit_version,
            ContainerOrigin::Derived);
    bindContainerIdentityToRegistry(identity, registry, cid, /*owns_detached_preview_slot=*/true);
    return cid;
}
