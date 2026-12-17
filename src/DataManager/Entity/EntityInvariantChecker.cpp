/**
 * @file EntityInvariantChecker.cpp
 * @brief Implementation of DataManager <-> EntityRegistry synchronization invariant checks
 */
#include "Entity/EntityInvariantChecker.hpp"

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace Neuralyzer::Entity {

namespace {

struct ObservedElement {
    EntityId id{0};
    EntityKind expected_kind{};
    TimeFrameIndex time{0};
    int expected_local_index{0};
    std::size_t flat_index{0};
};

void recordViolation(EntityInvariantReport & report, std::string message) {
    report.violations.push_back(std::move(message));
}

void auditCommonElementInvariants(
        std::string const & key,
        ObservedElement const & elem,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        std::unordered_set<EntityId> & container_seen_ids,
        EntityInvariantReport & report) {
    ++report.live_elements_checked;

    if (options.check_registered_nonzero) {
        if (elem.id == EntityId{0}) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << ", t=" << elem.time.getValue() << "] stores sentinel EntityId{0}";
            recordViolation(report, oss.str());
            return;
        }
    }

    if (elem.id == EntityId{0}) {
        return;
    }

    if (options.check_unique_single_owner) {
        if (!container_seen_ids.insert(elem.id).second) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << ", t=" << elem.time.getValue() << "] contains duplicate EntityId "
                << elem.id.id;
            recordViolation(report, oss.str());
        } else {
            auto const [it, inserted] = global_owner_by_id.emplace(elem.id, key);
            if (!inserted && it->second != key) {
                std::ostringstream oss;
                oss << "EntityId " << elem.id.id << " is claimed simultaneously by owning containers '"
                    << it->second << "' and '" << key << "'";
                recordViolation(report, oss.str());
            }
        }
    }

    auto const desc_opt = registry.get(elem.id);
    if (options.check_registered_nonzero && !desc_opt.has_value()) {
        std::ostringstream oss;
        oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
            << "] holds unregistered EntityId " << elem.id.id;
        recordViolation(report, oss.str());
        return;
    }

    if (!desc_opt.has_value()) {
        return;
    }

    if (options.check_registry_liveness_and_owner) {
        if (!registry.isAlive(elem.id)) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds tombstoned EntityId " << elem.id.id << " (isAlive() == false)";
            recordViolation(report, oss.str());
        }
        if (desc_opt->data_key != key) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " whose descriptor data_key='"
                << desc_opt->data_key << "'";
            recordViolation(report, oss.str());
        }
        if (desc_opt->kind != elem.expected_kind) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " with mismatched EntityKind";
            recordViolation(report, oss.str());
        }
        if (desc_opt->time_value != elem.time.getValue()) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " at time=" << elem.time.getValue()
                << " while descriptor time_value=" << desc_opt->time_value;
            recordViolation(report, oss.str());
        }
    }

    if (options.check_local_index_coherence &&
        desc_opt->local_index != elem.expected_local_index) {
        std::ostringstream oss;
        oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
            << ", t=" << elem.time.getValue() << "] holds EntityId " << elem.id.id
            << " at local_index=" << elem.expected_local_index
            << " while descriptor local_index=" << desc_opt->local_index;
        recordViolation(report, oss.str());
    }
}

template<typename RaggedT>
void auditRaggedContainer(
        std::string const & key,
        RaggedT const & container,
        EntityKind expected_kind,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        EntityInvariantReport & report) {
    if (!container.isStorageContiguous() || container.isLazy()) {
        return;
    }

    ++report.owning_containers_checked;
    std::unordered_set<EntityId> container_seen_ids;
    std::unordered_map<std::int64_t, int> per_time_ordinal;

    std::size_t flat_idx = 0;
    for (auto const elem: container.elementsView()) {
        TimeFrameIndex const t = elem.time();
        EntityId const id = elem.id();
        int const local_idx = per_time_ordinal[t.getValue()]++;

        auditCommonElementInvariants(
                key,
                ObservedElement{
                        .id = id,
                        .expected_kind = expected_kind,
                        .time = t,
                        .expected_local_index = local_idx,
                        .flat_index = flat_idx},
                registry,
                options,
                global_owner_by_id,
                container_seen_ids,
                report);

        if (options.check_container_lookup_roundtrip && id != EntityId{0}) {
            if (!container.getDataByEntityId(id).has_value()) {
                std::ostringstream oss;
                oss << "Container '" << key << "' getDataByEntityId(" << id.id
                    << ") returned nullopt for stored element at flat_idx=" << flat_idx;
                recordViolation(report, oss.str());
            }
            auto const looked_up_time = container.getTimeByEntityId(id);
            if (!looked_up_time.has_value() || *looked_up_time != t) {
                std::ostringstream oss;
                oss << "Container '" << key << "' getTimeByEntityId(" << id.id
                    << ") failed to match stored time=" << t.getValue();
                recordViolation(report, oss.str());
            }
        }

        ++flat_idx;
    }
}

