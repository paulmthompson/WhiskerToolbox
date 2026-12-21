/**
 * @file EntityGroupManager.cpp
 * @brief Implementation of EntityGroupManager v2 (per-group edit_version, mutually exclusive
 *        Condition Factors, ContainerEntity cohorts, and logical JSON serialization).
 */
#include "EntityGroupManager.hpp"

#include "Entity/EntityRegistry.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <utility>

namespace {

struct SerializedMemberEntry {
    std::string owner_key;
    std::string kind;
    std::int64_t time_value{0};
    int local_index{0};
};

struct SerializedGroupEntry {
    std::uint64_t export_id{0};
    std::string name;
    std::string description;
    GroupRole role{GroupRole::Scratchpad};
    std::uint64_t factor_export_id{0};
    DM_DataType cohort_data_type{DM_DataType::Unknown};
    std::vector<SerializedMemberEntry> members;
};

struct SerializedConditionFactorEntry {
    std::uint64_t export_id{0};
    std::string name;
    std::string description;
    std::vector<std::uint64_t> level_group_export_ids;
};

struct SerializedEntityGroupsDocument {
    int schema_version{1};
    std::vector<SerializedConditionFactorEntry> condition_factors;
    std::vector<SerializedGroupEntry> groups;
};

}// namespace

// ========== Private Helpers ==========

GroupDescriptor EntityGroupManager::_makeGroupDescriptor(GroupId id, GroupRecord const & rec) {
    return GroupDescriptor{
            .id = id,
            .name = rec.name,
            .description = rec.description,
            .entity_count = rec.entities.size(),
            .edit_version = rec.edit_version,
            .role = rec.role,
            .factor_id = rec.factor_id,
            .cohort_data_type = rec.cohort_data_type};
}

ConditionFactorDescriptor EntityGroupManager::_makeFactorDescriptor(
        ConditionFactorId id,
        ConditionFactorRecord const & rec) {
    return ConditionFactorDescriptor{
            .id = id,
            .name = rec.name,
            .description = rec.description,
            .level_group_ids = rec.level_group_ids,
            .edit_version = rec.edit_version};
}

void EntityGroupManager::_eraseReverseGroupLink(EntityId entity_id, GroupId group_id) {
    auto rev_it = m_entity_groups.find(entity_id);
    if (rev_it != m_entity_groups.end()) {
        rev_it->second.erase(group_id);
        if (rev_it->second.empty()) {
            m_entity_groups.erase(rev_it);
        }
    }
}

void EntityGroupManager::_bumpGroupAndFactorVersion(GroupRecord & rec) {
    ++rec.edit_version;
    if (rec.factor_id.isValid()) {
        if (auto fac_it = m_factors.find(rec.factor_id); fac_it != m_factors.end()) {
            ++fac_it->second.edit_version;
        }
    }
}

void EntityGroupManager::_evictFromSiblingFactorLevels(
        ConditionFactorRecord const & factor,
        GroupId keep_group_id,
        EntityId entity_id,
        std::unordered_set<GroupId> & bumped_siblings) {
    for (GroupId const sib_gid: factor.level_group_ids) {
        if (sib_gid == keep_group_id) {
            continue;
        }
        auto sib_it = m_groups.find(sib_gid);
        if (sib_it != m_groups.end() && sib_it->second.entities.erase(entity_id) > 0U) {
            _eraseReverseGroupLink(entity_id, sib_gid);
            bumped_siblings.insert(sib_gid);
        }
    }
}

// ========== Group Lifecycle & Metadata ==========

GroupId EntityGroupManager::createGroup(
        std::string const & name,
        std::string const & description) {
    GroupId const id{m_next_group_id++};
    m_groups.emplace(
            id,
            GroupRecord{
                    .name = name,
                    .description = description,
                    .entities = {},
                    .edit_version = 1U,
                    .role = GroupRole::Scratchpad,
                    .factor_id = ConditionFactorId{0},
                    .cohort_data_type = DM_DataType::Unknown});
    return id;
}

