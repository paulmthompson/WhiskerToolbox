/**
 * @file IdentityContractVerifier.cpp
 * @brief Implementation of declarative IdentityContract bucket (0-6) transition verifiers
 */
#include "oracle_v2/IdentityContractVerifier.hpp"

#include <algorithm>
#include <iterator>
#include <sstream>
#include <unordered_map>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

void addViolation(ContractVerificationReport & report, std::string msg) {
    report.violations.push_back(std::move(msg));
}

bool isAllowedKey(
        std::string_view key,
        std::string_view allowed_a,
        std::string_view allowed_b = {}) noexcept {
    return (!allowed_a.empty() && key == allowed_a) ||
           (!allowed_b.empty() && key == allowed_b);
}

/**
 * @brief Verify that all bystander containers outside {allowed_a, allowed_b} are 100% untouched.
 */
void auditBystanderContainersUnchanged(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        std::string_view allowed_a,
        std::string_view allowed_b,
        ContractVerificationReport & report) {
    for (auto const & [key, c_before]: before.containers_by_key) {
        if (isAllowedKey(key, allowed_a, allowed_b)) {
            continue;
        }
        auto const it_after = after.containers_by_key.find(key);
        if (it_after == after.containers_by_key.end()) {
            addViolation(report, "Bystander container '" + key + "' was unexpectedly removed");
            continue;
        }
        if (it_after->second != c_before) {
            addViolation(report, "Bystander container '" + key + "' was unexpectedly mutated");
        }
    }
    for (auto const & [key, _]: after.containers_by_key) {
        if (isAllowedKey(key, allowed_a, allowed_b)) {
            continue;
        }
        if (!before.containers_by_key.contains(key)) {
            addViolation(report, "Unexpected bystander container '" + key + "' was created");
        }
    }
}

/**
 * @brief Audit global structural sanity of @p after regardless of which bucket executed.
 */
void auditGlobalSnapshotSanity(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        ContractVerificationReport & report) {
    std::size_t sum_owning_unique_ids = 0;

    for (auto const & [key, c_snap]: after.containers_by_key) {
        if (!c_snap.is_owning) {
            continue;
        }
        if (c_snap.has_duplicate_entity_ids) {
            addViolation(
                    report,
                    "Owning container '" + key + "' contains duplicate non-zero EntityIds");
        }
        if (isDiscreteEntityBearingType(c_snap.data_type)) {
            for (std::size_t i = 0; i < c_snap.elements.size(); ++i) {
                if (c_snap.elements[i].id == EntityId{0}) {
                    std::ostringstream oss;
                    oss << "Owning container '" << key << "' element[" << i
                        << "] stores sentinel EntityId{0}";
                    addViolation(report, oss.str());
                    break;
                }
            }
            if (!c_snap.has_duplicate_entity_ids &&
                c_snap.sorted_unique_ids.size() != c_snap.element_count) {
                std::ostringstream oss;
                oss << "Owning discrete container '" << key << "' sorted_unique_ids count ("
                    << c_snap.sorted_unique_ids.size() << ") != element_count ("
                    << c_snap.element_count << ")";
                addViolation(report, oss.str());
            }
        }
        sum_owning_unique_ids += c_snap.sorted_unique_ids.size();
    }

    // Fast O(num_containers) check: if union size < sum of sizes, two owning containers share an EntityId
    if (after.sorted_owning_container_live_ids.size() < sum_owning_unique_ids) {
        std::unordered_map<EntityId, std::string> first_owner;
        first_owner.reserve(sum_owning_unique_ids);
        for (auto const & [key, c_snap]: after.containers_by_key) {
            if (!c_snap.is_owning) {
                continue;
            }
            for (EntityId const id: c_snap.sorted_unique_ids) {
                auto const [it, inserted] = first_owner.emplace(id, key);
                if (!inserted) {
                    std::ostringstream oss;
                    oss << "EntityId " << id.id
                        << " is simultaneously owned by two containers: '" << it->second
                        << "' and '" << key << "'";
                    addViolation(report, oss.str());
                }
            }
        }
    }

    if (!diff.resurrected_in_registry.empty()) {
        std::ostringstream oss;
        oss << "EntityRegistry resurrected " << diff.resurrected_in_registry.size()
            << " tombstoned EntityId(s) (first=" << diff.resurrected_in_registry.front().id << ")";
        addViolation(report, oss.str());
    }

    // Verify no two distinct live EntityIds in EntityRegistry claim the exact same
    // (owner_key, kind, time_value, local_index) primary tuple (catches rebindDataKey collisions).
    // Note: Do not short-circuit on before.registry_slots_by_id == after.registry_slots_by_id
    // unless before had zero collisions; only skip when registry slots and interned keys are
    // bit-for-bit identical to S_before AND S_before was non-empty and already audited.
    bool const registry_slots_identical_to_before =
            !before.registry_slots_by_id.empty() &&
            before.interned_registry_keys == after.interned_registry_keys &&
            before.registry_slots_by_id == after.registry_slots_by_id;
    if (!registry_slots_identical_to_before &&
        after.sorted_registry_live_ids.size() > 1U &&
        !after.registry_slots_by_id.empty()) {
        struct LiveTupleRecord {
            std::int32_t owner_key_index{-1};
            EntityKind kind{EntityKind::PointEntity};
            std::int64_t time_value{0};
            std::int32_t local_index{0};
            EntityId id{0};
        };

        std::vector<LiveTupleRecord> live_tuples;
        live_tuples.reserve(after.sorted_registry_live_ids.size());
        for (EntityId const id: after.sorted_registry_live_ids) {
            if (RegistrySlotSnapshot const * slot = after.findRegistrySlot(id)) {
                if (slot->kind == EntityKind::TimeEntity) {
                    if (slot->local_index != 0) {
                        std::ostringstream oss;
                        oss << "Live TimeEntity " << id.id << " has non-zero local_index="
                            << slot->local_index;
                        addViolation(report, oss.str());
                    }
                    std::string const clock_key{after.registryOwnerKey(id)};
                    if (!after.clocks_by_key.empty() && !after.clocks_by_key.contains(clock_key)) {
                        std::ostringstream oss;
                        oss << "Live TimeEntity " << id.id << " references unregistered clock '"
                            << clock_key << "'";
                        addViolation(report, oss.str());
                    }
                    if (std::ranges::binary_search(after.sorted_owning_container_live_ids, id)) {
                        std::ostringstream oss;
                        oss << "TimeEntity " << id.id << " (clock='" << clock_key
                            << "') collided with an owning DataObject element EntityId";
                        addViolation(report, oss.str());
                    }
                }
                if (isDiscreteElementEntityKind(slot->kind)) {
                    // Discrete elements are uniquely owned inside their authoritative DataObject
                    // containers (checked above via sorted_owning_container_live_ids) and no longer
                    // store duplicated (time_value, local_index) tuples in EntityRegistry.
                    continue;
                }
                if (isContainerLevelEntityKind(slot->kind) && after.registryOwnerKey(id).empty()) {
                    continue;
                }
                live_tuples.push_back(LiveTupleRecord{
                        .owner_key_index = slot->owner_key_index,
                        .kind = slot->kind,
                        .time_value = slot->time_value,
                        .local_index = slot->local_index,
                        .id = id});
            }
        }

        std::ranges::sort(live_tuples, [](LiveTupleRecord const & a, LiveTupleRecord const & b) {
            if (a.owner_key_index != b.owner_key_index) {
                return a.owner_key_index < b.owner_key_index;
            }
            if (a.kind != b.kind) {
                return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
            }
            if (a.time_value != b.time_value) {
                return a.time_value < b.time_value;
            }
            if (a.local_index != b.local_index) {
                return a.local_index < b.local_index;
            }
            return a.id < b.id;
        });

        for (std::size_t i = 1; i < live_tuples.size(); ++i) {
            LiveTupleRecord const & prev = live_tuples[i - 1U];
            LiveTupleRecord const & curr = live_tuples[i];
            if (prev.owner_key_index == curr.owner_key_index &&
                prev.kind == curr.kind &&
                prev.time_value == curr.time_value &&
                prev.local_index == curr.local_index) {
                std::ostringstream oss;
                oss << "EntityRegistry live tuple collision: EntityIds " << prev.id.id << " and "
                    << curr.id.id << " both claim live tuple (owner='"
                    << after.registryOwnerKey(curr.id) << "', t=" << curr.time_value
                    << ", local_index=" << curr.local_index << ")";
                addViolation(report, oss.str());
            }
        }
    }
}

