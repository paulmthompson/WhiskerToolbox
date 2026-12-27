/**
 * @file LeafMutationCommands.test.cpp
 * @brief Unit tests for SetImageSize, CreateData, SetDigitalEventAtTime, ClearIntervalRange,
 *        and ChangeImageSize provenance.
 */

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/DataObjects/ChangeImageSize.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/ClearIntervalRange.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/SetDigitalEventAtTime.hpp"
#include "Commands/DataObjects/SetImageSize.hpp"
#include "Commands/Identity/CreateData.hpp"
#include "Commands/register_core_commands.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <numeric>
#include <vector>

namespace {

[[nodiscard]] std::shared_ptr<DataManager> makeDmWithTime(int count = 100) {
    auto dm = std::make_shared<DataManager>();
    std::vector<int> times(static_cast<std::size_t>(count));
    std::ranges::iota(times, 0);
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), true);
    return dm;
}

}// namespace

TEST_CASE("RaggedTimeSeries::setImageSize bumps version on change and is a no-op when unchanged",
          "[DataObjects][ImageSize][version]") {
    PointData pts;
    LineData lines;
    MaskData masks;

    REQUIRE(pts.version() == 1U);
    REQUIRE(lines.version() == 1U);
    REQUIRE(masks.version() == 1U);

    // No-op setting default {-1, -1} preserves version
    pts.setImageSize(ImageSize{.width = -1, .height = -1});
    lines.setImageSize(ImageSize{.width = -1, .height = -1});
    masks.setImageSize(ImageSize{.width = -1, .height = -1});
    CHECK(pts.version() == 1U);
    CHECK(lines.version() == 1U);
    CHECK(masks.version() == 1U);

    // Actual change bumps version on all three derived types (no shadow)
    pts.setImageSize(ImageSize{.width = 640, .height = 480});
    lines.setImageSize(ImageSize{.width = 640, .height = 480});
    masks.setImageSize(ImageSize{.width = 640, .height = 480});
    CHECK(pts.version() == 2U);
    CHECK(lines.version() == 2U);
    CHECK(masks.version() == 2U);

    // Setting same value again is a no-op
    pts.setImageSize(ImageSize{.width = 640, .height = 480});
    lines.setImageSize(ImageSize{.width = 640, .height = 480});
    masks.setImageSize(ImageSize{.width = 640, .height = 480});
    CHECK(pts.version() == 2U);
    CHECK(lines.version() == 2U);
    CHECK(masks.version() == 2U);
}

TEST_CASE("SetImageSize updates metadata without scaling, records OpNode, and undoes in O(1)",
          "[commands][SetImageSize]") {
    commands::register_core_commands();

    auto dm = makeDmWithTime();
    auto pb = PointData::builder();
    pb.append(TimeFrameIndex(5), Point2D<float>{10.0f, 20.0f});
    auto pts = std::move(pb).build();
    dm->setData<PointData>("pts", pts, TimeKey("time"));

    EntityId const cid = dm->resolveDataKey("pts");
    REQUIRE(cid.isValid());
    auto const * reg = dm->getEntityRegistry();

    int observer_fires = 0;
    int const cb_id = pts->addObserver([&]() { ++observer_fires; });

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    std::size_t const ops_before = reg->opNodeCount();
    commands::SetImageSize cmd(commands::SetImageSizeParams{
            .data_key = "pts",
            .image_size = ImageSize{.width = 640, .height = 480}});

    auto const exec_res = cmd.execute(ctx);
    REQUIRE(exec_res.success);
    CHECK(pts->getImageSize() == ImageSize{.width = 640, .height = 480});
    // Coordinates untouched (metadata only)
    CHECK(pts->getAtTime(ClockTicks{5}).front().x == Catch::Approx(10.0f));
    CHECK(pts->getAtTime(ClockTicks{5}).front().y == Catch::Approx(20.0f));
    CHECK(observer_fires == 1);
    CHECK(reg->opNodeCount() == ops_before + 1U);

    // Undo restores previous unset {-1, -1} sentinel
    auto const undo_res = cmd.undo(ctx);
    REQUIRE(undo_res.success);
    CHECK(pts->getImageSize() == ImageSize{.width = -1, .height = -1});
    CHECK(observer_fires == 2);
    CHECK(reg->opNodeCount() == ops_before + 2U);

    pts->removeObserver(cb_id);
}