bool EntityGroupManager::deleteGroup(GroupId group_id) {
    auto it = m_groups.find(group_id);
    if (it == m_groups.end()) {
        return false;
    }

    for (EntityId const entity_id: it->second.entities) {
        _eraseReverseGroupLink(entity_id, group_id);
    }

    if (it->second.factor_id.isValid()) {
        auto fac_it = m_factors.find(it->second.factor_id);
        if (fac_it != m_factors.end()) {
            auto & levels = fac_it->second.level_group_ids;
            auto const rem = std::ranges::remove(levels, group_id);
            if (rem.begin() != levels.end()) {
                levels.erase(rem.begin(), levels.end());
                ++fac_it->second.edit_version;
            }
        }
    }

    m_groups.erase(it);
    return true;
}

bool EntityGroupManager::hasGroup(GroupId group_id) const {
    return m_groups.contains(group_id);
}

std::optional<GroupDescriptor> EntityGroupManager::getGroupDescriptor(GroupId group_id) const {
    auto const it = m_groups.find(group_id);
    return it != m_groups.end()
                   ? std::optional<GroupDescriptor>{_makeGroupDescriptor(group_id, it->second)}
                   : std::nullopt;
}

std::uint32_t EntityGroupManager::groupEditVersion(GroupId group_id) const {
    auto const it = m_groups.find(group_id);
    return it != m_groups.end() ? it->second.edit_version : 0U;
}

bool EntityGroupManager::updateGroup(
        GroupId group_id,
        std::string const & name,
        std::string const & description) {
    auto it = m_groups.find(group_id);
    if (it == m_groups.end()) {
        return false;
    }

    GroupRecord & rec = it->second;
    if (rec.name == name && rec.description == description) {
        return true;
    }

    rec.name = name;
    rec.description = description;
    _bumpGroupAndFactorVersion(rec);
    return true;
}

std::vector<GroupId> EntityGroupManager::getAllGroupIds() const {
    std::vector<GroupId> group_ids;
    group_ids.reserve(m_groups.size());
    for (auto const & [group_id, rec]: m_groups) {
        (void) rec;
        group_ids.push_back(group_id);
    }
    return group_ids;
}

std::vector<GroupDescriptor> EntityGroupManager::getAllGroupDescriptors() const {
    std::vector<GroupDescriptor> descriptors;
    descriptors.reserve(m_groups.size());
    for (auto const & [group_id, rec]: m_groups) {
        descriptors.push_back(_makeGroupDescriptor(group_id, rec));
    }
    return descriptors;
}

// ========== Experimental Condition Factors ==========

ConditionFactorId EntityGroupManager::createConditionFactor(
        std::string const & name,
        std::string const & description) {
    ConditionFactorId const id{m_next_factor_id++};
    m_factors.emplace(
            id,
            ConditionFactorRecord{
                    .name = name,
                    .description = description,
                    .level_group_ids = {},
                    .edit_version = 1U});
    return id;
}

bool EntityGroupManager::deleteConditionFactor(
        ConditionFactorId factor_id,
        bool delete_level_groups) {
    auto fac_it = m_factors.find(factor_id);
    if (fac_it == m_factors.end()) {
        return false;
    }

    std::vector<GroupId> const level_ids = fac_it->second.level_group_ids;
    m_factors.erase(fac_it);

    for (GroupId const gid: level_ids) {
        if (delete_level_groups) {
            auto g_it = m_groups.find(gid);
            if (g_it != m_groups.end()) {
                for (EntityId const eid: g_it->second.entities) {
                    _eraseReverseGroupLink(eid, gid);
                }
                m_groups.erase(g_it);
            }
        } else if (auto g_it = m_groups.find(gid); g_it != m_groups.end()) {
            g_it->second.factor_id = ConditionFactorId{0};
            g_it->second.role = GroupRole::Scratchpad;
            ++g_it->second.edit_version;
        }
    }
    return true;
}

bool EntityGroupManager::hasConditionFactor(ConditionFactorId factor_id) const {
    return m_factors.contains(factor_id);
}

std::optional<ConditionFactorDescriptor> EntityGroupManager::getConditionFactor(
        ConditionFactorId factor_id) const {
    auto const it = m_factors.find(factor_id);
    return it != m_factors.end()
                   ? std::optional<ConditionFactorDescriptor>{_makeFactorDescriptor(factor_id, it->second)}
                   : std::nullopt;
}

std::uint32_t EntityGroupManager::factorEditVersion(ConditionFactorId factor_id) const {
    auto const it = m_factors.find(factor_id);
    return it != m_factors.end() ? it->second.edit_version : 0U;
}

