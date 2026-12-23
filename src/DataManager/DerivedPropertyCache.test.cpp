/**
 * @file DerivedPropertyCache.test.cpp
 * @brief Unit and integration tests for `DerivedPropertyCache`, `AnalogMomentsTag`,
 *        `GapSegmentsTag`, and `DataManager` eager eviction hooks.
 */
#include "DerivedPropertyCache.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"
#include "DataManager.hpp"
#include "GapSegmentsTag.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct MockVersionedData {
    EntityId id{0};
    std::uint32_t ver{1U};
    double payload{0.0};

    [[nodiscard]] EntityId containerId() const noexcept { return id; }
    [[nodiscard]] std::uint32_t version() const noexcept { return ver; }
};

struct CountingExactTag {
    struct Params {
        int scale{1};
        [[nodiscard]] constexpr bool operator==(Params const &) const noexcept = default;
    };
    struct ParamsHash {
        [[nodiscard]] std::size_t operator()(Params const & p) const noexcept {
            return std::hash<int>{}(p.scale);
        }
    };
    struct Result {
        double value{0.0};
    };

    static constexpr bool depends_on_clock = false;
    inline static std::atomic<int> compute_calls{0};

    static Result compute(MockVersionedData const & data, Params const & params) {
        compute_calls.fetch_add(1, std::memory_order_relaxed);
        return Result{.value = data.payload * static_cast<double>(params.scale)};
    }
};

struct CountingFidelityTag {
    struct Params {
        [[nodiscard]] constexpr bool operator==(Params const &) const noexcept = default;
    };
    struct Result {
        double value{0.0};
        bool was_exact{false};
    };

    static constexpr bool depends_on_clock = false;
    inline static std::atomic<int> approx_calls{0};
    inline static std::atomic<int> exact_calls{0};
    inline static bool approx_reports_exact{false};

    static Result compute(MockVersionedData const & data, Params const & /*params*/) {
        exact_calls.fetch_add(1, std::memory_order_relaxed);
        return Result{.value = data.payload, .was_exact = true};
    }

    static std::pair<Result, bool> computeApproximate(
            MockVersionedData const & data,
            Params const & /*params*/) {
        approx_calls.fetch_add(1, std::memory_order_relaxed);
        if (approx_reports_exact) {
            return {Result{.value = data.payload, .was_exact = true}, true};
        }
        return {Result{.value = data.payload + 0.5, .was_exact = false}, false};
    }
};

struct CountingClockTag {
    struct Params {
        [[nodiscard]] constexpr bool operator==(Params const &) const noexcept = default;
    };
    struct Result {
        std::size_t clock_frames{0U};
        double payload{0.0};
    };

    static constexpr bool depends_on_clock = true;
    inline static std::atomic<int> compute_calls{0};

    static Result compute(
            MockVersionedData const & data,
            TimeFrame const * clock,
            Params const & /*params*/) {
        compute_calls.fetch_add(1, std::memory_order_relaxed);
        std::size_t const frames =
                (clock != nullptr) ? static_cast<std::size_t>(clock->getTotalFrameCount()) : 0U;
        return Result{.clock_frames = frames, .payload = data.payload};
    }
};

}// namespace