void insertSortedUnique(std::vector<EntityId> & vec, EntityId id) {
    if (!id.isValid()) {
        return;
    }
    auto const pos = std::ranges::lower_bound(vec, id);
    if (pos == vec.end() || *pos != id) {
        vec.insert(pos, id);
    }
}

/**
 * @brief Verify that TimeFrame clocks are unchanged except for an optional companion clock
 *        created or updated in-place (e.g. `SynthesizeData` `time_frame_mode`).
 */
void auditClockTransitions(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        TombstoneLedger const & ledger_through_before,
        ContractVerificationReport & report) {
    if (!scope.allowed_companion_clock_key.has_value() ||
        scope.allowed_companion_clock_key->empty()) {
        if (!diff.clocks_unchanged) {
            addViolation(report, "Operation unexpectedly altered TimeFrame clocks");
        }
        return;
    }

    std::string const & companion_tk = *scope.allowed_companion_clock_key;
    for (auto const & [tk, clk_before]: before.clocks_by_key) {
        if (tk == companion_tk) {
            continue;
        }
        auto const it_other = after.clocks_by_key.find(tk);
        if (it_other == after.clocks_by_key.end() || it_other->second != clk_before) {
            std::ostringstream oss;
            oss << "Operation altered bystander TimeFrame clock '" << tk << "'";
            addViolation(report, oss.str());
        }
    }
    for (auto const & [tk, _]: after.clocks_by_key) {
        if (tk != companion_tk && !before.clocks_by_key.contains(tk)) {
            std::ostringstream oss;
            oss << "Operation created unexpected bystander TimeFrame clock '" << tk << "'";
            addViolation(report, oss.str());
        }
    }

    auto const it_comp_a = after.clocks_by_key.find(companion_tk);
    if (it_comp_a == after.clocks_by_key.end()) {
        std::ostringstream oss;
        oss << "Expected companion TimeFrame clock '" << companion_tk << "' missing in S_after";
        addViolation(report, oss.str());
        return;
    }
    ClockIdentitySnapshot const & clk_after = it_comp_a->second;
    auto const it_comp_b = before.clocks_by_key.find(companion_tk);
    if (it_comp_b == before.clocks_by_key.end()) {
        if (clk_after.clock_entity_id.isValid()) {
            if (ledger_through_before.wasEverSeen(clk_after.clock_entity_id)) {
                std::ostringstream oss;
                oss << "Companion clock '" << companion_tk
                    << "' reused historical TimeFrameEntity " << clk_after.clock_entity_id.id;
                addViolation(report, oss.str());
            }
            if (!after.registry_slots_by_id.empty()) {
                RegistrySlotSnapshot const * clk_slot =
                        after.findRegistrySlot(clk_after.clock_entity_id);
                if (clk_slot == nullptr || !clk_slot->alive ||
                    clk_slot->kind != EntityKind::TimeFrameEntity ||
                    after.registryOwnerKey(clk_after.clock_entity_id) != companion_tk) {
                    std::ostringstream oss;
                    oss << "Companion clock '" << companion_tk
                        << "' registered invalid TimeFrameEntity slot "
                        << clk_after.clock_entity_id.id;
                    addViolation(report, oss.str());
                }
            }
        }
    } else {
        if (!scope.allow_companion_clock_overwrite) {
            std::ostringstream oss;
            oss << "Companion clock '" << companion_tk
                << "' already existed in S_before when overwrite was not permitted";
            addViolation(report, oss.str());
        }
        ClockIdentitySnapshot const & clk_before = it_comp_b->second;
        if (clk_after.clock_entity_id != clk_before.clock_entity_id ||
            clk_after.edit_version < clk_before.edit_version ||
            clk_after.registered_time_entities != clk_before.registered_time_entities) {
            std::ostringstream oss;
            oss << "Overwritten companion clock '" << companion_tk
                << "' failed to preserve TimeFrameEntity ID, version monotonicity, or TimeEntities";
            addViolation(report, oss.str());
        }
    }
}

/**
 * @brief Audit EntityRegistry slot descriptors against target container @p key (container slot + stored elements).
 */
void auditTargetRegistrySlots(
        IdentitySnapshot const & after,
        std::string const & key,
        ContainerIdentitySnapshot const & c_after,
        ContractTargetScope const & scope,
        ContractVerificationReport & report) {
    if (after.registry_slots_by_id.empty()) {
        return;
    }

    if (c_after.container_id.isValid()) {
        RegistrySlotSnapshot const * c_slot = after.findRegistrySlot(c_after.container_id);
        if (c_slot == nullptr) {
            std::ostringstream oss;
            oss << "Container '" << key << "' holds unregistered ContainerEntity "
                << c_after.container_id.id;
            addViolation(report, oss.str());
        } else {
            if (!c_slot->alive) {
                std::ostringstream oss;
                oss << "Container '" << key << "' holds tombstoned ContainerEntity "
                    << c_after.container_id.id;
                addViolation(report, oss.str());
            }
            if (c_slot->kind != EntityKind::ContainerEntity) {
                std::ostringstream oss;
                oss << "Container '" << key << "' container_id " << c_after.container_id.id
                    << " has non-ContainerEntity kind in EntityRegistry";
                addViolation(report, oss.str());
            }
            std::string_view const c_owner_key = after.registryOwnerKey(c_after.container_id);
            if (c_owner_key != key) {
                std::ostringstream oss;
                oss << "Container '" << key << "' ContainerEntity " << c_after.container_id.id
                    << " reports EntityRegistry owner '" << c_owner_key << "'";
                addViolation(report, oss.str());
            }
        }
    }

    if (!c_after.is_owning || !isDiscreteEntityBearingType(c_after.data_type)) {
        return;
    }

    auto const exp_kind = expectedEntityKind(c_after.data_type);
    for (std::size_t i = 0; i < c_after.elements.size(); ++i) {
        ElementIdentityRecord const & elem = c_after.elements[i];
        if (elem.id == EntityId{0}) {
            continue;// Already reported by auditGlobalSnapshotSanity
        }
        RegistrySlotSnapshot const * slot = after.findRegistrySlot(elem.id);
        if (slot == nullptr) {
            std::ostringstream oss;
            oss << "Container '" << key << "' element[" << i << "] holds unregistered EntityId "
                << elem.id.id;
            addViolation(report, oss.str());
            continue;
        }
        if (!slot->alive) {
            std::ostringstream oss;
            oss << "Container '" << key << "' element[" << i << "] holds tombstoned EntityId "
                << elem.id.id << " (EntityRegistry::isAlive == false)";
            addViolation(report, oss.str());
        }
        std::string_view const owner_key = after.registryOwnerKey(elem.id);
        if (owner_key != key) {
            std::ostringstream oss;
            oss << "Container '" << key << "' element[" << i << "] holds EntityId "
                << elem.id.id << " whose EntityRegistry owner is '" << owner_key << "'";
            addViolation(report, oss.str());
        }
        if (exp_kind.has_value() && slot->kind != *exp_kind) {
            std::ostringstream oss;
            oss << "Container '" << key << "' element[" << i << "] holds EntityId "
                << elem.id.id << " with mismatched EntityKind in EntityRegistry";
            addViolation(report, oss.str());
        }
        if (slot->time_value != 0 || slot->local_index != 0) {
            std::ostringstream oss;
            oss << "Container '" << key << "' discrete element[" << i << "] EntityId "
                << elem.id.id << " unexpectedly carries non-zero registry time_value="
                << slot->time_value << " / local_index=" << slot->local_index;
            addViolation(report, oss.str());
        }
        (void) scope;
    }
}

/**
 * @brief Verify that EntityGroupManager groups only lose IDs within @p allowed_lost_ids
 *        and only gain IDs within @p allowed_gained_ids.
 */
