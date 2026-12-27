
#include <catch2/catch_test_macros.hpp>

#include "features/LabelAssembler.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

// ============================================================================
// Helpers
// ============================================================================

namespace {

/**
 * @brief Create a DigitalIntervalSeries with given interval bounds
 *
 * Each pair in intervals_vec is (start, end) inclusive.
 * The series is assigned the given TimeFrame.
 */
std::shared_ptr<DigitalIntervalSeries> makeIntervalSeries(
        std::vector<std::pair<int64_t, int64_t>> const & intervals_vec,
        std::shared_ptr<TimeFrame> tf) {
    std::vector<TimeFrameInterval> intervals;
    intervals.reserve(intervals_vec.size());
    for (auto const & [s, e]: intervals_vec) {
        intervals.push_back(TimeFrameInterval{TimeFrameIndex(s), TimeFrameIndex(e)});
    }
    auto series = std::make_shared<DigitalIntervalSeries>(std::move(intervals));
    series->setTimeFrame(std::move(tf));
    return series;
}

/**
 * @brief Build a vector of TimeFrameIndex from a list of int64_t values
 */
std::vector<TimeFrameIndex> makeRowTimes(std::vector<int64_t> const & values) {
    std::vector<TimeFrameIndex> times;
    times.reserve(values.size());
    for (auto v: values) {
        times.emplace_back(v);
    }
    return times;
}

/**
 * @brief Register TimeEntity IDs for a set of time values and add them to a group
 *
 * @return Vector of registered EntityIds
 */
std::vector<EntityId> registerTimeEntitiesInGroup(
        EntityRegistry & registry,
        EntityGroupManager & groups,
        GroupId group_id,
        std::string const & time_key,
        std::vector<int64_t> const & time_values) {
    std::vector<EntityId> ids;
    ids.reserve(time_values.size());
    for (auto tv: time_values) {
        auto eid = registry.ensureTimeEntityId(time_key, TimeFrameIndex(tv));
        ids.push_back(eid);
        groups.addEntityToGroup(group_id, eid);
    }
    return ids;
}

/**
 * @brief Ensure a LineData container exists in @p dm at @p data_key, append lines at @p time_values,
 *        and add their container-authoritative `LineEntity` IDs to @p group_id.
 */
std::vector<EntityId> registerLineEntitiesInGroup(
        DataManager & dm,
        GroupId group_id,
        std::string const & data_key,
        std::vector<int64_t> const & time_values) {
    if (!dm.getTime(TimeKey("time")) || dm.getTime(TimeKey("time"))->getTotalFrameCount() == 0) {
        dm.setTime(TimeKey("time"), createLinearTimeFrame(100), /*overwrite=*/true);
    }
    auto lines = dm.getData<LineData>(data_key);
    if (!lines) {
        lines = std::make_shared<LineData>();
        dm.setData(data_key, lines, TimeKey("time"));
        lines = dm.getData<LineData>(data_key);
    }
    auto * groups = dm.getEntityGroupManager();
    std::vector<EntityId> ids;
    ids.reserve(time_values.size());
    Line2D const sample_line{std::vector<float>{1.0f, 2.0f}, std::vector<float>{3.0f, 4.0f}};
    for (auto const tv: time_values) {
        EntityId const eid = lines->addAtTime(ClockTicks{tv}, sample_line, NotifyObservers::No);
        ids.push_back(eid);
        groups->addEntityToGroup(group_id, eid);
    }
    return ids;
}

}// anonymous namespace

// ============================================================================
// assembleLabelsFromIntervals — binary labeling
// ============================================================================

TEST_CASE("LabelAssembler: binary labels from intervals basic", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    // Intervals: [10, 20] and [30, 40]
    auto intervals = makeIntervalSeries({{10, 20}, {30, 40}}, tf);

    auto row_times = makeRowTimes({5, 10, 15, 20, 25, 30, 35, 40, 45});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    REQUIRE(result.num_classes == 2);
    REQUIRE(result.labels.n_elem == 9);
    CHECK(result.unlabeled_count == 0);

    // Expected: outside, inside×3, outside, inside×3, outside
    CHECK(result.labels(0) == 0);// 5  → outside
    CHECK(result.labels(1) == 1);// 10 → inside (interval start)
    CHECK(result.labels(2) == 1);// 15 → inside
    CHECK(result.labels(3) == 1);// 20 → inside (interval end)
    CHECK(result.labels(4) == 0);// 25 → outside (gap)
    CHECK(result.labels(5) == 1);// 30 → inside (second interval start)
    CHECK(result.labels(6) == 1);// 35 → inside
    CHECK(result.labels(7) == 1);// 40 → inside (second interval end)
    CHECK(result.labels(8) == 0);// 45 → outside
}