bool EntityGroupManager::updateConditionFactor(
        ConditionFactorId factor_id,
        std::string const & name,
        std::string const & description) {
    auto it = m_factors.find(factor_id);
    if (it == m_factors.end()) {
        return false;
    }
    if (it->second.name == name && it->second.description == description) {
        return true;
    }
    it->second.name = name;
    it->second.description = description;
    ++it->second.edit_version;
    return true;
}

std::vector<ConditionFactorId> EntityGroupManager::getAllConditionFactorIds() const {
    std::vector<ConditionFactorId> ids;
    ids.reserve(m_factors.size());
    for (auto const & [fid, rec]: m_factors) {
        (void) rec;
        ids.push_back(fid);
    }
    return ids;
}

std::vector<ConditionFactorDescriptor> EntityGroupManager::getAllConditionFactors() const {
    std::vector<ConditionFactorDescriptor> out;
    out.reserve(m_factors.size());
    for (auto const & [fid, rec]: m_factors) {
        out.push_back(_makeFactorDescriptor(fid, rec));
    }
    return out;
}

GroupId EntityGroupManager::createFactorLevelGroup(
        ConditionFactorId factor_id,
        std::string const & level_name,
        std::string const & description) {
    auto fac_it = m_factors.find(factor_id);
    if (fac_it == m_factors.end()) {
        return GroupId{0};
    }

    GroupId const gid{m_next_group_id++};
    m_groups.emplace(
            gid,
            GroupRecord{
                    .name = level_name,
                    .description = description,
                    .entities = {},
                    .edit_version = 1U,
                    .role = GroupRole::ConditionLevel,
                    .factor_id = factor_id,
                    .cohort_data_type = DM_DataType::Unknown});
    fac_it->second.level_group_ids.push_back(gid);
    ++fac_it->second.edit_version;
    return gid;
}

bool EntityGroupManager::attachGroupToFactor(ConditionFactorId factor_id, GroupId group_id) {
    auto fac_it = m_factors.find(factor_id);
    auto grp_it = m_groups.find(group_id);
    if (fac_it == m_factors.end() || grp_it == m_groups.end()) {
        return false;
    }

    GroupRecord & rec = grp_it->second;
    if (rec.role == GroupRole::ContainerCohort) {
        return false;
    }
    if (rec.factor_id == factor_id) {
        return true;
    }
    if (rec.factor_id.isValid()) {
        return false;
    }

    std::unordered_set<GroupId> bumped_siblings;
    for (EntityId const eid: rec.entities) {
        _evictFromSiblingFactorLevels(fac_it->second, group_id, eid, bumped_siblings);
    }
    for (GroupId const sib_gid: bumped_siblings) {
        ++m_groups.at(sib_gid).edit_version;
    }

    rec.role = GroupRole::ConditionLevel;
    rec.factor_id = factor_id;
    ++rec.edit_version;
    fac_it->second.level_group_ids.push_back(group_id);
    ++fac_it->second.edit_version;
    return true;
}

bool EntityGroupManager::detachGroupFromFactor(GroupId group_id) {
    auto grp_it = m_groups.find(group_id);
    if (grp_it == m_groups.end() || !grp_it->second.factor_id.isValid()) {
        return false;
    }

    ConditionFactorId const fid = grp_it->second.factor_id;
    grp_it->second.factor_id = ConditionFactorId{0};
    grp_it->second.role = GroupRole::Scratchpad;
    ++grp_it->second.edit_version;

    if (auto fac_it = m_factors.find(fid); fac_it != m_factors.end()) {
        auto & levels = fac_it->second.level_group_ids;
        auto const rem = std::ranges::remove(levels, group_id);
        levels.erase(rem.begin(), levels.end());
        ++fac_it->second.edit_version;
    }
    return true;
}

ConditionFactorId EntityGroupManager::getFactorForGroup(GroupId group_id) const {
    auto const it = m_groups.find(group_id);
    return it != m_groups.end() ? it->second.factor_id : ConditionFactorId{0};
}

