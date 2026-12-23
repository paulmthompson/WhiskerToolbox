/**
 * @file PropagatedUncertainty.test.cpp
 * @brief Unit tests for PropagatedUncertainty contracts, UncertaintyStore, and UncertaintyConsumers.
 */

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"
#include "Diagnostics/Uncertainty/UncertaintyStore.hpp"

#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Neuralyzer::Diagnostics;
using Catch::Matchers::WithinAbs;

namespace {

template<typename T>
[[nodiscard]] T requireValue(std::optional<T> opt) {
    REQUIRE(opt.has_value());
    if (opt.has_value()) {
        return std::move(opt.value());
    }
    return T{};
}

[[nodiscard]] std::shared_ptr<TensorData> makeDrawsCube(
        std::vector<float> const & row_major_knc,
        std::size_t k_draws,
        std::size_t n_rows,
        std::size_t c_cols) {
    return std::make_shared<TensorData>(TensorData::createND(
            row_major_knc,
            {AxisDescriptor{.name = "draw", .size = k_draws},
             AxisDescriptor{.name = "row", .size = n_rows},
             AxisDescriptor{.name = "feature", .size = c_cols}}));
}

[[nodiscard]] EnsembleTensor makeSimpleEnsemble() {
    // K = 5 draws, N = 2 rows, C = 2 features:
    // Row 0, col 0: draws = {10, 12, 14, 16, 18}, nominal = 13 -> mean = 14, bias = +1, sd = sqrt(10)
    // Row 1, col 0: draws = {20, 20, 20, 20, 20}, nominal = 20 -> mean = 20, bias = 0, sd = 0
    // Row 0, col 1: draws = {1, 2, 3, 4, 5},      nominal = 2  -> mean = 3,  bias = +1, sd = sqrt(2.5)
    // Row 1, col 1: draws = {100, 110, 120, 130, 140}, nominal = 120 -> mean = 120, bias = 0, sd = sqrt(250)
    std::vector<float> const cube_flat = {
            // draw 0: [row0(c0,c1), row1(c0,c1)]
            10.0f, 1.0f, 20.0f, 100.0f,
            // draw 1
            12.0f, 2.0f, 20.0f, 110.0f,
            // draw 2
            14.0f, 3.0f, 20.0f, 120.0f,
            // draw 3
            16.0f, 4.0f, 20.0f, 130.0f,
            // draw 4
            18.0f, 5.0f, 20.0f, 140.0f};

    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100});
    auto const ts = std::make_shared<SparseTimeIndexStorage>(
            std::vector<TimeFrameIndex>{TimeFrameIndex(0), TimeFrameIndex(1)});

    std::vector<float> const nom_flat = {
            13.0f, 2.0f,
            20.0f, 120.0f};
    auto const nominal = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            nom_flat, 2, 2, ts, tf, {"angle_deg", "speed"}));

    return EnsembleTensor{
            .draws = makeDrawsCube(cube_flat, 5, 2, 2),
            .nominal = nominal,
            .n_degenerate_draws = 0,
    };
}

}// namespace

TEST_CASE("PropagatedUncertainty validates EnsembleTensor structural invariants",
          "[Diagnostics][PropagatedUncertainty]") {
    auto const valid_ens = makeSimpleEnsemble();
    PropagatedUncertainty const valid_u{valid_ens};

    CHECK(isValid(valid_u));
    CHECK(numRows(valid_u) == 2);
    CHECK(numFeatures(valid_u) == 2);
    CHECK(nominalTensor(valid_u) == valid_ens.nominal);
    CHECK(rawCubeTensor(valid_u) == valid_ens.draws);

    SECTION("Null draws or null nominal fails validation") {
        PropagatedUncertainty const null_draws{EnsembleTensor{.draws = nullptr, .nominal = valid_ens.nominal}};
        PropagatedUncertainty const null_nom{EnsembleTensor{.draws = valid_ens.draws, .nominal = nullptr}};
        CHECK_FALSE(isValid(null_draws));
        CHECK_FALSE(isValid(null_nom));
        CHECK(numRows(null_draws) == 0);
        CHECK(numFeatures(null_nom) == 0);
    }

    SECTION("Rank mismatch or row/column mismatch fails validation") {
        auto const wrong_nom_rows = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2));
        PropagatedUncertainty const bad_rows{EnsembleTensor{.draws = valid_ens.draws, .nominal = wrong_nom_rows}};
        CHECK_FALSE(isValid(bad_rows));

        auto const wrong_rank = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}, 2, 2));
        PropagatedUncertainty const bad_rank{EnsembleTensor{.draws = wrong_rank, .nominal = valid_ens.nominal}};
        CHECK_FALSE(isValid(bad_rank));
    }
}