void auditEventContainer(
        std::string const & key,
        DigitalEventSeries const & container,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        EntityInvariantReport & report) {
    if (container.isView() || container.isLazy() || container.storesRelativeTimes()) {
        return;
    }

    ++report.owning_containers_checked;
    std::unordered_set<EntityId> container_seen_ids;
    std::unordered_map<std::int64_t, int> per_time_ordinal;

    for (std::size_t i = 0; i < container.size(); ++i) {
        TimeFrameIndex const t = container.getStoredEvent(i);
        EntityId const id = container.getStoredEntityId(i);
        int const local_idx = per_time_ordinal[t.getValue()]++;

        EntityInvariantOptions event_options = options;
        if (!options.check_event_local_index_zero) {
            event_options.check_local_index_coherence = false;
        }

        auditCommonElementInvariants(
                key,
                ObservedElement{
                        .id = id,
                        .expected_kind = EntityKind::EventEntity,
                        .time = t,
                        .expected_local_index = local_idx,
                        .flat_index = i},
                registry,
                event_options,
                global_owner_by_id,
                container_seen_ids,
                report);
    }
}

void auditIntervalContainer(
        std::string const & key,
        DigitalIntervalSeries const & container,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        EntityInvariantReport & report) {
    if (container.isView() || container.isLazy()) {
        return;
    }

    ++report.owning_containers_checked;
    std::unordered_set<EntityId> container_seen_ids;

    for (std::size_t i = 0; i < container.size(); ++i) {
        TimeFrameInterval const iv = container.getStoredInterval(i);
        EntityId const id = container.getStoredEntityId(i);
        std::int64_t const end_val = iv.end.getValue();
        int const v1_expected_end =
                (end_val >= static_cast<std::int64_t>(std::numeric_limits<int>::min()) &&
                 end_val <= static_cast<std::int64_t>(std::numeric_limits<int>::max()))
                        ? static_cast<int>(end_val)
                        : -1;

        auditCommonElementInvariants(
                key,
                ObservedElement{
                        .id = id,
                        .expected_kind = EntityKind::IntervalEntity,
                        .time = iv.start,
                        .expected_local_index = v1_expected_end,
                        .flat_index = i},
                registry,
                options,
                global_owner_by_id,
                container_seen_ids,
                report);

        if (options.check_container_lookup_roundtrip &&
            id != EntityId{0} &&
            container.getTimeFrame() != nullptr) {
            if (!container.getIntervalByEntityId(id).has_value()) {
                std::ostringstream oss;
                oss << "Container '" << key << "' getIntervalByEntityId(" << id.id
                    << ") returned nullopt for stored interval at flat_idx=" << i;
                recordViolation(report, oss.str());
            }
        }
    }
}

}// namespace

EntityInvariantReport validateEntityInvariants(
        DataManager & dm,
        EntityInvariantOptions const & options) {
    EntityInvariantReport report;
    EntityRegistry const * registry = dm.getEntityRegistry();
    if (registry == nullptr) {
        recordViolation(report, "DataManager::getEntityRegistry() returned nullptr");
        return report;
    }

    std::unordered_map<EntityId, std::string> global_owner_by_id;

    for (std::string const & key: dm.getAllKeys()) {
        if (auto const pts = dm.getData<PointData>(key)) {
            auditRaggedContainer(key, *pts, EntityKind::PointEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const lines = dm.getData<LineData>(key)) {
            auditRaggedContainer(key, *lines, EntityKind::LineEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const masks = dm.getData<MaskData>(key)) {
            auditRaggedContainer(key, *masks, EntityKind::MaskEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const events = dm.getData<DigitalEventSeries>(key)) {
            auditEventContainer(key, *events, *registry, options, global_owner_by_id, report);
        } else if (auto const intervals = dm.getData<DigitalIntervalSeries>(key)) {
            auditIntervalContainer(key, *intervals, *registry, options, global_owner_by_id, report);
        }
    }

    for (EntityId const dead_id: options.expected_deleted_ids) {
        if (dead_id == EntityId{0}) {
            continue;
        }
        if (auto const it = global_owner_by_id.find(dead_id); it != global_owner_by_id.end()) {
            std::ostringstream oss;
            oss << "Deleted EntityId " << dead_id.id
                << " is still stored inside owning container '" << it->second << "'";
            recordViolation(report, oss.str());
        }
        if (options.check_registry_liveness_and_owner && registry->isAlive(dead_id)) {
            std::ostringstream oss;
            oss << "Deleted EntityId " << dead_id.id
                << " still reports EntityRegistry::isAlive() == true";
            recordViolation(report, oss.str());
        }
    }

    return report;
}

}// namespace Neuralyzer::Entity