TEST_CASE("DerivedPropertyCache hit, miss, and in-place version overwrite",
          "[DataManager][DerivedPropertyCache]") {
    using namespace Neuralyzer;
    CountingExactTag::compute_calls.store(0);

    DerivedPropertyCache cache;
    MockVersionedData data{.id = EntityId{42U}, .ver = 1U, .payload = 10.0};

    auto const r1 = queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 2});
    REQUIRE(r1 != nullptr);
    CHECK(r1->value == 20.0);
    CHECK(CountingExactTag::compute_calls.load() == 1);
    CHECK(cache.entryCount() == 1U);

    // Second identical query is a cache hit returning the exact same shared_ptr
    auto const r2 = queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 2});
    CHECK(r2.get() == r1.get());
    CHECK(CountingExactTag::compute_calls.load() == 1);
    CHECK(cache.entryCount() == 1U);

    // Mutate payload and bump version: overwrites slot in-place with zero ghost-key buildup
    data.payload = 25.0;
    data.ver = 2U;
    auto const r3 = queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 2});
    REQUIRE(r3 != nullptr);
    CHECK(r3->value == 50.0);
    CHECK(CountingExactTag::compute_calls.load() == 2);
    CHECK(cache.entryCount() == 1U);

    // Distinct Params occupy a distinct slot in the same bucket
    auto const r4 = queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 3});
    REQUIRE(r4 != nullptr);
    CHECK(r4->value == 75.0);
    CHECK(CountingExactTag::compute_calls.load() == 3);
    CHECK(cache.entryCount() == 2U);
}

TEST_CASE("DerivedPropertyCache monotonic PropertyFidelity promotion",
          "[DataManager][DerivedPropertyCache]") {
    using namespace Neuralyzer;
    CountingFidelityTag::approx_calls.store(0);
    CountingFidelityTag::exact_calls.store(0);
    CountingFidelityTag::approx_reports_exact = false;

    DerivedPropertyCache cache;
    MockVersionedData const data{.id = EntityId{7U}, .ver = 1U, .payload = 100.0};

    SECTION("Approximate hits Approximate, Exact promotes in-place, subsequent Approximate hits Exact") {
        auto const a1 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(a1->value == 100.5);
        CHECK_FALSE(a1->was_exact);
        CHECK(CountingFidelityTag::approx_calls.load() == 1);
        CHECK(CountingFidelityTag::exact_calls.load() == 0);
        CHECK(cache.entryCount() == 1U);

        // Repeat Approximate hits cached approximate result
        auto const a2 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(a2.get() == a1.get());
        CHECK(CountingFidelityTag::approx_calls.load() == 1);
        CHECK(CountingFidelityTag::exact_calls.load() == 0);

        // Request Exact: promotes in-place without creating a second entry
        auto const e1 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Exact);
        CHECK(e1->value == 100.0);
        CHECK(e1->was_exact);
        CHECK(CountingFidelityTag::approx_calls.load() == 1);
        CHECK(CountingFidelityTag::exact_calls.load() == 1);
        CHECK(cache.entryCount() == 1U);

        // Subsequent Approximate query receives the promoted Exact entry (no downgrade)
        auto const a3 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(a3.get() == e1.get());
        CHECK(a3->was_exact);
        CHECK(CountingFidelityTag::approx_calls.load() == 1);
        CHECK(CountingFidelityTag::exact_calls.load() == 1);
    }

    SECTION("Approximate path reporting is_exact == true immediately satisfies Exact queries") {
        CountingFidelityTag::approx_reports_exact = true;

        auto const a1 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(a1->was_exact);
        CHECK(CountingFidelityTag::approx_calls.load() == 1);
        CHECK(CountingFidelityTag::exact_calls.load() == 0);

        auto const e1 = queryProperty<CountingFidelityTag>(
                &cache, data, nullptr, {}, PropertyFidelity::Exact);
        CHECK(e1.get() == a1.get());
        CHECK(CountingFidelityTag::exact_calls.load() == 0);
    }
}

