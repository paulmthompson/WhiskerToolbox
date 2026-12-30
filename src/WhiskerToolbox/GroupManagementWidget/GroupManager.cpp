#include "GroupManager.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager/DataManager.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"

#include <rfl/json.hpp>

#include <QDebug>
#include <QMetaObject>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
[[nodiscard]] constexpr GroupId toEntityGroupId(int group_id) noexcept {
    return group_id > 0 ? GroupId{static_cast<std::uint64_t>(group_id)} : GroupId{0};
}

[[nodiscard]] constexpr bool isDeletableDiscreteType(DM_DataType data_type) noexcept {
    switch (data_type) {
        case DM_DataType::Points:
        case DM_DataType::Line:
        case DM_DataType::Mask:
        case DM_DataType::DigitalEvent:
        case DM_DataType::DigitalInterval:
            return true;
        default:
            return false;
    }
}
}// namespace

QVector<QColor> const GroupManager::DEFAULT_COLORS = {
        QColor(31, 119, 180), // Blue
        QColor(255, 127, 14), // Orange
        QColor(44, 160, 44),  // Green
        QColor(214, 39, 40),  // Red
        QColor(148, 103, 189),// Purple
        QColor(140, 86, 75),  // Brown
        QColor(227, 119, 194),// Pink
        QColor(127, 127, 127),// Gray
        QColor(188, 189, 34), // Olive
        QColor(23, 190, 207)  // Cyan
};

GroupManager::GroupManager(std::shared_ptr<DataManager> data_manager, QObject * parent)
    : QObject(parent),
      m_entity_group_manager(
              data_manager && data_manager->getEntityRegistry()
                      ? &data_manager->getEntityRegistry()->groupManager()
                      : nullptr),
      m_data_manager(std::move(data_manager)),
      m_next_group_id(1) {
    // Assert that we have valid managers
    Q_ASSERT(m_data_manager != nullptr);
    Q_ASSERT(m_entity_group_manager != nullptr);

    // Initialize known groups set and live member counts
    auto ids = m_entity_group_manager->getAllGroupIds();
    for (auto gid: ids) {
        int const group_id = static_cast<int>(gid.id);
        m_known_group_ids.insert(group_id);
        m_last_known_member_counts[group_id] = getGroupMemberCount(group_id);
    }

    // Subscribe to bulk group change notifications
    m_groupObserverId = m_entity_group_manager->getGroupObservers().addObserver([this]() {
        // Ensure we update on the UI thread
        QMetaObject::invokeMethod(this, [this]() {
            // Detect newly created groups and emit groupCreated for them
            auto current_ids = m_entity_group_manager->getAllGroupIds();
            QSet<int> current_set;
            for (auto gid : current_ids) current_set.insert(static_cast<int>(gid.id));

            // New groups = current - known
            for (int gid : current_set) {
                if (!m_known_group_ids.contains(gid)) {
                    // Assign a default color for new groups only; don't touch existing colors
                    // Use the number of colors already assigned to select a palette entry
                    int const color_index = static_cast<int>(m_group_colors.size()) % DEFAULT_COLORS.size();
                    m_group_colors[gid] = DEFAULT_COLORS[color_index];
                    m_group_visibility[gid] = true;
                    m_last_known_member_counts[gid] = getGroupMemberCount(gid);
                    emit groupCreated(gid);
                }
            }
            // Removed groups = known - current
            for (int gid : std::as_const(m_known_group_ids)) {
                if (!current_set.contains(gid)) {
                    m_group_colors.remove(gid);
                    m_group_visibility.remove(gid);
                    m_last_known_member_counts.remove(gid);
                    emit groupRemoved(gid);
                }
            }
            // Update known set after emitting create/remove
            m_known_group_ids = current_set; }, Qt::QueuedConnection);
    });

    // Subscribe to EntityRegistry catalog notifications so container deletions/revisions
    // refresh live group member counts automatically.
    if (auto * reg = m_data_manager->getEntityRegistry()) {
        m_catalogObserverId = reg->catalogObservers().addObserver([this]() {
            QMetaObject::invokeMethod(
                    this, [this]() { refreshLiveGroupCounts(); }, Qt::AutoConnection);
        });
    }
}