TEST_CASE("ChangeImageSize commits provenance OpNode on rescaling", "[commands][ChangeImageSize]") {
    commands::register_core_commands();

    auto dm = makeDmWithTime();
    auto pb = PointData::builder();
    pb.append(TimeFrameIndex(1), Point2D<float>{10.0f, 20.0f});
    auto pts = std::move(pb).build();
    pts->setImageSize(ImageSize{.width = 100, .height = 100});
    dm->setData<PointData>("pts", pts, TimeKey("time"));

    auto const * reg = dm->getEntityRegistry();
    std::size_t const ops_before = reg->opNodeCount();

    commands::CommandContext ctx;
    ctx.data_manager = dm;
    commands::ChangeImageSize cmd(commands::ChangeImageSizeParams{
            .data_key = "pts",
            .width = 200,
            .height = 400});
    auto const res = cmd.execute(ctx);
    REQUIRE(res.success);
    CHECK(pts->getImageSize() == ImageSize{.width = 200, .height = 400});
    CHECK(pts->getAtTime(ClockTicks{1}).front().x == Catch::Approx(20.0f));
    CHECK(pts->getAtTime(ClockTicks{1}).front().y == Catch::Approx(80.0f));
    CHECK(reg->opNodeCount() == ops_before + 1U);
}

TEST_CASE("CreateData creates all 7 creatable types, enforces overwrite, and supports undo",
          "[commands][CreateData]") {
    commands::register_core_commands();

    auto dm = makeDmWithTime();
    commands::CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Creates each CreatableDataType with optional ImageSize and undoes cleanly") {
        struct Case {
            std::string key;
            commands::CreatableDataType type;
            DM_DataType expected_dm_type;
        };
        std::vector<Case> const cases = {
                {"c_pts", commands::CreatableDataType::Points, DM_DataType::Points},
                {"c_lin", commands::CreatableDataType::Line, DM_DataType::Line},
                {"c_msk", commands::CreatableDataType::Mask, DM_DataType::Mask},
                {"c_ana", commands::CreatableDataType::Analog, DM_DataType::Analog},
                {"c_evt", commands::CreatableDataType::DigitalEvent, DM_DataType::DigitalEvent},
                {"c_int", commands::CreatableDataType::DigitalInterval, DM_DataType::DigitalInterval},
                {"c_ten", commands::CreatableDataType::Tensor, DM_DataType::Tensor},
        };

        for (auto const & c: cases) {
            commands::CreateData cmd(commands::CreateDataParams{
                    .data_key = c.key,
                    .data_type = c.type,
                    .time_key = "time",
                    .image_size = ImageSize{.width = 320, .height = 240},
                    .overwrite = false});
            REQUIRE(cmd.execute(ctx).success);
            REQUIRE(dm->hasData(c.key));
            CHECK(dm->getType(c.key) == c.expected_dm_type);
            if (c.type == commands::CreatableDataType::Points) {
                CHECK(dm->getData<PointData>(c.key)->getImageSize() ==
                      ImageSize{.width = 320, .height = 240});
            }
            REQUIRE(cmd.undo(ctx).success);
            CHECK_FALSE(dm->hasData(c.key));
        }
    }

    SECTION("Collision fails when overwrite=false and restores previous container on undo when overwrite=true") {
        auto pb = PointData::builder();
        pb.append(TimeFrameIndex(2), Point2D<float>{3.0f, 4.0f});
        auto orig = std::move(pb).build();
        dm->setData<PointData>("shared_key", orig, TimeKey("time"));

        commands::CreateData fail_cmd(commands::CreateDataParams{
                .data_key = "shared_key",
                .data_type = commands::CreatableDataType::Line,
                .time_key = "time",
                .overwrite = false});
        CHECK_FALSE(fail_cmd.execute(ctx).success);
        CHECK(dm->getType("shared_key") == DM_DataType::Points);

        commands::CreateData replace_cmd(commands::CreateDataParams{
                .data_key = "shared_key",
                .data_type = commands::CreatableDataType::Line,
                .time_key = "time",
                .overwrite = true});
        REQUIRE(replace_cmd.execute(ctx).success);
        CHECK(dm->getType("shared_key") == DM_DataType::Line);

        REQUIRE(replace_cmd.undo(ctx).success);
        CHECK(dm->getType("shared_key") == DM_DataType::Points);
        auto restored = dm->getData<PointData>("shared_key");
        REQUIRE(restored != nullptr);
        CHECK(restored->getAtTime(ClockTicks{2}).size() == 1U);
    }
}

