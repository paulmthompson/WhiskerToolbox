/**
 * @file EntityRegistry.cpp
 * @brief Flat-arena implementation of EntityRegistry with 12-byte coordinate-free EntitySlots,
 *        interned keys, ContainerMeta catalog, zero-hash-insert batch element minting, and a
 *        dedicated sparse TimeEntity bidirectional index.
 */
#include "EntityRegistry.hpp"

#include "Entity/EntityGroupManager.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <limits>
#include <mutex>
#include <ranges>
#include <sstream>
#include <unordered_set>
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

EntityRegistry::EntityRegistry()
    : m_group_manager(std::make_unique<EntityGroupManager>()) {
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

    m_op_nodes.clear();
    m_op_nodes.push_back(Neuralyzer::Entity::Lineage::OpNode{});// OpNodeId 0 reserved sentinel
    m_producer_by_versioned_target.clear();
    m_consumers_by_versioned_source.clear();
    m_merkle_by_versioned_entity.clear();
    m_file_origins.clear();
    m_generator_recipes.clear();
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
                    syncAnchorOriginsUnlocked(existing_meta.container_id, origin);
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
                syncAnchorOriginsUnlocked(container_id, origin);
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
                        syncAnchorOriginsUnlocked(detached_preview_id, request.origin);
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
                syncAnchorOriginsUnlocked(cid, request.origin);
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
    syncAnchorOriginsUnlocked(container_id, effective_origin);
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

void EntityRegistry::resolveBatchEditVersions(
        std::span<EntityId const> ids,
        std::span<std::uint32_t> out_versions,
        EntityId expected_owner_container_id) const {
    assert(ids.size() == out_versions.size());
    if (out_versions.empty()) {
        return;
    }
    if (ids.empty()) {
        std::ranges::fill(out_versions, 0U);
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::size_t const n = std::min(ids.size(), out_versions.size());
    bool const check_owner = expected_owner_container_id.isValid();
    std::uint32_t expected_meta_idx = 0U;
    if (check_owner) {
        expected_meta_idx = resolveOwnerMetaForContainerUnlocked(
                expected_owner_container_id, EntityKind::ContainerEntity);
        if (expected_meta_idx == 0U) {
            std::ranges::fill(out_versions, 0U);
            return;
        }
    }

    for (std::size_t i = 0U; i < n; ++i) {
        EntityId const id = ids[i];
        if (id.id > 0U && id.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[id.id];
            bool const valid_live =
                    slot.isAlive() && (!check_owner || slot.owner_or_meta_idx == expected_meta_idx);
            out_versions[i] = valid_live ? slot.edit_version : 0U;
        } else {
            out_versions[i] = 0U;
        }
    }
    if (out_versions.size() > n) {
        std::ranges::fill(out_versions.subspan(n), 0U);
    }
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

// ============================================================================
// Provenance Arena, Root Anchors, Multi-Hop Resolution, & Exporters
// ============================================================================

namespace {

std::string escapeJsonString(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 4U);
    for (char const ch: sv) {
        switch (ch) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20U) {
                    std::array<char, 8> buf{};
                    std::snprintf(buf.data(), buf.size(), "\\u%04x",
                                  static_cast<unsigned int>(static_cast<unsigned char>(ch)));
                    out += buf.data();
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    return out;
}

std::string escapeMermaidLabel(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char const ch: sv) {
        if (ch == '"' || ch == '\n' || ch == '\r') {
            out.push_back(' ');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string_view mappingVariantName(
        Neuralyzer::Entity::Lineage::MappingDescriptor const & mapping) noexcept {
    using namespace Neuralyzer::Entity::Lineage;
    if (std::holds_alternative<AffineBijection1To1>(mapping)) {
        return "AffineBijection1To1";
    }
    if (std::holds_alternative<BitmaskSurvivor1To1>(mapping)) {
        return "BitmaskSurvivor1To1";
    }
    if (std::holds_alternative<PiecewiseRunMap>(mapping)) {
        return "PiecewiseRunMap";
    }
    return "TimeGroupedMapping";
}

std::string_view stencilVariantName(
        Neuralyzer::Entity::Lineage::CouplingStencil const & stencil) noexcept {
    using namespace Neuralyzer::Entity::Lineage;
    if (std::holds_alternative<PointwiseCoupling>(stencil)) {
        return "PointwiseCoupling";
    }
    if (std::holds_alternative<WindowStencil>(stencil)) {
        return "WindowStencil";
    }
    if (std::holds_alternative<IntervalWindowCoupling>(stencil)) {
        return "IntervalWindowCoupling";
    }
    return "GlobalMomentCoupling";
}

struct VersionedFlatPairHash {
    [[nodiscard]] std::size_t operator()(
            std::pair<VersionedEntityId, std::size_t> const & p) const noexcept {
        std::size_t const h1 = std::hash<VersionedEntityId>{}(p.first);
        std::size_t const h2 = std::hash<std::size_t>{}(p.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

}// namespace

void EntityRegistry::syncAnchorOriginsUnlocked(EntityId container_id, ContainerOrigin new_origin) {
    if (!container_id.isValid()) {
        return;
    }
    if (new_origin != ContainerOrigin::LoadedFromFile) {
        m_file_origins.erase(container_id);
    }
    if (new_origin != ContainerOrigin::Synthesized) {
        m_generator_recipes.erase(container_id);
    }
}

VersionedEntityId EntityRegistry::normalizeVersionedIdUnlocked(
        VersionedEntityId vid) const noexcept {
    if (!vid.id.isValid()) {
        return VersionedEntityId{};
    }
    if (vid.version != 0U) {
        return vid;
    }
    if (vid.id.id < m_slots.size()) {
        return VersionedEntityId{.id = vid.id, .version = m_slots[vid.id.id].edit_version};
    }
    return VersionedEntityId{.id = vid.id, .version = 1U};
}

std::uint64_t EntityRegistry::lookupOrComputeRevisionMerkleUnlocked(
        VersionedEntityId vid) const noexcept {
    if (auto const it = m_merkle_by_versioned_entity.find(vid);
        it != m_merkle_by_versioned_entity.end()) {
        return it->second;
    }
    return Neuralyzer::Entity::Lineage::computeBaselineRevisionMerkleHash(vid);
}

bool EntityRegistry::wouldCreateProvenanceCycleUnlocked(
        std::span<Neuralyzer::Entity::Lineage::OpInputEdge const> inputs,
        std::span<Neuralyzer::Entity::Lineage::OpOutputEdge const> outputs) const {
    std::unordered_set<VersionedEntityId> output_set;
    output_set.reserve(outputs.size());
    for (std::size_t i = 0U; i < outputs.size(); ++i) {
        auto const & out_edge = outputs[i];
        if (!out_edge.target.isValid()) {
            return true;
        }
        for (std::size_t j = 0U; j < i; ++j) {
            if (outputs[j].target == out_edge.target &&
                (outputs[j].mapping_input_slot == out_edge.mapping_input_slot ||
                 outputs[j].mapping_input_slot ==
                         Neuralyzer::Entity::Lineage::kAllElementInputSlots ||
                 out_edge.mapping_input_slot ==
                         Neuralyzer::Entity::Lineage::kAllElementInputSlots)) {
                return true;// Duplicate or conflicting input-slot mapping on same OpNode target
            }
        }
        output_set.insert(out_edge.target);
    }

    std::vector<VersionedEntityId> stack;
    std::unordered_set<VersionedEntityId> visited;
    stack.reserve(inputs.size() * 2U);

    for (auto const & in_edge: inputs) {
        if (!in_edge.source.isValid()) {
            continue;
        }
        if (in_edge.kind == Neuralyzer::Entity::Lineage::OpInputKind::ConditionFactor) {
            continue;
        }
        if (output_set.contains(in_edge.source)) {
            return true;// Direct self-loop on identical (id, version)
        }
        if (visited.insert(in_edge.source).second) {
            stack.push_back(in_edge.source);
        }
    }

    while (!stack.empty()) {
        VersionedEntityId const curr = stack.back();
        stack.pop_back();

        auto const prod_it = m_producer_by_versioned_target.find(curr);
        if (prod_it == m_producer_by_versioned_target.end() ||
            prod_it->second == 0U ||
            prod_it->second >= m_op_nodes.size()) {
            continue;
        }
        auto const & upstream_op = m_op_nodes[prod_it->second];
        for (auto const & up_in: upstream_op.inputs) {
            if (!up_in.source.isValid() ||
                up_in.kind == Neuralyzer::Entity::Lineage::OpInputKind::ConditionFactor) {
                continue;
            }
            if (output_set.contains(up_in.source)) {
                return true;
            }
            if (visited.insert(up_in.source).second) {
                stack.push_back(up_in.source);
            }
        }
    }
    return false;
}

Neuralyzer::Entity::Lineage::OpNodeId EntityRegistry::commitOpNode(
        Neuralyzer::Entity::Lineage::OpNode node) {
    using namespace Neuralyzer::Entity::Lineage;
    if (node.outputs.empty()) {
        return 0U;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    for (OpInputEdge & in_edge: node.inputs) {
        if (!in_edge.source.isValid()) {
            return 0U;
        }
        if (in_edge.kind != OpInputKind::ConditionFactor) {
            in_edge.source = normalizeVersionedIdUnlocked(in_edge.source);
        } else if (in_edge.source.version == 0U) {
            in_edge.source.version = 1U;
        }
    }

    for (OpOutputEdge & out_edge: node.outputs) {
        if (!out_edge.target.isValid()) {
            return 0U;
        }
        out_edge.target = normalizeVersionedIdUnlocked(out_edge.target);
    }

    if (wouldCreateProvenanceCycleUnlocked(node.inputs, node.outputs)) {
        return 0U;
    }

    std::vector<std::uint64_t> input_hashes;
    input_hashes.reserve(node.inputs.size());
    for (OpInputEdge const & in_edge: node.inputs) {
        if (in_edge.kind == OpInputKind::ConditionFactor) {
            input_hashes.push_back(computeBaselineRevisionMerkleHash(in_edge.source));
        } else {
            input_hashes.push_back(lookupOrComputeRevisionMerkleUnlocked(in_edge.source));
        }
    }

    node.merkle_hash = computeOpNodeMerkleHash(node, input_hashes);

    // Single-slot detached preview reuse: if the sole target is a live unnamed container
    // whose previous terminal OpNode also solely targeted it, update that OpNode in place.
    OpNodeId assigned_id = 0U;
    if (node.outputs.size() == 1U) {
        EntityId const target_cid = node.outputs[0].target.id;
        if (target_cid.id > 0U && target_cid.id < m_slots.size()) {
            EntitySlot const & tslot = m_slots[target_cid.id];
            if (tslot.isAlive() && isContainerLevelEntityKind(tslot.kind)) {
                ContainerMeta const & tmeta = m_containers[tslot.owner_or_meta_idx];
                if (tmeta.current_key_id == 0U &&
                    tmeta.head_op_id > 0U &&
                    tmeta.head_op_id < m_op_nodes.size() &&
                    m_op_nodes[tmeta.head_op_id].outputs.size() == 1U &&
                    m_op_nodes[tmeta.head_op_id].outputs[0].target.id == target_cid) {
                    assigned_id = tmeta.head_op_id;
                    VersionedEntityId const prev_vid =
                            m_op_nodes[assigned_id].outputs[0].target;
                    if (prev_vid != node.outputs[0].target) {
                        m_producer_by_versioned_target.erase(prev_vid);
                        m_merkle_by_versioned_entity.erase(prev_vid);
                    }
                }
            }
        }
    }

    if (assigned_id == 0U) {
        assert(m_op_nodes.size() < static_cast<std::size_t>(std::numeric_limits<OpNodeId>::max()));
        assigned_id = static_cast<OpNodeId>(m_op_nodes.size());
        node.op_id = assigned_id;
        m_op_nodes.push_back(node);
    } else {
        for (OpInputEdge const & old_in: m_op_nodes[assigned_id].inputs) {
            if (auto const cit = m_consumers_by_versioned_source.find(old_in.source);
                cit != m_consumers_by_versioned_source.end()) {
                std::erase(cit->second, assigned_id);
                if (cit->second.empty()) {
                    m_consumers_by_versioned_source.erase(cit);
                }
            }
        }
        node.op_id = assigned_id;
        m_op_nodes[assigned_id] = node;
    }

    OpNode const & stored = m_op_nodes[assigned_id];
    for (OpInputEdge const & in_edge: stored.inputs) {
        auto & consumers = m_consumers_by_versioned_source[in_edge.source];
        if (std::ranges::find(consumers, assigned_id) == consumers.end()) {
            consumers.push_back(assigned_id);
        }
    }
    for (OpOutputEdge const & out_edge: stored.outputs) {
        m_producer_by_versioned_target[out_edge.target] = assigned_id;
        m_merkle_by_versioned_entity[out_edge.target] = stored.merkle_hash;

        EntityId const cid = out_edge.target.id;
        if (cid.id > 0U && cid.id < m_slots.size()) {
            EntitySlot const & slot = m_slots[cid.id];
            if (isContainerLevelEntityKind(slot.kind) &&
                slot.owner_or_meta_idx > 0U &&
                slot.owner_or_meta_idx < m_containers.size() &&
                out_edge.target.version >= slot.edit_version) {
                ContainerMeta & meta = m_containers[slot.owner_or_meta_idx];
                meta.head_op_id = assigned_id;
                meta.merkle_hash = stored.merkle_hash;
            }
        }
    }

    return assigned_id;
}

std::optional<Neuralyzer::Entity::Lineage::OpNode> EntityRegistry::findOpNode(
        Neuralyzer::Entity::Lineage::OpNodeId op_id) const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (op_id == 0U || op_id >= m_op_nodes.size()) {
        return std::nullopt;
    }
    return m_op_nodes[op_id];
}

std::optional<Neuralyzer::Entity::Lineage::OpNode> EntityRegistry::findProducerOp(
        VersionedEntityId target) const {
    if (!target.isValid()) {
        return std::nullopt;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    VersionedEntityId const norm = normalizeVersionedIdUnlocked(target);
    auto const it = m_producer_by_versioned_target.find(norm);
    if (it == m_producer_by_versioned_target.end() ||
        it->second == 0U ||
        it->second >= m_op_nodes.size()) {
        return std::nullopt;
    }
    return m_op_nodes[it->second];
}

std::vector<Neuralyzer::Entity::Lineage::OpNode> EntityRegistry::findConsumerOps(
        VersionedEntityId source,
        std::string_view operation_name) const {
    using namespace Neuralyzer::Entity::Lineage;
    if (!source.isValid()) {
        return {};
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (source.version == 0U) {
        if (source.id.id >= m_slots.size() || !m_slots[source.id.id].isAlive()) {
            return {};
        }
        source.version = m_slots[source.id.id].edit_version;
    }

    auto const it = m_consumers_by_versioned_source.find(source);
    if (it == m_consumers_by_versioned_source.end()) {
        return {};
    }

    std::vector<OpNode> matches;
    matches.reserve(it->second.size());
    for (OpNodeId const op_id: it->second) {
        if (op_id == 0U || op_id >= m_op_nodes.size()) {
            continue;
        }
        OpNode const & op = m_op_nodes[op_id];
        if (!operation_name.empty() &&
            (op.steps.empty() || op.steps.front().operation_name != operation_name)) {
            continue;
        }

        bool const has_live_current_output = std::ranges::any_of(
                op.outputs,
                [this, op_id](OpOutputEdge const & out_edge) noexcept {
                    EntityId const cid = out_edge.target.id;
                    if (!cid.isValid() || cid.id >= m_slots.size()) {
                        return false;
                    }
                    EntitySlot const & slot = m_slots[cid.id];
                    if (!slot.isAlive() || slot.edit_version != out_edge.target.version) {
                        return false;
                    }
                    auto const prod_it = m_producer_by_versioned_target.find(out_edge.target);
                    return prod_it != m_producer_by_versioned_target.end() &&
                           prod_it->second == op_id;
                });
        if (has_live_current_output) {
            matches.push_back(op);
        }
    }
    return matches;
}

std::size_t EntityRegistry::opNodeCount() const {
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    return m_op_nodes.size() > 1U ? (m_op_nodes.size() - 1U) : 0U;
}

std::uint64_t EntityRegistry::revisionMerkleHash(VersionedEntityId entity) const {
    if (!entity.isValid()) {
        return 0ULL;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    VersionedEntityId const norm = normalizeVersionedIdUnlocked(entity);
    return lookupOrComputeRevisionMerkleUnlocked(norm);
}

void EntityRegistry::setFileOrigin(
        EntityId container_id,
        Neuralyzer::Entity::Lineage::FileOriginRecord origin) {
    if (!container_id.isValid()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (container_id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & slot = m_slots[container_id.id];
    if (!isContainerLevelEntityKind(slot.kind) || !slot.isAlive()) {
        return;
    }

    m_generator_recipes.erase(container_id);
    VersionedEntityId const vid{.id = container_id, .version = slot.edit_version};
    std::uint64_t const h =
            Neuralyzer::Entity::Lineage::computeFileOriginMerkleHash(vid, origin);
    m_file_origins[container_id] = std::move(origin);
    m_merkle_by_versioned_entity[vid] = h;

    ContainerMeta & meta = m_containers[slot.owner_or_meta_idx];
    meta.origin = ContainerOrigin::LoadedFromFile;
    meta.merkle_hash = h;
}

std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> EntityRegistry::fileOrigin(
        EntityId container_id) const {
    if (!container_id.isValid()) {
        return std::nullopt;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (auto const it = m_file_origins.find(container_id); it != m_file_origins.end()) {
        return it->second;
    }
    return std::nullopt;
}

void EntityRegistry::clearFileOrigin(EntityId container_id) {
    if (!container_id.isValid()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    m_file_origins.erase(container_id);
}

void EntityRegistry::setGeneratorRecipe(
        EntityId container_id,
        Neuralyzer::Entity::Lineage::GeneratorRecipeRecord recipe) {
    if (!container_id.isValid()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (container_id.id >= m_slots.size()) {
        return;
    }
    EntitySlot const & slot = m_slots[container_id.id];
    if (!isContainerLevelEntityKind(slot.kind) || !slot.isAlive()) {
        return;
    }

    m_file_origins.erase(container_id);
    VersionedEntityId const vid{.id = container_id, .version = slot.edit_version};
    std::uint64_t const h =
            Neuralyzer::Entity::Lineage::computeGeneratorRecipeMerkleHash(vid, recipe);
    m_generator_recipes[container_id] = std::move(recipe);
    m_merkle_by_versioned_entity[vid] = h;

    ContainerMeta & meta = m_containers[slot.owner_or_meta_idx];
    meta.origin = ContainerOrigin::Synthesized;
    meta.merkle_hash = h;
}

std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord> EntityRegistry::generatorRecipe(
        EntityId container_id) const {
    if (!container_id.isValid()) {
        return std::nullopt;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (auto const it = m_generator_recipes.find(container_id); it != m_generator_recipes.end()) {
        return it->second;
    }
    return std::nullopt;
}

void EntityRegistry::clearGeneratorRecipe(EntityId container_id) {
    if (!container_id.isValid()) {
        return;
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();
    m_generator_recipes.erase(container_id);
}

std::vector<std::pair<VersionedEntityId, std::size_t>> EntityRegistry::resolveElementToRoots(
        VersionedEntityId target_container,
        std::size_t target_flat_index) const {
    using namespace Neuralyzer::Entity::Lineage;
    if (!target_container.isValid()) {
        return {};
    }

    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    if (target_container.version == 0U &&
        (target_container.id.id >= m_slots.size() ||
         !isContainerLevelEntityKind(m_slots[target_container.id.id].kind))) {
        return {};
    }
    VersionedEntityId const start_vid = normalizeVersionedIdUnlocked(target_container);

    std::vector<std::pair<VersionedEntityId, std::size_t>> queue;
    queue.emplace_back(start_vid, target_flat_index);

    std::unordered_set<std::pair<VersionedEntityId, std::size_t>, VersionedFlatPairHash> visited;
    visited.insert(queue.front());

    std::vector<std::pair<VersionedEntityId, std::size_t>> roots;
    std::unordered_set<std::pair<VersionedEntityId, std::size_t>, VersionedFlatPairHash> root_seen;

    for (std::size_t head = 0U; head < queue.size(); ++head) {
        auto const [curr_vid, curr_idx] = queue[head];
        auto const prod_it = m_producer_by_versioned_target.find(curr_vid);
        if (prod_it == m_producer_by_versioned_target.end() ||
            prod_it->second == 0U ||
            prod_it->second >= m_op_nodes.size()) {
            if (root_seen.insert({curr_vid, curr_idx}).second) {
                roots.emplace_back(curr_vid, curr_idx);
            }
            continue;
        }

        OpNode const & op = m_op_nodes[prod_it->second];
        bool found_target_edge = false;
        std::vector<std::size_t> src_indices;
        for (OpOutputEdge const & out_edge: op.outputs) {
            if (out_edge.target != curr_vid) {
                continue;
            }
            found_target_edge = true;
            src_indices.clear();
            if (!tryMapDstToSrcIndices(out_edge.mapping, curr_idx, src_indices)) {
                if (auto const * tg = std::get_if<TimeGroupedMapping>(&out_edge.mapping)) {
                    if (tg->kind == TimeGroupKind::AllToOneByTime &&
                        !tg->retained_src_frame_rle.empty()) {
                        std::size_t frame_cursor = 0U;
                        std::size_t flat_cursor = 0U;
                        for (RleFrameBoundary const & run: tg->retained_src_frame_rle) {
                            if (run.frame_run_length == 0U || run.elements_per_frame == 0U) {
                                continue;
                            }
                            auto const run_frames = static_cast<std::size_t>(run.frame_run_length);
                            auto const per_frame = static_cast<std::size_t>(run.elements_per_frame);
                            if (curr_idx < frame_cursor + run_frames) {
                                std::size_t const local_frame = curr_idx - frame_cursor;
                                std::size_t const begin_idx = flat_cursor + local_frame * per_frame;
                                src_indices.reserve(per_frame);
                                for (std::size_t k = 0U; k < per_frame; ++k) {
                                    src_indices.push_back(begin_idx + k);
                                }
                                break;
                            }
                            frame_cursor += run_frames;
                            flat_cursor += run_frames * per_frame;
                        }
                    }
                }
            }
            if (src_indices.empty()) {
                continue;
            }

            for (OpInputEdge const & in_edge: op.inputs) {
                if (in_edge.kind != OpInputKind::DataContainer) {
                    continue;
                }
                if (out_edge.mapping_input_slot != kAllElementInputSlots &&
                    in_edge.input_slot_idx != out_edge.mapping_input_slot) {
                    continue;
                }
                for (std::size_t const src_idx: src_indices) {
                    std::pair<VersionedEntityId, std::size_t> const next{in_edge.source, src_idx};
                    if (visited.insert(next).second) {
                        queue.push_back(next);
                    }
                }
            }
        }
        if (!found_target_edge) {
            if (root_seen.insert({curr_vid, curr_idx}).second) {
                roots.emplace_back(curr_vid, curr_idx);
            }
        }
    }

    return roots;
}

Neuralyzer::Entity::Lineage::ClockTicksWindow EntityRegistry::resolveInfluenceWindow(
        VersionedEntityId target_container,
        Neuralyzer::Entity::Lineage::ClockTicksWindow query,
        std::function<std::shared_ptr<TimeFrame const>(EntityId)> const & clock_lookup) const {
    using namespace Neuralyzer::Entity::Lineage;
    ClockTicksWindow normalized_query = query;
    if (normalized_query.end < normalized_query.start) {
        std::swap(normalized_query.start, normalized_query.end);
    }
    if (!target_container.isValid() || normalized_query.couples_entire_session) {
        return normalized_query;
    }

    struct HopSnapshot {
        VersionedEntityId target{};
        EntityId step_clock_id{0};
        CouplingStencil stencil{PointwiseCoupling{}};
        std::vector<VersionedEntityId> upstream_data_inputs;
    };

    VersionedEntityId start_vid{};
    std::unordered_map<VersionedEntityId, HopSnapshot> hops;
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();

        start_vid = normalizeVersionedIdUnlocked(target_container);

        auto resolve_clock_for_entity = [this](EntityId id) noexcept -> EntityId {
            if (id.id == 0U || id.id >= m_slots.size()) {
                return EntityId{0};
            }
            EntitySlot const & slot = m_slots[id.id];
            if (slot.kind == EntityKind::TimeFrameEntity) {
                return id;
            }
            if (slot.owner_or_meta_idx > 0U && slot.owner_or_meta_idx < m_containers.size()) {
                return m_containers[slot.owner_or_meta_idx].clock_entity_id;
            }
            return EntityId{0};
        };

        std::vector<VersionedEntityId> stack{start_vid};
        while (!stack.empty()) {
            VersionedEntityId const curr = stack.back();
            stack.pop_back();
            if (hops.contains(curr)) {
                continue;
            }
            auto const prod_it = m_producer_by_versioned_target.find(curr);
            if (prod_it == m_producer_by_versioned_target.end() ||
                prod_it->second == 0U ||
                prod_it->second >= m_op_nodes.size()) {
                continue;
            }
            OpNode const & op = m_op_nodes[prod_it->second];
            OpOutputEdge const * matching_out = nullptr;
            for (OpOutputEdge const & out_edge: op.outputs) {
                if (out_edge.target == curr) {
                    matching_out = &out_edge;
                    break;
                }
            }
            if (matching_out == nullptr) {
                continue;
            }

            HopSnapshot snap;
            snap.target = curr;
            snap.stencil = matching_out->stencil;
            snap.step_clock_id = resolve_clock_for_entity(curr.id);

            for (OpInputEdge const & in_edge: op.inputs) {
                if (!snap.step_clock_id.isValid() &&
                    in_edge.kind == OpInputKind::TimeFrameClock) {
                    snap.step_clock_id = in_edge.source.id;
                }
                if (in_edge.kind == OpInputKind::DataContainer) {
                    if (!snap.step_clock_id.isValid()) {
                        snap.step_clock_id = resolve_clock_for_entity(in_edge.source.id);
                    }
                    snap.upstream_data_inputs.push_back(in_edge.source);
                    if (!hops.contains(in_edge.source)) {
                        stack.push_back(in_edge.source);
                    }
                }
            }
            hops.emplace(curr, std::move(snap));
        }
    }

    if (hops.empty()) {
        return normalized_query;
    }

    std::unordered_map<EntityId, std::shared_ptr<TimeFrame const>> clock_cache;
    auto get_clock = [&](EntityId clk_id) -> TimeFrame const * {
        if (!clk_id.isValid() || !clock_lookup) {
            return nullptr;
        }
        auto const it = clock_cache.find(clk_id);
        if (it != clock_cache.end()) {
            return it->second.get();
        }
        std::shared_ptr<TimeFrame const> tf = clock_lookup(clk_id);
        TimeFrame const * raw = tf.get();
        clock_cache.emplace(clk_id, std::move(tf));
        return raw;
    };

    std::vector<std::pair<VersionedEntityId, ClockTicksWindow>> worklist;
    worklist.emplace_back(start_vid, normalized_query);

    bool has_leaf_window = false;
    ClockTicksWindow envelope = normalized_query;

    while (!worklist.empty()) {
        auto const [curr_vid, curr_win] = worklist.back();
        worklist.pop_back();

        auto const hop_it = hops.find(curr_vid);
        if (hop_it == hops.end()) {
            if (!has_leaf_window) {
                envelope = curr_win;
                has_leaf_window = true;
            } else {
                envelope.start = std::min(envelope.start, curr_win.start);
                envelope.end = std::max(envelope.end, curr_win.end);
                envelope.couples_entire_session =
                        envelope.couples_entire_session || curr_win.couples_entire_session;
            }
            continue;
        }

        HopSnapshot const & hop = hop_it->second;
        ClockTicksWindow const dilated = dilateBackwardSupport(
                curr_win,
                hop.stencil,
                get_clock(hop.step_clock_id));
        if (dilated.couples_entire_session) {
            envelope.couples_entire_session = true;
        }
        if (hop.upstream_data_inputs.empty()) {
            if (!has_leaf_window) {
                envelope = dilated;
                has_leaf_window = true;
            } else {
                envelope.start = std::min(envelope.start, dilated.start);
                envelope.end = std::max(envelope.end, dilated.end);
                envelope.couples_entire_session =
                        envelope.couples_entire_session || dilated.couples_entire_session;
            }
            continue;
        }
        for (VersionedEntityId const up_vid: hop.upstream_data_inputs) {
            worklist.emplace_back(up_vid, dilated);
        }
    }

    return envelope;
}

std::string EntityRegistry::exportProvenanceMermaid() const {
    using namespace Neuralyzer::Entity::Lineage;
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::ostringstream oss;
    oss << "flowchart LR\n";

    std::unordered_set<VersionedEntityId> declared_entities;
    auto declare_entity = [&](VersionedEntityId vid, OpInputKind kind_hint) {
        if (!declared_entities.insert(vid).second) {
            return;
        }
        if (kind_hint == OpInputKind::ConditionFactor) {
            oss << "  F_" << vid.id.id << "_v" << vid.version
                << "[\"ConditionFactor #" << vid.id.id << " (v" << vid.version << ")\"]\n";
            return;
        }
        std::string label;
        if (vid.id.id > 0U && vid.id.id < m_slots.size()) {
            std::uint32_t const meta_idx = m_slots[vid.id.id].owner_or_meta_idx;
            if (meta_idx > 0U && meta_idx < m_containers.size()) {
                ContainerMeta const & meta = m_containers[meta_idx];
                std::string const name = escapeMermaidLabel(m_key_names[meta.current_key_id]);
                label = name.empty() ? ("detached#" + std::to_string(vid.id.id)) : name;
                label += " (#" + std::to_string(vid.id.id) + " v" +
                         std::to_string(vid.version) + ", " +
                         std::string(containerOriginToString(meta.origin)) + ")";
            }
        }
        if (label.empty()) {
            label = "entity#" + std::to_string(vid.id.id) + " (v" +
                    std::to_string(vid.version) + ")";
        }
        oss << "  E_" << vid.id.id << "_v" << vid.version << "[\"" << label << "\"]\n";
    };

    for (std::size_t idx = 1U; idx < m_op_nodes.size(); ++idx) {
        OpNode const & op = m_op_nodes[idx];
        std::string step_summary;
        for (std::size_t s = 0U; s < op.steps.size(); ++s) {
            if (s > 0U) {
                step_summary += " -> ";
            }
            step_summary += escapeMermaidLabel(op.steps[s].operation_name);
        }
        if (step_summary.empty()) {
            step_summary = "OpNode";
        }
        oss << "  OP_" << op.op_id << "{{\"Op #" << op.op_id << ": " << step_summary << "\"}}\n";

        for (OpInputEdge const & in_edge: op.inputs) {
            declare_entity(in_edge.source, in_edge.kind);
            std::string const prefix =
                    (in_edge.kind == OpInputKind::ConditionFactor) ? "F_" : "E_";
            oss << "  " << prefix << in_edge.source.id.id << "_v" << in_edge.source.version
                << " -->|\"" << opInputKindToString(in_edge.kind) << "[" << in_edge.input_slot_idx
                << "]\"| OP_" << op.op_id << "\n";
        }
        for (OpOutputEdge const & out_edge: op.outputs) {
            declare_entity(out_edge.target, OpInputKind::DataContainer);
            oss << "  OP_" << op.op_id << " -->|\"" << mappingVariantName(out_edge.mapping)
                << " / " << stencilVariantName(out_edge.stencil);
            if (out_edge.mapping_input_slot != kAllElementInputSlots) {
                oss << " [slot " << out_edge.mapping_input_slot << "]";
            }
            oss << "\"| E_" << out_edge.target.id.id << "_v" << out_edge.target.version << "\n";
        }
    }

    return oss.str();
}

std::string EntityRegistry::exportProvenanceDot() const {
    using namespace Neuralyzer::Entity::Lineage;
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::ostringstream oss;
    oss << "digraph ProvenanceDag {\n";
    oss << "  rankdir=LR;\n";

    std::unordered_set<VersionedEntityId> declared_entities;
    auto declare_entity = [&](VersionedEntityId vid, OpInputKind kind_hint) {
        if (!declared_entities.insert(vid).second) {
            return;
        }
        if (kind_hint == OpInputKind::ConditionFactor) {
            oss << "  F_" << vid.id.id << "_v" << vid.version
                << " [shape=ellipse, label=\"ConditionFactor #" << vid.id.id
                << " (v" << vid.version << ")\"];\n";
            return;
        }
        std::string label;
        if (vid.id.id > 0U && vid.id.id < m_slots.size()) {
            std::uint32_t const meta_idx = m_slots[vid.id.id].owner_or_meta_idx;
            if (meta_idx > 0U && meta_idx < m_containers.size()) {
                ContainerMeta const & meta = m_containers[meta_idx];
                std::string const name = escapeJsonString(m_key_names[meta.current_key_id]);
                label = name.empty() ? ("detached#" + std::to_string(vid.id.id)) : name;
                label += " (#" + std::to_string(vid.id.id) + " v" +
                         std::to_string(vid.version) + ", " +
                         std::string(containerOriginToString(meta.origin)) + ")";
            }
        }
        if (label.empty()) {
            label = "entity#" + std::to_string(vid.id.id) + " (v" +
                    std::to_string(vid.version) + ")";
        }
        oss << "  E_" << vid.id.id << "_v" << vid.version
            << " [shape=box, label=\"" << label << "\"];\n";
    };

    for (std::size_t idx = 1U; idx < m_op_nodes.size(); ++idx) {
        OpNode const & op = m_op_nodes[idx];
        std::string step_summary;
        for (std::size_t s = 0U; s < op.steps.size(); ++s) {
            if (s > 0U) {
                step_summary += " -> ";
            }
            step_summary += escapeJsonString(op.steps[s].operation_name);
        }
        if (step_summary.empty()) {
            step_summary = "OpNode";
        }
        oss << "  OP_" << op.op_id << " [shape=hexagon, label=\"Op #" << op.op_id << ": "
            << step_summary << "\"];\n";

        for (OpInputEdge const & in_edge: op.inputs) {
            declare_entity(in_edge.source, in_edge.kind);
            std::string const prefix =
                    (in_edge.kind == OpInputKind::ConditionFactor) ? "F_" : "E_";
            oss << "  " << prefix << in_edge.source.id.id << "_v" << in_edge.source.version
                << " -> OP_" << op.op_id << " [label=\"" << opInputKindToString(in_edge.kind)
                << "[" << in_edge.input_slot_idx << "]\"];\n";
        }
        for (OpOutputEdge const & out_edge: op.outputs) {
            declare_entity(out_edge.target, OpInputKind::DataContainer);
            oss << "  OP_" << op.op_id << " -> E_" << out_edge.target.id.id << "_v"
                << out_edge.target.version << " [label=\"" << mappingVariantName(out_edge.mapping)
                << " / " << stencilVariantName(out_edge.stencil);
            if (out_edge.mapping_input_slot != kAllElementInputSlots) {
                oss << " [slot " << out_edge.mapping_input_slot << "]";
            }
            oss << "\"];\n";
        }
    }

    oss << "}\n";
    return oss.str();
}

std::string EntityRegistry::exportProvenanceJson() const {
    using namespace Neuralyzer::Entity::Lineage;
    std::scoped_lock const lock(m_mutex);
    recordLockAcquiredUnlocked();

    std::ostringstream oss;
    oss << R"({"file_origins":[)";
    std::vector<EntityId> file_ids;
    file_ids.reserve(m_file_origins.size());
    for (auto const & [cid, _]: m_file_origins) {
        file_ids.push_back(cid);
    }
    std::ranges::sort(file_ids);
    for (std::size_t i = 0U; i < file_ids.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        EntityId const cid = file_ids[i];
        FileOriginRecord const & rec = m_file_origins.at(cid);
        oss << R"({"container_id":)" << cid.id
            << R"(,"filepath":")" << escapeJsonString(rec.filepath)
            << R"(","format":")" << escapeJsonString(rec.format)
            << R"(","data_type":")" << escapeJsonString(rec.data_type)
            << R"(","load_params_json":")" << escapeJsonString(rec.load_params_json) << R"("})";
    }

    oss << R"(],"generator_recipes":[)";
    std::vector<EntityId> gen_ids;
    gen_ids.reserve(m_generator_recipes.size());
    for (auto const & [cid, _]: m_generator_recipes) {
        gen_ids.push_back(cid);
    }
    std::ranges::sort(gen_ids);
    for (std::size_t i = 0U; i < gen_ids.size(); ++i) {
        if (i > 0U) {
            oss << ',';
        }
        EntityId const cid = gen_ids[i];
        GeneratorRecipeRecord const & rec = m_generator_recipes.at(cid);
        oss << R"({"container_id":)" << cid.id
            << R"(,"generator_name":")" << escapeJsonString(rec.generator_name)
            << R"(","output_type":")" << escapeJsonString(rec.output_type)
            << R"(","params_json":")" << escapeJsonString(rec.params_json) << R"("})";
    }

    oss << R"(],"op_nodes":[)";
    for (std::size_t idx = 1U; idx < m_op_nodes.size(); ++idx) {
        if (idx > 1U) {
            oss << ',';
        }
        OpNode const & op = m_op_nodes[idx];
        oss << R"({"op_id":)" << op.op_id
            << R"(,"merkle_hash":)" << op.merkle_hash
            << R"(,"inputs":[)";
        for (std::size_t i = 0U; i < op.inputs.size(); ++i) {
            if (i > 0U) {
                oss << ',';
            }
            OpInputEdge const & in_edge = op.inputs[i];
            oss << R"({"id":)" << in_edge.source.id.id
                << R"(,"version":)" << in_edge.source.version
                << R"(,"kind":")" << opInputKindToString(in_edge.kind)
                << R"(","slot":)" << in_edge.input_slot_idx << '}';
        }
        oss << R"(],"outputs":[)";
        for (std::size_t i = 0U; i < op.outputs.size(); ++i) {
            if (i > 0U) {
                oss << ',';
            }
            OpOutputEdge const & out_edge = op.outputs[i];
            oss << R"({"id":)" << out_edge.target.id.id
                << R"(,"version":)" << out_edge.target.version
                << R"(,"mapping":")" << mappingVariantName(out_edge.mapping)
                << R"(","stencil":")" << stencilVariantName(out_edge.stencil) << '"';
            if (out_edge.mapping_input_slot != kAllElementInputSlots) {
                oss << R"(,"mapping_input_slot":)" << out_edge.mapping_input_slot;
            }
            oss << '}';
        }
        oss << R"(],"steps":[)";
        for (std::size_t i = 0U; i < op.steps.size(); ++i) {
            if (i > 0U) {
                oss << ',';
            }
            StepRecipe const & step = op.steps[i];
            oss << R"({"operation_name":")" << escapeJsonString(step.operation_name)
                << R"(","params_json":")" << escapeJsonString(step.params_json) << R"("})";
        }
        oss << "]}";
    }
    oss << "]}";
    return oss.str();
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
    bytes += m_op_nodes.capacity() * sizeof(Neuralyzer::Entity::Lineage::OpNode);
    for (auto const & op: m_op_nodes) {
        bytes += op.inputs.capacity() * sizeof(Neuralyzer::Entity::Lineage::OpInputEdge);
        bytes += op.outputs.capacity() * sizeof(Neuralyzer::Entity::Lineage::OpOutputEdge);
        bytes += op.steps.capacity() * sizeof(Neuralyzer::Entity::Lineage::StepRecipe);
    }
    bytes += m_producer_by_versioned_target.bucket_count() * sizeof(void *) +
             m_producer_by_versioned_target.size() *
                     (sizeof(std::pair<VersionedEntityId const,
                                       Neuralyzer::Entity::Lineage::OpNodeId>) +
                      16U);
    bytes += m_merkle_by_versioned_entity.bucket_count() * sizeof(void *) +
             m_merkle_by_versioned_entity.size() *
                     (sizeof(std::pair<VersionedEntityId const, std::uint64_t>) + 16U);
    bytes += m_file_origins.bucket_count() * sizeof(void *) +
             m_file_origins.size() *
                     (sizeof(std::pair<EntityId const,
                                       Neuralyzer::Entity::Lineage::FileOriginRecord>) +
                      16U);
    bytes += m_generator_recipes.bucket_count() * sizeof(void *) +
             m_generator_recipes.size() *
                     (sizeof(std::pair<EntityId const,
                                       Neuralyzer::Entity::Lineage::GeneratorRecipeRecord>) +
                      16U);
    bytes += m_consumers_by_versioned_source.bucket_count() * sizeof(void *);
    for (auto const & [_, consumer_ids]: m_consumers_by_versioned_source) {
        bytes += sizeof(std::pair<VersionedEntityId const,
                                  std::vector<Neuralyzer::Entity::Lineage::OpNodeId>>) +
                 16U +
                 consumer_ids.capacity() * sizeof(Neuralyzer::Entity::Lineage::OpNodeId);
    }
    return bytes;
}

EntityGroupManager & EntityRegistry::groupManager() noexcept {
    return *m_group_manager;
}

EntityGroupManager const & EntityRegistry::groupManager() const noexcept {
    return *m_group_manager;
}

void EntityRegistry::clear() {
    {
        std::scoped_lock const lock(m_mutex);
        recordLockAcquiredUnlocked();
        resetUnlocked();
    }
    if (m_group_manager) {
        m_group_manager->clear();
    }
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