GroupManager::~GroupManager() {
    if (m_catalogObserverId != 0) {
        if (auto * reg = m_data_manager ? m_data_manager->getEntityRegistry() : nullptr) {
            reg->catalogObservers().removeObserver(m_catalogObserverId);
        }
        m_catalogObserverId = 0;
    }
    if (m_groupObserverId != 0) {
        m_entity_group_manager->getGroupObservers().removeObserver(m_groupObserverId);
        m_groupObserverId = 0;
    }
}

void GroupManager::refreshLiveGroupCounts() {
    auto const group_ids = m_entity_group_manager->getAllGroupIds();
    for (GroupId const entity_gid: group_ids) {
        int const gid = static_cast<int>(entity_gid.id);
        int const live_count = getGroupMemberCount(gid);
        auto const it = m_last_known_member_counts.constFind(gid);
        if (it == m_last_known_member_counts.constEnd() || it.value() != live_count) {
            m_last_known_member_counts[gid] = live_count;
            emit groupModified(gid);
        }
    }
}

int GroupManager::createGroup(QString const & name) {
    QColor const color = getNextDefaultColor();
    return createGroup(name, color);
}

int GroupManager::createGroup(QString const & name, QColor const & color) {

    GroupId const entity_group_id = m_entity_group_manager->createGroup(name.toStdString());

    auto const group_id = static_cast<int>(entity_group_id.id);
    m_group_colors[group_id] = color;
    m_group_visibility[group_id] = true;// Groups are visible by default
    m_last_known_member_counts[group_id] = 0;
    // Track as known to avoid duplicate create on next observer notification
    m_known_group_ids.insert(group_id);

    qDebug() << "GroupManager: Created group" << group_id << "with name" << name;

    emit groupCreated(group_id);
    return group_id;
}

bool GroupManager::removeGroup(int group_id) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->deleteGroup(entity_group_id)) {
        return false;
    }

    m_group_colors.remove(group_id);
    m_group_visibility.remove(group_id);
    m_last_known_member_counts.remove(group_id);
    m_known_group_ids.remove(group_id);

    qDebug() << "GroupManager: Removed group" << group_id;

    emit groupRemoved(group_id);
    return true;
}

std::optional<GroupManager::Group> GroupManager::getGroup(int group_id) const {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    auto descriptor = m_entity_group_manager->getGroupDescriptor(entity_group_id);
    if (!descriptor.has_value()) {
        return std::nullopt;
    }

    Group group(group_id,
                QString::fromStdString(descriptor->name),
                m_group_colors.value(group_id, QColor(128, 128, 128)),
                m_group_visibility.value(group_id, true));

    return group;
}

bool GroupManager::setGroupName(int group_id, QString const & name) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    // Get current descriptor to preserve description
    auto descriptor = m_entity_group_manager->getGroupDescriptor(entity_group_id);
    if (!descriptor.has_value()) {
        return false;
    }

    // Avoid redundant updates/signals if the name is unchanged
    if (QString::fromStdString(descriptor->name) == name) {
        return true;
    }

    if (!m_entity_group_manager->updateGroup(entity_group_id, name.toStdString(), descriptor->description)) {
        return false;
    }

    qDebug() << "GroupManager: Updated group" << group_id << "name to" << name;

    emit groupModified(group_id);
    return true;
}

bool GroupManager::setGroupColor(int group_id, QColor const & color) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->hasGroup(entity_group_id)) {
        return false;
    }

    m_group_colors[group_id] = color;

    qDebug() << "GroupManager: Updated group" << group_id << "color";

    emit groupModified(group_id);
    return true;
}

bool GroupManager::setGroupVisibility(int group_id, bool visible) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->hasGroup(entity_group_id)) {
        return false;
    }

    m_group_visibility[group_id] = visible;

    qDebug() << "GroupManager: Updated group" << group_id << "visibility to" << visible;

    emit groupModified(group_id);
    return true;
}