std::optional<GroupId> EntityGroupManager::getEntityFactorLevel(
        ConditionFactorId factor_id,
        EntityId entity_id) const {
    if (!m_factors.contains(factor_id)) {
        return std::nullopt;
    }
    auto const rev_it = m_entity_groups.find(entity_id);
    if (rev_it == m_entity_groups.end()) {
        return std::nullopt;
    }
    for (GroupId const gid: rev_it->second) {
        auto const g_it = m_groups.find(gid);
        if (g_it != m_groups.end() && g_it->second.factor_id == factor_id) {
            return gid;
        }
    }
    return std::nullopt;
}

// ========== ContainerEntity Cohorts & Liveness-Filtered Queries ==========

GroupId EntityGroupManager::createContainerCohort(
        std::string const & name,
        DM_DataType expected_data_type,
        std::string const & description) {
    GroupId const id{m_next_group_id++};
    m_groups.emplace(
            id,
            GroupRecord{
                    .name = name,
                    .description = description,
                    .entities = {},
                    .edit_version = 1U,
                    .role = GroupRole::ContainerCohort,
                    .factor_id = ConditionFactorId{0},
                    .cohort_data_type = expected_data_type});
    return id;
}

std::vector<EntityId> EntityGroupManager::getLiveEntitiesInGroup(
        GroupId group_id,
        EntityRegistry const & registry) const {
    auto const it = m_groups.find(group_id);
    if (it == m_groups.end()) {
        return {};
    }

    std::vector<EntityId> live;
    live.reserve(it->second.entities.size());
    for (EntityId const eid: it->second.entities) {
        if (registry.isAlive(eid)) {
            live.push_back(eid);
        }
    }
    std::ranges::sort(live);
    return live;
}

std::vector<EntityId> EntityGroupManager::resolveLiveCohortContainers(
        GroupId cohort_id,
        EntityRegistry const & registry) const {
    auto const it = m_groups.find(cohort_id);
    if (it == m_groups.end()) {
        return {};
    }

    DM_DataType const expected_dt = it->second.cohort_data_type;
    std::vector<EntityId> containers;
    containers.reserve(it->second.entities.size());
    for (EntityId const cid: it->second.entities) {
        auto const slot = registry.getSlot(cid);
        if (!slot.has_value() || !slot->isAlive() ||
            slot->kind != EntityKind::ContainerEntity) {
            continue;
        }
        if (expected_dt != DM_DataType::Unknown) {
            auto const meta = registry.containerMeta(cid);
            if (!meta.has_value() || meta->data_type != expected_dt) {
                continue;
            }
        }
        containers.push_back(cid);
    }
    std::ranges::sort(containers);
    return containers;
}

std::vector<std::string> EntityGroupManager::resolveLiveCohortKeys(
        GroupId cohort_id,
        EntityRegistry const & registry) const {
    auto const live_cids = resolveLiveCohortContainers(cohort_id, registry);
    std::vector<std::string> keys;
    keys.reserve(live_cids.size());
    for (EntityId const cid: live_cids) {
        std::string key = registry.containerName(cid);
        if (!key.empty()) {
            keys.push_back(std::move(key));
        }
    }
    return keys;
}

// ========== Entity Membership Management ==========

bool EntityGroupManager::addEntityToGroup(GroupId group_id, EntityId entity_id) {
    return _addEntitiesSpan(group_id, std::span<EntityId const>(&entity_id, 1U)) > 0U;
}

std::size_t EntityGroupManager::_addEntitiesSpan(
        GroupId group_id,
        std::span<EntityId const> entity_ids) {
    auto group_it = m_groups.find(group_id);
    if (group_it == m_groups.end() || entity_ids.empty()) {
        return 0U;
    }

    GroupRecord & rec = group_it->second;
    rec.entities.reserve(rec.entities.size() + entity_ids.size());
    m_entity_groups.reserve(m_entity_groups.size() + entity_ids.size());

    ConditionFactorRecord * factor_ptr = nullptr;
    if (rec.factor_id.isValid()) {
        if (auto fac_it = m_factors.find(rec.factor_id); fac_it != m_factors.end()) {
            factor_ptr = &fac_it->second;
        }
    }

    std::unordered_set<GroupId> bumped_siblings;
    std::size_t added_count = 0U;
    for (EntityId const entity_id: entity_ids) {
        auto [ignored, inserted] = rec.entities.insert(entity_id);
        (void) ignored;
        if (!inserted) {
            continue;
        }

        if (factor_ptr != nullptr) {
            _evictFromSiblingFactorLevels(*factor_ptr, group_id, entity_id, bumped_siblings);
        }

        m_entity_groups[entity_id].insert(group_id);
        ++added_count;
    }

    if (added_count > 0U) {
        ++rec.edit_version;
        for (GroupId const sib_gid: bumped_siblings) {
            ++m_groups.at(sib_gid).edit_version;
        }
        if (factor_ptr != nullptr) {
            ++factor_ptr->edit_version;
        }
    }

    return added_count;
}