TEST_CASE("LabelAssembler: binary labels class names default", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);
    auto intervals = makeIntervalSeries({{10, 20}}, tf);
    auto row_times = makeRowTimes({5, 15});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    REQUIRE(result.class_names.size() == 2);
    CHECK(result.class_names[0] == "Outside");
    CHECK(result.class_names[1] == "Inside");
}

TEST_CASE("LabelAssembler: binary labels custom class names", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);
    auto intervals = makeIntervalSeries({{10, 20}}, tf);
    auto row_times = makeRowTimes({5, 15});

    MLCore::LabelFromIntervals config;
    config.positive_class_name = "Contact";
    config.negative_class_name = "No Contact";

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times, config);

    REQUIRE(result.class_names.size() == 2);
    CHECK(result.class_names[0] == "No Contact");
    CHECK(result.class_names[1] == "Contact");
}

TEST_CASE("LabelAssembler: binary all inside", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    auto intervals = makeIntervalSeries({{0, 99}}, tf);
    auto row_times = makeRowTimes({0, 25, 50, 75, 99});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    for (arma::uword i = 0; i < result.labels.n_elem; ++i) {
        CHECK(result.labels(i) == 1);
    }
}

TEST_CASE("LabelAssembler: binary all outside", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    // Empty interval series
    auto intervals = makeIntervalSeries({}, tf);
    auto row_times = makeRowTimes({0, 25, 50, 75, 99});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    for (arma::uword i = 0; i < result.labels.n_elem; ++i) {
        CHECK(result.labels(i) == 0);
    }
}

TEST_CASE("LabelAssembler: binary single row_time", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);
    auto intervals = makeIntervalSeries({{10, 20}}, tf);
    auto row_times = makeRowTimes({15});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    REQUIRE(result.labels.n_elem == 1);
    CHECK(result.labels(0) == 1);
}

TEST_CASE("LabelAssembler: binary throws on empty row_times", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);
    auto intervals = makeIntervalSeries({{10, 20}}, tf);
    std::vector<TimeFrameIndex> empty_times;

    CHECK_THROWS_AS(
            MLCore::assembleLabelsFromIntervals(*intervals, *tf, empty_times),
            std::invalid_argument);
}

// ============================================================================
// assembleLabelsFromTimeEntityGroups — multi-class from TimeEntity groups
// ============================================================================

TEST_CASE("LabelAssembler: time entity groups binary", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    std::string const time_key = "camera";

    // Create two groups: "Contact" (class 0) and "No Contact" (class 1)
    auto g_contact = groups.createGroup("Contact");
    auto g_no_contact = groups.createGroup("No Contact");

    // Register time entities and assign to groups
    // Contact at frames 10, 15, 20
    registerTimeEntitiesInGroup(registry, groups, g_contact, time_key, {10, 15, 20});
    // No Contact at frames 5, 25, 30
    registerTimeEntitiesInGroup(registry, groups, g_no_contact, time_key, {5, 25, 30});

    auto row_times = makeRowTimes({5, 10, 15, 20, 25, 30});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g_contact, g_no_contact};
    config.time_key = time_key;

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    REQUIRE(result.num_classes == 2);
    REQUIRE(result.labels.n_elem == 6);
    CHECK(result.unlabeled_count == 0);

    CHECK(result.labels(0) == 1);// frame 5  → No Contact (class 1)
    CHECK(result.labels(1) == 0);// frame 10 → Contact (class 0)
    CHECK(result.labels(2) == 0);// frame 15 → Contact (class 0)
    CHECK(result.labels(3) == 0);// frame 20 → Contact (class 0)
    CHECK(result.labels(4) == 1);// frame 25 → No Contact (class 1)
    CHECK(result.labels(5) == 1);// frame 30 → No Contact (class 1)

    // Check class names come from group names
    REQUIRE(result.class_names.size() == 2);
    CHECK(result.class_names[0] == "Contact");
    CHECK(result.class_names[1] == "No Contact");
}

