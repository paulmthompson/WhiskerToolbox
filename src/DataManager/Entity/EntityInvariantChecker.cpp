/**
 * @file EntityInvariantChecker.cpp
 * @brief Implementation of DataManager <-> EntityRegistry synchronization invariant checks
 */
#include "Entity/EntityInvariantChecker.hpp"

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

void auditClockIdentity(
        TimeKey const & tk,
        TimeFrame const & tf,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        EntityInvariantReport & report) {
    EntityId const clock_id = tf.containerId();
    if (options.check_registered_nonzero && !clock_id.isValid()) {
        recordViolation(
                report,
                "TimeFrame clock '" + tk.str() + "' has unbound containerId() == EntityId{0}");
        return;
    }
    if (!clock_id.isValid()) {
        return;
    }

    if (options.check_unique_single_owner) {
        std::string const clock_tag = "clock:" + tk.str();
        auto const [it, inserted] = global_owner_by_id.emplace(clock_id, clock_tag);
        if (!inserted && it->second != clock_tag) {
            std::ostringstream oss;
            oss << "TimeFrameEntity " << clock_id.id << " for clock '" << tk.str()
                << "' collides with '" << it->second << "'";
            recordViolation(report, oss.str());
        }
    }

    auto const slot_opt = registry.getSlot(clock_id);
    if (options.check_registered_nonzero && !slot_opt.has_value()) {
        std::ostringstream oss;
        oss << "TimeFrame clock '" << tk.str() << "' holds unregistered TimeFrameEntity "
            << clock_id.id;
        recordViolation(report, oss.str());
        return;
    }
    if (!slot_opt.has_value()) {
        return;
    }

    if (options.check_registry_liveness_and_owner) {
        if (!slot_opt->isAlive()) {
            std::ostringstream oss;
            oss << "TimeFrame clock '" << tk.str() << "' holds tombstoned TimeFrameEntity "
                << clock_id.id;
            recordViolation(report, oss.str());
        }
        if (slot_opt->kind != EntityKind::TimeFrameEntity) {
            std::ostringstream oss;
            oss << "TimeFrame clock '" << tk.str() << "' EntityId " << clock_id.id
                << " has non-TimeFrameEntity kind";
            recordViolation(report, oss.str());
        }
        std::string const reg_name = registry.containerName(clock_id);
        if (reg_name != tk.str()) {
            std::ostringstream oss;
            oss << "TimeFrame clock '" << tk.str() << "' TimeFrameEntity " << clock_id.id
                << " reports containerName='" << reg_name << "'";
            recordViolation(report, oss.str());
        }
        if (registry.findTimeFrameByKey(tk.str()) != clock_id) {
            std::ostringstream oss;
            oss << "EntityRegistry::findTimeFrameByKey('" << tk.str()
                << "') does not resolve to TimeFrame::containerId() " << clock_id.id;
            recordViolation(report, oss.str());
        }
        if (slot_opt->edit_version != tf.version()) {
            std::ostringstream oss;
            oss << "TimeFrame clock '" << tk.str() << "' version()=" << tf.version()
                << " != EntityRegistry editVersion=" << slot_opt->edit_version;
            recordViolation(report, oss.str());
        }
    }
}