TEST_CASE("DerivedPropertyCache bypasses nullptr cache, unbound data, and unbound clock",
          "[DataManager][DerivedPropertyCache]") {
    using namespace Neuralyzer;
    CountingExactTag::compute_calls.store(0);
    CountingClockTag::compute_calls.store(0);

    DerivedPropertyCache cache;

    // 1. nullptr cache always computes directly
    MockVersionedData const bound_data{.id = EntityId{11U}, .ver = 1U, .payload = 3.0};
    auto const n1 = queryProperty<CountingExactTag>(nullptr, bound_data);
    auto const n2 = queryProperty<CountingExactTag>(nullptr, bound_data);
    CHECK(n1->value == 3.0);
    CHECK(n2->value == 3.0);
    CHECK(CountingExactTag::compute_calls.load() == 2);
    CHECK(cache.entryCount() == 0U);

    // 2. Unbound container (EntityId{0}) never touches cache
    MockVersionedData const unbound_data{.id = EntityId{0U}, .ver = 1U, .payload = 5.0};
    auto const u1 = queryProperty<CountingExactTag>(&cache, unbound_data);
    auto const u2 = queryProperty<CountingExactTag>(&cache, unbound_data);
    CHECK(u1->value == 5.0);
    CHECK(u2->value == 5.0);
    CHECK(CountingExactTag::compute_calls.load() == 4);
    CHECK(cache.entryCount() == 0U);

    // 3. Clock-dependent tag with unbound stack TimeFrame bypasses cache
    TimeFrame const unbound_clock({0, 10, 20});
    REQUIRE_FALSE(unbound_clock.containerId().isValid());
    auto const c1 = queryProperty<CountingClockTag>(&cache, bound_data, &unbound_clock);
    auto const c2 = queryProperty<CountingClockTag>(&cache, bound_data, &unbound_clock);
    CHECK(c1->clock_frames == 3U);
    CHECK(c2->clock_frames == 3U);
    CHECK(CountingClockTag::compute_calls.load() == 2);
    CHECK(cache.entryCount() == 0U);
}

TEST_CASE("DerivedPropertyCache bounded per-bucket LRU eviction",
          "[DataManager][DerivedPropertyCache]") {
    using namespace Neuralyzer;
    CountingExactTag::compute_calls.store(0);

    DerivedPropertyCache cache(3U);
    MockVersionedData const data{.id = EntityId{55U}, .ver = 1U, .payload = 2.0};

    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 1}));
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 2}));
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 3}));
    REQUIRE(cache.entryCount() == 3U);
    REQUIRE(CountingExactTag::compute_calls.load() == 3);

    // Refresh scale=1 so scale=2 becomes the least recently used entry
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 1}));
    REQUIRE(CountingExactTag::compute_calls.load() == 3);

    // Inserting scale=4 evicts scale=2, keeping {1, 3, 4}
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 4}));
    CHECK(cache.entryCount() == 3U);
    CHECK(CountingExactTag::compute_calls.load() == 4);

    // 1, 3, and 4 are still cached hits
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 1}));
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 3}));
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 4}));
    CHECK(CountingExactTag::compute_calls.load() == 4);

    // 2 was evicted and must recompute
    static_cast<void>(queryProperty<CountingExactTag>(&cache, data, nullptr, {.scale = 2}));
    CHECK(CountingExactTag::compute_calls.load() == 5);
    CHECK(cache.entryCount() == 3U);
}

