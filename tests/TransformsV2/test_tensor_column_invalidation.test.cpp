/**
 * @file test_tensor_column_invalidation.test.cpp
 * @brief Unit tests for `TensorColumnInvalidation` (`ObserverData` -> `LazyInvalidationRelay` wiring).
 */

#include "TransformsV2/core/TensorColumnInvalidation.hpp"

#include "../fixtures/GatherAlignmentFixtures.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

using namespace Neuralyzer::TensorBuilders;

namespace {

using Neuralyzer::Test::GatherFixtures::createIdentityTimeFrameForMax;

void setDefaultIdentityTimeFrame(DataManager & dm, int64_t const max_time) {
    REQUIRE(dm.setTime(TimeKey("time"), createIdentityTimeFrameForMax(max_time), true));
}

std::shared_ptr<AnalogTimeSeries> createConstantAnalog(std::size_t const n, float const value) {
    std::vector<float> vals(n, value);
    std::vector<TimeFrameIndex> times;
    times.reserve(n);
    for (std::size_t i = 0U; i < n; ++i) {
        times.emplace_back(static_cast<int64_t>(i));
    }
    auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
    series->setTimeFrame(createIdentityTimeFrameForMax(static_cast<int64_t>(n)));
    return series;
}

}// namespace

TEST_CASE("buildInvalidationWiringFn wires observers and invalidates targeted lazy column",
          "[TensorColumnInvalidation]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("src1", createConstantAnalog(4U, 1.0f), TimeKey("time"));
    dm.setData<AnalogTimeSeries>("src2", createConstantAnalog(4U, 2.0f), TimeKey("time"));

    std::size_t col0_evals = 0U;
    std::size_t col1_evals = 0U;
    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{
            .name = "col0",
            .provider = [&dm, &col0_evals]() {
                ++col0_evals;
                auto const s = dm.getData<AnalogTimeSeries>("src1");
                auto const sp = s->getAnalogTimeSeries();
                return std::vector<float>(sp.begin(), sp.end());
            },
            .cache = {}});
    columns.push_back(ColumnSource{
            .name = "col1",
            .provider = [&dm, &col1_evals]() {
                ++col1_evals;
                auto const s = dm.getData<AnalogTimeSeries>("src2");
                auto const sp = s->getAnalogTimeSeries();
                return std::vector<float>(sp.begin(), sp.end());
            },
            .cache = {}});

    auto const wiring = buildInvalidationWiringFn(dm, {"src1", "src2"});
    auto tensor = TensorData::createFromLazyColumns(
            4U, std::move(columns), RowDescriptor::ordinal(4U), wiring);

    CHECK(tensor.getColumn(0) == std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(tensor.getColumn(1) == std::vector<float>{2.0f, 2.0f, 2.0f, 2.0f});
    CHECK(col0_evals == 1U);
    CHECK(col1_evals == 1U);

    bool observer_fired = false;
    [[maybe_unused]] auto const obs_id = tensor.addObserver([&observer_fired]() {
        observer_fired = true;
    });

    dm.getData<AnalogTimeSeries>("src1")->notifyObservers();
    CHECK(observer_fired);

    // Only column 0 recomputes; column 1 stays cached
    CHECK(tensor.getColumn(0) == std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(tensor.getColumn(1) == std::vector<float>{2.0f, 2.0f, 2.0f, 2.0f});
    CHECK(col0_evals == 2U);
    CHECK(col1_evals == 1U);
}

TEST_CASE("buildInvalidationWiringFn skips empty source keys safely",
          "[TensorColumnInvalidation]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 100);
    dm.setData<AnalogTimeSeries>("src1", createConstantAnalog(3U, 5.0f), TimeKey("time"));

    auto const wiring = buildInvalidationWiringFn(dm, {"src1", ""});

    std::vector<ColumnSource> columns;
    columns.push_back(ColumnSource{
            .name = "values",
            .provider = []() { return std::vector<float>{5.0f, 5.0f, 5.0f}; },
            .cache = {}});
    columns.push_back(ColumnSource{
            .name = "constant",
            .provider = []() { return std::vector<float>{1.0f, 2.0f, 3.0f}; },
            .cache = {}});

    auto tensor = TensorData::createFromLazyColumns(
            3U, std::move(columns), RowDescriptor::ordinal(3U), wiring);

    CHECK(tensor.getColumn(0) == std::vector<float>{5.0f, 5.0f, 5.0f});
    CHECK(tensor.getColumn(1) == std::vector<float>{1.0f, 2.0f, 3.0f});
}

TEST_CASE("buildInvalidationWiringFnForColumnEntities tracks multi-entity subscriptions, in-place revisions, and teardown",
          "[TensorColumnInvalidation]") {
    DataManager dm;
    setDefaultIdentityTimeFrame(dm, 500);
    dm.setData<AnalogTimeSeries>("primary", createConstantAnalog(2U, 10.0f), TimeKey("time"));
    auto aux_events =
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{TimeFrameIndex{100}});
    dm.setData<DigitalEventSeries>("aux_events", aux_events, TimeKey("time"));

    EntityId const primary_id = dm.resolveDataKey("primary");
    EntityId const aux_id = dm.resolveDataKey("aux_events");
    REQUIRE(primary_id.isValid());
    REQUIRE(aux_id.isValid());

    std::size_t eval_count = 0U;
    {
        std::vector<ColumnSource> cols;
        cols.push_back(ColumnSource{
                .name = "multi_dep",
                .provider = [&eval_count]() {
                    ++eval_count;
                    return std::vector<float>{static_cast<float>(eval_count), 0.0f};
                },
                .cache = {}});
        std::vector<std::vector<EntityId>> const per_col_ids{{primary_id, aux_id}};
        auto wired_tensor = TensorData::createFromLazyColumns(
                2U,
                std::move(cols),
                RowDescriptor::ordinal(2U),
                buildInvalidationWiringFnForColumnEntities(dm, per_col_ids));

        CHECK(wired_tensor.getColumn(0)[0] == 1.0f);
        CHECK(wired_tensor.getColumn(0)[0] == 1.0f);// cached

        // Secondary entity notification invalidates the column
        aux_events->addEvent(ClockTicks{200});
        CHECK(wired_tensor.getColumn(0)[0] == 2.0f);

        // Mode 2 in-place revision replaces underlying AnalogTimeSeries pointer on primary_id
        // and re-attaches the observer callback cleanly
        auto const rev = dm.reviseDataInPlace(
                primary_id,
                createConstantAnalog(2U, 20.0f),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::InPlaceRevision,
                        .allow_destructive_manual_overwrite = true});
        REQUIRE(rev.ok());
        CHECK(wired_tensor.getColumn(0)[0] == 3.0f);

        dm.getData<AnalogTimeSeries>("primary")->notifyObservers();
        CHECK(wired_tensor.getColumn(0)[0] == 4.0f);
    }

    // After wired_tensor destruction, firing upstream observers must not dangle or invoke callbacks
    aux_events->addEvent(ClockTicks{300});
    dm.getData<AnalogTimeSeries>("primary")->notifyObservers();
    CHECK(eval_count == 4U);
}