bool EntityGroupManager::removeEntityFromGroup(GroupId group_id, EntityId entity_id) {
    return _removeEntitiesSpan(group_id, std::span<EntityId const>(&entity_id, 1U)) > 0U;
}

std::size_t EntityGroupManager::removeEntitiesFromGroup(
        GroupId group_id,
        std::span<EntityId const> entity_ids) {
    return _removeEntitiesSpan(group_id, entity_ids);
}

std::size_t EntityGroupManager::removeEntitiesFromGroup(
        GroupId group_id,
        std::vector<EntityId> const & entity_ids) {
    return _removeEntitiesSpan(group_id, std::span<EntityId const>(entity_ids));
}

std::size_t EntityGroupManager::_removeEntitiesSpan(
        GroupId group_id,
        std::span<EntityId const> entity_ids) {
    auto group_it = m_groups.find(group_id);
    if (group_it == m_groups.end() || entity_ids.empty()) {
        return 0U;
    }

    GroupRecord & rec = group_it->second;
    std::size_t removed_count = 0U;
    for (EntityId const entity_id: entity_ids) {
        if (rec.entities.erase(entity_id) > 0U) {
            _eraseReverseGroupLink(entity_id, group_id);
            ++removed_count;
        }
    }

    if (removed_count > 0U) {
        _bumpGroupAndFactorVersion(rec);
    }
    return removed_count;
}