void auditGroupMembershipBounds(
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        std::vector<EntityId> const & allowed_lost_ids,
        std::vector<EntityId> const & allowed_gained_ids,
        ContractVerificationReport & report) {
    if (before.groups_by_id.size() != after.groups_by_id.size()) {
        addViolation(report, "EntityGroupManager group count unexpectedly changed");
        return;
    }
    for (auto const & [gid, g_before]: before.groups_by_id) {
        auto const it_after = after.groups_by_id.find(gid);
        if (it_after == after.groups_by_id.end()) {
            std::ostringstream oss;
            oss << "EntityGroupManager group " << gid << " ('" << g_before.name
                << "') was unexpectedly deleted";
            addViolation(report, oss.str());
            continue;
        }
        GroupIdentitySnapshot const & g_after = it_after->second;
        if (g_after.name != g_before.name) {
            std::ostringstream oss;
            oss << "EntityGroupManager group " << gid << " name changed from '" << g_before.name
                << "' to '" << g_after.name << "'";
            addViolation(report, oss.str());
        }

        std::vector<EntityId> group_lost;
        std::vector<EntityId> group_gained;
        std::ranges::set_difference(
                g_before.sorted_member_ids, g_after.sorted_member_ids, std::back_inserter(group_lost));
        std::ranges::set_difference(
                g_after.sorted_member_ids, g_before.sorted_member_ids, std::back_inserter(group_gained));

        for (EntityId const lost_id: group_lost) {
            if (!std::ranges::binary_search(allowed_lost_ids, lost_id)) {
                std::ostringstream oss;
                oss << "Group " << gid << " ('" << g_before.name
                    << "') lost surviving EntityId " << lost_id.id;
                addViolation(report, oss.str());
            }
        }
        for (EntityId const gained_id: group_gained) {
            if (!std::ranges::binary_search(allowed_gained_ids, gained_id)) {
                std::ostringstream oss;
                oss << "Group " << gid << " ('" << g_before.name
                    << "') unexpectedly gained EntityId " << gained_id.id;
                addViolation(report, oss.str());
            }
        }
    }
}

void verifyContainerMetadataPreserved(
        std::string const & key,
        ContainerIdentitySnapshot const & c_before,
        ContainerIdentitySnapshot const & c_after,
        ContractVerificationReport & report,
        std::optional<std::string> const & expected_new_time_key = std::nullopt) {
    if (c_after.container_id != c_before.container_id) {
        addViolation(report, "Container '" + key + "' container_id unexpectedly changed");
    }
    if (c_after.data_type != c_before.data_type) {
        addViolation(report, "Container '" + key + "' DM_DataType unexpectedly changed");
    }
    std::string const & required_tk =
            expected_new_time_key.has_value() ? *expected_new_time_key : c_before.time_key;
    if (c_after.time_key != required_tk) {
        addViolation(
                report,
                "Container '" + key + "' time_key changed from '" + c_before.time_key +
                        "' to '" + c_after.time_key + "' (expected '" + required_tk + "')");
    }
    if (c_after.is_owning != c_before.is_owning) {
        addViolation(report, "Container '" + key + "' is_owning flag unexpectedly changed");
    }
    if (c_after.container_version < c_before.container_version) {
        std::ostringstream oss;
        oss << "Container '" << key << "' container_version regressed from "
            << c_before.container_version << " to " << c_after.container_version;
        addViolation(report, oss.str());
    }
    if (expected_new_time_key.has_value()) {
        if (*expected_new_time_key != c_before.time_key &&
            c_after.container_version <= c_before.container_version) {
            std::ostringstream oss;
            oss << "Container '" << key << "' clock rebind ('" << c_before.time_key
                << "' -> '" << c_after.time_key
                << "') failed to increment container_version (" << c_before.container_version
                << " -> " << c_after.container_version << ")";
            addViolation(report, oss.str());
        }
        if (*expected_new_time_key == c_before.time_key &&
            c_after.container_version != c_before.container_version) {
            std::ostringstream oss;
            oss << "Container '" << key << "' idempotent clock rebind ('" << c_before.time_key
                << "') unexpectedly bumped container_version (" << c_before.container_version
                << " -> " << c_after.container_version << ")";
            addViolation(report, oss.str());
        }
    }
}

// ============================================================================
// Bucket 0: IdentityInvariant
// ============================================================================
void verifyBucket0IdentityInvariant(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        ContractVerificationReport & report) {
    // Subcase 0b: RenameData(old_key -> new_key)
    if (scope.renamed_container_alias.has_value() &&
        scope.renamed_container_alias->first != scope.renamed_container_alias->second) {
        auto const & [old_key, new_key] = *scope.renamed_container_alias;
        auto const it_old = before.containers_by_key.find(old_key);
        if (it_old == before.containers_by_key.end()) {
            addViolation(report, "RenameData source container '" + old_key + "' missing in S_before");
            return;
        }
        if (before.containers_by_key.contains(new_key)) {
            addViolation(report, "RenameData destination key '" + new_key + "' already existed in S_before");
        }
        if (after.containers_by_key.contains(old_key)) {
            addViolation(report, "RenameData old key '" + old_key + "' still exists in S_after");
        }
        auto const it_new = after.containers_by_key.find(new_key);
        if (it_new == after.containers_by_key.end()) {
            addViolation(report, "RenameData destination key '" + new_key + "' missing in S_after");
            return;
        }

        auditBystanderContainersUnchanged(before, after, old_key, new_key, report);

        ContainerIdentitySnapshot expected_new = it_old->second;
        expected_new.current_key = new_key;
        if (it_new->second != expected_new) {
            addViolation(
                    report,
                    "RenameData('" + old_key + "' -> '" + new_key +
                            "') altered container identity, elements, version, or metadata");
        }
        if (!diff.clocks_unchanged) {
            addViolation(report, "RenameData unexpectedly altered TimeFrame clocks");
        }
        if (!diff.groups_unchanged) {
            addViolation(report, "RenameData unexpectedly altered EntityGroupManager groups");
        }
        if (after.sorted_owning_container_live_ids != before.sorted_owning_container_live_ids ||
            !diff.registry_live_unchanged || !diff.registry_tombstoned_unchanged ||
            after.max_allocated_entity_id != before.max_allocated_entity_id) {
            addViolation(report, "RenameData unexpectedly altered live or tombstoned EntityId sets");
        }
        auditTargetRegistrySlots(after, new_key, it_new->second, scope, report);
        return;
    }

    // Subcase 0c: RenameTimeFrame(old_time_key -> new_time_key)
    if (scope.renamed_clock_alias.has_value() &&
        scope.renamed_clock_alias->first != scope.renamed_clock_alias->second) {
        auto const & [old_tk, new_tk] = *scope.renamed_clock_alias;
        auto const it_old_clock = before.clocks_by_key.find(old_tk);
        if (it_old_clock == before.clocks_by_key.end()) {
            addViolation(report, "RenameTimeFrame source clock '" + old_tk + "' missing in S_before");
            return;
        }
        if (after.clocks_by_key.contains(old_tk) || !after.clocks_by_key.contains(new_tk)) {
            addViolation(
                    report,
                    "RenameTimeFrame('" + old_tk + "' -> '" + new_tk +
                            "') failed to move clock alias cleanly");
            return;
        }
        ClockIdentitySnapshot expected_clock = it_old_clock->second;
        expected_clock.time_key = new_tk;
        if (after.clocks_by_key.at(new_tk) != expected_clock) {
            addViolation(
                    report,
                    "RenameTimeFrame('" + old_tk + "' -> '" + new_tk +
                            "') altered clock frame count, version, or TimeEntities");
        }
        for (auto const & [tk, c_before]: before.clocks_by_key) {
            if (tk == old_tk) {
                continue;
            }
            auto const it_c = after.clocks_by_key.find(tk);
            if (it_c == after.clocks_by_key.end() || it_c->second != c_before) {
                addViolation(report, "RenameTimeFrame altered bystander clock '" + tk + "'");
            }
        }
        if (!diff.added_container_keys.empty() || !diff.removed_container_keys.empty()) {
            addViolation(report, "RenameTimeFrame unexpectedly added or removed containers");
        }
        for (auto const & [key, c_before]: before.containers_by_key) {
            auto const it_a = after.containers_by_key.find(key);
            if (it_a == after.containers_by_key.end()) {
                continue;
            }
            ContainerIdentitySnapshot expected_c = c_before;
            if (expected_c.time_key == old_tk) {
                expected_c.time_key = new_tk;
            }
            if (it_a->second != expected_c) {
                addViolation(
                        report,
                        "RenameTimeFrame unexpectedly altered container '" + key + "'");
            }
        }
        if (!diff.groups_unchanged ||
            after.sorted_owning_container_live_ids != before.sorted_owning_container_live_ids ||
            !diff.registry_live_unchanged || !diff.registry_tombstoned_unchanged) {
            addViolation(report, "RenameTimeFrame unexpectedly altered groups or EntityId sets");
        }
        if (!after.registry_slots_by_id.empty()) {
            ClockIdentitySnapshot const & new_clk = after.clocks_by_key.at(new_tk);
            if (new_clk.clock_entity_id.isValid() &&
                after.registryOwnerKey(new_clk.clock_entity_id) != new_tk) {
                addViolation(
                        report,
                        "RenameTimeFrame failed to update TimeFrameEntity owner alias in EntityRegistry");
            }
            for (ElementIdentityRecord const & rec: new_clk.registered_time_entities) {
                if (after.registryOwnerKey(rec.id) != new_tk) {
                    addViolation(
                            report,
                            "RenameTimeFrame failed to update TimeEntity owner alias in EntityRegistry");
                    break;
                }
            }
        }
        return;
    }

    // Subcase 0a: Standard strict IdentityInvariant (zero identity/version/group/clock/registry delta)
    if (!diff.added_container_keys.empty()) {
        addViolation(
                report,
                "IdentityInvariant operation unexpectedly added container '" +
                        diff.added_container_keys.front() + "'");
    }
    if (!diff.removed_container_keys.empty()) {
        addViolation(
                report,
                "IdentityInvariant operation unexpectedly removed container '" +
                        diff.removed_container_keys.front() + "'");
    }
    for (auto const & [key, delta]: diff.container_deltas) {
        if (!delta.identity_unchanged) {
            addViolation(
                    report,
                    "IdentityInvariant operation mutated container '" + key + "'");
        }
    }
    if (!diff.clocks_unchanged) {
        addViolation(report, "IdentityInvariant operation mutated TimeFrame clocks or TimeEntities");
    }
    if (!diff.groups_unchanged) {
        addViolation(report, "IdentityInvariant operation mutated EntityGroupManager memberships");
    }
    if (!diff.registry_live_unchanged || !diff.registry_tombstoned_unchanged ||
        after.max_allocated_entity_id != before.max_allocated_entity_id) {
        addViolation(report, "IdentityInvariant operation mutated EntityRegistry live/tombstoned state");
    }
    if (report.ok() && before != after) {
        addViolation(report, "IdentityInvariant operation mutated EntityRegistry slot descriptor metadata");
    }
}

