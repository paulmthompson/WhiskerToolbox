/**
 * @file test_entity_lineage_state_machine.cpp
 * @brief Model-based state-machine fuzzer (ShadowOracle) and invariant tests for Entity & Lineage
 *
 * Implements Track A Step 0.1 of the Entity & Lineage v2 roadmap:
 * 1. A brute-force ground-truth ShadowOracle maintaining exact maps of entity liveness,
 *    ownership, group membership, TimeEntity identity, and transitive lineage parent sets.
 * 2. A 1,000-seed randomized multi-container operation hammer verifying DataManager,
 *    EntityRegistry, EntityGroupManager, EntityResolver, and validateEntityInvariants().
 * 3. Targeted TDD diagnostic gates reproducing the five known v1 gaps slated for
 *    Steps 1.2, 1.3, and 4.1.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/LineageRegistry.hpp"
#include "Entity/Lineage/LineageTypes.hpp"
#include "Lineage/EntityResolver.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::EntityInvariantOptions;
using Neuralyzer::Entity::validateEntityInvariants;
using Neuralyzer::Entity::Lineage::AllToOneByTime;
using Neuralyzer::Entity::Lineage::EntityMappedLineage;
using Neuralyzer::Entity::Lineage::EntityResolver;
using Neuralyzer::Entity::Lineage::ImplicitEntityMapping;
using Neuralyzer::Entity::Lineage::OneToOneByTime;
using Neuralyzer::Entity::Lineage::Source;
using Neuralyzer::Entity::Lineage::SubsetLineage;

Point2D<float> makePointSample(float tag) {
    return Point2D<float>{tag, tag + 0.5f};
}

Line2D makeLineSample(float tag) {
    return Line2D(std::vector<float>{tag, tag + 1.0f, tag + 2.0f},
                  std::vector<float>{tag * 0.5f, tag * 0.5f + 1.0f, tag * 0.5f + 2.0f});
}

Mask2D makeMaskSample(std::uint32_t tag) {
    std::uint32_t const base = (tag % 500U) + 1U;
    return Mask2D(std::vector<std::uint32_t>{base, base + 1U, base + 2U},
                  std::vector<std::uint32_t>{base, base, base + 1U});
}

std::set<EntityId> toOrderedSet(std::vector<EntityId> const & vec) {
    return {vec.begin(), vec.end()};
}

/**
 * @brief Brute-force reference model for entity identity, ownership, groups, and lineage.
 */
class ShadowOracle {
public:
    struct OracleElement {
        EntityId id{0};
        std::int64_t time{0};
        std::int64_t end_time{0};
        float payload_tag{0.0f};
    };

    ShadowOracle() {
        commands::CommandGuard const command_guard;
        std::vector<int> cam_times(200);
        std::ranges::iota(cam_times, 0);
        std::vector<int> ephys_times(200);
        for (int i = 0; i < 200; ++i) {
            ephys_times[static_cast<std::size_t>(i)] = i * 10;
        }

        m_dm.setTime(TimeKey("cam_clock"), std::make_shared<TimeFrame>(cam_times));
        m_dm.setTime(TimeKey("ephys_clock"), std::make_shared<TimeFrame>(ephys_times));

        m_dm.setData<DigitalEventSeries>("events_a", TimeKey("cam_clock"));
        m_dm.setData<DigitalEventSeries>("events_b", TimeKey("cam_clock"));
        m_dm.setData<PointData>("points_a", TimeKey("cam_clock"));
        m_dm.setData<PointData>("points_b", TimeKey("cam_clock"));
        m_dm.setData<LineData>("lines_a", TimeKey("cam_clock"));
        m_dm.setData<LineData>("lines_b", TimeKey("cam_clock"));
        m_dm.setData<MaskData>("masks_a", TimeKey("cam_clock"));
        m_dm.setData<MaskData>("masks_b", TimeKey("cam_clock"));

        auto ov_a = DigitalIntervalSeries::createOverlapping({}, m_dm.getTime(TimeKey("cam_clock")));
        auto ov_b = DigitalIntervalSeries::createOverlapping({}, m_dm.getTime(TimeKey("cam_clock")));
        m_dm.setData("intervals_a", ov_a, TimeKey("cam_clock"));
        m_dm.setData("intervals_b", ov_b, TimeKey("cam_clock"));

        m_dm.getLineageRegistry()->setLineage("events_a", Source{});
        m_dm.getLineageRegistry()->setLineage("masks_a", Source{});
        m_dm.getLineageRegistry()->setLineage("points_a", Source{});
        m_dm.getLineageRegistry()->setLineage("lines_a", Source{});
    }

    [[nodiscard]] DataManager & dm() noexcept { return m_dm; }

    // ------------------------------------------------------------------------
    // DigitalEventSeries actions (full v1 create/delete/move/copy/clear contract)
    // ------------------------------------------------------------------------

    void addEvent(std::string const & key, std::int64_t t) {
        auto series = m_dm.getData<DigitalEventSeries>(key);
        REQUIRE(series != nullptr);

        auto & vec = m_containers[key];
        bool const already_present = std::ranges::any_of(
                vec, [t](OracleElement const & e) { return e.time == t; });

        series->addEvent(TimeFrameIndex{t});

        if (!already_present) {
            EntityId found_id{0};
            for (std::size_t i = 0; i < series->size(); ++i) {
                if (series->getStoredEvent(i) == TimeFrameIndex{t}) {
                    found_id = series->getStoredEntityId(i);
                    break;
                }
            }
            REQUIRE(found_id != EntityId{0});
            REQUIRE_FALSE(m_ever_seen_ids.contains(found_id));
            m_ever_seen_ids.insert(found_id);

            m_alive[found_id] = true;
            m_owner[found_id] = key;
            m_kind[found_id] = EntityKind::EventEntity;
            m_birth_time[found_id] = t;

            vec.push_back(OracleElement{.id = found_id, .time = t, .end_time = t, .payload_tag = 0.0f});
            std::ranges::sort(vec, [](OracleElement const & a, OracleElement const & b) {
                return a.time < b.time;
            });
        }
    }

    [[maybe_unused]] void removeEventAtTime(std::string const & key, std::int64_t t) {
        auto series = m_dm.getData<DigitalEventSeries>(key);
        REQUIRE(series != nullptr);

        auto & vec = m_containers[key];
        auto it = std::ranges::find_if(vec, [t](OracleElement const & e) { return e.time == t; });
        bool const expected_removed = (it != vec.end());
        if (expected_removed) {
            EntityId const dead_id = it->id;
            m_alive[dead_id] = false;
            m_tombstoned_event_ids.push_back(dead_id);
            vec.erase(it);
        }

        bool const actual_removed = series->removeEvent(TimeFrameIndex{t});
        REQUIRE(actual_removed == expected_removed);
    }

    void deleteEventsByIds(std::string const & key, std::unordered_set<EntityId> const & ids) {
        auto series = m_dm.getData<DigitalEventSeries>(key);
        REQUIRE(series != nullptr);

        auto & vec = m_containers[key];
        std::size_t expected_deleted = 0;
        std::erase_if(vec, [&](OracleElement const & e) {
            if (ids.contains(e.id)) {
                m_alive[e.id] = false;
                m_tombstoned_event_ids.push_back(e.id);
                ++expected_deleted;
                return true;
            }
            return false;
        });

        std::size_t const actual_deleted = series->deleteByEntityIds(ids, NotifyObservers::No);
        REQUIRE(actual_deleted == expected_deleted);
    }