template<typename ObjT>
void auditContainerIdentity(
        std::string const & key,
        ObjT const & obj,
        DM_DataType expected_data_type,
        EntityId expected_clock_id,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        std::unordered_map<EntityId, std::string> & global_owner_by_id,
        EntityInvariantReport & report) {
    EntityId const cid = obj.containerId();
    if (options.check_registered_nonzero && !cid.isValid()) {
        recordViolation(
                report,
                "Hosted container '" + key + "' has unbound containerId() == EntityId{0}");
        return;
    }
    if (!cid.isValid()) {
        return;
    }

    if (options.check_unique_single_owner) {
        std::string const container_tag = "container:" + key;
        auto const [it, inserted] = global_owner_by_id.emplace(cid, container_tag);
        if (!inserted && it->second != container_tag) {
            std::ostringstream oss;
            oss << "ContainerEntity " << cid.id << " for container '" << key
                << "' collides with '" << it->second << "'";
            recordViolation(report, oss.str());
        }
    }

    auto const slot_opt = registry.getSlot(cid);
    if (options.check_registered_nonzero && !slot_opt.has_value()) {
        std::ostringstream oss;
        oss << "Hosted container '" << key << "' holds unregistered ContainerEntity " << cid.id;
        recordViolation(report, oss.str());
        return;
    }
    if (!slot_opt.has_value()) {
        return;
    }

    if (options.check_registry_liveness_and_owner) {
        if (!slot_opt->isAlive()) {
            std::ostringstream oss;
            oss << "Hosted container '" << key << "' holds tombstoned ContainerEntity " << cid.id;
            recordViolation(report, oss.str());
        }
        if (slot_opt->kind != EntityKind::ContainerEntity) {
            std::ostringstream oss;
            oss << "Hosted container '" << key << "' EntityId " << cid.id
                << " has non-ContainerEntity kind";
            recordViolation(report, oss.str());
        }
        std::string const reg_name = registry.containerName(cid);
        if (reg_name != key) {
            std::ostringstream oss;
            oss << "Hosted container '" << key << "' ContainerEntity " << cid.id
                << " reports containerName='" << reg_name << "'";
            recordViolation(report, oss.str());
        }
        if (registry.findContainerByKey(key) != cid) {
            std::ostringstream oss;
            oss << "EntityRegistry::findContainerByKey('" << key
                << "') does not resolve to containerId() " << cid.id;
            recordViolation(report, oss.str());
        }
        if (slot_opt->edit_version != obj.version()) {
            std::ostringstream oss;
            oss << "Hosted container '" << key << "' version()=" << obj.version()
                << " != EntityRegistry editVersion=" << slot_opt->edit_version;
            recordViolation(report, oss.str());
        }
        auto const meta_opt = registry.containerMeta(cid);
        if (!meta_opt.has_value()) {
            std::ostringstream oss;
            oss << "Hosted container '" << key << "' ContainerEntity " << cid.id
                << " missing ContainerMeta";
            recordViolation(report, oss.str());
        } else {
            if (meta_opt->data_type != expected_data_type) {
                std::ostringstream oss;
                oss << "Hosted container '" << key << "' ContainerMeta data_type mismatch";
                recordViolation(report, oss.str());
            }
            if (expected_clock_id.isValid() && meta_opt->clock_entity_id != expected_clock_id) {
                std::ostringstream oss;
                oss << "Hosted container '" << key << "' ContainerMeta clock_entity_id="
                    << meta_opt->clock_entity_id.id << " != expected TimeFrameEntity "
                    << expected_clock_id.id;
                recordViolation(report, oss.str());
            }
        }
    }
}