// ============================================================================
// Bucket 1: InPlaceValueMutation
// ============================================================================
void verifyBucket1InPlaceValueMutation(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        ContractVerificationReport & report) {
    std::string const & target_key = scope.primary_key;
    if (target_key.empty()) {
        addViolation(report, "InPlaceValueMutation requires non-empty scope.primary_key");
        return;
    }

    if (scope.target_is_clock) {
        auto const it_clk_b = before.clocks_by_key.find(target_key);
        auto const it_clk_a = after.clocks_by_key.find(target_key);
        if (it_clk_b == before.clocks_by_key.end() || it_clk_a == after.clocks_by_key.end()) {
            addViolation(
                    report,
                    "InPlaceValueMutation target TimeFrame clock '" + target_key +
                            "' must exist in both S_before and S_after");
            return;
        }
        auditBystanderContainersUnchanged(before, after, {}, {}, report);
        for (auto const & [tk, clk_before]: before.clocks_by_key) {
            if (tk == target_key) {
                continue;
            }
            auto const it_other = after.clocks_by_key.find(tk);
            if (it_other == after.clocks_by_key.end() || it_other->second != clk_before) {
                std::ostringstream oss;
                oss << "InPlaceValueMutation on clock '" << target_key
                    << "' altered bystander clock '" << tk << "'";
                addViolation(report, oss.str());
            }
        }
        ClockIdentitySnapshot const & clk_before = it_clk_b->second;
        ClockIdentitySnapshot const & clk_after = it_clk_a->second;
        if (clk_after.clock_entity_id != clk_before.clock_entity_id) {
            addViolation(
                    report,
                    "InPlaceValueMutation on clock '" + target_key +
                            "' changed TimeFrameEntity ID");
        }
        if (clk_after.edit_version < clk_before.edit_version) {
            addViolation(
                    report,
                    "InPlaceValueMutation on clock '" + target_key +
                            "' regressed clock edit_version");
        }
        if (clk_after.registered_time_entities != clk_before.registered_time_entities) {
            addViolation(
                    report,
                    "InPlaceValueMutation on clock '" + target_key +
                            "' altered registered TimeEntities");
        }
        if (!diff.groups_unchanged) {
            addViolation(
                    report,
                    "InPlaceValueMutation on clock '" + target_key +
                            "' unexpectedly altered EntityGroupManager memberships");
        }
        if (!diff.registry_live_unchanged || !diff.registry_tombstoned_unchanged ||
            after.max_allocated_entity_id != before.max_allocated_entity_id) {
            addViolation(
                    report,
                    "InPlaceValueMutation on clock '" + target_key +
                            "' minted or tombstoned EntityIds in EntityRegistry");
        }
        return;
    }

    auto const it_b = before.containers_by_key.find(target_key);
    auto const it_a = after.containers_by_key.find(target_key);
    if (it_b == before.containers_by_key.end() || it_a == after.containers_by_key.end()) {
        addViolation(
                report,
                "InPlaceValueMutation target container '" + target_key +
                        "' must exist in both S_before and S_after");
        return;
    }

    auditBystanderContainersUnchanged(before, after, target_key, {}, report);

    ContainerIdentitySnapshot const & c_before = it_b->second;
    ContainerIdentitySnapshot const & c_after = it_a->second;
    verifyContainerMetadataPreserved(
            target_key, c_before, c_after, report, scope.expected_new_time_key);

    if (scope.require_version_increment && c_after.container_version <= c_before.container_version) {
        std::ostringstream oss;
        oss << "InPlaceValueMutation on '" << target_key
            << "' failed to increment container_version (" << c_before.container_version
            << " -> " << c_after.container_version << ")";
        addViolation(report, oss.str());
    }

    if (c_after.element_count != c_before.element_count) {
        std::ostringstream oss;
        oss << "InPlaceValueMutation on '" << target_key << "' changed element_count ("
            << c_before.element_count << " -> " << c_after.element_count << ")";
        addViolation(report, oss.str());
    }

    if (c_after.elements.size() != c_before.elements.size()) {
        addViolation(
                report,
                "InPlaceValueMutation on '" + target_key + "' changed elements vector size");
    } else {
        for (std::size_t i = 0; i < c_before.elements.size(); ++i) {
            ElementIdentityRecord const & eb = c_before.elements[i];
            ElementIdentityRecord const & ea = c_after.elements[i];
            if (ea.id != eb.id) {
                std::ostringstream oss;
                oss << "InPlaceValueMutation on '" << target_key << "' altered EntityId at index "
                    << i << " (" << eb.id.id << " -> " << ea.id.id << ")";
                addViolation(report, oss.str());
                break;
            }
            if (ea.time_value != eb.time_value || ea.end_time_value != eb.end_time_value ||
                ea.local_index != eb.local_index) {
                std::ostringstream oss;
                oss << "InPlaceValueMutation on '" << target_key
                    << "' altered temporal coordinates/local_index of EntityId " << ea.id.id;
                addViolation(report, oss.str());
                break;
            }
            if (ea.edit_version < eb.edit_version) {
                std::ostringstream oss;
                oss << "InPlaceValueMutation on '" << target_key
                    << "' regressed element edit_version for EntityId " << ea.id.id;
                addViolation(report, oss.str());
                break;
            }
        }
    }

    if (!diff.clocks_unchanged) {
        addViolation(report, "InPlaceValueMutation unexpectedly altered TimeFrame clocks");
    }
    if (!diff.groups_unchanged) {
        addViolation(report, "InPlaceValueMutation unexpectedly altered EntityGroupManager memberships");
    }
    if (!diff.registry_live_unchanged || !diff.registry_tombstoned_unchanged ||
        after.max_allocated_entity_id != before.max_allocated_entity_id) {
        addViolation(report, "InPlaceValueMutation minted or tombstoned EntityIds in EntityRegistry");
    }

    auditTargetRegistrySlots(after, target_key, c_after, scope, report);
}