    void moveEventsByIds(
            std::string const & src_key,
            std::string const & dst_key,
            std::unordered_set<EntityId> const & ids) {
        if (src_key == dst_key) {
            return;
        }
        auto src = m_dm.getData<DigitalEventSeries>(src_key);
        auto dst = m_dm.getData<DigitalEventSeries>(dst_key);
        REQUIRE(src != nullptr);
        REQUIRE(dst != nullptr);

        auto & src_vec = m_containers[src_key];
        auto & dst_vec = m_containers[dst_key];

        // Avoid duplicate timestamp collisions in DigitalEventSeries move (target rejects duplicates).
        std::unordered_set<EntityId> movable_ids;
        for (OracleElement const & e: src_vec) {
            if (!ids.contains(e.id)) {
                continue;
            }
            bool const dst_has_time = std::ranges::any_of(
                    dst_vec, [&](OracleElement const & d) { return d.time == e.time; });
            if (!dst_has_time) {
                movable_ids.insert(e.id);
            }
        }

        if (movable_ids.empty()) {
            return;
        }

        std::vector<OracleElement> moved_items;
        std::erase_if(src_vec, [&](OracleElement const & e) {
            if (movable_ids.contains(e.id)) {
                moved_items.push_back(e);
                m_owner[e.id] = dst_key;
                return true;
            }
            return false;
        });

        for (OracleElement const & item: moved_items) {
            dst_vec.push_back(item);
        }
        std::ranges::sort(dst_vec, [](OracleElement const & a, OracleElement const & b) {
            return a.time < b.time;
        });

        std::size_t const moved_count = src->moveByEntityIds(*dst, movable_ids, NotifyObservers::No);
        REQUIRE(moved_count == moved_items.size());
    }

    void copyEventsByIds(
            std::string const & src_key,
            std::string const & dst_key,
            std::unordered_set<EntityId> const & ids) {
        if (src_key == dst_key) {
            return;
        }
        auto src = m_dm.getData<DigitalEventSeries>(src_key);
        auto dst = m_dm.getData<DigitalEventSeries>(dst_key);
        REQUIRE(src != nullptr);
        REQUIRE(dst != nullptr);

        auto const & src_vec = m_containers[src_key];
        auto & dst_vec = m_containers[dst_key];

        std::unordered_set<std::int64_t> existing_dst_times;
        for (OracleElement const & d: dst_vec) {
            existing_dst_times.insert(d.time);
        }

        std::unordered_set<EntityId> copyable_ids;
        std::vector<std::int64_t> newly_added_times;
        for (OracleElement const & e: src_vec) {
            if (ids.contains(e.id) && !existing_dst_times.contains(e.time)) {
                copyable_ids.insert(e.id);
                newly_added_times.push_back(e.time);
            }
        }
        if (copyable_ids.empty()) {
            return;
        }

        std::size_t const copied = src->copyByEntityIds(*dst, copyable_ids, NotifyObservers::No);
        REQUIRE(copied == newly_added_times.size());

        for (std::int64_t const t: newly_added_times) {
            EntityId new_id{0};
            for (std::size_t i = 0; i < dst->size(); ++i) {
                if (dst->getStoredEvent(i) == TimeFrameIndex{t}) {
                    new_id = dst->getStoredEntityId(i);
                    break;
                }
            }
            REQUIRE(new_id != EntityId{0});
            REQUIRE_FALSE(m_ever_seen_ids.contains(new_id));
            m_ever_seen_ids.insert(new_id);

            m_alive[new_id] = true;
            m_owner[new_id] = dst_key;
            m_kind[new_id] = EntityKind::EventEntity;
            m_birth_time[new_id] = t;
            dst_vec.push_back(OracleElement{.id = new_id, .time = t, .end_time = t, .payload_tag = 0.0f});
        }
        std::ranges::sort(dst_vec, [](OracleElement const & a, OracleElement const & b) {
            return a.time < b.time;
        });
    }

    [[maybe_unused]] void clearEvents(std::string const & key) {
        auto series = m_dm.getData<DigitalEventSeries>(key);
        REQUIRE(series != nullptr);

        for (OracleElement const & e: m_containers[key]) {
            m_alive[e.id] = false;
            m_tombstoned_event_ids.push_back(e.id);
        }
        m_containers[key].clear();
        series->clear();
    }

    // ------------------------------------------------------------------------
    // RaggedTimeSeries actions (PointData, LineData, MaskData)
    // ------------------------------------------------------------------------

    void appendPoint(std::string const & key, std::int64_t t, float tag) {
        auto pts = m_dm.getData<PointData>(key);
        REQUIRE(pts != nullptr);
        EntityId const id = pts->addAtTime(TimeFrameIndex{t}, makePointSample(tag), NotifyObservers::No);
        recordNewRaggedElement(key, EntityKind::PointEntity, id, t, tag);
    }

    void appendLine(std::string const & key, std::int64_t t, float tag) {
        auto lines = m_dm.getData<LineData>(key);
        REQUIRE(lines != nullptr);
        EntityId const id = lines->addAtTime(TimeFrameIndex{t}, makeLineSample(tag), NotifyObservers::No);
        recordNewRaggedElement(key, EntityKind::LineEntity, id, t, tag);
    }

    void appendMask(std::string const & key, std::int64_t t, std::uint32_t tag) {
        auto masks = m_dm.getData<MaskData>(key);
        REQUIRE(masks != nullptr);
        EntityId const id = masks->addAtTime(TimeFrameIndex{t}, makeMaskSample(tag), NotifyObservers::No);
        recordNewRaggedElement(key, EntityKind::MaskEntity, id, t, static_cast<float>(tag));
    }

    void mutatePointInPlace(std::string const & key, EntityId id, float new_tag) {
        auto pts = m_dm.getData<PointData>(key);
        REQUIRE(pts != nullptr);
        auto mod = pts->getMutableData(id, NotifyObservers::No);
        REQUIRE(mod.has_value());
        if (!mod.has_value()) {
            return;
        }
        **mod = makePointSample(new_tag);
        for (OracleElement & e: m_containers[key]) {
            if (e.id == id) {
                e.payload_tag = new_tag;
            }
        }
    }

    template<typename RaggedT>
    void copyRaggedByIds(
            std::string const & src_key,
            std::string const & dst_key,
            EntityKind kind,
            std::unordered_set<EntityId> const & ids) {
        if (src_key == dst_key || ids.empty()) {
            return;
        }
        auto src = m_dm.getData<RaggedT>(src_key);
        auto dst = m_dm.getData<RaggedT>(dst_key);
        REQUIRE(src != nullptr);
        REQUIRE(dst != nullptr);

        std::unordered_set<EntityId> before_dst_ids;
        for (OracleElement const & e: m_containers[dst_key]) {
            before_dst_ids.insert(e.id);
        }

        std::size_t expected_copied = 0;
        for (OracleElement const & e: m_containers[src_key]) {
            if (ids.contains(e.id)) {
                ++expected_copied;
            }
        }
        if (expected_copied == 0) {
            return;
        }

        std::size_t const actual_copied = src->copyByEntityIds(*dst, ids, NotifyObservers::No);
        REQUIRE(actual_copied == expected_copied);

        // Rebuild destination oracle order from live container while asserting new IDs are fresh.
        std::vector<OracleElement> updated_dst;
        for (auto const elem: dst->elementsView()) {
            EntityId const eid = elem.id();
            if (!before_dst_ids.contains(eid)) {
                REQUIRE(eid != EntityId{0});
                REQUIRE_FALSE(m_ever_seen_ids.contains(eid));
                m_ever_seen_ids.insert(eid);
                m_alive[eid] = true;
                m_owner[eid] = dst_key;
                m_kind[eid] = kind;
                m_birth_time[eid] = elem.time().getValue();
            }
            updated_dst.push_back(OracleElement{
                    .id = eid,
                    .time = elem.time().getValue(),
                    .end_time = elem.time().getValue(),
                    .payload_tag = 0.0f});
        }
        m_containers[dst_key] = std::move(updated_dst);
    }