TEST_CASE("UncertaintyStore keys entries by exact VersionedEntityId and source_label",
          "[Diagnostics][UncertaintyStore]") {
    UncertaintyStore store;
    CHECK(store.empty());

    PropagatedUncertainty const u1{makeSimpleEnsemble()};
    PropagatedUncertainty const u2{makeSimpleEnsemble()};

    VersionedEntityId const cid1_v1{.id = EntityId{42}, .version = 1U};
    VersionedEntityId const cid1_v2{.id = EntityId{42}, .version = 2U};
    VersionedEntityId const cid2_v1{.id = EntityId{99}, .version = 1U};

    SECTION("Rejects invalid target, empty label, or invalid uncertainty") {
        CHECK_FALSE(store.put(VersionedEntityId{.id = EntityId{0}, .version = 1U}, "mc", u1));
        CHECK_FALSE(store.put(cid1_v1, "", u1));
        CHECK_FALSE(store.put(cid1_v1, "mc", PropagatedUncertainty{EnsembleTensor{}}));
        CHECK(store.empty());
    }

    SECTION("Exact version lookup misses automatically when edit_version advances") {
        REQUIRE(store.put(cid1_v1, "mc_64", u1));
        REQUIRE(store.put(cid1_v1, "mc_16", u2));
        REQUIRE(store.put(cid2_v1, "mc_64", u1));
        CHECK(store.size() == 3);

        CHECK(store.get(cid1_v1, "mc_64").has_value());
        CHECK(store.get(cid1_v1, "mc_16").has_value());
        CHECK_FALSE(store.get(cid1_v1, "missing").has_value());
        CHECK_FALSE(store.get(cid1_v2, "mc_64").has_value());

        auto const listed = store.listFor(cid1_v1);
        REQUIRE(listed.size() == 2);
        CHECK(listed[0].first == "mc_16");
        CHECK(listed[1].first == "mc_64");
    }

    SECTION("pruneStale and eraseContainer remove expected entries") {
        REQUIRE(store.put(cid1_v1, "mc", u1));
        REQUIRE(store.put(cid1_v2, "mc", u2));
        REQUIRE(store.put(cid2_v1, "mc", u1));

        CHECK(store.pruneStale(EntityId{42}, 2U) == 1);
        CHECK_FALSE(store.get(cid1_v1, "mc").has_value());
        CHECK(store.get(cid1_v2, "mc").has_value());
        CHECK(store.get(cid2_v1, "mc").has_value());

        CHECK(store.eraseContainer(EntityId{42}) == 1);
        CHECK(store.size() == 1);

        store.clear();
        CHECK(store.empty());
    }
}

