/**
 * @file TimeEntityGroupQueries.cpp
 * @brief Implementation of stateless `TimeEntity` registration, lookup, and cross-clock group queries.
 */
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"

#include "DataManager.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "IPayloadProvider.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>

namespace Neuralyzer::Entity {

EntityId ensureTimeEntityId(
        EntityRegistry & registry,
        EntityId clock_id,
        TimeFrameIndex index) {
    if (!clock_id.isValid()) {
        return EntityId{0};
    }
    return registry.ensureId(clock_id, EntityKind::TimeEntity, index, /*local_index=*/0);
}

EntityId ensureTimeEntityId(
        EntityRegistry & registry,
        TimeKey const & time_key,
        TimeFrameIndex index) {
    EntityId const clock_id = registry.findTimeFrameByKey(time_key.str());
    if (clock_id.isValid()) {
        return registry.ensureId(clock_id, EntityKind::TimeEntity, index, /*local_index=*/0);
    }
    return registry.ensureId(time_key.str(), EntityKind::TimeEntity, index, /*local_index=*/0);
}

EntityId ensureTimeEntityId(
        DataManager & dm,
        TimeKey const & time_key,
        TimeFrameIndex index) {
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return EntityId{0};
    }
    EntityId const clock_id = dm.resolveTimeKey(time_key);
    if (clock_id.isValid()) {
        return reg->ensureId(clock_id, EntityKind::TimeEntity, index, /*local_index=*/0);
    }
    return reg->ensureId(time_key.str(), EntityKind::TimeEntity, index, /*local_index=*/0);
}

std::vector<EntityId> ensureTimeEntityIds(
        EntityRegistry & registry,
        EntityId clock_id,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    std::vector<EntityId> ids;
    auto const count = end.getValue() - start.getValue() + 1;
    if (count <= 0 || !clock_id.isValid()) {
        return ids;
    }
    ids.resize(static_cast<std::size_t>(count));
    registry.ensureSequentialIds(clock_id, EntityKind::TimeEntity, start, ids);
    return ids;
}

std::vector<EntityId> ensureTimeEntityIds(
        EntityRegistry & registry,
        TimeKey const & time_key,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    std::vector<EntityId> ids;
    auto const count = end.getValue() - start.getValue() + 1;
    if (count <= 0) {
        return ids;
    }
    ids.resize(static_cast<std::size_t>(count));
    EntityId const clock_id = registry.findTimeFrameByKey(time_key.str());
    if (clock_id.isValid()) {
        registry.ensureSequentialIds(clock_id, EntityKind::TimeEntity, start, ids);
        return ids;
    }
    registry.ensureSequentialIds(time_key.str(), EntityKind::TimeEntity, start, ids);
    return ids;
}

std::vector<EntityId> ensureTimeEntityIds(
        DataManager & dm,
        TimeKey const & time_key,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    std::vector<EntityId> ids;
    EntityRegistry * reg = dm.getEntityRegistry();
    auto const count = end.getValue() - start.getValue() + 1;
    if (reg == nullptr || count <= 0) {
        return ids;
    }
    ids.resize(static_cast<std::size_t>(count));
    EntityId const clock_id = dm.resolveTimeKey(time_key);
    if (clock_id.isValid()) {
        reg->ensureSequentialIds(clock_id, EntityKind::TimeEntity, start, ids);
        return ids;
    }
    reg->ensureSequentialIds(time_key.str(), EntityKind::TimeEntity, start, ids);
    return ids;
}

std::optional<std::pair<TimeKey, TimeFrameIndex>>
resolveTimeEntity(EntityRegistry const & registry, EntityId id) {
    if (!registry.isAlive(id)) {
        return std::nullopt;
    }
    auto const desc = registry.get(id);
    if (!desc.has_value() || desc->kind != EntityKind::TimeEntity) {
        return std::nullopt;
    }
    return std::make_pair(TimeKey(desc->data_key), TimeFrameIndex(desc->time_value));
}

std::optional<std::pair<TimeKey, TimeFrameIndex>>
resolveTimeEntity(DataManager const & dm, EntityId id) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return std::nullopt;
    }
    return resolveTimeEntity(*reg, id);
}