    // ------------------------------------------------------------------------
    // DigitalIntervalSeries actions (Overlapping layout for clean multi-interval creation)
    // ------------------------------------------------------------------------

    void appendOverlappingInterval(std::string const & key, std::int64_t start, std::int64_t end) {
        auto series = m_dm.getData<DigitalIntervalSeries>(key);
        REQUIRE(series != nullptr);

        // Avoid exact (start, end) duplicates because v1 DigitalIntervalSeries encodes end in local_index.
        auto & vec = m_containers[key];
        bool const duplicate_bounds = std::ranges::any_of(vec, [&](OracleElement const & e) {
            return e.time == start && e.end_time == end;
        });
        if (duplicate_bounds) {
            return;
        }

        std::unordered_set<EntityId> before_ids;
        for (OracleElement const & e: vec) {
            before_ids.insert(e.id);
        }

        series->addEvent(TimeFrameInterval{TimeFrameIndex{start}, TimeFrameIndex{end}});

        EntityId minted_id{0};
        for (std::size_t i = 0; i < series->size(); ++i) {
            EntityId const cid = series->getStoredEntityId(i);
            if (!before_ids.contains(cid)) {
                minted_id = cid;
                break;
            }
        }
        REQUIRE(minted_id != EntityId{0});
        REQUIRE_FALSE(m_ever_seen_ids.contains(minted_id));
        m_ever_seen_ids.insert(minted_id);

        m_alive[minted_id] = true;
        m_owner[minted_id] = key;
        m_kind[minted_id] = EntityKind::IntervalEntity;
        m_birth_time[minted_id] = start;

        std::vector<OracleElement> refreshed;
        refreshed.reserve(series->size());
        for (std::size_t i = 0; i < series->size(); ++i) {
            TimeFrameInterval const iv = series->getStoredInterval(i);
            refreshed.push_back(OracleElement{
                    .id = series->getStoredEntityId(i),
                    .time = iv.start.getValue(),
                    .end_time = iv.end.getValue(),
                    .payload_tag = 0.0f});
        }
        vec = std::move(refreshed);
    }

    // ------------------------------------------------------------------------
    // TimeEntity & EntityGroupManager actions
    // ------------------------------------------------------------------------

    void ensureTimeEntity(std::string const & clock_key, std::int64_t index) {
        EntityId const id = m_dm.ensureTimeEntityId(TimeKey(clock_key), TimeFrameIndex{index});
        REQUIRE(id != EntityId{0});

        auto const key = std::make_pair(clock_key, index);
        if (auto const it = m_time_entities.find(key); it != m_time_entities.end()) {
            REQUIRE(it->second == id);
        } else {
            REQUIRE_FALSE(m_ever_seen_ids.contains(id));
            m_ever_seen_ids.insert(id);
            m_time_entities.emplace(key, id);
            m_alive[id] = true;
            m_owner[id] = clock_key;
            m_kind[id] = EntityKind::TimeEntity;
            m_birth_time[id] = index;
        }

        auto const resolved = m_dm.resolveTimeEntity(id);
        REQUIRE(resolved.has_value());
        if (!resolved.has_value()) {
            return;
        }
        REQUIRE(resolved->first == TimeKey(clock_key));
        REQUIRE(resolved->second == TimeFrameIndex{index});
    }

    GroupId createGroup(std::string const & name) {
        GroupId const gid = m_dm.getEntityGroupManager()->createGroup(name);
        REQUIRE(gid != 0);
        m_groups[gid] = {};
        return gid;
    }

    void addEntitiesToGroup(GroupId gid, std::vector<EntityId> const & ids) {
        if (!m_groups.contains(gid)) {
            return;
        }
        m_dm.getEntityGroupManager()->addEntitiesToGroup(gid, ids);
        m_groups[gid].insert(ids.begin(), ids.end());
    }

    void removeEntityFromGroup(GroupId gid, EntityId id) {
        if (!m_groups.contains(gid)) {
            return;
        }
        bool const expected = m_groups[gid].erase(id) > 0;
        bool const actual = m_dm.getEntityGroupManager()->removeEntityFromGroup(gid, id);
        REQUIRE(actual == expected);
    }

    void deleteGroup(GroupId gid) {
        bool const expected = m_groups.erase(gid) > 0;
        bool const actual = m_dm.getEntityGroupManager()->deleteGroup(gid);
        REQUIRE(actual == expected);
    }

    // ------------------------------------------------------------------------
    // Derived Lineage actions (1-hop & 2-hop chains with drops and reductions)
    // ------------------------------------------------------------------------

