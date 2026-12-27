#ifndef INDEX_GROUPING_HPP
#define INDEX_GROUPING_HPP

#include "Entity/EntityGroupManager.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief Group elements of a `RaggedTimeSeries` directly by their within-timestamp ordinal index
 *        without copying element payloads or allocating intermediate maps.
 *
 * 1. Scans `series.elements()` in a single pass to find the maximum number of elements at any timestamp.
 * 2. Creates `max_elements` groups (`"<prefix> 0"`, `"<prefix> 1"`, ...).
 * 3. Scans `series.elements()` to assign each valid `EntityId` at within-frame ordinal `i` to `group_ids[i]`.
 *
 * @tparam RaggedSeries `RaggedTimeSeries` container type (`LineData`, `PointData`, `MaskData`)
 * @param series Source ragged container
 * @param group_manager Target `EntityGroupManager`
 * @param group_name_prefix Prefix for created group names (e.g., `"Whisker"`, `"Point"`)
 * @param group_description_template Template for group descriptions (replaces up to two `{}` placeholders)
 * @return Number of groups created
 */
template<typename RaggedSeries>
inline std::size_t groupByIndex(
        RaggedSeries const & series,
        EntityGroupManager * group_manager,
        std::string const & group_name_prefix,
        std::string const & group_description_template = "Group {} - elements at vector index {}") {
    if (!group_manager) {
        return 0;
    }

    std::size_t max_elements = 0;
    std::optional<TimeFrameIndex> prev_time;
    std::size_t run_count = 0;
    for (auto const elem: series.elements()) {
        if (prev_time.has_value() && elem.time() == *prev_time) {
            ++run_count;
        } else {
            prev_time = elem.time();
            run_count = 1;
        }
        max_elements = std::max(max_elements, run_count);
    }

    if (max_elements == 0) {
        return 0;
    }

    std::vector<GroupId> group_ids;
    group_ids.reserve(max_elements);

    for (std::size_t i = 0; i < max_elements; ++i) {
        std::string const group_name = group_name_prefix + " " + std::to_string(i);
        std::string description = group_description_template;

        if (std::size_t const pos = description.find("{}"); pos != std::string::npos) {
            description.replace(pos, 2, std::to_string(i));
            if (std::size_t const pos2 = description.find("{}"); pos2 != std::string::npos) {
                description.replace(pos2, 2, std::to_string(i));
            }
        }

        group_ids.push_back(group_manager->createGroup(group_name, description));
    }

    prev_time.reset();
    std::size_t ordinal = 0;
    for (auto const elem: series.elements()) {
        if (!prev_time.has_value() || elem.time() != *prev_time) {
            prev_time = elem.time();
            ordinal = 0;
        }
        if (EntityId const entity_id = elem.id(); entity_id.isValid() && ordinal < group_ids.size()) {
            group_manager->addEntityToGroup(group_ids[ordinal], entity_id);
        }
        ++ordinal;
    }

    group_manager->notifyGroupsChanged();
    return max_elements;
}

#endif// INDEX_GROUPING_HPP