TEST_CASE("AnalogMomentsTag exact, NaN-safe, and deterministic approximate computation",
          "[DataManager][DerivedPropertyCache][AnalogMomentsTag]") {
    using namespace Neuralyzer;
    using Catch::Matchers::WithinAbs;
    using Catch::Matchers::WithinRel;

    SECTION("Empty series returns NaNs and zero finite_count") {
        AnalogTimeSeries const empty_series;
        auto const res = AnalogMomentsTag::compute(empty_series);
        CHECK(res.finite_count == 0U);
        CHECK(std::isnan(res.mean));
        CHECK(std::isnan(res.std_dev_population));
        CHECK(std::isnan(res.std_dev_sample));
        CHECK(std::isnan(res.min_val));
        CHECK(std::isnan(res.max_val));
    }

    SECTION("Single finite sample with non-finite values") {
        float const nan_val = std::numeric_limits<float>::quiet_NaN();
        float const inf_val = std::numeric_limits<float>::infinity();
        AnalogTimeSeries const series(
                std::vector<float>{nan_val, 7.5f, inf_val, -inf_val}, 4U);
        auto const res = AnalogMomentsTag::compute(series);
        CHECK(res.finite_count == 1U);
        CHECK_THAT(res.mean, WithinAbs(7.5, 1e-12));
        CHECK_THAT(res.std_dev_population, WithinAbs(0.0, 1e-12));
        CHECK(std::isnan(res.std_dev_sample));
        CHECK(res.min_val == 7.5f);
        CHECK(res.max_val == 7.5f);
    }

    SECTION("Known dataset exact population and sample standard deviations") {
        // Classic dataset: mean = 5.0, pop_var = 4.0 (pop_std = 2.0), sample_var = 32/7
        AnalogTimeSeries const series(
                std::vector<float>{2.0f, 4.0f, 4.0f, 4.0f, 5.0f, 5.0f, 7.0f, 9.0f}, 8U);
        auto const [approx_res, is_exact] = AnalogMomentsTag::computeApproximate(series);
        CHECK(is_exact);
        CHECK(approx_res.finite_count == 8U);
        CHECK_THAT(approx_res.mean, WithinAbs(5.0, 1e-12));
        CHECK_THAT(approx_res.std_dev_population, WithinAbs(2.0, 1e-12));
        CHECK_THAT(approx_res.std_dev_sample, WithinAbs(std::sqrt(32.0 / 7.0), 1e-12));
        CHECK(approx_res.min_val == 2.0f);
        CHECK(approx_res.max_val == 9.0f);
    }

    SECTION("Large series uses deterministic strided approximate path and promotes to Exact") {
        constexpr std::size_t kN = AnalogMomentsTag::kApproximateExactThreshold + 50'000U;
        std::vector<float> vals(kN);
        for (std::size_t i = 0U; i < kN; ++i) {
            vals[i] = std::sin(static_cast<float>(i) * 0.01f) * 3.0f + 10.0f;
        }

        DataManager dm;
        auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), kN);
        dm.setData<AnalogTimeSeries>("large_sig", series, TimeKey("time"));

        auto const [direct_approx, is_exact] = AnalogMomentsTag::computeApproximate(*series);
        CHECK_FALSE(is_exact);
        CHECK(direct_approx.finite_count < kN);

        // Cached Approximate -> deterministic and close to exact
        auto const approx_cached = queryProperty<AnalogMomentsTag>(
                &dm.propertyCache(), *series, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(approx_cached->finite_count == direct_approx.finite_count);
        CHECK_THAT(approx_cached->mean, WithinAbs(direct_approx.mean, 1e-12));
        CHECK(dm.propertyCache().entryCount() == 1U);

        // Promote in-place to Exact
        auto const exact_cached = queryProperty<AnalogMomentsTag>(
                &dm.propertyCache(), *series, nullptr, {}, PropertyFidelity::Exact);
        CHECK(exact_cached->finite_count == kN);
        CHECK(dm.propertyCache().entryCount() == 1U);
        CHECK_THAT(approx_cached->mean, WithinRel(exact_cached->mean, 0.02));
        CHECK_THAT(approx_cached->std_dev_population,
                   WithinRel(exact_cached->std_dev_population, 0.02));

        // Subsequent Approximate hits the promoted Exact entry
        auto const after_promote = queryProperty<AnalogMomentsTag>(
                &dm.propertyCache(), *series, nullptr, {}, PropertyFidelity::Approximate);
        CHECK(after_promote.get() == exact_cached.get());
    }
}