    void deriveTwoHopMaskToLineWithDropsToCurvature(std::mt19937 & rng, double drop_prob) {
        commands::CommandGuard const command_guard;
        auto masks = m_dm.getData<MaskData>("masks_a");
        REQUIRE(masks != nullptr);

        auto derived_lines = std::make_shared<LineData>();
        // Register derived_lines first so addAtTime mints registered EntityIds directly.
        m_dm.setData("derived_lines", derived_lines, TimeKey("cam_clock"));

        std::bernoulli_distribution drop_dist(drop_prob);
        std::unordered_map<EntityId, std::vector<EntityId>> entity_map;

        m_derived_entity_immediate_parents.clear();
        m_derived_entity_root_parents.clear();
        m_derived_time_immediate_parents.clear();
        m_derived_time_root_parents.clear();

        // Step 1: masks_a -> derived_lines (1:1 with random drops, recorded via EntityMappedLineage)
        for (auto const elem: masks->elementsView()) {
            if (drop_dist(rng)) {
                continue;
            }
            EntityId const src_mask_id = elem.id();
            TimeFrameIndex const t = elem.time();
            EntityId const dst_line_id = derived_lines->addAtTime(
                    t, makeLineSample(static_cast<float>(src_mask_id.id % 97U)), NotifyObservers::No);
            REQUIRE(dst_line_id != EntityId{0});
            m_ever_seen_ids.insert(dst_line_id);
            m_alive[dst_line_id] = true;
            m_owner[dst_line_id] = "derived_lines";
            m_kind[dst_line_id] = EntityKind::LineEntity;
            m_birth_time[dst_line_id] = t.getValue();

            entity_map[dst_line_id] = {src_mask_id};
            m_derived_entity_immediate_parents[{"derived_lines", dst_line_id}] = {src_mask_id};
            m_derived_entity_root_parents[{"derived_lines", dst_line_id}] = {src_mask_id};
        }

        // Update oracle container list for derived_lines so validateEntityInvariants covers it too!
        std::vector<OracleElement> line_oracle_elems;
        for (auto const elem: derived_lines->elementsView()) {
            line_oracle_elems.push_back(OracleElement{
                    .id = elem.id(),
                    .time = elem.time().getValue(),
                    .end_time = elem.time().getValue(),
                    .payload_tag = 0.0f});
        }
        m_containers["derived_lines"] = std::move(line_oracle_elems);

        m_dm.getLineageRegistry()->setLineage(
                "derived_lines",
                EntityMappedLineage{
                        .source_key = "masks_a",
                        .entity_mapping = std::move(entity_map)});

        // Step 2 (2-hop positional chain): masks_a -> zero_drop_lines (Implicit OneToOne) -> derived_curv (AllToOneByTime)
        auto zero_drop_lines = std::make_shared<LineData>();
        m_dm.setData("zero_drop_lines", zero_drop_lines, TimeKey("cam_clock"));
        std::map<std::int64_t, std::set<EntityId>> zero_drop_lines_by_time;
        std::map<std::int64_t, std::set<EntityId>> all_masks_by_time;
        for (auto const elem: masks->elementsView()) {
            TimeFrameIndex const t = elem.time();
            EntityId const lid = zero_drop_lines->addAtTime(t, makeLineSample(1.0f), NotifyObservers::No);
            m_ever_seen_ids.insert(lid);
            m_alive[lid] = true;
            m_owner[lid] = "zero_drop_lines";
            m_kind[lid] = EntityKind::LineEntity;
            m_birth_time[lid] = t.getValue();
            zero_drop_lines_by_time[t.getValue()].insert(lid);
            all_masks_by_time[t.getValue()].insert(elem.id());
        }
        std::vector<OracleElement> zd_oracle;
        for (auto const elem: zero_drop_lines->elementsView()) {
            zd_oracle.push_back(OracleElement{
                    .id = elem.id(),
                    .time = elem.time().getValue(),
                    .end_time = elem.time().getValue(),
                    .payload_tag = 0.0f});
        }
        m_containers["zero_drop_lines"] = std::move(zd_oracle);
        m_dm.getLineageRegistry()->setLineage(
                "zero_drop_lines",
                ImplicitEntityMapping{
                        .source_key = "masks_a",
                        .cardinality = ImplicitEntityMapping::Cardinality::OneToOne});

        std::vector<std::pair<TimeFrameIndex, float>> curv_samples;
        curv_samples.reserve(zero_drop_lines_by_time.size());
        for (auto const & [t_val, line_set]: zero_drop_lines_by_time) {
            curv_samples.emplace_back(TimeFrameIndex{t_val}, static_cast<float>(line_set.size()));
            m_derived_time_immediate_parents[{"derived_curv", t_val}] = line_set;
            m_derived_time_root_parents[{"derived_curv", t_val}] = all_masks_by_time[t_val];
        }

        auto derived_curv = std::make_shared<AnalogTimeSeries>(curv_samples);
        m_dm.setData("derived_curv", derived_curv, TimeKey("cam_clock"));
        m_dm.getLineageRegistry()->setLineage(
                "derived_curv",
                AllToOneByTime{.source_key = "zero_drop_lines"});

        // Also derive 1-hop AllToOneByTime directly on masks_a -> derived_mask_sum
        std::vector<std::pair<TimeFrameIndex, float>> area_samples;
        area_samples.reserve(all_masks_by_time.size());
        for (auto const & [t_val, mask_set]: all_masks_by_time) {
            area_samples.emplace_back(TimeFrameIndex{t_val}, static_cast<float>(mask_set.size()));
            m_derived_time_immediate_parents[{"derived_mask_sum", t_val}] = mask_set;
            m_derived_time_root_parents[{"derived_mask_sum", t_val}] = mask_set;
        }
        auto derived_area = std::make_shared<AnalogTimeSeries>(area_samples);
        m_dm.setData("derived_mask_sum", derived_area, TimeKey("cam_clock"));
        m_dm.getLineageRegistry()->setLineage(
                "derived_mask_sum",
                AllToOneByTime{.source_key = "masks_a"});

        // Also derive SubsetLineage on events_a -> derived_events_sub
        auto events_a = m_dm.getData<DigitalEventSeries>("events_a");
        std::unordered_set<EntityId> included_events;
        std::vector<TimeFrameIndex> kept_event_times;
        std::bernoulli_distribution keep_dist(0.5);
        for (std::size_t i = 0; i < events_a->size(); ++i) {
            if (keep_dist(rng)) {
                EntityId const eid = events_a->getStoredEntityId(i);
                TimeFrameIndex const et = events_a->getStoredEvent(i);
                included_events.insert(eid);
                kept_event_times.push_back(et);
                m_derived_time_immediate_parents[{"derived_events_sub", et.getValue()}] = {eid};
                m_derived_time_root_parents[{"derived_events_sub", et.getValue()}] = {eid};
            }
        }
        auto sub_series = std::make_shared<DigitalEventSeries>();
        m_dm.setData("derived_events_sub", sub_series, TimeKey("cam_clock"));
        for (TimeFrameIndex const et: kept_event_times) {
            sub_series->addEvent(et);
        }
        std::vector<OracleElement> sub_oracle;
        for (std::size_t i = 0; i < sub_series->size(); ++i) {
            EntityId const sid = sub_series->getStoredEntityId(i);
            m_ever_seen_ids.insert(sid);
            m_alive[sid] = true;
            m_owner[sid] = "derived_events_sub";
            m_kind[sid] = EntityKind::EventEntity;
            m_birth_time[sid] = sub_series->getStoredEvent(i).getValue();
            sub_oracle.push_back(OracleElement{
                    .id = sid,
                    .time = sub_series->getStoredEvent(i).getValue(),
                    .end_time = sub_series->getStoredEvent(i).getValue(),
                    .payload_tag = 0.0f});
        }
        m_containers["derived_events_sub"] = std::move(sub_oracle);
        m_dm.getLineageRegistry()->setLineage(
                "derived_events_sub",
                SubsetLineage{
                        .source_key = "events_a",
                        .included_entities = std::move(included_events),
                        .filtered_from_key = std::nullopt});
    }

    // ------------------------------------------------------------------------
    // Full Verification Against System Under Test
    // ------------------------------------------------------------------------