TEST_CASE("SetDigitalEventAtTime adds, removes, handles no-ops, and undoes cleanly",
          "[commands][SetDigitalEventAtTime]") {
    commands::register_core_commands();

    auto dm = makeDmWithTime();
    auto events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex(10)});
    dm->setData<DigitalEventSeries>("ev", events, TimeKey("time"));

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    // Add new event at 25 and undo
    commands::SetDigitalEventAtTime add_cmd(commands::SetDigitalEventAtTimeParams{
            .data_key = "ev",
            .time = 25,
            .present = true});
    REQUIRE(add_cmd.execute(ctx).success);
    CHECK(events->size() == 2U);
    REQUIRE(add_cmd.undo(ctx).success);
    CHECK(events->size() == 1U);

    // No-op add at existing 10 -> undo must NOT delete 10
    commands::SetDigitalEventAtTime noop_add(commands::SetDigitalEventAtTimeParams{
            .data_key = "ev",
            .time = 10,
            .present = true});
    REQUIRE(noop_add.execute(ctx).success);
    CHECK(events->size() == 1U);
    REQUIRE(noop_add.undo(ctx).success);
    CHECK(events->size() == 1U);

    // Remove existing event at 10 and undo
    commands::SetDigitalEventAtTime rem_cmd(commands::SetDigitalEventAtTimeParams{
            .data_key = "ev",
            .time = 10,
            .present = false});
    REQUIRE(rem_cmd.execute(ctx).success);
    CHECK(events->size() == 0U);
    REQUIRE(rem_cmd.undo(ctx).success);
    CHECK(events->size() == 1U);
    CHECK(events->getStoredEvent(0) == TimeFrameIndex(10));
}

TEST_CASE("ClearIntervalRange carves ranges in O(log N + K) with exact undo restoration",
          "[commands][ClearIntervalRange]") {
    commands::register_core_commands();

    auto dm = makeDmWithTime(200001);
    auto series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(50000)},
            TimeFrameInterval{TimeFrameIndex(60000), TimeFrameIndex(80000)},
            TimeFrameInterval{TimeFrameIndex(90000), TimeFrameIndex(150000)}});
    dm->setData<DigitalIntervalSeries>("iv", series, TimeKey("time"));

    commands::CommandContext ctx;
    ctx.data_manager = dm;

    SECTION("Carving across multiple intervals deletes middle and clips both boundaries") {
        EntityId const cid = dm->resolveDataKey("iv");
        std::uint32_t const v_root = series->version();
        auto const * reg = dm->getEntityRegistry();
        REQUIRE(reg != nullptr);

        commands::ClearIntervalRange cmd(commands::ClearIntervalRangeParams{
                .interval_key = "iv",
                .start_frame = 20000,
                .end_frame = 120000});
        REQUIRE(cmd.execute(ctx).success);
        REQUIRE(series->size() == 2U);
        CHECK(series->getStoredInterval(0) ==
              TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(19999)});
        CHECK(series->getStoredInterval(1) ==
              TimeFrameInterval{TimeFrameIndex(120001), TimeFrameIndex(150000)});

        auto const roots_left = reg->resolveElementToRoots({cid, series->version()}, 0U);
        REQUIRE(roots_left.size() == 1U);
        CHECK(roots_left[0].first == VersionedEntityId{cid, v_root});
        CHECK(roots_left[0].second == 0U);

        auto const roots_right = reg->resolveElementToRoots({cid, series->version()}, 1U);
        REQUIRE(roots_right.size() == 1U);
        CHECK(roots_right[0].first == VersionedEntityId{cid, v_root});
        CHECK(roots_right[0].second == 2U);

        REQUIRE(cmd.undo(ctx).success);
        REQUIRE(series->size() == 3U);
        CHECK(series->getStoredInterval(0) ==
              TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(50000)});
        CHECK(series->getStoredInterval(1) ==
              TimeFrameInterval{TimeFrameIndex(60000), TimeFrameIndex(80000)});
        CHECK(series->getStoredInterval(2) ==
              TimeFrameInterval{TimeFrameIndex(90000), TimeFrameIndex(150000)});

        auto const undo_roots_0 = reg->resolveElementToRoots({cid, series->version()}, 0U);
        REQUIRE(undo_roots_0.size() == 1U);
        CHECK(undo_roots_0[0].first == VersionedEntityId{cid, v_root});
        CHECK(undo_roots_0[0].second == 0U);

        auto const undo_roots_2 = reg->resolveElementToRoots({cid, series->version()}, 2U);
        REQUIRE(undo_roots_2.size() == 1U);
        CHECK(undo_roots_2[0].first == VersionedEntityId{cid, v_root});
        CHECK(undo_roots_2[0].second == 2U);
    }

    SECTION("Interior carve splits a single interval into two and undo merges back") {
        commands::ClearIntervalRange cmd(commands::ClearIntervalRangeParams{
                .interval_key = "iv",
                .start_frame = 10000,
                .end_frame = 20000});
        REQUIRE(cmd.execute(ctx).success);
        REQUIRE(series->size() == 4U);
        CHECK(series->getStoredInterval(0) ==
              TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(9999)});
        CHECK(series->getStoredInterval(1) ==
              TimeFrameInterval{TimeFrameIndex(20001), TimeFrameIndex(50000)});

        REQUIRE(cmd.undo(ctx).success);
        REQUIRE(series->size() == 3U);
        CHECK(series->getStoredInterval(0) ==
              TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(50000)});
    }
}