void auditCommonElementInvariants(
        std::string const & key,
        std::optional<DataKeyId> expected_key_id,
        EntityId expected_owner_container_id,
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

    auto const rec_opt = registry.getHistorical(elem.id);
    if (options.check_registered_nonzero && !rec_opt.has_value()) {
        std::ostringstream oss;
        oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
            << "] holds unregistered EntityId " << elem.id.id;
        recordViolation(report, oss.str());
        return;
    }

    if (!rec_opt.has_value()) {
        return;
    }

    if (options.check_registry_liveness_and_owner) {
        if (!rec_opt->is_alive) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds tombstoned EntityId " << elem.id.id << " (isAlive() == false)";
            recordViolation(report, oss.str());
        }
        if (!expected_key_id.has_value() || rec_opt->current_owner_key_id != *expected_key_id) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " whose owner key='"
                << registry.keyName(rec_opt->current_owner_key_id) << "'";
            recordViolation(report, oss.str());
        }
        if (expected_owner_container_id.isValid() &&
            rec_opt->owner_container_id != expected_owner_container_id) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " whose ownerContainer()="
                << rec_opt->owner_container_id.id
                << " != containerId()=" << expected_owner_container_id.id;
            recordViolation(report, oss.str());
        }
        if (rec_opt->kind != elem.expected_kind) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] holds EntityId " << elem.id.id << " with mismatched EntityKind";
            recordViolation(report, oss.str());
        }
        if (rec_opt->time_entity_frame.has_value()) {
            std::ostringstream oss;
            oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                << "] discrete element EntityId " << elem.id.id
                << " unexpectedly carries a TimeEntity frame coordinate";
            recordViolation(report, oss.str());
        }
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
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
    std::unordered_set<EntityId> container_seen_ids;
    std::unordered_map<std::int64_t, int> per_time_ordinal;

    std::size_t flat_idx = 0;
    for (auto const elem: container.elementsView()) {
        TimeFrameIndex const t = elem.time();
        EntityId const id = elem.id();
        int const local_idx = per_time_ordinal[t.getValue()]++;

        auditCommonElementInvariants(
                key,
                expected_key_id,
                container.containerId(),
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
            auto const looked_up_time = container.findTimeByEntityId(id);
            if (!looked_up_time.has_value() || *looked_up_time != t) {
                std::ostringstream oss;
                oss << "Container '" << key << "' findTimeByEntityId(" << id.id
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
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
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
                expected_key_id,
                container.containerId(),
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

        if (options.check_container_lookup_roundtrip && id != EntityId{0}) {
            auto const looked_up_time = container.findTimeByEntityId(id);
            if (!looked_up_time.has_value() || *looked_up_time != t) {
                std::ostringstream oss;
                oss << "Container '" << key << "' findTimeByEntityId(" << id.id
                    << ") failed to match stored event time=" << t.getValue();
                recordViolation(report, oss.str());
            }
        }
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
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
    std::unordered_set<EntityId> container_seen_ids;
    std::unordered_map<std::int64_t, int> per_time_ordinal;

    for (std::size_t i = 0; i < container.size(); ++i) {
        TimeFrameInterval const iv = container.getStoredInterval(i);
        EntityId const id = container.getStoredEntityId(i);
        int const local_idx = per_time_ordinal[iv.start.getValue()]++;

        auditCommonElementInvariants(
                key,
                expected_key_id,
                container.containerId(),
                ObservedElement{
                        .id = id,
                        .expected_kind = EntityKind::IntervalEntity,
                        .time = iv.start,
                        .expected_local_index = local_idx,
                        .flat_index = i},
                registry,
                options,
                global_owner_by_id,
                container_seen_ids,
                report);

        if (options.check_container_lookup_roundtrip && id != EntityId{0}) {
            auto const looked_up_start = container.findStartTimeByEntityId(id);
            if (!looked_up_start.has_value() || *looked_up_start != iv.start) {
                std::ostringstream oss;
                oss << "Container '" << key << "' findStartTimeByEntityId(" << id.id
                    << ") failed to match stored interval start=" << iv.start.getValue();
                recordViolation(report, oss.str());
            }
            if (container.getTimeFrame() != nullptr &&
                !container.getIntervalByEntityId(id).has_value()) {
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

    auto const tf_keys = dm.getTimeFrameKeys();
    auto const tf_ids = dm.getTimeFrameIds();
    if (tf_keys.size() != tf_ids.size()) {
        std::ostringstream oss;
        oss << "DataManager::getTimeFrameKeys().size()=" << tf_keys.size()
            << " != getTimeFrameIds().size()=" << tf_ids.size();
        recordViolation(report, oss.str());
    }

    for (TimeKey const & tk: tf_keys) {
        if (auto const tf = dm.getTime(tk)) {
            auditClockIdentity(tk, *tf, *registry, options, global_owner_by_id, report);
            EntityId const clock_id = tf->containerId();
            if (clock_id.isValid()) {
                if (dm.resolveTimeKey(tk) != clock_id) {
                    recordViolation(
                            report,
                            "DataManager::resolveTimeKey('" + tk.str() +
                                    "') mismatched TimeFrame::containerId()");
                }
                if (!dm.hasTime(clock_id) || dm.getTime(clock_id) != tf) {
                    recordViolation(
                            report,
                            "DataManager::getTime(EntityId) mismatched getTime('" + tk.str() + "')");
                }
                if (dm.getClock(clock_id) != tf ||
                    dm.getClock(VersionedEntityId{.id = clock_id, .version = tf->version()}) != tf ||
                    dm.getClock(VersionedEntityId{.id = clock_id, .version = tf->version() + 1U}) != nullptr) {
                    recordViolation(
                            report,
                            "IPayloadProvider::getClock consistency failure for clock '" + tk.str() + "'");
                }
            }
        } else {
            recordViolation(report, "DataManager::getTime('" + tk.str() + "') returned nullptr");
        }
    }

    auto const all_keys = dm.getAllKeys();
    auto const all_cids = dm.getAllContainerIds();
    if (all_keys.size() != all_cids.size()) {
        std::ostringstream oss;
        oss << "DataManager::getAllKeys().size()=" << all_keys.size()
            << " != getAllContainerIds().size()=" << all_cids.size();
        recordViolation(report, oss.str());
    }

    for (std::string const & key: all_keys) {
        DM_DataType const expected_dt = dm.getType(key);
        TimeKey const tk = dm.getTimeKey(key);
        auto const tf = tk.empty() ? nullptr : dm.getTime(tk);
        EntityId const expected_clock_id = tf ? tf->containerId() : EntityId{0};
        EntityId const resolved_cid = dm.resolveDataKey(key);
        if (!resolved_cid.isValid() || !dm.hasData(resolved_cid)) {
            recordViolation(
                    report,
                    "DataManager::resolveDataKey('" + key + "') failed to resolve hosted container");
        } else {
            if (dm.getType(resolved_cid) != expected_dt) {
                recordViolation(
                        report,
                        "DataManager::getType(EntityId) mismatched getType('" + key + "')");
            }
            if (dm.getTimeKey(resolved_cid) != tk || dm.getClockId(resolved_cid) != expected_clock_id) {
                recordViolation(
                        report,
                        "DataManager::getTimeKey(EntityId) / getClockId(EntityId) mismatched '" + key + "'");
            }
            auto const var_opt = dm.getDataVariant(resolved_cid);
            if (!var_opt.has_value()) {
                recordViolation(
                        report,
                        "DataManager::getDataVariant(EntityId) returned nullopt for '" + key + "'");
            } else {
                std::uint32_t const obj_ver = std::visit(
                        [](auto const & ptr) -> std::uint32_t { return ptr ? ptr->version() : 0U; },
                        *var_opt);
                if (!dm.getPayload(VersionedEntityId{.id = resolved_cid, .version = 0U}).has_value() ||
                    !dm.getPayload(VersionedEntityId{.id = resolved_cid, .version = obj_ver}).has_value() ||
                    dm.getPayload(VersionedEntityId{.id = resolved_cid, .version = obj_ver + 1U}).has_value()) {
                    recordViolation(
                            report,
                            "IPayloadProvider::getPayload(VersionedEntityId) consistency failure for '" +
                                    key + "'");
                }
            }
        }

        if (auto const pts = dm.getData<PointData>(key)) {
            auditContainerIdentity(
                    key, *pts, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
            auditRaggedContainer(key, *pts, EntityKind::PointEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const lines = dm.getData<LineData>(key)) {
            auditContainerIdentity(
                    key, *lines, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
            auditRaggedContainer(key, *lines, EntityKind::LineEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const masks = dm.getData<MaskData>(key)) {
            auditContainerIdentity(
                    key, *masks, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
            auditRaggedContainer(key, *masks, EntityKind::MaskEntity, *registry,
                                 options, global_owner_by_id, report);
        } else if (auto const events = dm.getData<DigitalEventSeries>(key)) {
            auditContainerIdentity(
                    key, *events, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
            auditEventContainer(key, *events, *registry, options, global_owner_by_id, report);
        } else if (auto const intervals = dm.getData<DigitalIntervalSeries>(key)) {
            auditContainerIdentity(
                    key, *intervals, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
            auditIntervalContainer(key, *intervals, *registry, options, global_owner_by_id, report);
        } else if (auto const analog = dm.getData<AnalogTimeSeries>(key)) {
            auditContainerIdentity(
                    key, *analog, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
        } else if (auto const ragged_analog = dm.getData<RaggedAnalogTimeSeries>(key)) {
            auditContainerIdentity(
                    key, *ragged_analog, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
        } else if (auto const tensor = dm.getData<TensorData>(key)) {
            auditContainerIdentity(
                    key, *tensor, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
        } else if (auto const media = dm.getData<MediaData>(key)) {
            auditContainerIdentity(
                    key, *media, expected_dt, expected_clock_id, *registry,
                    options, global_owner_by_id, report);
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