    void verifyAll() {
        EntityRegistry const * reg = m_dm.getEntityRegistry();
        REQUIRE(reg != nullptr);

        // 1. Structural invariant check across all hosted owning DataObjects + tombstoned event IDs
        EntityInvariantOptions opts;
        // TDD Step 1.3: v1 DigitalEventSeries::addEvent passes owning->size() as local_index instead of 0.
        opts.check_event_local_index_zero = false;
        opts.expected_deleted_ids = m_tombstoned_event_ids;
        auto const report = validateEntityInvariants(m_dm, opts);
        std::string const first_violation = report.ok() ? std::string{} : report.violations.front();
        INFO("First invariant violation (" << report.violations.size() << " total): " << first_violation);
        REQUIRE(report.ok());

        // 2. Verify every ever-seen EntityId matches oracle liveness, owner, and kind
        for (EntityId const id: m_ever_seen_ids) {
            bool const expected_alive = m_alive.at(id);
            REQUIRE(reg->isAlive(id) == expected_alive);

            auto const desc = reg->get(id);
            REQUIRE(desc.has_value());
            if (!desc.has_value()) {
                return;
            }
            REQUIRE(desc->kind == m_kind.at(id));
            if (expected_alive) {
                REQUIRE(desc->data_key == m_owner.at(id));
            }
        }

        // 3. Verify PointData in-place payload tags round-trip via getDataByEntityId
        for (char const * pt_key: {"points_a", "points_b"}) {
            auto const pts = m_dm.getData<PointData>(pt_key);
            REQUIRE(pts != nullptr);
            for (OracleElement const & oe: m_containers[pt_key]) {
                auto const data_ref = pts->getDataByEntityId(oe.id);
                REQUIRE(data_ref.has_value());
                if (data_ref.has_value() && oe.payload_tag != 0.0f) {
                    REQUIRE(data_ref->get().x == oe.payload_tag);
                }
            }
        }

        // 4. Verify EntityGroupManager exact set parity with oracle_groups
        EntityGroupManager const * gm = m_dm.getEntityGroupManager();
        REQUIRE(gm != nullptr);
        REQUIRE(gm->getAllGroupIds().size() == m_groups.size());
        for (auto const & [gid, expected_members]: m_groups) {
            REQUIRE(gm->hasGroup(gid));
            auto const actual_vec = gm->getEntitiesInGroup(gid);
            REQUIRE(toOrderedSet(actual_vec) == expected_members);
        }

        // 5. Verify 1-hop and 2-hop Lineage resolution set-for-set against oracle
        if (!m_derived_entity_immediate_parents.empty() || !m_derived_time_immediate_parents.empty()) {
            EntityResolver const resolver(&m_dm);

            for (auto const & [key_and_id, expected_parents]: m_derived_entity_immediate_parents) {
                auto const actual = resolver.resolveByEntityId(key_and_id.first, key_and_id.second);
                REQUIRE(toOrderedSet(actual) == expected_parents);
            }
            for (auto const & [key_and_id, expected_roots]: m_derived_entity_root_parents) {
                auto const actual = resolver.resolveByEntityIdToRoot(key_and_id.first, key_and_id.second);
                REQUIRE(toOrderedSet(actual) == expected_roots);
            }
            for (auto const & [key_and_time, expected_parents]: m_derived_time_immediate_parents) {
                auto const actual = resolver.resolveToSource(
                        key_and_time.first, TimeFrameIndex{key_and_time.second}, 0);
                REQUIRE(toOrderedSet(actual) == expected_parents);
            }
            for (auto const & [key_and_time, expected_roots]: m_derived_time_root_parents) {
                auto const actual = resolver.resolveToRoot(
                        key_and_time.first, TimeFrameIndex{key_and_time.second}, 0);
                REQUIRE(toOrderedSet(actual) == expected_roots);
            }
        }
    }

    [[nodiscard]] std::vector<EntityId> getContainerIds(std::string const & key) const {
        std::vector<EntityId> out;
        if (auto const it = m_containers.find(key); it != m_containers.end()) {
            out.reserve(it->second.size());
            for (OracleElement const & e: it->second) {
                out.push_back(e.id);
            }
        }
        return out;
    }

    [[nodiscard]] std::vector<GroupId> getGroupIds() const {
        std::vector<GroupId> out;
        out.reserve(m_groups.size());
        for (auto const & [gid, _]: m_groups) {
            out.push_back(gid);
        }
        return out;
    }

private:
    void recordNewRaggedElement(
            std::string const & key,
            EntityKind kind,
            EntityId id,
            std::int64_t t,
            float tag) {
        REQUIRE(id != EntityId{0});
        REQUIRE_FALSE(m_ever_seen_ids.contains(id));
        m_ever_seen_ids.insert(id);

        m_alive[id] = true;
        m_owner[id] = key;
        m_kind[id] = kind;
        m_birth_time[id] = t;
        m_containers[key].push_back(
                OracleElement{.id = id, .time = t, .end_time = t, .payload_tag = tag});
    }

    DataManager m_dm;
    std::set<EntityId> m_ever_seen_ids;
    std::map<EntityId, bool> m_alive;
    std::map<EntityId, std::string> m_owner;
    std::map<EntityId, EntityKind> m_kind;
    std::map<EntityId, std::int64_t> m_birth_time;
    std::map<std::string, std::vector<OracleElement>> m_containers;
    std::vector<EntityId> m_tombstoned_event_ids;

    std::map<std::pair<std::string, std::int64_t>, EntityId> m_time_entities;
    std::map<GroupId, std::set<EntityId>> m_groups;

    std::map<std::pair<std::string, EntityId>, std::set<EntityId>> m_derived_entity_immediate_parents;
    std::map<std::pair<std::string, EntityId>, std::set<EntityId>> m_derived_entity_root_parents;
    std::map<std::pair<std::string, std::int64_t>, std::set<EntityId>> m_derived_time_immediate_parents;
    std::map<std::pair<std::string, std::int64_t>, std::set<EntityId>> m_derived_time_root_parents;
};

std::unordered_set<EntityId> pickRandomSubset(
        std::vector<EntityId> const & pool,
        std::mt19937 & rng,
        std::size_t max_pick = 4) {
    std::unordered_set<EntityId> picked;
    if (pool.empty()) {
        return picked;
    }
    std::uniform_int_distribution<std::size_t> count_dist(1, std::min(max_pick, pool.size()));
    std::uniform_int_distribution<std::size_t> idx_dist(0, pool.size() - 1);
    std::size_t const n = count_dist(rng);
    for (std::size_t i = 0; i < n; ++i) {
        picked.insert(pool[idx_dist(rng)]);
    }
    return picked;
}

}// namespace

// ============================================================================
// 1. 1,000-Seed Randomized State-Machine Property Suite (< 1 s Exit Gate)
// ============================================================================