QMap<int, GroupManager::Group> GroupManager::getGroups() const {
    QMap<int, Group> result;

    auto group_ids = m_entity_group_manager->getAllGroupIds();
    for (GroupId const entity_group_id: group_ids) {
        auto descriptor = m_entity_group_manager->getGroupDescriptor(entity_group_id);
        if (descriptor.has_value()) {
            auto group_id = static_cast<int>(entity_group_id.id);
            Group const group(group_id,
                              QString::fromStdString(descriptor->name),
                              m_group_colors.value(group_id, QColor(128, 128, 128)),
                              m_group_visibility.value(group_id, true));
            result[group_id] = group;
        }
    }

    return result;
}

// ===== EntityId-based API =====
bool GroupManager::assignEntitiesToGroup(int group_id, std::unordered_set<EntityId> const & entity_ids) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->hasGroup(entity_group_id)) {
        return false;
    }

    std::vector<EntityId> const entity_vector(entity_ids.begin(), entity_ids.end());

    std::size_t const added_count = m_entity_group_manager->addEntitiesToGroup(entity_group_id, entity_vector);

    qDebug() << "GroupManager: Assigned" << added_count << "entities to group" << group_id;
    if (added_count > 0) {
        m_last_known_member_counts[group_id] = getGroupMemberCount(group_id);
        emit groupModified(group_id);
    }

    return added_count > 0;
}

bool GroupManager::removeEntitiesFromGroup(int group_id, std::unordered_set<EntityId> const & entity_ids) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->hasGroup(entity_group_id)) {
        return false;
    }

    std::vector<EntityId> const entity_vector(entity_ids.begin(), entity_ids.end());

    std::size_t const removed_count = m_entity_group_manager->removeEntitiesFromGroup(entity_group_id, entity_vector);

    if (removed_count > 0) {
        qDebug() << "GroupManager: Removed" << removed_count << "entities from group" << group_id;
        m_last_known_member_counts[group_id] = getGroupMemberCount(group_id);
        emit groupModified(group_id);
    }

    return removed_count > 0;
}

void GroupManager::ungroupEntities(std::unordered_set<EntityId> const & entity_ids) {
    std::unordered_set<int> affected_groups;

    // For each entity, find which groups it belongs to and remove it
    for (EntityId const entity_id: entity_ids) {
        auto group_ids = m_entity_group_manager->getGroupsContainingEntity(entity_id);
        for (GroupId const entity_group_id: group_ids) {
            auto const group_id = static_cast<int>(entity_group_id.id);
            affected_groups.insert(group_id);

            std::vector<EntityId> const single_entity = {entity_id};
            m_entity_group_manager->removeEntitiesFromGroup(entity_group_id, single_entity);
        }
    }

    if (!affected_groups.empty()) {
        qDebug() << "GroupManager: Ungrouped" << entity_ids.size() << "entities from" << affected_groups.size() << "groups";
        for (int const gid: affected_groups) {
            m_last_known_member_counts[gid] = getGroupMemberCount(gid);
            emit groupModified(gid);
        }
    }
}

int GroupManager::getEntityGroup(EntityId id) const {
    auto group_ids = m_entity_group_manager->getGroupsContainingEntity(id);

    // Return the first group (assuming entities belong to at most one group for now)
    if (!group_ids.empty()) {
        return static_cast<int>(group_ids[0].id);
    }

    return -1;// Not in any group
}

QColor GroupManager::getEntityColor(EntityId id, QColor const & default_color) const {
    int const group_id = getEntityGroup(id);
    if (group_id == -1) {
        return default_color;
    }

    return m_group_colors.value(group_id, default_color);
}

bool GroupManager::isEntityGroupVisible(EntityId id) const {
    int const group_id = getEntityGroup(id);
    if (group_id == -1) {
        return true;// Entities not in a group are always visible
    }

    return m_group_visibility.value(group_id, true);
}