TEST_CASE("UncertaintyConsumers extract exact quantiles, sample SD, and bias for EnsembleTensor",
          "[Diagnostics][UncertaintyConsumers]") {
    PropagatedUncertainty const u{makeSimpleEnsemble()};

    SECTION("Bounds, SD, and bias on feature column 0 at 50% and 95% confidence") {
        // Draws row 0: [10, 12, 14, 16, 18] (n=5 -> h = p * 4)
        // 50% CI -> p_lo = 0.25 (h=1 -> 12), p_hi = 0.75 (h=3 -> 16)
        auto const b50 = requireValue(extractBounds(u, 0, 0.50));
        CHECK_THAT(b50.nominal[0], WithinAbs(13.0f, 1e-5f));
        CHECK_THAT(b50.lower[0], WithinAbs(12.0f, 1e-5f));
        CHECK_THAT(b50.upper[0], WithinAbs(16.0f, 1e-5f));
        CHECK_THAT(b50.lower[1], WithinAbs(20.0f, 1e-5f));
        CHECK_THAT(b50.upper[1], WithinAbs(20.0f, 1e-5f));

        // 95% CI -> p_lo = 0.025 (h=0.1 -> 10 + 0.1*2 = 10.2), p_hi = 0.975 (h=3.9 -> 16 + 0.9*2 = 17.8)
        auto const b95 = requireValue(extractBounds(u, 0, 0.95));
        CHECK_THAT(b95.lower[0], WithinAbs(10.2f, 1e-4f));
        CHECK_THAT(b95.upper[0], WithinAbs(17.8f, 1e-4f));

        auto const sd = requireValue(extractStandardError(u, 0));
        CHECK_THAT(sd.at(0), WithinAbs(static_cast<float>(std::sqrt(10.0)), 1e-4f));
        CHECK_THAT(sd.at(1), WithinAbs(0.0f, 1e-5f));

        auto const bias = requireValue(estimateBias(u, 0));
        CHECK_THAT(bias.at(0), WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(bias.at(1), WithinAbs(0.0f, 1e-5f));
    }

    SECTION("Feature column 1 extracts independently") {
        auto const sd1 = requireValue(extractStandardError(u, 1));
        auto const bias1 = requireValue(estimateBias(u, 1));
        CHECK_THAT(sd1.at(0), WithinAbs(static_cast<float>(std::sqrt(2.5)), 1e-4f));
        CHECK_THAT(sd1.at(1), WithinAbs(static_cast<float>(std::sqrt(250.0)), 1e-4f));
        CHECK_THAT(bias1.at(0), WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(bias1.at(1), WithinAbs(0.0f, 1e-5f));
    }

    SECTION("Invalid confidence level or out-of-range feature column returns nullopt") {
        CHECK_FALSE(extractBounds(u, 2, 0.95).has_value());
        CHECK_FALSE(extractBounds(u, 0, 0.0).has_value());
        CHECK_FALSE(extractBounds(u, 0, 1.0).has_value());
        CHECK_FALSE(extractBounds(u, 0, -0.5).has_value());
        CHECK_FALSE(extractBounds(u, 0, std::numeric_limits<double>::quiet_NaN()).has_value());
        CHECK_FALSE(extractStandardError(u, 2).has_value());
        CHECK_FALSE(estimateBias(u, 2).has_value());
        CHECK_FALSE(materializeSummaryTensor2D(u, 2, 0.95).has_value());
    }
}

TEST_CASE("UncertaintyConsumers ignore isolated NaN draws per row without poisoning valid draws",
          "[Diagnostics][UncertaintyConsumers][nan]") {
    float const nan = std::numeric_limits<float>::quiet_NaN();

    // K = 4 draws, N = 3 rows, C = 1 feature:
    // Row 0: {2, NaN, 4, 6} -> 3 finite draws: mean=4, sd=2, 50% CI [3, 5]
    // Row 1: {NaN, 5, NaN, NaN} -> 1 finite draw: bounds=[5, 5], sd=NaN, bias=5-5=0
    // Row 2: {NaN, NaN, NaN, NaN} -> 0 finite draws: bounds=[NaN, NaN], sd=NaN, bias=NaN
    std::vector<float> const cube_flat = {
            2.0f, nan, nan,
            nan, 5.0f, nan,
            4.0f, nan, nan,
            6.0f, nan, nan};
    auto const nominal = std::make_shared<TensorData>(
            TensorData::createOrdinal2D(std::vector<float>{3.0f, 5.0f, 7.0f}, 3, 1, {"angle"}));

    PropagatedUncertainty const u{EnsembleTensor{
            .draws = makeDrawsCube(cube_flat, 4, 3, 1),
            .nominal = nominal,
            .n_degenerate_draws = 8,
    }};

    auto const bounds = requireValue(extractBounds(u, 0, 0.50));
    auto const sd = requireValue(extractStandardError(u, 0));
    auto const bias = requireValue(estimateBias(u, 0));

    CHECK_THAT(bounds.lower[0], WithinAbs(3.0f, 1e-5f));
    CHECK_THAT(bounds.upper[0], WithinAbs(5.0f, 1e-5f));
    CHECK_THAT(sd.at(0), WithinAbs(2.0f, 1e-5f));
    CHECK_THAT(bias.at(0), WithinAbs(1.0f, 1e-5f));

    CHECK_THAT(bounds.lower[1], WithinAbs(5.0f, 1e-5f));
    CHECK_THAT(bounds.upper[1], WithinAbs(5.0f, 1e-5f));
    CHECK(std::isnan(sd.at(1)));
    CHECK_THAT(bias.at(1), WithinAbs(0.0f, 1e-5f));

    CHECK(std::isnan(bounds.lower[2]));
    CHECK(std::isnan(bounds.upper[2]));
    CHECK(std::isnan(sd.at(2)));
    CHECK(std::isnan(bias.at(2)));
}

TEST_CASE("materializeSummaryTensor2D emits 5-column TensorData preserving all RowTypes",
          "[Diagnostics][UncertaintyConsumers][materialize]") {
    auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 50, 100});
    std::vector<float> const cube_flat = {
            10.0f, 20.0f,
            14.0f, 24.0f,
            18.0f, 28.0f};
    auto const draws = makeDrawsCube(cube_flat, 3, 2, 1);

    SECTION("RowType::TimeFrameIndex preserves TimeIndexStorage and TimeFrame") {
        auto const ts = std::make_shared<SparseTimeIndexStorage>(
                std::vector<TimeFrameIndex>{TimeFrameIndex(0), TimeFrameIndex(2)});
        auto const nom = std::make_shared<TensorData>(
                TensorData::createTimeSeries2D(std::vector<float>{12.0f, 24.0f}, 2, 1, ts, tf));
        PropagatedUncertainty const u{EnsembleTensor{.draws = draws, .nominal = nom}};

        auto const summary_ptr = requireValue(materializeSummaryTensor2D(u, 0, 0.50));
        REQUIRE(summary_ptr != nullptr);
        auto const & summary = *summary_ptr;

        CHECK(summary.ndim() == 2);
        CHECK(summary.numRows() == 2);
        CHECK(summary.numColumns() == 5);
        CHECK(summary.columnNames() == std::vector<std::string>{"nominal", "lower", "upper", "sd", "bias"});
        CHECK(summary.rowType() == RowType::TimeFrameIndex);
        CHECK(summary.rows().timeStoragePtr() == ts);
        CHECK(summary.getTimeFrame() == tf);

        auto const row0 = summary.row(0);
        CHECK_THAT(row0[0], WithinAbs(12.0f, 1e-5f));
        CHECK_THAT(row0[1], WithinAbs(12.0f, 1e-5f));
        CHECK_THAT(row0[2], WithinAbs(16.0f, 1e-5f));
        CHECK_THAT(row0[3], WithinAbs(4.0f, 1e-5f));
        CHECK_THAT(row0[4], WithinAbs(2.0f, 1e-5f));
    }

    SECTION("RowType::Interval preserves intervals and TimeFrame") {
        std::vector<TimeFrameInterval> const intervals = {
                TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(1)},
                TimeFrameInterval{TimeFrameIndex(1), TimeFrameIndex(2)}};
        auto const nom = std::make_shared<TensorData>(
                TensorData::createFromIntervals(std::vector<float>{14.0f, 24.0f}, 2, 1, intervals, tf));
        PropagatedUncertainty const u{EnsembleTensor{.draws = draws, .nominal = nom}};

        auto const summary_ptr = requireValue(materializeSummaryTensor2D(u, 0, 0.95));
        REQUIRE(summary_ptr != nullptr);
        CHECK(summary_ptr->rowType() == RowType::Interval);
        CHECK(summary_ptr->rows().intervals().size() == 2);
        CHECK(summary_ptr->getTimeFrame() == tf);
    }

    SECTION("RowType::EntityId preserves shared foreign-key EntityIds") {
        auto const ids = std::make_shared<std::vector<EntityId> const>(
                std::vector<EntityId>{EntityId{7}, EntityId{11}});
        auto const nom = std::make_shared<TensorData>(
                TensorData::createFromEntityIds(std::vector<float>{14.0f, 24.0f}, 2, 1, ids, tf));
        PropagatedUncertainty const u{EnsembleTensor{.draws = draws, .nominal = nom}};

        auto const summary_ptr = requireValue(materializeSummaryTensor2D(u, 0, 0.95));
        REQUIRE(summary_ptr != nullptr);
        CHECK(summary_ptr->rowType() == RowType::EntityId);
        CHECK(summary_ptr->rows().entityIdsPtr() == ids);
    }

    SECTION("RowType::Ordinal preserves ordinal rows") {
        auto const nom = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(std::vector<float>{14.0f, 24.0f}, 2, 1));
        PropagatedUncertainty const u{EnsembleTensor{.draws = draws, .nominal = nom}};

        auto const summary_ptr = requireValue(materializeSummaryTensor2D(u, 0, 0.95));
        REQUIRE(summary_ptr != nullptr);
        CHECK(summary_ptr->rowType() == RowType::Ordinal);
        CHECK(summary_ptr->numColumns() == 5);
    }
}

