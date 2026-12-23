/**
 * @file TimeSeriesDataStore.test.cpp
 * @brief Unit tests for `TimeSeriesDataStore` integration with `DerivedPropertyCache` +
 *        `AnalogMomentsTag` and group-scaling overrides.
 */
#include "Core/TimeSeriesDataStore.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <numbers>
#include <vector>

using Catch::Approx;

TEST_CASE("TimeSeriesDataStore queries DerivedPropertyCache via AnalogMomentsTag",
          "[DataViewer][TimeSeriesDataStore][DerivedPropertyCache]") {
    DataManager dm;
    std::vector<int> ticks(100);
    for (int i = 0; i < 100; ++i) {
        ticks[static_cast<std::size_t>(i)] = i * 10;
    }
    dm.setTime(TimeKey("dv_clk"), std::make_shared<TimeFrame>(ticks));

    std::vector<float> vals(100);
    for (std::size_t i = 0U; i < vals.size(); ++i) {
        vals[i] = 10.0f + 2.0f * std::sin(2.0f * std::numbers::pi_v<float> * 0.05f * static_cast<float>(i));
    }
    auto const expected = Neuralyzer::AnalogMomentsTag::compute(
            *std::make_shared<AnalogTimeSeries>(vals, 100U));

    auto sig = std::make_shared<AnalogTimeSeries>(std::move(vals), 100U);
    dm.setData<AnalogTimeSeries>("ch0", sig, TimeKey("dv_clk"));
    auto hosted = dm.getData<AnalogTimeSeries>("ch0");
    REQUIRE(hosted != nullptr);

    DataViewer::TimeSeriesDataStore store;
    store.setPropertyCache(&dm.propertyCache());
    REQUIRE(dm.propertyCache().entryCount() == 0U);

    store.addAnalogSeries("ch0", hosted);
    CHECK(dm.propertyCache().entryCount() == 1U);

    auto const * cache = store.getAnalogDataCache("ch0");
    REQUIRE(cache != nullptr);
    CHECK(cache->is_valid());
    CHECK(cache->cached_mean == Approx(static_cast<float>(expected.mean)).margin(1e-4f));
    CHECK(cache->individual_std_dev == Approx(static_cast<float>(expected.std_dev_population)).margin(1e-4f));
    CHECK(cache->cached_std_dev == Approx(cache->individual_std_dev));
    CHECK(cache->intrinsic_scale == Approx(1.0f / (3.0f * cache->individual_std_dev)).margin(1e-5f));

    // Removing and re-adding reuses the single cached DerivedPropertyCache slot
    REQUIRE(store.removeAnalogSeries("ch0"));
    store.addAnalogSeries("ch0", hosted);
    CHECK(dm.propertyCache().entryCount() == 1U);
    auto const * cache_readded = store.getAnalogDataCache("ch0");
    REQUIRE(cache_readded != nullptr);
    CHECK(cache_readded->cached_mean == Approx(static_cast<float>(expected.mean)).margin(1e-4f));

    // Revising the hosted series in-place evicts the stale cache slot; reloading refreshes moments
    std::vector<float> shifted(100, 50.0f);
    shifted[0] = 54.0f;
    shifted[1] = 46.0f;
    {
        commands::CommandGuard const guard;
        auto revised = std::make_shared<AnalogTimeSeries>(std::move(shifted), 100U);
        auto const rev_res = dm.reviseDataInPlace(
                hosted->containerId(),
                DataTypeVariant{std::move(revised)},
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::InPlaceRevision,
                        .origin = ContainerOrigin::ManualInMemory,
                        .allow_destructive_manual_overwrite = true});
        REQUIRE(rev_res.ok());
    }
    CHECK(dm.propertyCache().entryCount() == 0U);

    store.addAnalogSeries("ch0", dm.getData<AnalogTimeSeries>("ch0"));
    store.refreshAnalogIntrinsicProperties("ch0");
    auto const * cache_refreshed = store.getAnalogDataCache("ch0");
    REQUIRE(cache_refreshed != nullptr);
    CHECK(cache_refreshed->cached_mean == Approx(50.0f).margin(1e-3f));
    CHECK(dm.propertyCache().entryCount() == 1U);
}