int GroupManager::getGroupMemberCount(int group_id) const {
    GroupId const entity_group_id = toEntityGroupId(group_id);
    auto const entities = m_entity_group_manager->getEntitiesInGroup(entity_group_id);
    if (entities.empty()) {
        return 0;
    }

    auto const * reg = m_data_manager ? m_data_manager->getEntityRegistry() : nullptr;
    if (!reg) {
        return static_cast<int>(entities.size());
    }

    int live_count = 0;
    for (EntityId const eid: entities) {
        auto const hist = reg->getHistorical(eid);
        if (hist.has_value() && !hist->is_alive) {
            continue;
        }
        ++live_count;
    }
    return live_count;
}

void GroupManager::clearAllGroups() {
    qDebug() << "GroupManager: Clearing all groups";

    // Clear EntityGroupManager
    m_entity_group_manager->clear();

    // Clear our color, visibility, and count mappings
    m_group_colors.clear();
    m_group_visibility.clear();
    m_last_known_member_counts.clear();
    m_known_group_ids.clear();

    m_next_group_id = 1;

    // Note: We don't emit specific signals here since everything is being cleared
}

uint64_t GroupManager::generation() const {
    return m_entity_group_manager->generation();
}

QColor GroupManager::getNextDefaultColor() const {
    if (DEFAULT_COLORS.isEmpty()) {
        return {128, 128, 128};// Fallback gray
    }

    // Cycle through the default colors based on current group count
    auto group_ids = m_entity_group_manager->getAllGroupIds();
    auto color_index = static_cast<int>(group_ids.size()) % DEFAULT_COLORS.size();
    return DEFAULT_COLORS[color_index];
}

// ===== Common Group Operations for Context Menus =====

int GroupManager::createGroupWithEntities(std::unordered_set<EntityId> const & entity_ids) {
    if (entity_ids.empty()) {
        return -1;
    }

    QString group_name = QString("Group %1").arg(m_entity_group_manager->getAllGroupIds().size() + 1);
    int group_id = createGroup(group_name);

    if (group_id != -1) {
        assignEntitiesToGroup(group_id, entity_ids);
    }

    return group_id;
}

std::vector<std::pair<int, QString>> GroupManager::getGroupsForContextMenu() const {
    std::vector<std::pair<int, QString>> result;

    auto groups = getGroups();
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        result.emplace_back(it.key(), it.value().name);
    }

    return result;
}

bool GroupManager::mergeGroups(int target_group_id, std::vector<int> const & source_group_ids) {
    // Validate target group exists
    GroupId const target_entity_group_id = toEntityGroupId(target_group_id);
    if (!m_entity_group_manager->hasGroup(target_entity_group_id)) {
        qDebug() << "GroupManager: Target group" << target_group_id << "does not exist";
        return false;
    }

    // Validate source groups exist and are different from target
    for (int source_group_id: source_group_ids) {
        if (source_group_id == target_group_id) {
            qDebug() << "GroupManager: Cannot merge group into itself:" << source_group_id;
            return false;
        }

        GroupId const source_entity_group_id = toEntityGroupId(source_group_id);
        if (!m_entity_group_manager->hasGroup(source_entity_group_id)) {
            qDebug() << "GroupManager: Source group" << source_group_id << "does not exist";
            return false;
        }
    }

    // Collect all entities from source groups
    std::unordered_set<EntityId> entities_to_merge;
    for (int source_group_id: source_group_ids) {
        GroupId const source_entity_group_id = toEntityGroupId(source_group_id);
        auto entities_in_group = m_entity_group_manager->getEntitiesInGroup(source_entity_group_id);

        for (EntityId entity_id: entities_in_group) {
            entities_to_merge.insert(entity_id);
        }
    }

    // Move all entities to target group
    if (!entities_to_merge.empty()) {
        std::vector<EntityId> entities_vector(entities_to_merge.begin(), entities_to_merge.end());
        m_entity_group_manager->addEntitiesToGroup(target_entity_group_id, entities_vector);
    }

    // Remove source groups
    for (int source_group_id: source_group_ids) {
        GroupId const source_entity_group_id = toEntityGroupId(source_group_id);

        // Remove all entities from source group first
        auto entities_in_group = m_entity_group_manager->getEntitiesInGroup(source_entity_group_id);
        if (!entities_in_group.empty()) {
            std::vector<EntityId> entities_vector(entities_in_group.begin(), entities_in_group.end());
            m_entity_group_manager->removeEntitiesFromGroup(source_entity_group_id, entities_vector);
        }

        // Delete the source group
        static_cast<void>(m_entity_group_manager->deleteGroup(source_entity_group_id));

        // Clean up our mappings
        m_group_colors.remove(source_group_id);
        m_group_visibility.remove(source_group_id);
        m_last_known_member_counts.remove(source_group_id);
        m_known_group_ids.remove(source_group_id);

        qDebug() << "GroupManager: Removed source group" << source_group_id;
        emit groupRemoved(source_group_id);
    }

    qDebug() << "GroupManager: Merged" << source_group_ids.size() << "groups into group" << target_group_id;
    m_last_known_member_counts[target_group_id] = getGroupMemberCount(target_group_id);
    emit groupModified(target_group_id);

    return true;
}