std::vector<EntityId> EntityGroupManager::getEntitiesInGroup(GroupId group_id) const {
    auto const it = m_groups.find(group_id);
    if (it == m_groups.end()) {
        return {};
    }

    std::vector<EntityId> entities;
    entities.reserve(it->second.entities.size());
    for (EntityId const entity_id: it->second.entities) {
        entities.push_back(entity_id);
    }
    return entities;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
bool EntityGroupManager::isEntityInGroup(GroupId group_id, EntityId entity_id) const {
    auto const it = m_groups.find(group_id);
    return it != m_groups.end() && it->second.entities.contains(entity_id);
}

std::vector<GroupId> EntityGroupManager::getGroupsContainingEntity(EntityId entity_id) const {
    auto const it = m_entity_groups.find(entity_id);
    if (it == m_entity_groups.end()) {
        return {};
    }

    std::vector<GroupId> groups;
    groups.reserve(it->second.size());
    for (GroupId const group_id: it->second) {
        groups.push_back(group_id);
    }
    return groups;
}

std::size_t EntityGroupManager::getGroupSize(GroupId group_id) const {
    auto const it = m_groups.find(group_id);
    return it != m_groups.end() ? it->second.entities.size() : 0U;
}

bool EntityGroupManager::clearGroup(GroupId group_id) {
    auto group_it = m_groups.find(group_id);
    if (group_it == m_groups.end()) {
        return false;
    }

    GroupRecord & rec = group_it->second;
    if (rec.entities.empty()) {
        return true;
    }

    for (EntityId const entity_id: rec.entities) {
        _eraseReverseGroupLink(entity_id, group_id);
    }
    rec.entities.clear();
    _bumpGroupAndFactorVersion(rec);
    return true;
}

void EntityGroupManager::clear() {
    m_groups.clear();
    m_factors.clear();
    m_entity_groups.clear();
    m_next_group_id = 1U;
    m_next_factor_id = 1U;
}

std::size_t EntityGroupManager::getGroupCount() const {
    return m_groups.size();
}

std::size_t EntityGroupManager::getTotalEntityCount() const {
    return m_entity_groups.size();
}

// ========== Session-Preserving Logical JSON Serialization ==========

std::string EntityGroupManager::exportGroupsToJson(IElementCoordinateResolver const & provider) const {
    SerializedEntityGroupsDocument doc;
    EntityRegistry const * registry = provider.entityRegistry();
    if (registry == nullptr) {
        return rfl::json::write(doc);
    }

    std::vector<ConditionFactorId> sorted_fids = getAllConditionFactorIds();
    std::ranges::sort(sorted_fids);
    doc.condition_factors.reserve(sorted_fids.size());
    for (ConditionFactorId const fid: sorted_fids) {
        ConditionFactorRecord const & frec = m_factors.at(fid);
        std::vector<std::uint64_t> level_export_ids;
        level_export_ids.reserve(frec.level_group_ids.size());
        for (GroupId const lgid: frec.level_group_ids) {
            level_export_ids.push_back(lgid.id);
        }
        doc.condition_factors.push_back(SerializedConditionFactorEntry{
                .export_id = fid.id,
                .name = frec.name,
                .description = frec.description,
                .level_group_export_ids = std::move(level_export_ids)});
    }

    std::vector<GroupId> sorted_gids = getAllGroupIds();
    std::ranges::sort(sorted_gids);
    doc.groups.reserve(sorted_gids.size());
    for (GroupId const gid: sorted_gids) {
        GroupRecord const & grec = m_groups.at(gid);
        SerializedGroupEntry g_entry{
                .export_id = gid.id,
                .name = grec.name,
                .description = grec.description,
                .role = grec.role,
                .factor_export_id = grec.factor_id.id,
                .cohort_data_type = grec.cohort_data_type,
                .members = {}};

        std::vector<EntityId> sorted_members(grec.entities.begin(), grec.entities.end());
        std::ranges::sort(sorted_members);

        g_entry.members.reserve(sorted_members.size());
        for (EntityId const eid: sorted_members) {
            auto const rec = registry->getHistorical(eid);
            if (!rec.has_value() || !rec->is_alive || rec->current_owner_key_id == 0U) {
                continue;
            }

            std::int64_t time_val = 0;
            std::int32_t local_idx = 0;
            if (rec->kind == EntityKind::TimeEntity) {
                if (!rec->time_entity_frame.has_value()) {
                    continue;
                }
                time_val = rec->time_entity_frame->getValue();
            } else if (isDiscreteElementEntityKind(rec->kind)) {
                if (!rec->owner_container_id.isValid()) {
                    continue;
                }
                auto const coord = provider.describeLiveElement(rec->owner_container_id, eid);
                if (!coord.has_value()) {
                    continue;
                }
                time_val = coord->storage_frame_index.getValue();
                local_idx = coord->local_index;
            }

            g_entry.members.push_back(SerializedMemberEntry{
                    .owner_key = registry->keyName(rec->current_owner_key_id),
                    .kind = std::string(entityKindToString(rec->kind)),
                    .time_value = time_val,
                    .local_index = local_idx});
        }

        doc.groups.push_back(std::move(g_entry));
    }

    return rfl::json::write(doc);
}

GroupImportResult EntityGroupManager::importGroupsFromJson(
        IElementCoordinateResolver const & provider,
        std::string_view json,
        bool clear_existing) {
    EntityRegistry * registry = provider.mutableEntityRegistry();
    if (registry == nullptr) {
        return GroupImportResult{
                .success = false,
                .error_message = "EntityGroupManager::importGroupsFromJson requires a mutable EntityRegistry"};
    }
    return importGroupsFromJson(*registry, provider, json, clear_existing);
}

GroupImportResult EntityGroupManager::importGroupsFromJson(
        EntityRegistry & registry,
        IElementCoordinateResolver const & provider,
        std::string_view json,
        bool clear_existing) {
    auto parsed = rfl::json::read<SerializedEntityGroupsDocument, rfl::DefaultIfMissing>(
            std::string(json));
    if (!parsed) {
        return GroupImportResult{
                .success = false,
                .error_message = parsed.error().what()};
    }

    SerializedEntityGroupsDocument const & doc = parsed.value();
    if (doc.schema_version != 1) {
        return GroupImportResult{
                .success = false,
                .error_message = "Unsupported EntityGroupManager schema_version: " +
                                 std::to_string(doc.schema_version)};
    }

    if (clear_existing) {
        clear();
    }

    GroupImportResult report;
    report.success = true;

    std::unordered_map<std::uint64_t, ConditionFactorId> factor_id_map;
    factor_id_map.reserve(doc.condition_factors.size());
    for (SerializedConditionFactorEntry const & f_entry: doc.condition_factors) {
        ConditionFactorId const new_fid = createConditionFactor(f_entry.name, f_entry.description);
        if (f_entry.export_id != 0U) {
            factor_id_map.emplace(f_entry.export_id, new_fid);
        }
        ++report.factors_imported;
    }

    std::unordered_map<std::uint64_t, GroupId> group_id_map;
    group_id_map.reserve(doc.groups.size());
    for (SerializedGroupEntry const & g_entry: doc.groups) {
        GroupId new_gid{0};
        if (g_entry.role == GroupRole::ConditionLevel && g_entry.factor_export_id != 0U) {
            if (auto const f_it = factor_id_map.find(g_entry.factor_export_id);
                f_it != factor_id_map.end()) {
                new_gid = createFactorLevelGroup(f_it->second, g_entry.name, g_entry.description);
            }
        } else if (g_entry.role == GroupRole::ContainerCohort) {
            new_gid = createContainerCohort(
                    g_entry.name, g_entry.cohort_data_type, g_entry.description);
        }

        if (!new_gid.isValid()) {
            new_gid = createGroup(g_entry.name, g_entry.description);
        }
        if (g_entry.export_id != 0U) {
            group_id_map.emplace(g_entry.export_id, new_gid);
        }
        ++report.groups_imported;

        std::vector<EntityId> resolved_ids;
        resolved_ids.reserve(g_entry.members.size());
        for (SerializedMemberEntry const & m: g_entry.members) {
            auto const kind_opt = entityKindFromString(m.kind);
            if (!kind_opt.has_value() || m.owner_key.empty()) {
                ++report.members_unresolved;
                continue;
            }
            EntityKind const kind = *kind_opt;
            EntityId resolved{0};
            if (kind == EntityKind::ContainerEntity) {
                resolved = registry.findContainerByKey(m.owner_key);
            } else if (kind == EntityKind::TimeFrameEntity) {
                resolved = registry.findTimeFrameByKey(m.owner_key);
            } else if (kind == EntityKind::TimeEntity) {
                EntityId const clock_id = registry.findTimeFrameByKey(m.owner_key);
                if (clock_id.isValid()) {
                    resolved = registry.ensureTimeEntityId(
                            clock_id,
                            TimeFrameIndex{m.time_value});
                } else {
                    resolved = registry.findTimeEntityId(
                            m.owner_key,
                            TimeFrameIndex{m.time_value});
                }
            } else {
                EntityId const container_id = registry.findContainerByKey(m.owner_key);
                if (container_id.isValid()) {
                    resolved = provider.findLiveElementByCoord(
                            container_id,
                            kind,
                            TimeFrameIndex{m.time_value},
                            m.local_index);
                }
            }

            if (resolved.isValid()) {
                resolved_ids.push_back(resolved);
                ++report.members_resolved;
            } else {
                ++report.members_unresolved;
            }
        }

        if (!resolved_ids.empty()) {
            (void) _addEntitiesSpan(new_gid, resolved_ids);
        }
    }

    // Preserve exact ConditionFactor level ordering when level_group_export_ids was specified
    for (SerializedConditionFactorEntry const & f_entry: doc.condition_factors) {
        auto const f_it = factor_id_map.find(f_entry.export_id);
        if (f_it == factor_id_map.end() || f_entry.level_group_export_ids.empty()) {
            continue;
        }
        ConditionFactorRecord & frec = m_factors.at(f_it->second);
        std::vector<GroupId> ordered;
        ordered.reserve(frec.level_group_ids.size());
        for (std::uint64_t const exp_gid: f_entry.level_group_export_ids) {
            if (auto const g_it = group_id_map.find(exp_gid); g_it != group_id_map.end()) {
                if (std::ranges::find(frec.level_group_ids, g_it->second) !=
                            frec.level_group_ids.end() &&
                    std::ranges::find(ordered, g_it->second) == ordered.end()) {
                    ordered.push_back(g_it->second);
                }
            }
        }
        for (GroupId const gid: frec.level_group_ids) {
            if (std::ranges::find(ordered, gid) == ordered.end()) {
                ordered.push_back(gid);
            }
        }
        frec.level_group_ids = std::move(ordered);
    }

    return report;
}