TEST_CASE("LabelAssembler: time entity groups with unlabeled rows", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    std::string const time_key = "camera";
    auto g_class0 = groups.createGroup("ClassA");

    // Only frames 10 and 20 are labeled
    registerTimeEntitiesInGroup(registry, groups, g_class0, time_key, {10, 20});

    // Row times include unlabeled frames
    auto row_times = makeRowTimes({5, 10, 15, 20, 25});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g_class0};
    config.time_key = time_key;

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    REQUIRE(result.num_classes == 1);
    CHECK(result.unlabeled_count == 3);// frames 5, 15, 25 unlabeled

    CHECK(result.labels(0) == 1);// frame 5  → unlabeled (sentinel = num_classes = 1)
    CHECK(result.labels(1) == 0);// frame 10 → ClassA (class 0)
    CHECK(result.labels(2) == 1);// frame 15 → unlabeled
    CHECK(result.labels(3) == 0);// frame 20 → ClassA (class 0)
    CHECK(result.labels(4) == 1);// frame 25 → unlabeled
}

TEST_CASE("LabelAssembler: time entity groups three classes", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    std::string const time_key = "camera";
    auto g0 = groups.createGroup("Rest");
    auto g1 = groups.createGroup("Walk");
    auto g2 = groups.createGroup("Run");

    registerTimeEntitiesInGroup(registry, groups, g0, time_key, {0, 1, 2});
    registerTimeEntitiesInGroup(registry, groups, g1, time_key, {10, 11, 12});
    registerTimeEntitiesInGroup(registry, groups, g2, time_key, {20, 21, 22});

    auto row_times = makeRowTimes({0, 1, 2, 10, 11, 12, 20, 21, 22});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g0, g1, g2};
    config.time_key = time_key;

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    REQUIRE(result.num_classes == 3);
    REQUIRE(result.labels.n_elem == 9);
    CHECK(result.unlabeled_count == 0);

    // Rest = 0, Walk = 1, Run = 2
    CHECK(result.labels(0) == 0);
    CHECK(result.labels(1) == 0);
    CHECK(result.labels(2) == 0);
    CHECK(result.labels(3) == 1);
    CHECK(result.labels(4) == 1);
    CHECK(result.labels(5) == 1);
    CHECK(result.labels(6) == 2);
    CHECK(result.labels(7) == 2);
    CHECK(result.labels(8) == 2);

    REQUIRE(result.class_names.size() == 3);
    CHECK(result.class_names[0] == "Rest");
    CHECK(result.class_names[1] == "Walk");
    CHECK(result.class_names[2] == "Run");
}

TEST_CASE("LabelAssembler: time entity groups ignores different time_key", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    auto g0 = groups.createGroup("ClassA");

    // Register entities with different time keys
    auto eid_camera = registry.ensureTimeEntityId("camera", TimeFrameIndex(10));
    auto eid_ephys = registry.ensureTimeEntityId("ephys", TimeFrameIndex(10));
    groups.addEntityToGroup(g0, eid_camera);
    groups.addEntityToGroup(g0, eid_ephys);

    auto row_times = makeRowTimes({10});

    // Only match "camera" entities
    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g0};
    config.time_key = "camera";

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    // Should find the match via the camera entity
    CHECK(result.labels(0) == 0);
    CHECK(result.unlabeled_count == 0);
}

TEST_CASE("LabelAssembler: time entity groups ignores non-TimeEntity kinds", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    auto g0 = groups.createGroup("ClassA");

    // Register a TimeEntity and a LineEntity at the same key
    auto time_eid = registry.ensureTimeEntityId("camera", TimeFrameIndex(10));
    auto line_eid = registry.mintElementId("camera", EntityKind::LineEntity);
    groups.addEntityToGroup(g0, time_eid);
    groups.addEntityToGroup(g0, line_eid);

    auto row_times = makeRowTimes({10, 20});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g0};
    config.time_key = "camera";

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    // frame 10 matched via TimeEntity, frame 20 unlabeled
    CHECK(result.labels(0) == 0);
    CHECK(result.labels(1) == 1);// sentinel = num_classes
    CHECK(result.unlabeled_count == 1);
}

TEST_CASE("LabelAssembler: time entity groups first group wins on collision", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    std::string const time_key = "camera";
    auto g0 = groups.createGroup("GroupA");
    auto g1 = groups.createGroup("GroupB");

    // Frame 10 is in both groups — g0 (label 0) should win
    registerTimeEntitiesInGroup(registry, groups, g0, time_key, {10});
    // Same entity in g1 — the entity already exists, so ensureId returns the same ID
    auto eid = registry.ensureTimeEntityId(time_key, TimeFrameIndex(10));
    groups.addEntityToGroup(g1, eid);

    auto row_times = makeRowTimes({10});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g0, g1};
    config.time_key = time_key;

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    // First group (g0) should win → label 0
    CHECK(result.labels(0) == 0);
}