// ============================================================================
// Bucket 2: PureMint
// ============================================================================
void verifyBucket2PureMint(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        TombstoneLedger const & ledger_through_before,
        ContractVerificationReport & report) {
    std::string const & target_key = scope.primary_key;
    if (target_key.empty()) {
        addViolation(report, "PureMint requires non-empty scope.primary_key");
        return;
    }

    if (scope.target_is_clock) {
        auto const it_clk_a = after.clocks_by_key.find(target_key);
        if (it_clk_a == after.clocks_by_key.end()) {
            addViolation(
                    report,
                    "PureMint target TimeFrame clock '" + target_key + "' missing in S_after");
            return;
        }
        auditBystanderContainersUnchanged(before, after, {}, {}, report);
        for (auto const & [tk, clk_before]: before.clocks_by_key) {
            if (tk == target_key) {
                continue;
            }
            auto const it_other = after.clocks_by_key.find(tk);
            if (it_other == after.clocks_by_key.end() || it_other->second != clk_before) {
                std::ostringstream oss;
                oss << "PureMint on clock '" << target_key << "' altered bystander clock '" << tk
                    << "'";
                addViolation(report, oss.str());
            }
        }

        ClockIdentitySnapshot const & clk_after = it_clk_a->second;
        auto const it_clk_b = before.clocks_by_key.find(target_key);
        std::vector<EntityId> prior_time_ids;
        if (it_clk_b != before.clocks_by_key.end()) {
            ClockIdentitySnapshot const & clk_before = it_clk_b->second;
            if (clk_after.clock_entity_id != clk_before.clock_entity_id ||
                clk_after.frame_count != clk_before.frame_count ||
                clk_after.edit_version < clk_before.edit_version) {
                addViolation(
                        report,
                        "PureMint on clock '" + target_key + "' altered clock frame_count or regressed metadata");
            }
            prior_time_ids.reserve(clk_before.registered_time_entities.size());
            for (ElementIdentityRecord const & rec: clk_before.registered_time_entities) {
                prior_time_ids.push_back(rec.id);
                bool const still_present = std::ranges::any_of(
                        clk_after.registered_time_entities,
                        [&](ElementIdentityRecord const & a) { return a == rec; });
                if (!still_present) {
                    std::ostringstream oss;
                    oss << "PureMint on clock '" << target_key << "' lost pre-existing TimeEntity "
                        << rec.id.id;
                    addViolation(report, oss.str());
                }
            }
            std::ranges::sort(prior_time_ids);
        } else if (clk_after.clock_entity_id.isValid()) {
            if (ledger_through_before.wasEverSeen(clk_after.clock_entity_id)) {
                std::ostringstream oss;
                oss << "PureMint on new clock '" << target_key
                    << "' reused historical TimeFrameEntity " << clk_after.clock_entity_id.id;
                addViolation(report, oss.str());
            }
            if (!after.registry_slots_by_id.empty()) {
                RegistrySlotSnapshot const * clk_slot =
                        after.findRegistrySlot(clk_after.clock_entity_id);
                if (clk_slot == nullptr || !clk_slot->alive ||
                    clk_slot->kind != EntityKind::TimeFrameEntity ||
                    after.registryOwnerKey(clk_after.clock_entity_id) != target_key) {
                    std::ostringstream oss;
                    oss << "PureMint on new clock '" << target_key
                        << "' registered invalid TimeFrameEntity slot "
                        << clk_after.clock_entity_id.id;
                    addViolation(report, oss.str());
                }
            }
        }

        for (ElementIdentityRecord const & rec: clk_after.registered_time_entities) {
            if (std::ranges::binary_search(prior_time_ids, rec.id)) {
                continue;
            }
            if (ledger_through_before.wasEverSeen(rec.id)) {
                std::ostringstream oss;
                oss << "PureMint on clock '" << target_key << "' reused historical EntityId "
                    << rec.id.id;
                addViolation(report, oss.str());
            }
            if (!after.registry_slots_by_id.empty() &&
                !std::ranges::binary_search(after.sorted_registry_live_ids, rec.id)) {
                std::ostringstream oss;
                oss << "PureMint on clock '" << target_key << "' minted TimeEntity " << rec.id.id
                    << " that is not live in EntityRegistry";
                addViolation(report, oss.str());
            }
        }

        if (!diff.newly_present_in_owning_containers.empty() ||
            !diff.vanished_from_owning_containers.empty() ||
            !diff.newly_tombstoned_in_registry.empty() ||
            !diff.groups_unchanged) {
            addViolation(
                    report,
                    "PureMint on clock '" + target_key +
                            "' unexpectedly altered owning containers, tombstones, or groups");
        }
        return;
    }

    if (!scope.secondary_key.empty() && scope.secondary_key != target_key) {
        if (!before.containers_by_key.contains(scope.secondary_key)) {
            addViolation(
                    report,
                    "PureMint copy source '" + scope.secondary_key + "' missing in S_before");
        }
    }

    auto const it_a = after.containers_by_key.find(target_key);
    if (it_a == after.containers_by_key.end()) {
        addViolation(report, "PureMint target container '" + target_key + "' missing in S_after");
        return;
    }
    ContainerIdentitySnapshot const & c_after = it_a->second;

    auditBystanderContainersUnchanged(before, after, target_key, {}, report);

    std::vector<EntityId> minted_ids;
    auto const it_b = before.containers_by_key.find(target_key);
    if (it_b != before.containers_by_key.end()) {
        if (!c_after.is_owning) {
            addViolation(
                    report,
                    "PureMint mutating existing container '" + target_key +
                            "' requires an owning DataObject");
        }
        ContainerIdentitySnapshot const & c_before = it_b->second;
        verifyContainerMetadataPreserved(target_key, c_before, c_after, report);

        if (c_after.element_count < c_before.element_count) {
            std::ostringstream oss;
            oss << "PureMint on '" << target_key << "' decreased element_count ("
                << c_before.element_count << " -> " << c_after.element_count << ")";
            addViolation(report, oss.str());
        }

        ContainerSnapshotDelta const & delta = diff.container_deltas.at(target_key);
        if (!delta.lost_ids.empty()) {
            std::ostringstream oss;
            oss << "PureMint on '" << target_key << "' lost " << delta.lost_ids.size()
                << " pre-existing EntityId(s) (first=" << delta.lost_ids.front().id << ")";
            addViolation(report, oss.str());
        }
        if (c_after.is_owning) {
            minted_ids = delta.gained_ids;
        }

        if (c_after.is_owning && isDiscreteEntityBearingType(c_after.data_type) &&
            c_after.element_count >= c_before.element_count) {
            std::size_t const expected_new = c_after.element_count - c_before.element_count;
            if (minted_ids.size() != expected_new) {
                std::ostringstream oss;
                oss << "PureMint on '" << target_key << "' added " << expected_new
                    << " discrete element(s) but minted " << minted_ids.size()
                    << " distinct new EntityId(s) (duplicate/colliding EntityId)";
                addViolation(report, oss.str());
            }
        }
    } else {
        if (c_after.is_owning) {
            minted_ids = c_after.sorted_unique_ids;
        }
        RegistrySlotSnapshot const * prev_c_slot = before.findRegistrySlot(c_after.container_id);
        bool const was_live_unnamed_preview =
                prev_c_slot != nullptr &&
                prev_c_slot->alive &&
                prev_c_slot->kind == EntityKind::ContainerEntity &&
                before.registryOwnerKey(c_after.container_id).empty();
        if (!was_live_unnamed_preview) {
            insertSortedUnique(minted_ids, c_after.container_id);
        }
    }

    // Every newly minted EntityId must be strictly disjoint from all historical IDs in TombstoneLedger
    for (EntityId const minted_id: minted_ids) {
        if (ledger_through_before.wasEverSeen(minted_id)) {
            std::ostringstream oss;
            oss << "PureMint on '" << target_key << "' reused historical EntityId " << minted_id.id
                << (ledger_through_before.isTombstoned(minted_id) ? " (TOMBSTONED)" : " (ALREADY LIVE)");
            addViolation(report, oss.str());
        }
        if (!after.registry_slots_by_id.empty() &&
            !std::ranges::binary_search(after.sorted_registry_live_ids, minted_id)) {
            std::ostringstream oss;
            oss << "PureMint on '" << target_key << "' minted EntityId " << minted_id.id
                << " that is not live in EntityRegistry";
            addViolation(report, oss.str());
        }
    }

    if (!diff.vanished_from_owning_containers.empty()) {
        addViolation(report, "PureMint caused EntityIds to vanish from owning containers");
    }
    if (!diff.newly_tombstoned_in_registry.empty()) {
        addViolation(report, "PureMint unexpectedly tombstoned EntityIds in EntityRegistry");
    }
    auditClockTransitions(scope, before, after, diff, ledger_through_before, report);
    if (!diff.groups_unchanged) {
        addViolation(report, "PureMint unexpectedly altered EntityGroupManager memberships");
    }

    auditTargetRegistrySlots(after, target_key, c_after, scope, report);
}

