/**
 * @file LabelAssembler.cpp
 * @brief Implementation of label assembly from intervals, time-entity groups, and data-entity groups
 */

#include "LabelAssembler.hpp"

#include "DataManager/detail/IPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <optional>
#include <ranges>
#include <stdexcept>
#include <unordered_map>

namespace MLCore {

// ============================================================================
// Internal helpers
// ============================================================================

namespace {

std::vector<std::string> buildClassNames(
        EntityGroupManager const & groups,
        std::vector<GroupId> const & class_groups) {
    std::vector<std::string> names;
    names.reserve(class_groups.size());
    for (auto gid: class_groups) {
        auto desc = groups.getGroupDescriptor(gid);
        names.push_back(desc ? desc->name : "Class_" + std::to_string(gid.id));
    }
    return names;
}

std::unordered_map<std::int64_t, std::size_t> buildTimeEntityLabelMap(
        EntityGroupManager const & groups,
        EntityRegistry const & registry,
        std::vector<GroupId> const & class_groups,
        std::string const & time_key) {
    std::unordered_map<std::int64_t, std::size_t> time_to_label;
    EntityId const match_clock_id = registry.findTimeFrameByKey(time_key);
    std::optional<DataKeyId> const match_key_id = registry.findInternedKeyId(time_key);
    if (!match_clock_id.isValid() && !match_key_id.has_value()) {
        return time_to_label;
    }

    for (std::size_t label = 0; label < class_groups.size(); ++label) {
        auto entity_ids = groups.getEntitiesInGroup(class_groups[label]);
        for (EntityId const eid: entity_ids) {
            auto const loc = registry.findLiveTimeEntity(eid);
            if (!loc.has_value()) {
                continue;
            }
            if (match_clock_id.isValid() && loc->clock_entity_id.isValid()) {
                if (loc->clock_entity_id != match_clock_id) {
                    continue;
                }
            } else if (!match_key_id.has_value() || loc->clock_key_id != *match_key_id) {
                continue;
            }

            // First assignment wins — lower class index has priority
            time_to_label.try_emplace(loc->frame_index.getValue(), label);
        }
    }

    return time_to_label;
}

std::unordered_map<std::int64_t, std::size_t> buildDataEntityTimeLabelMap(
        EntityGroupManager const & groups,
        IPayloadProvider const & provider,
        std::vector<GroupId> const & class_groups,
        std::string const & data_key) {
    std::unordered_map<std::int64_t, std::size_t> time_to_label;
    if (data_key.empty()) {
        return time_to_label;
    }
    EntityRegistry const * registry = provider.entityRegistry();
    if (registry == nullptr) {
        return time_to_label;
    }
    EntityId const container_id = registry->findContainerByKey(data_key);
    if (!container_id.isValid()) {
        return time_to_label;
    }

    std::vector<std::optional<TimeFrameIndex>> resolved_frames;
    for (std::size_t label = 0; label < class_groups.size(); ++label) {
        auto const entity_ids = groups.getEntitiesInGroup(class_groups[label]);
        resolved_frames.resize(entity_ids.size());
        provider.resolveContainerElementFrameIndices(container_id, entity_ids, resolved_frames);
        for (auto const & frame_opt: resolved_frames) {
            if (frame_opt.has_value()) {
                time_to_label.try_emplace(frame_opt->getValue(), label);
            }
        }
    }

    return time_to_label;
}

AssembledLabels labelsFromTimeLabelMap(
        std::unordered_map<std::int64_t, std::size_t> const & time_to_label,
        std::vector<std::string> class_names,
        std::size_t num_classes,
        std::span<TimeFrameIndex const> row_times) {
    AssembledLabels result;
    result.num_classes = num_classes;
    result.class_names = std::move(class_names);
    result.labels.set_size(row_times.size());
    result.unlabeled_count = 0;

    for (std::size_t i = 0; i < row_times.size(); ++i) {
        auto it = time_to_label.find(row_times[i].getValue());
        if (it != time_to_label.end()) {
            result.labels(i) = it->second;
        } else {
            result.labels(i) = num_classes;// sentinel for unlabeled
            ++result.unlabeled_count;
        }
    }

    return result;
}

}// anonymous namespace

// ============================================================================
// assembleLabelsFromIntervals
// ============================================================================

AssembledLabels assembleLabelsFromIntervals(
        DigitalIntervalSeries const & intervals,
        TimeFrame const & source_time_frame,
        std::span<TimeFrameIndex const> row_times,
        LabelFromIntervals const & config) {
    if (row_times.empty()) {
        throw std::invalid_argument(
                "row_times must not be empty for label assembly");
    }

    AssembledLabels result;
    result.num_classes = 2;
    result.class_names = {config.negative_class_name, config.positive_class_name};
    result.labels.set_size(row_times.size());
    result.unlabeled_count = 0;// binary mode: every row gets a label

    for (std::size_t i = 0; i < row_times.size(); ++i) {
        ClockTicks const ticks = source_time_frame.getTimeAtIndex(row_times[i]);
        bool const inside = intervals.hasIntervalAtTime(ticks);
        result.labels(i) = inside ? 1 : 0;
    }

    return result;
}

// ============================================================================
// assembleLabelsFromTimeEntityGroups
// ============================================================================

AssembledLabels assembleLabelsFromTimeEntityGroups(
        EntityGroupManager const & groups,
        EntityRegistry const & registry,
        std::span<TimeFrameIndex const> row_times,
        LabelFromTimeEntityGroups const & config) {
    if (row_times.empty()) {
        throw std::invalid_argument(
                "row_times must not be empty for label assembly");
    }
    if (config.class_groups.empty()) {
        throw std::invalid_argument(
                "class_groups must not be empty for label assembly");
    }

    auto class_names = buildClassNames(groups, config.class_groups);

    auto time_to_label = buildTimeEntityLabelMap(
            groups, registry, config.class_groups, config.time_key);

    return labelsFromTimeLabelMap(
            time_to_label, std::move(class_names),
            config.class_groups.size(), row_times);
}

// ============================================================================
// assembleLabelsFromDataEntityGroups
// ============================================================================

AssembledLabels assembleLabelsFromDataEntityGroups(
        EntityGroupManager const & groups,
        IPayloadProvider const & provider,
        std::span<TimeFrameIndex const> row_times,
        LabelFromDataEntityGroups const & config) {
    if (row_times.empty()) {
        throw std::invalid_argument(
                "row_times must not be empty for label assembly");
    }
    if (config.class_groups.empty()) {
        throw std::invalid_argument(
                "class_groups must not be empty for label assembly");
    }

    auto class_names = buildClassNames(groups, config.class_groups);

    auto time_to_label = buildDataEntityTimeLabelMap(
            groups, provider, config.class_groups, config.data_key);

    return labelsFromTimeLabelMap(
            time_to_label, std::move(class_names),
            config.class_groups.size(), row_times);
}

AssembledLabels assembleLabelsFromDataEntityGroups(
        EntityGroupManager const & groups,
        EntityRegistry const & registry,
        std::span<EntityId const> row_entity_ids,
        LabelFromDataEntityGroups const & config) {
    if (row_entity_ids.empty()) {
        throw std::invalid_argument(
                "row_entity_ids must not be empty for label assembly");
    }
    if (config.class_groups.empty()) {
        throw std::invalid_argument(
                "class_groups must not be empty for label assembly");
    }

    AssembledLabels result;
    result.num_classes = config.class_groups.size();
    result.class_names = buildClassNames(groups, config.class_groups);
    result.labels.set_size(row_entity_ids.size());
    result.unlabeled_count = 0;

    bool const filter_by_key = !config.data_key.empty();
    std::optional<DataKeyId> const required_key_id =
            filter_by_key ? registry.findInternedKeyId(config.data_key) : std::nullopt;

    for (std::size_t i = 0; i < row_entity_ids.size(); ++i) {
        EntityId const eid = row_entity_ids[i];
        bool matched = false;

        bool key_ok = false;
        if (!filter_by_key) {
            key_ok = registry.getSlotIfAlive(eid).has_value();
        } else if (required_key_id.has_value()) {
            auto const owner_key_id = registry.findLiveOwnerKeyId(eid);
            key_ok = owner_key_id.has_value() && *owner_key_id == *required_key_id;
        }

        if (key_ok) {
            for (std::size_t label = 0; label < config.class_groups.size(); ++label) {
                if (groups.isEntityInGroup(config.class_groups[label], eid)) {
                    result.labels(i) = label;
                    matched = true;
                    break;
                }
            }
        }

        if (!matched) {
            result.labels(i) = result.num_classes;
            ++result.unlabeled_count;
        }
    }

    return result;
}

// ============================================================================
// assembleLabelsFromEvents
// ============================================================================

AssembledLabels assembleLabelsFromEvents(
        DigitalEventSeries const & events,
        TimeFrame const & source_time_frame,
        std::span<TimeFrameIndex const> row_times,
        LabelFromEvents const & config) {
    if (row_times.empty()) {
        throw std::invalid_argument(
                "row_times must not be empty for label assembly");
    }

    AssembledLabels result;
    result.num_classes = 2;
    result.class_names = {config.negative_class_name, config.positive_class_name};
    result.labels.set_size(row_times.size());
    result.unlabeled_count = 0;// binary mode: every row gets a label

    for (std::size_t i = 0; i < row_times.size(); ++i) {
        ClockTicks const ticks = source_time_frame.getTimeAtIndex(row_times[i]);
        auto range = events.viewInRange(ticks, ticks);
        result.labels(i) = std::ranges::distance(range) > 0 ? 1 : 0;
    }

    return result;
}

// ============================================================================
// Utility functions
// ============================================================================

std::vector<std::string> getClassNamesFromGroups(
        EntityGroupManager const & groups,
        std::vector<GroupId> const & class_group_ids) {
    return buildClassNames(groups, class_group_ids);
}

std::size_t countRowsInsideIntervals(
        DigitalIntervalSeries const & intervals,
        TimeFrame const & source_time_frame,
        std::span<TimeFrameIndex const> row_times) {
    std::size_t count = 0;
    for (auto const & t: row_times) {
        ClockTicks const ticks = source_time_frame.getTimeAtIndex(t);
        if (intervals.hasIntervalAtTime(ticks)) {
            ++count;
        }
    }
    return count;
}

}// namespace MLCore