TEST_CASE("GapSegmentsTag and DataManager lifecycle eviction hooks",
          "[DataManager][DerivedPropertyCache][GapSegmentsTag]") {
    using namespace Neuralyzer;
    using namespace Neuralyzer::Time;

    DataManager dm;

    // Non-uniform clock with a hardware dropout between frame 3 (30) and frame 4 (200)
    auto clk_a = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 200, 210, 220});
    auto clk_b = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60});
    REQUIRE(dm.setTime(TimeKey("clk_a"), clk_a));
    REQUIRE(dm.setTime(TimeKey("clk_b"), clk_b));

    auto sig = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f}, 7U);
    dm.setData<AnalogTimeSeries>("sig", sig, TimeKey("clk_a"));

    auto const segs_a = queryProperty<GapSegmentsTag>(
            &dm.propertyCache(), *sig, sig->getTimeFrame().get(), ClockTicksGapSpec{});
    REQUIRE(segs_a != nullptr);
    REQUIRE(segs_a->size() == 2U);
    CHECK((*segs_a)[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 4U});
    CHECK((*segs_a)[1] == ContiguousIndexSegment{.begin_idx = 4U, .end_idx = 7U});

    // Also cache moments on the same container
    static_cast<void>(queryProperty<AnalogMomentsTag>(&dm.propertyCache(), *sig));
    CHECK(dm.propertyCache().entryCount() == 2U);

    // Rebinding clock via setTimeKey eagerly evicts entries for sig
    REQUIRE(dm.setTimeKey("sig", TimeKey("clk_b")));
    CHECK(dm.propertyCache().entryCount() == 0U);

    // Re-query on uniform clk_b -> single contiguous segment
    auto const segs_b = queryProperty<GapSegmentsTag>(
            &dm.propertyCache(), *sig, sig->getTimeFrame().get(), ClockTicksGapSpec{});
    REQUIRE(segs_b != nullptr);
    REQUIRE(segs_b->size() == 1U);
    CHECK((*segs_b)[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 7U});
    CHECK(dm.propertyCache().entryCount() == 1U);

    // Removing clk_b eagerly evicts clock-dependent entries referencing clk_b
    REQUIRE(dm.removeTime(TimeKey("clk_b")));
    CHECK(dm.propertyCache().entryCount() == 0U);

    // Re-populate under clk_a, then reviseDataInPlace -> eagerly evicted
    REQUIRE(dm.setTimeKey("sig", TimeKey("clk_a")));
    static_cast<void>(queryProperty<AnalogMomentsTag>(&dm.propertyCache(), *sig));
    REQUIRE(dm.propertyCache().entryCount() == 1U);

    EntityId const sig_cid = dm.resolveDataKey("sig");
    auto sig_v2 = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.f, 20.f, 30.f, 40.f, 50.f, 60.f, 70.f}, 7U);
    auto const rev_res = dm.reviseDataInPlace(
            sig_cid,
            DataTypeVariant{sig_v2},
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision,
                    .origin = ContainerOrigin::ManualInMemory,
                    .allow_destructive_manual_overwrite = true});
    REQUIRE(rev_res.ok());
    CHECK(dm.propertyCache().entryCount() == 0U);

    // Re-populate and test wholesale replacement via setData
    static_cast<void>(queryProperty<AnalogMomentsTag>(&dm.propertyCache(), *sig_v2));
    REQUIRE(dm.propertyCache().entryCount() == 1U);
    auto sig_v3 = std::make_shared<AnalogTimeSeries>(std::vector<float>{1.f, 2.f}, 2U);
    dm.setData<AnalogTimeSeries>("sig", sig_v3, TimeKey("clk_a"));
    CHECK(dm.propertyCache().entryCount() == 0U);

    // Re-populate and test deleteData
    static_cast<void>(queryProperty<AnalogMomentsTag>(&dm.propertyCache(), *sig_v3));
    REQUIRE(dm.propertyCache().entryCount() == 1U);
    REQUIRE(dm.deleteData("sig"));
    CHECK(dm.propertyCache().entryCount() == 0U);

    // Test TensorData RowType::TimeFrameIndex with GapSegmentsTag + in-place TensorData::setData mutation + reset()
    auto sparse_storage = TimeIndexStorageFactory::createFromTimeIndices(
            std::vector<TimeFrameIndex>{
                    TimeFrameIndex(0), TimeFrameIndex(1), TimeFrameIndex(5), TimeFrameIndex(6)});
    auto tensor = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            std::vector<float>{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f},
            4U,
            2U,
            sparse_storage,
            clk_a));
    dm.setData<TensorData>("tensor_ts", tensor, TimeKey("clk_a"));
    auto const t_segs = queryProperty<GapSegmentsTag>(
            &dm.propertyCache(), *tensor, tensor->getTimeFrame().get(), ClockTicksGapSpec{});
    REQUIRE(t_segs != nullptr);
    REQUIRE(t_segs->size() == 2U);
    CHECK((*t_segs)[0] == ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 2U});
    CHECK((*t_segs)[1] == ContiguousIndexSegment{.begin_idx = 2U, .end_idx = 4U});
    CHECK(dm.propertyCache().entryCount() == 1U);

    // Direct in-place TensorData::setData bumps version -> overwrites cache entry in place
    std::uint32_t const ver_before = tensor->version();
    tensor->setData(std::vector<float>{9.f, 8.f, 7.f, 6.f, 5.f, 4.f, 3.f, 2.f}, {4U, 2U});
    REQUIRE(tensor->version() > ver_before);
    auto const t_segs_after = queryProperty<GapSegmentsTag>(
            &dm.propertyCache(), *tensor, tensor->getTimeFrame().get(), ClockTicksGapSpec{});
    REQUIRE(t_segs_after != nullptr);
    CHECK(t_segs_after.get() != t_segs.get());
    CHECK(dm.propertyCache().entryCount() == 1U);

    // DataManager::reset() clears the entire cache
    dm.reset();
    CHECK(dm.propertyCache().entryCount() == 0U);
}