// ============================================================================
// Bucket 3: MonotonicTombstone
// ============================================================================
void verifyBucket3MonotonicTombstone(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        ContractVerificationReport & report) {
    std::string const & target_key = scope.primary_key;
    if (target_key.empty()) {
        addViolation(report, "MonotonicTombstone requires non-empty scope.primary_key");
        return;
    }

    if (scope.target_is_clock) {
        auto const it_clk_b = before.clocks_by_key.find(target_key);
        if (it_clk_b == before.clocks_by_key.end()) {
            addViolation(
                    report,
                    "MonotonicTombstone target clock '" + target_key + "' missing in S_before");
            return;
        }
        if (after.clocks_by_key.contains(target_key)) {
            addViolation(
                    report,
                    "MonotonicTombstone target clock '" + target_key + "' still present in S_after");
        }
        if (!scope.allow_primary_container_removal) {
            addViolation(
                    report,
                    "MonotonicTombstone removed clock '" + target_key +
                            "' with allow_primary_container_removal == false");
        }
        auditBystanderContainersUnchanged(before, after, {}, {}, report);
        for (auto const & [tk, clk_before]: before.clocks_by_key) {
            if (tk == target_key) {
                continue;
            }
            auto const it_other = after.clocks_by_key.find(tk);
            if (it_other == after.clocks_by_key.end() || it_other->second != clk_before) {
                std::ostringstream oss;
                oss << "MonotonicTombstone on clock '" << target_key
                    << "' altered bystander clock '" << tk << "'";
                addViolation(report, oss.str());
            }
        }
        EntityId const dead_clk_id = it_clk_b->second.clock_entity_id;
        if (dead_clk_id.isValid() && !after.registry_slots_by_id.empty() &&
            !std::ranges::binary_search(diff.newly_tombstoned_in_registry, dead_clk_id)) {
            std::ostringstream oss;
            oss << "MonotonicTombstone removed clock '" << target_key
                << "' without tombstoning TimeFrameEntity " << dead_clk_id.id;
            addViolation(report, oss.str());
        }
        if (after.max_allocated_entity_id > before.max_allocated_entity_id ||
            !diff.groups_unchanged) {
            addViolation(
                    report,
                    "MonotonicTombstone on clock '" + target_key +
                            "' unexpectedly minted EntityIds or altered groups");
        }
        return;
    }

    auto const it_b = before.containers_by_key.find(target_key);
    if (it_b == before.containers_by_key.end()) {
        addViolation(
                report,
                "MonotonicTombstone target container '" + target_key + "' missing in S_before");
        return;
    }
    ContainerIdentitySnapshot const & c_before = it_b->second;

    auditBystanderContainersUnchanged(before, after, target_key, {}, report);

    std::vector<EntityId> removed_ids;
    auto const it_a = after.containers_by_key.find(target_key);
    if (it_a == after.containers_by_key.end()) {
        if (!scope.allow_primary_container_removal) {
            addViolation(
                    report,
                    "MonotonicTombstone unexpectedly removed entire container '" + target_key +
                            "' (allow_primary_container_removal == false)");
        }
        if (c_before.is_owning) {
            removed_ids = c_before.sorted_unique_ids;
        }
        insertSortedUnique(removed_ids, c_before.container_id);
    } else {
        ContainerIdentitySnapshot const & c_after = it_a->second;
        verifyContainerMetadataPreserved(target_key, c_before, c_after, report);

        if (c_after.element_count > c_before.element_count) {
            std::ostringstream oss;
            oss << "MonotonicTombstone on '" << target_key << "' increased element_count ("
                << c_before.element_count << " -> " << c_after.element_count << ")";
            addViolation(report, oss.str());
        }

        ContainerSnapshotDelta const & delta = diff.container_deltas.at(target_key);
        if (!delta.gained_ids.empty()) {
            std::ostringstream oss;
            oss << "MonotonicTombstone on '" << target_key << "' unexpectedly minted/gained "
                << delta.gained_ids.size() << " EntityId(s) (first="
                << delta.gained_ids.front().id << ")";
            addViolation(report, oss.str());
        }
        removed_ids = delta.lost_ids;
        auditTargetRegistrySlots(after, target_key, c_after, scope, report);
    }

    if (!diff.newly_present_in_owning_containers.empty() ||
        after.max_allocated_entity_id > before.max_allocated_entity_id) {
        addViolation(report, "MonotonicTombstone unexpectedly minted new EntityIds");
    }

    // Every removed ID must be newly tombstoned in EntityRegistry, and NO other IDs may be tombstoned
    if (!after.registry_slots_by_id.empty() || !before.registry_slots_by_id.empty() ||
        !after.sorted_registry_tombstoned_ids.empty() || !after.sorted_registry_live_ids.empty()) {
        for (EntityId const dead_id: removed_ids) {
            if (!std::ranges::binary_search(diff.newly_tombstoned_in_registry, dead_id)) {
                std::ostringstream oss;
                oss << "MonotonicTombstone removed EntityId " << dead_id.id << " from '"
                    << target_key
                    << "' without tombstoning it via EntityRegistry::markDeleted()";
                addViolation(report, oss.str());
            }
        }
        for (EntityId const tomb_id: diff.newly_tombstoned_in_registry) {
            if (!std::ranges::binary_search(removed_ids, tomb_id)) {
                std::ostringstream oss;
                oss << "MonotonicTombstone tombstoned unrelated bystander EntityId "
                    << tomb_id.id << " in EntityRegistry";
                addViolation(report, oss.str());
            }
        }
    }

    if (!diff.clocks_unchanged) {
        addViolation(report, "MonotonicTombstone unexpectedly altered TimeFrame clocks");
    }
    auditGroupMembershipBounds(before, after, removed_ids, {}, report);
}