bool GroupManager::deleteGroupAndEntities(int group_id) {
    GroupId const entity_group_id = toEntityGroupId(group_id);

    if (!m_entity_group_manager->hasGroup(entity_group_id)) {
        return false;
    }

    // Get all entities in the group
    auto const entities = m_entity_group_manager->getEntitiesInGroup(entity_group_id);
    if (entities.empty()) {
        // No entities to delete, just remove the group
        return removeGroup(group_id);
    }

    qDebug() << "GroupManager: Deleting group" << group_id << "with" << entities.size() << "entities";

    if (auto const * reg = m_data_manager ? m_data_manager->getEntityRegistry() : nullptr) {
        std::map<std::string, std::vector<std::uint64_t>> ids_by_key;
        for (EntityId const eid: entities) {
            if (!eid.isValid()) {
                continue;
            }
            auto const hist = reg->getHistorical(eid);
            if (!hist.has_value() || !hist->is_alive) {
                continue;
            }
            auto const meta = reg->containerMeta(eid);
            if (!meta.has_value() || !isDeletableDiscreteType(meta->data_type)) {
                continue;
            }
            std::string const key = reg->containerName(eid);
            if (key.empty()) {
                continue;
            }
            ids_by_key[key].push_back(eid.id);
        }

        if (!ids_by_key.empty()) {
            commands::register_core_commands();

            commands::CommandSequenceDescriptor seq;
            seq.name = "DeleteGroupEntities";
            seq.commands.reserve(ids_by_key.size());

            for (auto & [key, raw_ids]: ids_by_key) {
                std::ranges::sort(raw_ids);
                auto const dup = std::ranges::unique(raw_ids);
                raw_ids.erase(dup.begin(), dup.end());

                commands::DeleteByEntityIdsParams params;
                params.data_key = key;
                params.entity_ids = std::move(raw_ids);

                auto const json_str = rfl::json::write(params);
                auto parsed = rfl::json::read<rfl::Generic>(json_str);
                if (!parsed) {
                    continue;
                }

                commands::CommandDescriptor desc;
                desc.command_name = "DeleteByEntityIds";
                desc.parameters = std::move(*parsed);
                seq.commands.push_back(std::move(desc));
            }

            if (!seq.commands.empty()) {
                if (m_command_dispatcher != nullptr) {
                    static_cast<void>(m_command_dispatcher->dispatchSequence(seq));
                } else {
                    commands::CommandContext ctx;
                    ctx.data_manager = m_data_manager;
                    static_cast<void>(commands::executeSequence(seq, ctx));
                }
            }
        }
    }

    // Remove the group (this will also remove all entity-group associations)
    bool const group_removed = removeGroup(group_id);

    if (group_removed) {
        qDebug() << "GroupManager: Successfully deleted group" << group_id << "and all its entities";
    }

    return group_removed;
}