TEST_CASE("LabelAssembler: time entity groups throws on empty class_groups", "[LabelAssembler]") {
    EntityRegistry const registry;
    EntityGroupManager const groups;

    auto row_times = makeRowTimes({10});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {};
    config.time_key = "camera";

    CHECK_THROWS_AS(
            MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config),
            std::invalid_argument);
}

TEST_CASE("LabelAssembler: time entity groups throws on empty row_times", "[LabelAssembler]") {
    EntityRegistry const registry;
    EntityGroupManager groups;

    auto g0 = groups.createGroup("A");
    std::vector<TimeFrameIndex> empty_times;

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g0};
    config.time_key = "camera";

    CHECK_THROWS_AS(
            MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, empty_times, config),
            std::invalid_argument);
}

// ============================================================================
// assembleLabelsFromDataEntityGroups — multi-class from data entity groups
// ============================================================================

TEST_CASE("LabelAssembler: data entity groups basic", "[LabelAssembler]") {
    DataManager dm;
    auto & groups = *dm.getEntityGroupManager();

    std::string const data_key = "whisker0";
    auto g0 = groups.createGroup("Protraction");
    auto g1 = groups.createGroup("Retraction");

    // Register LineEntity entities in hosted container at specific times
    registerLineEntitiesInGroup(dm, g0, data_key, {10, 20, 30});
    registerLineEntitiesInGroup(dm, g1, data_key, {40, 50, 60});

    auto row_times = makeRowTimes({10, 20, 30, 40, 50, 60});

    MLCore::LabelFromDataEntityGroups config;
    config.data_key = data_key;
    config.class_groups = {g0, g1};

    auto result = MLCore::assembleLabelsFromDataEntityGroups(groups, dm, row_times, config);

    REQUIRE(result.num_classes == 2);
    REQUIRE(result.labels.n_elem == 6);
    CHECK(result.unlabeled_count == 0);

    CHECK(result.labels(0) == 0);// 10 → Protraction
    CHECK(result.labels(1) == 0);// 20 → Protraction
    CHECK(result.labels(2) == 0);// 30 → Protraction
    CHECK(result.labels(3) == 1);// 40 → Retraction
    CHECK(result.labels(4) == 1);// 50 → Retraction
    CHECK(result.labels(5) == 1);// 60 → Retraction

    REQUIRE(result.class_names.size() == 2);
    CHECK(result.class_names[0] == "Protraction");
    CHECK(result.class_names[1] == "Retraction");
}

TEST_CASE("LabelAssembler: data entity groups ignores different data_key", "[LabelAssembler]") {
    DataManager dm;
    auto & groups = *dm.getEntityGroupManager();

    auto g0 = groups.createGroup("ClassA");

    registerLineEntitiesInGroup(dm, g0, "whisker0", {10});
    registerLineEntitiesInGroup(dm, g0, "whisker1", {10});

    auto row_times = makeRowTimes({10});

    MLCore::LabelFromDataEntityGroups config;
    config.data_key = "whisker0";
    config.class_groups = {g0};

    auto result = MLCore::assembleLabelsFromDataEntityGroups(groups, dm, row_times, config);

    CHECK(result.labels(0) == 0);
    CHECK(result.unlabeled_count == 0);
}

TEST_CASE("LabelAssembler: data entity groups with unlabeled rows", "[LabelAssembler]") {
    DataManager dm;
    auto & groups = *dm.getEntityGroupManager();

    auto g0 = groups.createGroup("Labeled");
    registerLineEntitiesInGroup(dm, g0, "whisker0", {10, 20});

    auto row_times = makeRowTimes({5, 10, 15, 20, 25});

    MLCore::LabelFromDataEntityGroups config;
    config.data_key = "whisker0";
    config.class_groups = {g0};

    auto result = MLCore::assembleLabelsFromDataEntityGroups(groups, dm, row_times, config);

    CHECK(result.unlabeled_count == 3);// frames 5, 15, 25
    CHECK(result.labels(0) == 1);      // sentinel = num_classes = 1
    CHECK(result.labels(1) == 0);      // labeled
    CHECK(result.labels(2) == 1);      // sentinel
    CHECK(result.labels(3) == 0);      // labeled
    CHECK(result.labels(4) == 1);      // sentinel
}