// ============================================================================
// Bucket 4: PartitionTransfer
// ============================================================================
void verifyBucket4PartitionTransfer(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        ContractVerificationReport & report) {
    std::string const & src_key = scope.primary_key;
    std::string const & dst_key = scope.secondary_key;
    if (src_key.empty() || dst_key.empty()) {
        addViolation(
                report,
                "PartitionTransfer requires both scope.primary_key (source) and scope.secondary_key (destination)");
        return;
    }

    if (src_key == dst_key) {
        verifyBucket0IdentityInvariant(ContractTargetScope{}, before, after, diff, report);
        return;
    }

    auto const it_src_b = before.containers_by_key.find(src_key);
    auto const it_dst_b = before.containers_by_key.find(dst_key);
    auto const it_src_a = after.containers_by_key.find(src_key);
    auto const it_dst_a = after.containers_by_key.find(dst_key);
    if (it_src_b == before.containers_by_key.end() || it_dst_b == before.containers_by_key.end() ||
        it_src_a == after.containers_by_key.end() || it_dst_a == after.containers_by_key.end()) {
        addViolation(
                report,
                "PartitionTransfer source '" + src_key + "' and destination '" + dst_key +
                        "' must exist in both S_before and S_after");
        return;
    }

    auditBystanderContainersUnchanged(before, after, src_key, dst_key, report);

    verifyContainerMetadataPreserved(src_key, it_src_b->second, it_src_a->second, report);
    verifyContainerMetadataPreserved(dst_key, it_dst_b->second, it_dst_a->second, report);

    ContainerSnapshotDelta const & src_delta = diff.container_deltas.at(src_key);
    ContainerSnapshotDelta const & dst_delta = diff.container_deltas.at(dst_key);

    if (!src_delta.gained_ids.empty()) {
        std::ostringstream oss;
        oss << "PartitionTransfer source '" << src_key << "' unexpectedly gained "
            << src_delta.gained_ids.size() << " EntityId(s)";
        addViolation(report, oss.str());
    }
    if (!dst_delta.lost_ids.empty()) {
        std::ostringstream oss;
        oss << "PartitionTransfer destination '" << dst_key << "' unexpectedly lost "
            << dst_delta.lost_ids.size() << " pre-existing EntityId(s)";
        addViolation(report, oss.str());
    }

    // Conservation law: every ID lost from source A must appear in destination B, and vice versa
    if (src_delta.lost_ids != dst_delta.gained_ids) {
        std::ostringstream oss;
        oss << "PartitionTransfer('" << src_key << "' -> '" << dst_key
            << "') violated EntityId conservation: source lost " << src_delta.lost_ids.size()
            << " ID(s) while destination gained " << dst_delta.gained_ids.size() << " ID(s)";
        addViolation(report, oss.str());
    }

    // Disjointness after transfer: A_after ∩ B_after == ∅
    std::vector<EntityId> overlap;
    std::ranges::set_intersection(
            it_src_a->second.sorted_unique_ids,
            it_dst_a->second.sorted_unique_ids,
            std::back_inserter(overlap));
    if (!overlap.empty()) {
        std::ostringstream oss;
        oss << "PartitionTransfer('" << src_key << "' -> '" << dst_key
            << "') left " << overlap.size() << " EntityId(s) in both containers (first="
            << overlap.front().id << ")";
        addViolation(report, oss.str());
    }

    if (!diff.newly_present_in_owning_containers.empty() ||
        !diff.vanished_from_owning_containers.empty() ||
        !diff.newly_tombstoned_in_registry.empty() ||
        !diff.registry_live_unchanged ||
        after.max_allocated_entity_id != before.max_allocated_entity_id) {
        addViolation(
                report,
                "PartitionTransfer minted, dropped, or tombstoned EntityIds instead of conserving global live set");
    }

    if (!diff.clocks_unchanged) {
        addViolation(report, "PartitionTransfer unexpectedly altered TimeFrame clocks");
    }
    if (!diff.groups_unchanged) {
        addViolation(report, "PartitionTransfer failed to preserve EntityGroupManager memberships");
    }

    auditTargetRegistrySlots(after, src_key, it_src_a->second, scope, report);
    auditTargetRegistrySlots(after, dst_key, it_dst_a->second, scope, report);
}

// ============================================================================
// Bucket 5: CoalesceOrBranch
// ============================================================================
void verifyBucket5CoalesceOrBranch(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        TombstoneLedger const & ledger_through_before,
        ContractVerificationReport & report) {
    std::string const & target_key = scope.primary_key;
    if (target_key.empty()) {
        addViolation(report, "CoalesceOrBranch requires non-empty scope.primary_key");
        return;
    }

    auto const it_b = before.containers_by_key.find(target_key);
    auto const it_a = after.containers_by_key.find(target_key);
    if (it_b == before.containers_by_key.end() || it_a == after.containers_by_key.end()) {
        addViolation(
                report,
                "CoalesceOrBranch target container '" + target_key +
                        "' must exist in both S_before and S_after");
        return;
    }

    auditBystanderContainersUnchanged(before, after, target_key, {}, report);
    verifyContainerMetadataPreserved(target_key, it_b->second, it_a->second, report);

    ContainerSnapshotDelta const & delta = diff.container_deltas.at(target_key);

    // 1. Every vanished ID from target_key must be newly tombstoned in EntityRegistry
    if (!after.registry_slots_by_id.empty() || !before.registry_slots_by_id.empty() ||
        !after.sorted_registry_tombstoned_ids.empty() || !after.sorted_registry_live_ids.empty()) {
        for (EntityId const lost_id: delta.lost_ids) {
            if (!std::ranges::binary_search(diff.newly_tombstoned_in_registry, lost_id)) {
                std::ostringstream oss;
                oss << "CoalesceOrBranch on '" << target_key << "' dropped EntityId "
                    << lost_id.id << " without tombstoning it in EntityRegistry";
                addViolation(report, oss.str());
            }
        }
        for (EntityId const tomb_id: diff.newly_tombstoned_in_registry) {
            if (!std::ranges::binary_search(delta.lost_ids, tomb_id)) {
                // Compound CoalesceOrBranch operations (e.g. multi-interval copyByEntityIds onto a
                // Disjoint target) may mint an intermediate element inside target_key and
                // coalesce/erase it within the same call.
                bool const is_ephemeral_internal_coalesce =
                        !ledger_through_before.wasEverSeen(tomb_id) &&
                        tomb_id > before.max_allocated_entity_id &&
                        after.registryOwnerKey(tomb_id) == target_key;
                if (!is_ephemeral_internal_coalesce) {
                    std::ostringstream oss;
                    oss << "CoalesceOrBranch tombstoned unrelated bystander EntityId "
                        << tomb_id.id << " in EntityRegistry";
                    addViolation(report, oss.str());
                }
            }
        }
    }

    // 2. Every newly branched/merged ID in target_key must be disjoint from historical TombstoneLedger
    for (EntityId const gained_id: delta.gained_ids) {
        if (ledger_through_before.wasEverSeen(gained_id)) {
            std::ostringstream oss;
            oss << "CoalesceOrBranch on '" << target_key << "' reused historical EntityId "
                << gained_id.id
                << (ledger_through_before.isTombstoned(gained_id) ? " (TOMBSTONED)" : " (ALREADY LIVE)");
            addViolation(report, oss.str());
        }
        if (!after.registry_slots_by_id.empty() &&
            !std::ranges::binary_search(after.sorted_registry_live_ids, gained_id)) {
            std::ostringstream oss;
            oss << "CoalesceOrBranch on '" << target_key << "' produced EntityId "
                << gained_id.id << " that is not live in EntityRegistry";
            addViolation(report, oss.str());
        }
    }

    if (!diff.clocks_unchanged) {
        addViolation(report, "CoalesceOrBranch unexpectedly altered TimeFrame clocks");
    }
    auditGroupMembershipBounds(before, after, delta.lost_ids, delta.gained_ids, report);
    auditTargetRegistrySlots(after, target_key, it_a->second, scope, report);
}