TEST_CASE("IntervalTensor validates 3-slice bounds, returns nullopt for estimateBias, and emits 4-column summary",
          "[Diagnostics][PropagatedUncertainty][IntervalTensor]") {
    // 3 slices (nominal, lower, upper), 2 rows, 1 feature; nominal_confidence_level = 0.95 (z ~= 1.959964)
    // Row 0: nominal = 90, half-width = 1.959964 * 5.0 = 9.79982 -> SD == 5.0
    // Row 1: nominal = 2,  half-width = 1.959964 * 4.0 = 7.83986 -> lower < 0 (linearized spillover!)
    float const hw0 = 1.95996398454f * 5.0f;
    float const hw1 = 1.95996398454f * 4.0f;
    std::vector<float> const bounds_flat = {
            90.0f, 2.0f,            // slice 0: nominal
            90.0f - hw0, 2.0f - hw1,// slice 1: lower
            90.0f + hw0, 2.0f + hw1 // slice 2: upper
    };
    auto const bounds_cube = makeDrawsCube(bounds_flat, 3, 2, 1);
    auto const nom = std::make_shared<TensorData>(
            TensorData::createOrdinal2D(std::vector<float>{90.0f, 2.0f}, 2, 1));

    PropagatedUncertainty const u{IntervalTensor{
            .bounds = bounds_cube,
            .nominal = nom,
            .nominal_confidence_level = 0.95,
    }};

    REQUIRE(isValid(u));
    CHECK(numRows(u) == 2);
    CHECK(numFeatures(u) == 1);
    CHECK(rawCubeTensor(u) == bounds_cube);

    // Exact coverage passthrough
    auto const b95 = requireValue(extractBounds(u, 0, 0.95));
    CHECK_THAT(b95.nominal[0], WithinAbs(90.0f, 1e-4f));
    CHECK_THAT(b95.lower[0], WithinAbs(90.0f - hw0, 1e-4f));
    CHECK_THAT(b95.upper[0], WithinAbs(90.0f + hw0, 1e-4f));

    // Rescaled 68.2689% CI (1 sigma -> half-width ~= 5.0)
    auto const b68 = requireValue(extractBounds(u, 0, 0.682689492));
    CHECK_THAT(b68.lower[0], WithinAbs(85.0f, 1e-3f));
    CHECK_THAT(b68.upper[0], WithinAbs(95.0f, 1e-3f));

    // Standard error recovers exact Gaussian SD
    auto const sd = requireValue(extractStandardError(u, 0));
    CHECK_THAT(sd[0], WithinAbs(5.0f, 1e-4f));
    CHECK_THAT(sd[1], WithinAbs(4.0f, 1e-4f));

    // Endpoint-only representation honestly reports no bias estimate!
    CHECK_FALSE(estimateBias(u, 0).has_value());

    // Materialized 2D summary has exactly 4 columns (no "bias" column)
    auto const summary = requireValue(materializeSummaryTensor2D(u, 0, 0.95));
    REQUIRE(summary != nullptr);
    CHECK(summary->numColumns() == 4);
    CHECK(summary->columnNames() == std::vector<std::string>{"nominal", "lower", "upper", "sd"});
    CHECK_THAT(summary->row(0)[3], WithinAbs(5.0f, 1e-4f));

    // Invalid slice count (!= 3) or out-of-range confidence level fails isValid()
    auto const bad_slices = makeDrawsCube(std::vector<float>(4, 1.0f), 2, 2, 1);
    CHECK_FALSE(isValid(PropagatedUncertainty{IntervalTensor{.bounds = bad_slices, .nominal = nom}}));
    CHECK_FALSE(isValid(PropagatedUncertainty{IntervalTensor{
            .bounds = bounds_cube,
            .nominal = nom,
            .nominal_confidence_level = 1.0}}));
}