TEST_CASE("LabelAssembler: data entity groups supports PointData, DigitalEventSeries, and DigitalIntervalSeries containers",
          "[LabelAssembler]") {
    DataManager dm;
    dm.setTime(TimeKey("time"), createLinearTimeFrame(100), /*overwrite=*/true);
    auto & groups = *dm.getEntityGroupManager();
    auto const g0 = groups.createGroup("Positive");

    auto pts = std::make_shared<PointData>();
    dm.setData("pts_key", pts, TimeKey("time"));
    EntityId const p_eid =
            dm.getData<PointData>("pts_key")->addAtTime(ClockTicks{10}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
    groups.addEntityToGroup(g0, p_eid);

    auto ev = std::make_shared<DigitalEventSeries>();
    dm.setData("ev_key", ev, TimeKey("time"));
    dm.getData<DigitalEventSeries>("ev_key")->addEvent(ClockTicks{20});
    groups.addEntityToGroup(g0, dm.getData<DigitalEventSeries>("ev_key")->getStoredEntityId(0));

    auto iv = std::make_shared<DigitalIntervalSeries>();
    dm.setData("iv_key", iv, TimeKey("time"));
    dm.getData<DigitalIntervalSeries>("iv_key")->addEvent(
            ClockTicksInterval{ClockTicks{30}, ClockTicks{35}});
    groups.addEntityToGroup(g0, dm.getData<DigitalIntervalSeries>("iv_key")->getStoredEntityId(0));

    auto const row_times = makeRowTimes({10, 20, 30});

    CHECK(MLCore::assembleLabelsFromDataEntityGroups(
                  groups, dm, row_times, MLCore::LabelFromDataEntityGroups{"pts_key", {g0}})
                  .labels(0) == 0);
    CHECK(MLCore::assembleLabelsFromDataEntityGroups(
                  groups, dm, row_times, MLCore::LabelFromDataEntityGroups{"ev_key", {g0}})
                  .labels(1) == 0);
    CHECK(MLCore::assembleLabelsFromDataEntityGroups(
                  groups, dm, row_times, MLCore::LabelFromDataEntityGroups{"iv_key", {g0}})
                  .labels(2) == 0);
}

TEST_CASE("LabelAssembler: data entity groups ignores TimeEntity, ContainerEntity, and TimeFrameEntity",
          "[LabelAssembler]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("camera"), createLinearTimeFrame(50)));
    auto & groups = *dm.getEntityGroupManager();
    auto & registry = *dm.getEntityRegistry();

    auto const g0 = groups.createGroup("OnlyDiscreteElements");

    // Non-element entities sharing the exact same key ("camera") must NOT label frames 0 or 5
    auto masks = std::make_shared<MaskData>();
    dm.setData("camera", masks, TimeKey("camera"));
    auto hosted_masks = dm.getData<MaskData>("camera");
    EntityId const mask_eid = hosted_masks->addAtTime(
            ClockTicks{10},
            Mask2D{std::vector<std::uint32_t>{1U}, std::vector<std::uint32_t>{1U}},
            NotifyObservers::No);
    EntityId const container_eid = hosted_masks->containerId();
    EntityId const clock_eid = dm.resolveTimeKey(TimeKey("camera"));
    EntityId const time_eid = registry.ensureTimeEntityId(clock_eid, TimeFrameIndex(5));

    groups.addEntityToGroup(g0, container_eid);
    groups.addEntityToGroup(g0, clock_eid);
    groups.addEntityToGroup(g0, time_eid);
    groups.addEntityToGroup(g0, mask_eid);

    auto const row_times = makeRowTimes({0, 5, 10});

    MLCore::LabelFromDataEntityGroups config;
    config.data_key = "camera";
    config.class_groups = {g0};

    auto const result = MLCore::assembleLabelsFromDataEntityGroups(groups, dm, row_times, config);

    CHECK(result.unlabeled_count == 2);// frames 0 and 5 remain unlabeled (sentinel = 1)
    CHECK(result.labels(0) == 1);
    CHECK(result.labels(1) == 1);
    CHECK(result.labels(2) == 0);// frame 10 labeled via MaskEntity
}

TEST_CASE("LabelAssembler: data entity groups throws on empty class_groups", "[LabelAssembler]") {
    DataManager const dm;
    auto const & groups = *dm.getEntityGroupManager();

    auto row_times = makeRowTimes({10});

    MLCore::LabelFromDataEntityGroups config;
    config.data_key = "whisker0";
    config.class_groups = {};

    CHECK_THROWS_AS(
            MLCore::assembleLabelsFromDataEntityGroups(groups, dm, row_times, config),
            std::invalid_argument);
}

// ============================================================================
// getClassNamesFromGroups
// ============================================================================

TEST_CASE("LabelAssembler: getClassNamesFromGroups returns group names", "[LabelAssembler]") {
    EntityGroupManager groups;

    auto g1 = groups.createGroup("Contact");
    auto g2 = groups.createGroup("No Contact");
    auto g3 = groups.createGroup("Ambiguous");

    auto names = MLCore::getClassNamesFromGroups(groups, {g1, g2, g3});

    REQUIRE(names.size() == 3);
    CHECK(names[0] == "Contact");
    CHECK(names[1] == "No Contact");
    CHECK(names[2] == "Ambiguous");
}

TEST_CASE("LabelAssembler: getClassNamesFromGroups fallback for missing groups", "[LabelAssembler]") {
    EntityGroupManager groups;

    auto g1 = groups.createGroup("Existing");
    GroupId const nonexistent_id{9999};

    auto names = MLCore::getClassNamesFromGroups(groups, {g1, nonexistent_id});

    REQUIRE(names.size() == 2);
    CHECK(names[0] == "Existing");
    CHECK(names[1] == "Class_9999");
}

TEST_CASE("LabelAssembler: getClassNamesFromGroups empty input", "[LabelAssembler]") {
    EntityGroupManager const groups;

    auto names = MLCore::getClassNamesFromGroups(groups, {});

    CHECK(names.empty());
}

// ============================================================================
// countRowsInsideIntervals
// ============================================================================

TEST_CASE("LabelAssembler: countRowsInsideIntervals basic", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    auto intervals = makeIntervalSeries({{10, 20}, {30, 40}}, tf);

    auto row_times = makeRowTimes({5, 10, 15, 25, 35, 45});

    auto count = MLCore::countRowsInsideIntervals(*intervals, *tf, row_times);

    // Inside: 10, 15, 35 → count = 3
    CHECK(count == 3);
}

TEST_CASE("LabelAssembler: countRowsInsideIntervals all inside", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    auto intervals = makeIntervalSeries({{0, 99}}, tf);

    auto row_times = makeRowTimes({0, 50, 99});

    CHECK(MLCore::countRowsInsideIntervals(*intervals, *tf, row_times) == 3);
}

TEST_CASE("LabelAssembler: countRowsInsideIntervals none inside", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    auto intervals = makeIntervalSeries({}, tf);

    auto row_times = makeRowTimes({0, 50, 99});

    CHECK(MLCore::countRowsInsideIntervals(*intervals, *tf, row_times) == 0);
}

TEST_CASE("LabelAssembler: countRowsInsideIntervals empty row_times", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    auto intervals = makeIntervalSeries({{10, 20}}, tf);

    std::vector<TimeFrameIndex> empty_times;

    CHECK(MLCore::countRowsInsideIntervals(*intervals, *tf, empty_times) == 0);
}

// ============================================================================
// Edge cases
// ============================================================================

TEST_CASE("LabelAssembler: interval boundary inclusivity", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    // Single interval [10, 20]
    auto intervals = makeIntervalSeries({{10, 20}}, tf);

    // Test exact boundaries
    auto row_times = makeRowTimes({9, 10, 20, 21});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    CHECK(result.labels(0) == 0);// 9  → outside (just before)
    CHECK(result.labels(1) == 1);// 10 → inside (start boundary)
    CHECK(result.labels(2) == 1);// 20 → inside (end boundary)
    CHECK(result.labels(3) == 0);// 21 → outside (just after)
}

TEST_CASE("LabelAssembler: adjacent intervals", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);
    // Adjacent intervals: [10, 19] and [20, 29]
    auto intervals = makeIntervalSeries({{10, 19}, {20, 29}}, tf);

    auto row_times = makeRowTimes({9, 10, 19, 20, 29, 30});

    auto result = MLCore::assembleLabelsFromIntervals(*intervals, *tf, row_times);

    CHECK(result.labels(0) == 0);// 9  → outside
    CHECK(result.labels(1) == 1);// 10 → inside first
    CHECK(result.labels(2) == 1);// 19 → inside first (end)
    CHECK(result.labels(3) == 1);// 20 → inside second (start)
    CHECK(result.labels(4) == 1);// 29 → inside second (end)
    CHECK(result.labels(5) == 0);// 30 → outside
}