TEST_CASE("TimeSeriesDataStore handles large Approximate queries, Exact subsumption, and group scaling",
          "[DataViewer][TimeSeriesDataStore][DerivedPropertyCache]") {
    DataManager dm;

    SECTION("Large series uses Approximate fidelity and reuses precomputed Exact moments") {
        constexpr std::size_t n = Neuralyzer::AnalogMomentsTag::kApproximateExactThreshold + 20'000U;
        std::vector<float> vals(n);
        for (std::size_t i = 0U; i < n; ++i) {
            vals[i] = 5.0f + 3.0f * std::sin(0.01f * static_cast<float>(i));
        }
        dm.setData<AnalogTimeSeries>("long_sig", std::make_shared<AnalogTimeSeries>(std::move(vals), n), TimeKey("time"));
        auto hosted = dm.getData<AnalogTimeSeries>("long_sig");
        REQUIRE(hosted != nullptr);

        // Pre-populate Exact entry (e.g., from an upstream scientific transform)
        auto const exact_res = dm.propertyCache().query<Neuralyzer::AnalogMomentsTag>(
                *hosted, nullptr, {}, Neuralyzer::PropertyFidelity::Exact);
        REQUIRE(dm.propertyCache().entryCount() == 1U);

        DataViewer::TimeSeriesDataStore store;
        store.setPropertyCache(&dm.propertyCache());
        store.addAnalogSeries("long_sig", hosted);

        // DataViewer Approximate query reuses the Exact entry verbatim
        auto const * cache = store.getAnalogDataCache("long_sig");
        REQUIRE(cache != nullptr);
        CHECK(cache->cached_mean == Approx(static_cast<float>(exact_res->mean)).margin(1e-5f));
        CHECK(cache->individual_std_dev == Approx(static_cast<float>(exact_res->std_dev_population)).margin(1e-5f));
        CHECK(dm.propertyCache().entryCount() == 1U);
    }

    SECTION("Group scaling uses max individual_std_dev and reverts cleanly") {
        std::vector<float> low_amp(64);
        std::vector<float> high_amp(64);
        for (std::size_t i = 0U; i < 64U; ++i) {
            float const s = std::sin(2.0f * std::numbers::pi_v<float> * 0.125f * static_cast<float>(i));
            low_amp[i] = 1.0f * s;
            high_amp[i] = 10.0f * s;
        }
        dm.setData<AnalogTimeSeries>("g_0", std::make_shared<AnalogTimeSeries>(std::move(low_amp), 64U), TimeKey("time"));
        dm.setData<AnalogTimeSeries>("g_1", std::make_shared<AnalogTimeSeries>(std::move(high_amp), 64U), TimeKey("time"));

        DataViewer::TimeSeriesDataStore store;
        store.setPropertyCache(&dm.propertyCache());
        store.addAnalogSeries("g_0", dm.getData<AnalogTimeSeries>("g_0"));
        store.addAnalogSeries("g_1", dm.getData<AnalogTimeSeries>("g_1"));

        std::vector<std::string> const keys = {"g_0", "g_1"};
        float const sd0 = store.getAnalogDataCache("g_0")->individual_std_dev;
        float const sd1 = store.getAnalogDataCache("g_1")->individual_std_dev;
        REQUIRE(sd1 > sd0 * 5.0f);

        float const group_max = store.computeGroupMaxStdDev(keys);
        CHECK(group_max == Approx(sd1));

        store.applyGroupStdDev(keys, group_max);
        CHECK(store.getAnalogDataCache("g_0")->cached_std_dev == Approx(sd1));
        CHECK(store.getAnalogDataCache("g_0")->individual_std_dev == Approx(sd0));
        CHECK(store.getAnalogDataCache("g_0")->intrinsic_scale == Approx(1.0f / (3.0f * sd1)));

        store.revertToIndividualScaling(keys);
        CHECK(store.getAnalogDataCache("g_0")->cached_std_dev == Approx(sd0));
        CHECK(store.getAnalogDataCache("g_0")->intrinsic_scale == Approx(1.0f / (3.0f * sd0)));
    }

    SECTION("Detached nullptr cache and empty/NaN series remain safe") {
        DataViewer::TimeSeriesDataStore store;
        // _property_cache left as nullptr
        float const nan_val = std::numeric_limits<float>::quiet_NaN();
        auto nan_sig = std::make_shared<AnalogTimeSeries>(std::vector<float>{nan_val, nan_val}, 2U);
        store.addAnalogSeries("all_nan", nan_sig);
        auto const * cache = store.getAnalogDataCache("all_nan");
        REQUIRE(cache != nullptr);
        CHECK(cache->cached_mean == 0.0f);
        CHECK(cache->cached_std_dev == 0.0f);
        CHECK(cache->intrinsic_scale == 1.0f);
    }
}