// ============================================================================
// Bucket 6: DerivedTransformMapping (Structural Identity Invariants)
// ============================================================================
void verifyBucket6DerivedTransformMapping(
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        SnapshotDiff const & diff,
        TombstoneLedger const & ledger_through_before,
        ContractVerificationReport & report) {
    std::string const & output_key = scope.primary_key;
    if (output_key.empty()) {
        addViolation(report, "DerivedTransformMapping requires non-empty scope.primary_key (output)");
        return;
    }

    std::string const & secondary_output_key =
            (!scope.secondary_output_key.empty() && scope.secondary_output_key != output_key)
                    ? scope.secondary_output_key
                    : std::string{};

    for (std::string const & up_key: scope.upstream_keys) {
        auto const it_up_b = before.containers_by_key.find(up_key);
        auto const it_up_a = after.containers_by_key.find(up_key);
        if (it_up_b == before.containers_by_key.end() || it_up_a == after.containers_by_key.end()) {
            addViolation(
                    report,
                    "DerivedTransformMapping upstream input '" + up_key +
                            "' missing in S_before or S_after");
        } else if (up_key != output_key && up_key != secondary_output_key &&
                   it_up_a->second != it_up_b->second) {
            addViolation(
                    report,
                    "DerivedTransformMapping mutated upstream input container '" + up_key + "'");
        }
    }

    std::vector<std::string> output_keys{output_key};
    if (!secondary_output_key.empty()) {
        output_keys.push_back(secondary_output_key);
    }

    for (std::string const & out_k: output_keys) {
        if (!after.containers_by_key.contains(out_k)) {
            addViolation(
                    report,
                    "DerivedTransformMapping output container '" + out_k + "' missing in S_after");
            return;
        }
    }

    auditBystanderContainersUnchanged(before, after, output_key, secondary_output_key, report);

    std::vector<EntityId> minted_ids;
    std::vector<EntityId> replaced_lost_ids;
    bool any_output_overwritten = false;

    for (std::string const & out_k: output_keys) {
        auto const it_out_a = after.containers_by_key.find(out_k);
        auto const it_out_b = before.containers_by_key.find(out_k);

        if (it_out_a->second.is_owning) {
            for (EntityId const eid: it_out_a->second.sorted_unique_ids) {
                insertSortedUnique(minted_ids, eid);
            }
        }

        if (it_out_b == before.containers_by_key.end()) {
            RegistrySlotSnapshot const * prev_c_slot =
                    before.findRegistrySlot(it_out_a->second.container_id);
            bool const was_live_unnamed_preview =
                    prev_c_slot != nullptr &&
                    prev_c_slot->alive &&
                    prev_c_slot->kind == EntityKind::ContainerEntity &&
                    before.registryOwnerKey(it_out_a->second.container_id).empty();
            if (!was_live_unnamed_preview) {
                insertSortedUnique(minted_ids, it_out_a->second.container_id);
            }
        } else {
            // Mode 3 wholesale overwrite of existing out_k
            any_output_overwritten = true;
            if (it_out_b->second.is_owning) {
                for (EntityId const eid: it_out_b->second.sorted_unique_ids) {
                    insertSortedUnique(replaced_lost_ids, eid);
                }
            }
            if (it_out_a->second.container_id != it_out_b->second.container_id) {
                RegistrySlotSnapshot const * prev_c_slot =
                        before.findRegistrySlot(it_out_a->second.container_id);
                bool const was_live_unnamed_preview =
                        prev_c_slot != nullptr &&
                        prev_c_slot->alive &&
                        prev_c_slot->kind == EntityKind::ContainerEntity &&
                        before.registryOwnerKey(it_out_a->second.container_id).empty();
                if (!was_live_unnamed_preview) {
                    insertSortedUnique(minted_ids, it_out_a->second.container_id);
                }
                insertSortedUnique(replaced_lost_ids, it_out_b->second.container_id);
            }
        }
    }

    if (!any_output_overwritten) {
        if (!diff.newly_tombstoned_in_registry.empty()) {
            addViolation(
                    report,
                    "DerivedTransformMapping creating new container '" + output_key +
                            "' unexpectedly tombstoned EntityIds");
        }
    } else {
        for (EntityId const lost_id: replaced_lost_ids) {
            if (!after.registry_slots_by_id.empty() &&
                !std::ranges::binary_search(diff.newly_tombstoned_in_registry, lost_id)) {
                std::ostringstream oss;
                oss << "DerivedTransformMapping overwriting '" << output_key
                    << "' failed to tombstone replaced EntityId " << lost_id.id;
                addViolation(report, oss.str());
            }
        }
        for (EntityId const tomb_id: diff.newly_tombstoned_in_registry) {
            if (!std::ranges::binary_search(replaced_lost_ids, tomb_id)) {
                std::ostringstream oss;
                oss << "DerivedTransformMapping overwriting '" << output_key
                    << "' unexpectedly tombstoned borrowed/bystander EntityId " << tomb_id.id;
                addViolation(report, oss.str());
            }
        }
    }

    for (EntityId const minted_id: minted_ids) {
        if (ledger_through_before.wasEverSeen(minted_id)) {
            std::ostringstream oss;
            oss << "DerivedTransformMapping output '" << output_key
                << "' reused historical/upstream EntityId " << minted_id.id;
            addViolation(report, oss.str());
        }
    }

    auditClockTransitions(scope, before, after, diff, ledger_through_before, report);
    auditGroupMembershipBounds(before, after, replaced_lost_ids, {}, report);
    for (std::string const & out_k: output_keys) {
        auditTargetRegistrySlots(
                after, out_k, after.containers_by_key.at(out_k), scope, report);
    }
}

}// namespace

std::string ContractVerificationReport::formatReport(std::size_t max_ids_per_list) const {
    std::ostringstream oss;
    oss << "[" << identityContractName(contract) << "]";
    if (!operation_label.empty()) {
        oss << " (" << operation_label << ")";
    }
    if (ok()) {
        oss << ": OK";
        return oss.str();
    }

    oss << ": FAILED with " << violations.size() << " violation(s):\n";
    for (std::size_t i = 0; i < violations.size(); ++i) {
        oss << "  " << (i + 1U) << ". " << violations[i] << "\n";
    }
    oss << formatSnapshotDiff(diff, max_ids_per_list);
    return oss.str();
}

void verifyContractTransitionInto(
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger,
        ContractVerificationReport & report) {
    report.contract = contract;
    report.operation_label = scope.operation_label;
    report.violations.clear();
    diffIdentitySnapshotsInto(before, after, report.diff);

    // 1. Seed / validate S_before in persistent TombstoneLedger (idempotent if already recorded)
    for (std::string & v: ledger.recordSnapshot(before)) {
        addViolation(report, "Pre-snapshot TombstoneLedger violation: " + std::move(v));
    }

    // 2. Audit universal structural sanity of S_after
    auditGlobalSnapshotSanity(before, after, report.diff, report);

    // 3. Dispatch bucket-specific pre -> post transition verifier (against ledger through S_before)
    switch (contract) {
        case IdentityContract::IdentityInvariant:
            verifyBucket0IdentityInvariant(scope, before, after, report.diff, report);
            break;
        case IdentityContract::InPlaceValueMutation:
            verifyBucket1InPlaceValueMutation(scope, before, after, report.diff, report);
            break;
        case IdentityContract::PureMint:
            verifyBucket2PureMint(scope, before, after, report.diff, ledger, report);
            break;
        case IdentityContract::MonotonicTombstone:
            verifyBucket3MonotonicTombstone(scope, before, after, report.diff, report);
            break;
        case IdentityContract::PartitionTransfer:
            verifyBucket4PartitionTransfer(scope, before, after, report.diff, report);
            break;
        case IdentityContract::CoalesceOrBranch:
            verifyBucket5CoalesceOrBranch(scope, before, after, report.diff, ledger, report);
            break;
        case IdentityContract::DerivedTransformMapping:
            verifyBucket6DerivedTransformMapping(scope, before, after, report.diff, ledger, report);
            break;
    }

    // 4. Advance persistent TombstoneLedger to S_after, catching any tombstoned ID resurrection
    for (std::string & v: ledger.recordSnapshot(after)) {
        addViolation(report, "Post-snapshot TombstoneLedger violation: " + std::move(v));
    }
}

ContractVerificationReport verifyContractTransition(
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger) {
    ContractVerificationReport report;
    verifyContractTransitionInto(contract, scope, before, after, ledger, report);
    return report;
}

ContractVerificationReport verifyLiveContractTransition(
        DataManager & dm,
        IdentityContract contract,
        ContractTargetScope const & scope,
        IdentitySnapshot const & before,
        IdentitySnapshot const & after,
        TombstoneLedger & ledger,
        EntityInvariantOptions const & invariant_options) {
    ContractVerificationReport report =
            verifyContractTransition(contract, scope, before, after, ledger);

    EntityInvariantOptions live_opts = invariant_options;
    if (live_opts.expected_deleted_ids.empty() && !after.sorted_registry_tombstoned_ids.empty()) {
        live_opts.expected_deleted_ids = after.sorted_registry_tombstoned_ids;
    }

    EntityInvariantReport live_inv = validateEntityInvariants(dm, live_opts);
    for (std::string & v: live_inv.violations) {
        addViolation(report, "Live DataManager invariant violation: " + std::move(v));
    }

    return report;
}

}// namespace Neuralyzer::Entity::OracleV2