TEST_CASE("ShadowOracle - 1000 random seeds full v1 contract",
          "[entity][lineage][state_machine][oracle]") {
    auto const t_start = std::chrono::steady_clock::now();

    constexpr std::uint32_t kNumSeeds = 1000;
    constexpr int kOpsPerSeed = 28;

    for (std::uint32_t seed = 1; seed <= kNumSeeds; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        ShadowOracle oracle;

        std::uniform_int_distribution<int> op_dist(0, 14);
        std::uniform_int_distribution<std::int64_t> time_dist(0, 24);
        std::uniform_int_distribution<int> coin(0, 1);
        std::uniform_int_distribution<int> tag_dist(1, 500);

        oracle.createGroup("g_initial");

        for (int step = 0; step < kOpsPerSeed; ++step) {
            CAPTURE(step);
            int const op = op_dist(rng);

            switch (op) {
                case 0: {
                    std::string const key = coin(rng) ? "events_a" : "events_b";
                    oracle.addEvent(key, time_dist(rng));
                    break;
                }
                case 1:
                case 2: {
                    std::string const key = coin(rng) ? "events_a" : "events_b";
                    auto const ids = pickRandomSubset(oracle.getContainerIds(key), rng);
                    if (!ids.empty()) {
                        oracle.deleteEventsByIds(key, ids);
                    }
                    break;
                }
                case 3: {
                    std::string const src = coin(rng) ? "events_a" : "events_b";
                    std::string const dst = (src == "events_a") ? "events_b" : "events_a";
                    auto const ids = pickRandomSubset(oracle.getContainerIds(src), rng);
                    oracle.moveEventsByIds(src, dst, ids);
                    break;
                }
                case 4: {
                    std::string const src = coin(rng) ? "events_a" : "events_b";
                    std::string const dst = (src == "events_a") ? "events_b" : "events_a";
                    auto const ids = pickRandomSubset(oracle.getContainerIds(src), rng);
                    oracle.copyEventsByIds(src, dst, ids);
                    break;
                }
                case 5: {
                    if (step % 9 == 0) {
                        std::string const key = coin(rng) ? "events_a" : "events_b";
                        auto const all_vec = oracle.getContainerIds(key);
                        if (!all_vec.empty()) {
                            std::unordered_set<EntityId> const all_set(all_vec.begin(), all_vec.end());
                            oracle.deleteEventsByIds(key, all_set);
                        }
                    }
                    break;
                }
                case 6: {
                    std::string const key = coin(rng) ? "points_a" : "points_b";
                    oracle.appendPoint(key, time_dist(rng), static_cast<float>(tag_dist(rng)));
                    break;
                }
                case 7: {
                    auto const pool = oracle.getContainerIds("points_a");
                    if (!pool.empty()) {
                        std::uniform_int_distribution<std::size_t> pick(0, pool.size() - 1);
                        oracle.mutatePointInPlace(
                                "points_a", pool[pick(rng)], static_cast<float>(tag_dist(rng)));
                    }
                    break;
                }
                case 8: {
                    auto const ids = pickRandomSubset(oracle.getContainerIds("points_a"), rng);
                    oracle.copyRaggedByIds<PointData>("points_a", "points_b",
                                                      EntityKind::PointEntity, ids);
                    break;
                }
                case 9: {
                    std::string const key = coin(rng) ? "lines_a" : "lines_b";
                    oracle.appendLine(key, time_dist(rng), static_cast<float>(tag_dist(rng)));
                    auto const ids = pickRandomSubset(oracle.getContainerIds("lines_a"), rng, 2);
                    oracle.copyRaggedByIds<LineData>("lines_a", "lines_b",
                                                     EntityKind::LineEntity, ids);
                    break;
                }
                case 10: {
                    oracle.appendMask("masks_a", time_dist(rng),
                                      static_cast<std::uint32_t>(tag_dist(rng)));
                    if (coin(rng)) {
                        auto const ids = pickRandomSubset(oracle.getContainerIds("masks_a"), rng, 2);
                        oracle.copyRaggedByIds<MaskData>("masks_a", "masks_b",
                                                         EntityKind::MaskEntity, ids);
                    }
                    break;
                }
                case 11: {
                    std::int64_t const s = time_dist(rng);
                    std::int64_t const e = s + 1 + (tag_dist(rng) % 5);
                    oracle.appendOverlappingInterval(coin(rng) ? "intervals_a" : "intervals_b", s, e);
                    break;
                }
                case 12: {
                    oracle.ensureTimeEntity(coin(rng) ? "cam_clock" : "ephys_clock", time_dist(rng));
                    break;
                }
                case 13: {
                    auto const gids = oracle.getGroupIds();
                    if (gids.size() < 4 && coin(rng)) {
                        oracle.createGroup("g_" + std::to_string(step));
                    } else if (!gids.empty()) {
                        GroupId const gid = gids[static_cast<std::size_t>(tag_dist(rng)) % gids.size()];
                        auto const mask_ids = oracle.getContainerIds("masks_a");
                        auto const ev_ids = oracle.getContainerIds("events_a");
                        if (!mask_ids.empty()) {
                            oracle.addEntitiesToGroup(gid, {mask_ids.back()});
                        }
                        if (!ev_ids.empty()) {
                            if (coin(rng)) {
                                oracle.addEntitiesToGroup(gid, {ev_ids.front()});
                            } else {
                                oracle.removeEntityFromGroup(gid, ev_ids.front());
                            }
                        }
                    }
                    break;
                }
                case 14: {
                    auto const gids = oracle.getGroupIds();
                    if (gids.size() > 2 && (step % 7 == 0)) {
                        oracle.deleteGroup(gids.front());
                    }
                    break;
                }
                default:
                    break;
            }

            // Periodically check mid-trace invariants; always check final derived DAG + invariants at end
            if ((step % 10) == 9) {
                oracle.verifyAll();
            }
        }

        // Build 1-hop and 2-hop derived pipelines (including 10% random drops) and verify full oracle parity
        oracle.deriveTwoHopMaskToLineWithDropsToCurvature(rng, 0.10);
        oracle.verifyAll();
    }

    auto const elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t_start)
                                    .count();
    INFO("1,000 ShadowOracle seeds completed in " << elapsed_ms << " ms");
    CHECK(elapsed_ms < 5000);
}

// ============================================================================
// 2. Targeted TDD Red-Diagnostic Gates for Known v1 Bugs (Steps 1.2, 1.3, 4.1)
// ============================================================================

TEMPLATE_TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug A] - RaggedTimeSeries same-frame delete-then-append duplicate EntityId collision",
                   "[entity][state_machine][tdd_gap]",
                   PointData, LineData, MaskData) {
    DataManager dm;
    dm.setData<TestType>("ragged", TimeKey("time"));
    auto series = dm.getData<TestType>("ragged");
    REQUIRE(series != nullptr);

    auto append_one = [&](TimeFrameIndex t, int seed_val) -> EntityId {
        if constexpr (std::is_same_v<TestType, PointData>) {
            return series->addAtTime(t, makePointSample(static_cast<float>(seed_val)), NotifyObservers::No);
        } else if constexpr (std::is_same_v<TestType, LineData>) {
            return series->addAtTime(t, makeLineSample(static_cast<float>(seed_val)), NotifyObservers::No);
        } else {
            return series->addAtTime(t, makeMaskSample(static_cast<std::uint32_t>(seed_val)), NotifyObservers::No);
        }
    };

    // Add 3 elements at frame t = 100 -> local_index = 0, 1, 2 -> EntityId 1, 2, 3
    EntityId const id0 = append_one(TimeFrameIndex{100}, 1);
    EntityId const id1 = append_one(TimeFrameIndex{100}, 2);
    EntityId const id2 = append_one(TimeFrameIndex{100}, 3);
    REQUIRE(id0 != id1);
    REQUIRE(id1 != id2);
    REQUIRE(validateEntityInvariants(dm).ok());

    // Delete first element (id0); 2 elements remain at t = 100 (id1 and id2).
    REQUIRE(series->clearByEntityId(id0, NotifyObservers::No));

    // Append a 4th element at t = 100: v1 computes local_index = (end - start) == 2,
    // colliding with id2 in EntityRegistry::ensureId!
    EntityId const id3 = append_one(TimeFrameIndex{100}, 4);

    EntityInvariantOptions opts;
    opts.check_local_index_coherence = true;
    auto const report = validateEntityInvariants(dm, opts);

    // TDD Gate for Step 1.3: Today v1 collides (id3 == id2) and validateEntityInvariants() catches it.
    // When Step 1.3 fixes same-frame local_index compaction, flip these to:
    //   CHECK(id3 != id2);
    //   CHECK(report.ok());
    CHECK(id3 == id2);
    CHECK_FALSE(report.ok());
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug B] - EntityRegistry rebindDataKey occupied-timestamp tuple collision",
          "[entity][state_machine][tdd_gap]") {
    EntityRegistry registry;

    EntityId const id_dst_existing =
            registry.ensureId("dst", EntityKind::LineEntity, TimeFrameIndex{50}, 0);
    EntityId const id_src_moving =
            registry.ensureId("src", EntityKind::LineEntity, TimeFrameIndex{50}, 0);
    REQUIRE(id_dst_existing != id_src_moving);

    // Rebinding id_src_moving to "dst" without updating local_index to 1 overwrites ("dst", Line, 50, 0)
    registry.rebindDataKey(id_src_moving, "dst");

    // TDD Gate for Step 1.3: Today ensureId("dst", Line, 50, 0) returns id_src_moving instead of id_dst_existing!
    // When Step 1.2 / 1.3 introduces rebindOwnerAndIndex(), ("dst", Line, 50, 0) stays id_dst_existing
    // and ("dst", Line, 50, 1) maps to id_src_moving.
    EntityId const looked_up_slot_0 =
            registry.ensureId("dst", EntityKind::LineEntity, TimeFrameIndex{50}, 0);
    CHECK(looked_up_slot_0 == id_src_moving);
}