TEST_CASE("LabelAssembler: time entity groups with empty groups", "[LabelAssembler]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    auto g_empty = groups.createGroup("Empty");
    auto g_filled = groups.createGroup("Filled");

    registerTimeEntitiesInGroup(registry, groups, g_filled, "camera", {10, 20});

    auto row_times = makeRowTimes({10, 20});

    MLCore::LabelFromTimeEntityGroups config;
    config.class_groups = {g_empty, g_filled};
    config.time_key = "camera";

    auto result = MLCore::assembleLabelsFromTimeEntityGroups(groups, registry, row_times, config);

    // All rows should be labeled as class 1 (g_filled) since g_empty has no entities
    CHECK(result.labels(0) == 1);
    CHECK(result.labels(1) == 1);
    CHECK(result.unlabeled_count == 0);
}

// ============================================================================
// assembleLabelsFromEvents tests
// ============================================================================

TEST_CASE("LabelAssembler: binary labels from events basic", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(100);

    DigitalEventSeries events(std::vector<TimeFrameIndex>{
            TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(30)});
    events.setTimeFrame(tf);

    auto row_times = makeRowTimes({5, 10, 15, 20, 25, 30, 35});

    auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);

    REQUIRE(result.num_classes == 2);
    REQUIRE(result.labels.n_elem == 7);
    CHECK(result.unlabeled_count == 0);
    CHECK(result.class_names[0] == "NoEvent");
    CHECK(result.class_names[1] == "Event");

    CHECK(result.labels(0) == 0);// 5  → no event
    CHECK(result.labels(1) == 1);// 10 → event
    CHECK(result.labels(2) == 0);// 15 → no event
    CHECK(result.labels(3) == 1);// 20 → event
    CHECK(result.labels(4) == 0);// 25 → no event
    CHECK(result.labels(5) == 1);// 30 → event
    CHECK(result.labels(6) == 0);// 35 → no event
}