std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        GroupId group_id,
        EntityId target_clock_id) {
    std::vector<TimeFrameIndex> result;
    if (!target_clock_id.isValid()) {
        return result;
    }

    auto const entities = groups.getEntitiesInGroup(group_id);
    result.reserve(entities.size());
    for (EntityId const entity_id: entities) {
        auto const slot_opt = registry.getSlot(entity_id);
        if (!slot_opt.has_value() || !slot_opt->isAlive() ||
            slot_opt->kind != EntityKind::TimeEntity) {
            continue;
        }
        if (registry.ownerContainer(entity_id) == target_clock_id) {
            result.emplace_back(slot_opt->time_value);
        }
    }
    return result;
}

std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        GroupId group_id,
        TimeKey const & time_key) {
    EntityId const target_clock_id = registry.findTimeFrameByKey(time_key.str());
    std::vector<TimeFrameIndex> result;
    auto const entities = groups.getEntitiesInGroup(group_id);
    result.reserve(entities.size());

    for (EntityId const entity_id: entities) {
        auto const slot_opt = registry.getSlot(entity_id);
        if (!slot_opt.has_value() || !slot_opt->isAlive() ||
            slot_opt->kind != EntityKind::TimeEntity) {
            continue;
        }
        if (target_clock_id.isValid()) {
            if (registry.ownerContainer(entity_id) != target_clock_id) {
                continue;
            }
        } else {
            auto const desc = registry.get(entity_id);
            if (!desc.has_value() || desc->data_key != time_key.str()) {
                continue;
            }
        }
        result.emplace_back(slot_opt->time_value);
    }
    return result;
}

std::vector<TimeFrameIndex> getTimeIndicesInGroup(
        DataManager const & dm,
        GroupId group_id,
        TimeKey const & time_key) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    EntityGroupManager const * groups = dm.getEntityGroupManager();
    if (reg == nullptr || groups == nullptr) {
        return {};
    }
    EntityId const target_clock_id = dm.resolveTimeKey(time_key);
    if (target_clock_id.isValid()) {
        return getTimeIndicesInGroup(*reg, *groups, group_id, target_clock_id);
    }
    return getTimeIndicesInGroup(*reg, *groups, group_id, time_key);
}

std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        IPayloadProvider const & payloads,
        GroupId group_id,
        EntityId target_clock_id) {
    std::vector<TimeFrameIndex> result;
    if (!target_clock_id.isValid()) {
        return result;
    }
    auto const target_tf_ptr = payloads.getClock(target_clock_id);
    if (!target_tf_ptr) {
        return result;
    }
    auto const * target_tf = target_tf_ptr.get();
    std::string const target_name = registry.containerName(target_clock_id);

    auto const entities = groups.getEntitiesInGroup(group_id);
    result.reserve(entities.size());

    for (EntityId const entity_id: entities) {
        auto const slot_opt = registry.getSlot(entity_id);
        if (!slot_opt.has_value() || !slot_opt->isAlive() ||
            slot_opt->kind != EntityKind::TimeEntity) {
            continue;
        }

        TimeFrameIndex const source_idx(slot_opt->time_value);
        EntityId source_clock_id = registry.ownerContainer(entity_id);
        if (!source_clock_id.isValid()) {
            auto const desc = registry.get(entity_id);
            if (!desc.has_value()) {
                continue;
            }
            if (!target_name.empty() && desc->data_key == target_name) {
                result.push_back(source_idx);
                continue;
            }
            source_clock_id = registry.findTimeFrameByKey(desc->data_key);
        }

        if (!source_clock_id.isValid()) {
            continue;
        }
        if (source_clock_id == target_clock_id) {
            result.push_back(source_idx);
            continue;
        }
        auto const source_tf_ptr = payloads.getClock(source_clock_id);
        if (!source_tf_ptr) {
            continue;
        }
        result.push_back(convert_time_index(source_idx, source_tf_ptr.get(), target_tf));
    }
    return result;
}

std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        EntityRegistry const & registry,
        EntityGroupManager const & groups,
        IPayloadProvider const & payloads,
        GroupId group_id,
        TimeKey const & target_key) {
    EntityId const target_clock_id = registry.findTimeFrameByKey(target_key.str());
    return getTimeIndicesInGroupConverted(registry, groups, payloads, group_id, target_clock_id);
}

std::vector<TimeFrameIndex> getTimeIndicesInGroupConverted(
        DataManager const & dm,
        GroupId group_id,
        TimeKey const & target_key) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    EntityGroupManager const * groups = dm.getEntityGroupManager();
    if (reg == nullptr || groups == nullptr) {
        return {};
    }
    EntityId const target_clock_id = dm.resolveTimeKey(target_key);
    return getTimeIndicesInGroupConverted(*reg, *groups, dm, group_id, target_clock_id);
}

}// namespace Neuralyzer::Entity