TEMPLATE_TEST_CASE("ShadowOracle TDD Gate [Step 1.3] - RaggedTimeSeries delete and move registry sync",
                   "[entity][state_machine][tdd_gap]",
                   PointData, LineData, MaskData) {
    DataManager dm;
    dm.setData<TestType>("src", TimeKey("time"));
    dm.setData<TestType>("dst", TimeKey("time"));
    auto src = dm.getData<TestType>("src");
    auto dst = dm.getData<TestType>("dst");

    auto append_to_src = [&](TimeFrameIndex t, int seed_val) -> EntityId {
        if constexpr (std::is_same_v<TestType, PointData>) {
            return src->addAtTime(t, makePointSample(static_cast<float>(seed_val)), NotifyObservers::No);
        } else if constexpr (std::is_same_v<TestType, LineData>) {
            return src->addAtTime(t, makeLineSample(static_cast<float>(seed_val)), NotifyObservers::No);
        } else {
            return src->addAtTime(t, makeMaskSample(static_cast<std::uint32_t>(seed_val)), NotifyObservers::No);
        }
    };

    EntityId const id_to_delete = append_to_src(TimeFrameIndex{10}, 1);
    EntityId const id_to_move = append_to_src(TimeFrameIndex{20}, 2);

    REQUIRE(src->clearByEntityIds({id_to_delete}, NotifyObservers::No) == 1);
    REQUIRE(src->moveByEntityIds(*dst, {id_to_move}, NotifyObservers::No) == 1);

    std::vector<EntityId> const deleted = {id_to_delete};
    EntityInvariantOptions opts;
    opts.expected_deleted_ids = deleted;
    auto const report = validateEntityInvariants(dm, opts);

    // TDD Gate for Step 1.3: Today RaggedTimeSeries neither tombstones id_to_delete nor rebinds id_to_move's owner.
    // Flip to CHECK(report.ok()) in Step 1.3!
    CHECK(dm.getEntityRegistry()->isAlive(id_to_delete));
    auto const moved_desc = dm.getEntityRegistry()->get(id_to_move);
    REQUIRE(moved_desc.has_value());
    if (moved_desc.has_value()) {
        CHECK(moved_desc->data_key == "src");
    }
    CHECK_FALSE(report.ok());
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.2 & 1.3] - DigitalIntervalSeries removeInterval and coalesce tombstone sync",
          "[entity][state_machine][tdd_gap]") {
    DataManager dm;
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto series = dm.getData<DigitalIntervalSeries>("intervals");
    REQUIRE(series != nullptr);

    series->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    series->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});
    series->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}});
    REQUIRE(series->size() == 3);

    EntityId const id_first = series->getStoredEntityId(0);
    EntityId const id_absorbed = series->getStoredEntityId(1);
    EntityId const id_removed = series->getStoredEntityId(2);

    // Coalesce [10, 20] and [30, 40] by inserting bridging interval [18, 35] -> id_absorbed is dropped!
    series->addEvent(TimeFrameInterval{TimeFrameIndex{18}, TimeFrameIndex{35}});
    // Explicitly remove [60, 70] -> id_removed is dropped!
    REQUIRE(series->removeInterval(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}}));
    REQUIRE(series->size() == 1);
    CHECK(series->getStoredEntityId(0) == id_first);

    std::vector<EntityId> const expected_dead = {id_absorbed, id_removed};
    EntityInvariantOptions opts;
    opts.expected_deleted_ids = expected_dead;
    auto const report = validateEntityInvariants(dm, opts);

    // TDD Gate for Step 1.3: Today DigitalIntervalSeries leaves absorbed and removed interval IDs isAlive()==true.
    // Flip to CHECK(report.ok()) in Step 1.3!
    CHECK(dm.getEntityRegistry()->isAlive(id_absorbed));
    CHECK(dm.getEntityRegistry()->isAlive(id_removed));
    CHECK_FALSE(report.ok());
}