TEST_CASE("LabelAssembler: events with custom class names", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);

    DigitalEventSeries events(std::vector<TimeFrameIndex>{TimeFrameIndex(10)});
    events.setTimeFrame(tf);

    auto row_times = makeRowTimes({5, 10});

    MLCore::LabelFromEvents config;
    config.positive_class_name = "Contact";
    config.negative_class_name = "NoContact";

    auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times, config);

    REQUIRE(result.num_classes == 2);
    CHECK(result.class_names[0] == "NoContact");
    CHECK(result.class_names[1] == "Contact");
    CHECK(result.labels(0) == 0);
    CHECK(result.labels(1) == 1);
}

TEST_CASE("LabelAssembler: events all positive", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);

    DigitalEventSeries events(std::vector<TimeFrameIndex>{
            TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(30)});
    events.setTimeFrame(tf);

    auto row_times = makeRowTimes({10, 20, 30});

    auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);

    REQUIRE(result.num_classes == 2);
    CHECK(result.unlabeled_count == 0);
    for (std::size_t i = 0; i < result.labels.n_elem; ++i) {
        CHECK(result.labels(i) == 1);
    }
}

TEST_CASE("LabelAssembler: events all negative", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);

    DigitalEventSeries events;
    events.setTimeFrame(tf);
    // No events added

    auto row_times = makeRowTimes({5, 10, 15});

    auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);

    REQUIRE(result.num_classes == 2);
    CHECK(result.unlabeled_count == 0);
    for (std::size_t i = 0; i < result.labels.n_elem; ++i) {
        CHECK(result.labels(i) == 0);
    }
}

TEST_CASE("LabelAssembler: events single row", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);

    DigitalEventSeries events(std::vector<TimeFrameIndex>{TimeFrameIndex(10)});
    events.setTimeFrame(tf);

    SECTION("row matches event") {
        auto row_times = makeRowTimes({10});
        auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);
        REQUIRE(result.labels.n_elem == 1);
        CHECK(result.labels(0) == 1);
    }

    SECTION("row does not match event") {
        auto row_times = makeRowTimes({11});
        auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);
        REQUIRE(result.labels.n_elem == 1);
        CHECK(result.labels(0) == 0);
    }
}

TEST_CASE("LabelAssembler: events empty row_times throws", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(50);

    DigitalEventSeries events;
    events.setTimeFrame(tf);

    std::vector<TimeFrameIndex> empty_times;
    CHECK_THROWS_AS(
            MLCore::assembleLabelsFromEvents(events, *tf, empty_times),
            std::invalid_argument);
}

TEST_CASE("LabelAssembler: events dense", "[LabelAssembler]") {
    auto tf = createLinearTimeFrame(20);

    std::vector<TimeFrameIndex> event_times;
    // Events at even indices
    for (int i = 0; i < 20; i += 2) {
        event_times.emplace_back(i);
    }
    DigitalEventSeries events(std::move(event_times));
    events.setTimeFrame(tf);

    // Query all indices 0..19
    std::vector<int64_t> all_indices;
    all_indices.reserve(20);
    for (int i = 0; i < 20; ++i) {
        all_indices.push_back(i);
    }
    auto row_times = makeRowTimes(all_indices);

    auto result = MLCore::assembleLabelsFromEvents(events, *tf, row_times);

    REQUIRE(result.labels.n_elem == 20);
    for (std::size_t i = 0; i < 20; ++i) {
        if (i % 2 == 0) {
            CHECK(result.labels(i) == 1);
        } else {
            CHECK(result.labels(i) == 0);
        }
    }
}