TEST_CASE("DerivedPropertyCache concurrent readers and concurrent eviction",
          "[DataManager][DerivedPropertyCache]") {
    using namespace Neuralyzer;
    using namespace Neuralyzer::Time;
    using Catch::Matchers::WithinAbs;

    DataManager dm;
    auto clk = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70});
    REQUIRE(dm.setTime(TimeKey("clk"), clk));

    auto sig = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{2.f, 4.f, 4.f, 4.f, 5.f, 5.f, 7.f, 9.f}, 8U);
    dm.setData<AnalogTimeSeries>("sig", sig, TimeKey("clk"));
    EntityId const sig_id = sig->containerId();

    std::atomic<bool> stop{false};
    std::atomic<int> mismatch_count{0};

    std::vector<std::thread> threads;
    threads.reserve(7U);

    // 6 concurrent readers mixing Approximate/Exact queries across two tags
    for (int t = 0; t < 6; ++t) {
        threads.emplace_back([&, t]() {
            for (int iter = 0; iter < 200; ++iter) {
                PropertyFidelity const fid =
                        ((iter + t) % 2 == 0) ? PropertyFidelity::Approximate
                                              : PropertyFidelity::Exact;
                auto const moments = queryProperty<AnalogMomentsTag>(
                        &dm.propertyCache(), *sig, nullptr, {}, fid);
                if (!moments || std::abs(moments->mean - 5.0) > 1e-9 ||
                    std::abs(moments->std_dev_population - 2.0) > 1e-9) {
                    mismatch_count.fetch_add(1, std::memory_order_relaxed);
                }

                auto const segs = queryProperty<GapSegmentsTag>(
                        &dm.propertyCache(), *sig, sig->getTimeFrame().get(), ClockTicksGapSpec{});
                if (!segs || segs->size() != 1U ||
                    (*segs)[0] != ContiguousIndexSegment{.begin_idx = 0U, .end_idx = 8U}) {
                    mismatch_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    // 1 concurrent evictor thread exercising write-lock contention
    threads.emplace_back([&]() {
        while (!stop.load(std::memory_order_relaxed)) {
            dm.propertyCache().evictContainer(sig_id);
            std::this_thread::yield();
        }
    });

    for (std::size_t i = 0U; i < 6U; ++i) {
        threads[i].join();
    }
    stop.store(true, std::memory_order_relaxed);
    threads[6].join();

    CHECK(mismatch_count.load() == 0);
}