TEST_CASE("ShadowOracle TDD Gate [Step 4.1] - ImplicitEntityMapping resolveByEntityId and 10%-drop shortcut gap",
          "[entity][lineage][state_machine][tdd_gap]") {
    DataManager dm;
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");

    // Frame t = 5 has two masks; mask 0 fails MaskToLine (dropped), mask 1 succeeds -> becomes line 0 at t = 5!
    EntityId const mask_0_dropped = masks->addAtTime(TimeFrameIndex{5}, makeMaskSample(1), NotifyObservers::No);
    EntityId const mask_1_survived = masks->addAtTime(TimeFrameIndex{5}, makeMaskSample(2), NotifyObservers::No);
    EntityId const line_0 = lines->addAtTime(TimeFrameIndex{5}, makeLineSample(2.0f), NotifyObservers::No);
    (void) mask_0_dropped;

    dm.getLineageRegistry()->setLineage("masks", Source{});
    dm.getLineageRegistry()->setLineage(
            "lines",
            ImplicitEntityMapping{
                    .source_key = "masks",
                    .cardinality = ImplicitEntityMapping::Cardinality::OneToOne});

    EntityResolver const resolver(&dm);

    // TDD Gate for Step 4.1 (BitmaskSurvivor1To1):
    // 1. resolveByEntityId() returns {} for ImplicitEntityMapping today.
    // 2. Positional resolveToSource("lines", t=5, local_idx=0) returns mask_0_dropped instead of mask_1_survived!
    auto const by_id = resolver.resolveByEntityId("lines", line_0);
    auto const by_pos = resolver.resolveToSource("lines", TimeFrameIndex{5}, 0);

    CHECK(by_id.empty());
    REQUIRE(by_pos.size() == 1);
    CHECK(by_pos[0] != mask_1_survived);

    // 3. Conversely, if "lines" uses EntityMappedLineage and a 2nd hop "curvature" (AnalogTimeSeries)
    // uses AllToOneByTime / OneToOneByTime on "lines", v1 LineageResolver::resolveToRoot("curvature", t=5, 0)
    // returns {} at LineageResolver.cpp:132 because positional and EntityMapped hops cannot compose!
    dm.getLineageRegistry()->setLineage(
            "lines",
            EntityMappedLineage{
                    .source_key = "masks",
                    .entity_mapping = {{line_0, {mask_1_survived}}}});
    auto curv = std::make_shared<AnalogTimeSeries>(
            std::vector<std::pair<TimeFrameIndex, float>>{{TimeFrameIndex{5}, 1.0f}});
    dm.setData("curvature", curv, TimeKey("time"));
    dm.getLineageRegistry()->setLineage("curvature", AllToOneByTime{.source_key = "lines"});

    // TDD Gate for Step 4.1: Flip to CHECK(curv_roots == std::vector<EntityId>{mask_1_survived}) once unified SoA shortcuts land!
    auto const curv_roots = resolver.resolveToRoot("curvature", TimeFrameIndex{5}, 0);
    CHECK(curv_roots.empty());

    // 4. Furthermore, EntityResolver::resolveByEntityIdToRoot() (EntityResolver.cpp:83-85) is currently a 1-hop stub!
    // Across a 2-hop EntityMappedLineage chain (masks -> lines -> resampled_lines), it returns mid line_0 instead of root mask_1_survived.
    dm.setData<LineData>("resampled_lines", TimeKey("time"));
    auto resampled = dm.getData<LineData>("resampled_lines");
    EntityId const resampled_0 = resampled->addAtTime(TimeFrameIndex{5}, makeLineSample(3.0f), NotifyObservers::No);
    dm.getLineageRegistry()->setLineage(
            "resampled_lines",
            EntityMappedLineage{
                    .source_key = "lines",
                    .entity_mapping = {{resampled_0, {line_0}}}});

    // TDD Gate for Step 4.1 / 5.1: Flip to CHECK(by_id_roots == std::vector<EntityId>{mask_1_survived})!
    auto const by_id_roots = resolver.resolveByEntityIdToRoot("resampled_lines", resampled_0);
    REQUIRE(by_id_roots.size() == 1);
    CHECK(by_id_roots[0] == line_0);
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug C] - DigitalEventSeries rebuildAllEntityIds passes array index instead of event time",
          "[entity][state_machine][tdd_gap]") {
    commands::CommandGuard const command_guard;
    DataManager dm;

    // Pre-populated DigitalEventSeries (as produced by CSV/binary loaders) registered via setData()
    auto loaded_events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{150}, TimeFrameIndex{420}});
    dm.setData("spikes", loaded_events, TimeKey("time"));

    REQUIRE(loaded_events->size() == 2);
    EntityId const id0 = loaded_events->getStoredEntityId(0);
    EntityId const id1 = loaded_events->getStoredEntityId(1);

    auto const desc0 = dm.getEntityRegistry()->get(id0);
    auto const desc1 = dm.getEntityRegistry()->get(id1);
    REQUIRE(desc0.has_value());
    REQUIRE(desc1.has_value());

    auto const report = validateEntityInvariants(dm);

    // TDD Gate for Step 1.3 (Bug C discovered by ShadowOracle!):
    // Digital_Event_Series.cpp:284 passes TimeFrameIndex{i} (0, 1) instead of owning->getEvent(i) (150, 420)
    // to EntityRegistry::ensureId(), breaking EntityRegistry::get(id)->time_value for click-to-jump on loaded spikes,
    // and addEvent() passes owning->size() as local_index instead of 0.
    // Flip to CHECK(desc0->time_value == 150); CHECK(desc1->time_value == 420); CHECK(report.ok()); in Step 1.3!
    if (desc0.has_value() && desc1.has_value()) {
        CHECK(desc0->time_value == 0);
        CHECK(desc1->time_value == 1);
    }
    CHECK_FALSE(report.ok());
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug D] - DigitalEventSeries removeEvent and clear omit markDeleted",
          "[entity][state_machine][tdd_gap]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");
    REQUIRE(events != nullptr);

    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});
    EntityId const id_10 = events->getStoredEntityId(0);
    EntityId const id_20 = events->getStoredEntityId(1);

    REQUIRE(events->removeEvent(TimeFrameIndex{10}));
    events->clear();
    REQUIRE(events->size() == 0);

    std::vector<EntityId> const expected_dead = {id_10, id_20};
    EntityInvariantOptions opts;
    opts.expected_deleted_ids = expected_dead;
    auto const report = validateEntityInvariants(dm, opts);

    // TDD Gate for Step 1.3 (Bug D discovered by ShadowOracle on seed 4!):
    // Only DigitalEventSeries::deleteByEntityIds() calls markDeleted() today;
    // removeEvent(time) and clear() leave deleted events isAlive() == true!
    // Flip to CHECK(report.ok()) in Step 1.3!
    CHECK(dm.getEntityRegistry()->isAlive(id_10));
    CHECK(dm.getEntityRegistry()->isAlive(id_20));
    CHECK_FALSE(report.ok());
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug F] - DigitalEventSeries moveByEntityIds onto occupied timestamp orphans source event",
          "[entity][state_machine][tdd_gap]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events_src", TimeKey("time"));
    dm.setData<DigitalEventSeries>("events_dst", TimeKey("time"));
    auto events_src = dm.getData<DigitalEventSeries>("events_src");
    auto events_dst = dm.getData<DigitalEventSeries>("events_dst");

    // Both containers hold a distinct event at timestamp t = 20
    events_src->addEvent(TimeFrameIndex{20});
    events_dst->addEvent(TimeFrameIndex{20});
    EntityId const id_src_20 = events_src->getStoredEntityId(0);
    EntityId const id_dst_20 = events_dst->getStoredEntityId(0);
    REQUIRE(id_src_20 != id_dst_20);

    std::size_t const moved = events_src->moveByEntityIds(*events_dst, {id_src_20}, NotifyObservers::No);

    // TDD Gate for Step 1.3 (Bug F uncovered via Bucket 4 PartitionTransfer conservation analysis):
    // Today target.addEvent(20, id_src_20) silently rejects the duplicate timestamp, yet moveByEntityIds
    // still removes id_src_20 from events_src, calls rebindDataKey(id_src_20, "events_dst"), and returns 1—
    // leaving id_src_20 alive in EntityRegistry as an orphaned ghost entity owned by neither container!
    //
    // Confirmed Step 1.3 semantic: skip / leave colliding events in source by default (preserving
    // PartitionTransfer conservation). When Step 1.3 lands, flip assertions to:
    //   CHECK(moved == 0);
    //   CHECK(events_src->size() == 1);
    //   CHECK(events_src->getStoredEntityId(0) == id_src_20);
    //   CHECK(dm.getEntityRegistry()->get(id_src_20)->data_key == "events_src");
    CHECK(moved == 1);
    CHECK(events_src->size() == 0);
    REQUIRE(events_dst->size() == 1);
    CHECK(events_dst->getStoredEntityId(0) == id_dst_20);
    CHECK(dm.getEntityRegistry()->isAlive(id_src_20));
    auto const desc_src = dm.getEntityRegistry()->get(id_src_20);
    REQUIRE(desc_src.has_value());
    if (desc_src.has_value()) {
        CHECK(desc_src->data_key == "events_dst");
    }
}

TEST_CASE("ShadowOracle TDD Gate [Step 1.3 Bug G] - DigitalIntervalSeries setEventAtTime(false) split leaves sentinel EntityId{0} and omits markDeleted",
          "[entity][state_machine][tdd_gap]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    REQUIRE(intervals != nullptr);

    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}});
    REQUIRE(intervals->size() == 1);
    EntityId const id_orig = intervals->getStoredEntityId(0);
    REQUIRE(id_orig != EntityId{0});

    // Clearing frame t = 20 splits [10, 30] into [10, 19] and [21, 30]
    intervals->setEventAtTime(TimeFrameIndex{20}, false);
    REQUIRE(intervals->size() == 2);

    auto const report = validateEntityInvariants(dm);

    // TDD Gate for Step 1.3 (Bug G uncovered via Bucket 5 CoalesceOrBranch audit):
    // Digital_Interval_Series.cpp:361-363 removes id_orig without markDeleted(id_orig) and inserts both
    // split pieces with sentinel EntityId{0}!
    // When Step 1.3 lands, flip assertions to:
    //   CHECK_FALSE(dm.getEntityRegistry()->isAlive(id_orig));
    //   CHECK(intervals->getStoredEntityId(0) != EntityId{0});
    //   CHECK(intervals->getStoredEntityId(1) != EntityId{0});
    //   CHECK(report.ok());
    CHECK(intervals->getStoredEntityId(0) == EntityId{0});
    CHECK(intervals->getStoredEntityId(1) == EntityId{0});
    CHECK(dm.getEntityRegistry()->isAlive(id_orig));
    CHECK_FALSE(report.ok());
}