// ============================================================================
// Direct RowType::EntityId Label Assembly (Multi-Whisker & Gotcha 8 Cohorts)
// ============================================================================

TEST_CASE("LabelAssembler: RowType::EntityId resolves multiple whiskers at the same TimeFrameIndex without collision",
          "[LabelAssembler][EntityId]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    GroupId const g_c1 = groups.createGroup("Whisker_C1");
    GroupId const g_c2 = groups.createGroup("Whisker_C2");

    // Two distinct LineEntity whiskers living at the EXACT same frame!
    EntityId const w1_f42 =
            registry.mintElementId("whiskers", EntityKind::LineEntity);
    EntityId const w2_f42 =
            registry.mintElementId("whiskers", EntityKind::LineEntity);
    EntityId const w_unlabeled_f42 =
            registry.mintElementId("whiskers", EntityKind::LineEntity);

    groups.addEntityToGroup(g_c1, w1_f42);
    groups.addEntityToGroup(g_c2, w2_f42);

    MLCore::LabelFromDataEntityGroups cfg;
    cfg.data_key = "whiskers";
    cfg.class_groups = {g_c1, g_c2};

    std::vector<EntityId> const row_eids{w2_f42, w1_f42, w_unlabeled_f42};
    auto const assembled =
            MLCore::assembleLabelsFromDataEntityGroups(groups, registry, row_eids, cfg);

    REQUIRE(assembled.num_classes == 2);
    REQUIRE(assembled.labels.n_elem == 3);
    CHECK(assembled.labels(0) == 1);// w2_f42 -> Whisker_C2
    CHECK(assembled.labels(1) == 0);// w1_f42 -> Whisker_C1
    CHECK(assembled.labels(2) == 2);// unlabeled sentinel
    CHECK(assembled.unlabeled_count == 1);
}

TEST_CASE("LabelAssembler: RowType::EntityId labels Gotcha 8 ContainerEntity spike-unit cohorts from ConditionFactor",
          "[LabelAssembler][EntityId][Cohort]") {
    EntityRegistry registry;
    EntityGroupManager groups;

    EntityId const u_s1_a = registry.registerContainer("unit_s1_a", DM_DataType::DigitalEvent);
    EntityId const u_s1_b = registry.registerContainer("unit_s1_b", DM_DataType::DigitalEvent);
    EntityId const u_m1_a = registry.registerContainer("unit_m1_a", DM_DataType::DigitalEvent);
    EntityId const u_dead = registry.registerContainer("unit_dead", DM_DataType::DigitalEvent);

    ConditionFactorId const region_factor = groups.createConditionFactor("Region");
    GroupId const g_s1 = groups.createFactorLevelGroup(region_factor, "S1");
    GroupId const g_m1 = groups.createFactorLevelGroup(region_factor, "M1");
    REQUIRE(g_s1.isValid());
    REQUIRE(g_m1.isValid());

    groups.addEntityToGroup(g_s1, u_s1_a);
    groups.addEntityToGroup(g_s1, u_s1_b);
    groups.addEntityToGroup(g_m1, u_m1_a);
    groups.addEntityToGroup(g_m1, u_dead);

    // Tombstone u_dead before label assembly: dead ContainerEntity must be treated as unlabeled!
    registry.markDeleted(u_dead);
    CHECK_FALSE(registry.isAlive(u_dead));

    MLCore::LabelFromDataEntityGroups cfg;
    cfg.data_key.clear();// Empty data_key matches across multi-container population cohorts
    cfg.class_groups = {g_s1, g_m1};

    std::vector<EntityId> const row_eids{u_m1_a, u_s1_a, u_dead, u_s1_b};
    auto const assembled =
            MLCore::assembleLabelsFromDataEntityGroups(groups, registry, row_eids, cfg);

    REQUIRE(assembled.num_classes == 2);
    CHECK(assembled.class_names[0] == "S1");
    CHECK(assembled.class_names[1] == "M1");
    CHECK(assembled.labels(0) == 1);// u_m1_a -> M1
    CHECK(assembled.labels(1) == 0);// u_s1_a -> S1
    CHECK(assembled.labels(2) == 2);// u_dead -> tombstoned -> unlabeled sentinel
    CHECK(assembled.labels(3) == 0);// u_s1_b -> S1
    CHECK(assembled.unlabeled_count == 1);
}
