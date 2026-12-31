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

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

namespace Neuralyzer::Entity {

namespace {

struct ObservedElement {
    EntityId id{0};
    EntityKind expected_kind{};
    TimeFrameIndex time{0};
    std::size_t flat_index{0};
};

class OwnerIdTracker {
public:
    explicit OwnerIdTracker(std::size_t slot_count)
        : _owner_by_id(slot_count + 1U, -1) {}

    [[nodiscard]] std::int32_t registerOwnerTag(std::string tag) {
        auto const idx = static_cast<std::int32_t>(_owner_tags.size());
        _owner_tags.push_back(std::move(tag));
        return idx;
    }

    [[nodiscard]] std::optional<std::int32_t> claim(EntityId id, std::int32_t owner_idx) {
        if (id.id < _owner_by_id.size()) {
            std::int32_t & slot = _owner_by_id[id.id];
            if (slot != -1) {
                return slot;
            }
            slot = owner_idx;
            return std::nullopt;
        }
        auto const [it, inserted] = _overflow_owner_by_id.emplace(id, owner_idx);
        if (!inserted) {
            return it->second;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::string_view tagAt(std::int32_t owner_idx) const noexcept {
        return _owner_tags[static_cast<std::size_t>(owner_idx)];
    }

    [[nodiscard]] std::optional<std::string_view> ownerOf(EntityId id) const noexcept {
        if (id.id < _owner_by_id.size()) {
            std::int32_t const idx = _owner_by_id[id.id];
            if (idx >= 0) {
                return _owner_tags[static_cast<std::size_t>(idx)];
            }
            return std::nullopt;
        }
        if (auto const it = _overflow_owner_by_id.find(id); it != _overflow_owner_by_id.end()) {
            return _owner_tags[static_cast<std::size_t>(it->second)];
        }
        return std::nullopt;
    }

private:
    std::vector<std::int32_t> _owner_by_id;
    std::unordered_map<EntityId, std::int32_t> _overflow_owner_by_id;
    std::vector<std::string> _owner_tags;
};

void recordViolation(EntityInvariantReport & report, std::string message) {
    report.violations.push_back(std::move(message));
}

void auditClockIdentity(
        TimeKey const & tk,
        TimeFrame const & tf,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        OwnerIdTracker & owner_tracker,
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
        std::int32_t const clock_owner_idx = owner_tracker.registerOwnerTag("clock:" + tk.str());
        if (auto const existing = owner_tracker.claim(clock_id, clock_owner_idx);
            existing.has_value() && *existing != clock_owner_idx) {
            std::ostringstream oss;
            oss << "TimeFrameEntity " << clock_id.id << " for clock '" << tk.str()
                << "' collides with '" << owner_tracker.tagAt(*existing) << "'";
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
        OwnerIdTracker & owner_tracker,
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
        std::int32_t const container_owner_idx = owner_tracker.registerOwnerTag("container:" + key);
        if (auto const existing = owner_tracker.claim(cid, container_owner_idx);
            existing.has_value() && *existing != container_owner_idx) {
            std::ostringstream oss;
            oss << "ContainerEntity " << cid.id << " for container '" << key
                << "' collides with '" << owner_tracker.tagAt(*existing) << "'";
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
        std::int32_t owner_idx,
        std::optional<DataKeyId> expected_key_id,
        EntityId expected_owner_container_id,
        ObservedElement const & elem,
        EntityRegistry const & registry,
        EntityInvariantOptions const & options,
        OwnerIdTracker & owner_tracker,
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
        if (auto const existing = owner_tracker.claim(elem.id, owner_idx); existing.has_value()) {
            if (*existing == owner_idx) {
                std::ostringstream oss;
                oss << "Container '" << key << "' [flat_idx=" << elem.flat_index
                    << ", t=" << elem.time.getValue() << "] contains duplicate EntityId "
                    << elem.id.id;
                recordViolation(report, oss.str());
            } else {
                std::ostringstream oss;
                oss << "EntityId " << elem.id.id
                    << " is claimed simultaneously by owning containers '"
                    << owner_tracker.tagAt(*existing) << "' and '" << key << "'";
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
        OwnerIdTracker & owner_tracker,
        EntityInvariantReport & report) {
    if (!container.isStorageContiguous() || container.isLazy()) {
        return;
    }

    ++report.owning_containers_checked;
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
    std::int32_t const owner_idx = owner_tracker.registerOwnerTag(key);

    std::size_t flat_idx = 0;
    for (auto const elem: container.elementsView()) {
        TimeFrameIndex const t = elem.time();
        EntityId const id = elem.id();

        auditCommonElementInvariants(
                key,
                owner_idx,
                expected_key_id,
                container.containerId(),
                ObservedElement{
                        .id = id,
                        .expected_kind = expected_kind,
                        .time = t,
                        .flat_index = flat_idx},
                registry,
                options,
                owner_tracker,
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
        OwnerIdTracker & owner_tracker,
        EntityInvariantReport & report) {
    if (container.isView() || container.isLazy() || container.storesRelativeTimes()) {
        return;
    }

    ++report.owning_containers_checked;
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
    std::int32_t const owner_idx = owner_tracker.registerOwnerTag(key);

    for (std::size_t i = 0; i < container.size(); ++i) {
        TimeFrameIndex const t = container.getStoredEvent(i);
        EntityId const id = container.getStoredEntityId(i);

        auditCommonElementInvariants(
                key,
                owner_idx,
                expected_key_id,
                container.containerId(),
                ObservedElement{
                        .id = id,
                        .expected_kind = EntityKind::EventEntity,
                        .time = t,
                        .flat_index = i},
                registry,
                options,
                owner_tracker,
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
        OwnerIdTracker & owner_tracker,
        EntityInvariantReport & report) {
    if (container.isView() || container.isLazy()) {
        return;
    }

    ++report.owning_containers_checked;
    std::optional<DataKeyId> const expected_key_id = registry.findInternedKeyId(key);
    std::int32_t const owner_idx = owner_tracker.registerOwnerTag(key);

    for (std::size_t i = 0; i < container.size(); ++i) {
        TimeFrameInterval const iv = container.getStoredInterval(i);
        EntityId const id = container.getStoredEntityId(i);

        auditCommonElementInvariants(
                key,
                owner_idx,
                expected_key_id,
                container.containerId(),
                ObservedElement{
                        .id = id,
                        .expected_kind = EntityKind::IntervalEntity,
                        .time = iv.start,
                        .flat_index = i},
                registry,
                options,
                owner_tracker,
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

    OwnerIdTracker owner_tracker(registry->slotCount());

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
            auditClockIdentity(tk, *tf, *registry, options, owner_tracker, report);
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
        std::optional<DataTypeVariant> var_opt;
        if (!resolved_cid.isValid() || !dm.hasData(resolved_cid)) {
            recordViolation(
                    report,
                    "DataManager::resolveDataKey('" + key + "') failed to resolve hosted container");
            var_opt = dm.getDataVariant(key);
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
            var_opt = dm.getDataVariant(resolved_cid);
            if (!var_opt.has_value()) {
                recordViolation(
                        report,
                        "DataManager::getDataVariant(EntityId) returned nullopt for '" + key + "'");
                var_opt = dm.getDataVariant(key);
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

        if (var_opt.has_value()) {
            std::visit(
                    [&](auto const & ptr) {
                        if (!ptr) {
                            return;
                        }
                        using ObjT = std::decay_t<decltype(*ptr)>;
                        auditContainerIdentity(
                                key,
                                *ptr,
                                expected_dt,
                                expected_clock_id,
                                *registry,
                                options,
                                owner_tracker,
                                report);
                        if constexpr (std::is_same_v<ObjT, PointData>) {
                            auditRaggedContainer(
                                    key, *ptr, EntityKind::PointEntity, *registry,
                                    options, owner_tracker, report);
                        } else if constexpr (std::is_same_v<ObjT, LineData>) {
                            auditRaggedContainer(
                                    key, *ptr, EntityKind::LineEntity, *registry,
                                    options, owner_tracker, report);
                        } else if constexpr (std::is_same_v<ObjT, MaskData>) {
                            auditRaggedContainer(
                                    key, *ptr, EntityKind::MaskEntity, *registry,
                                    options, owner_tracker, report);
                        } else if constexpr (std::is_same_v<ObjT, DigitalEventSeries>) {
                            auditEventContainer(key, *ptr, *registry, options, owner_tracker, report);
                        } else if constexpr (std::is_same_v<ObjT, DigitalIntervalSeries>) {
                            auditIntervalContainer(key, *ptr, *registry, options, owner_tracker, report);
                        }
                    },
                    *var_opt);
        }
    }

    for (EntityId const dead_id: options.expected_deleted_ids) {
        if (dead_id == EntityId{0}) {
            continue;
        }
        if (auto const owner_tag = owner_tracker.ownerOf(dead_id); owner_tag.has_value()) {
            std::ostringstream oss;
            oss << "Deleted EntityId " << dead_id.id
                << " is still stored inside owning container '" << *owner_tag << "'";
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
