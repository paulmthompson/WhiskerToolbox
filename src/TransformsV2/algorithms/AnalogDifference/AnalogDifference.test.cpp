/**
 * @file AnalogDifference.test.cpp
 * @brief Catch2 tests for the AnalogDifference container transform
 *
 * Tests difference methods, window lag, edge policies, irregular time indices,
 * edge cases, JSON parameter round-trip, registry integration, and pipeline loading.
 */

#include "TransformsV2/algorithms/AnalogDifference/AnalogDifference.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

namespace {

ComputeContext makeCtx() {
    return ComputeContext{};
}

std::shared_ptr<AnalogTimeSeries> makeATS(std::vector<float> data) {
    auto const n = data.size();
    return std::make_shared<AnalogTimeSeries>(std::move(data), n);
}

std::shared_ptr<AnalogTimeSeries> makeATSWithTimes(
        std::vector<float> data,
        std::vector<TimeFrameIndex> times) {
    return std::make_shared<AnalogTimeSeries>(std::move(data), std::move(times));
}

AnalogDifferenceParams makeParams(
        DifferenceMethod method,
        int window,
        DifferenceEdgePolicy edge_policy) {
    AnalogDifferenceParams params;
    params.method = method;
    params.window = window;
    params.edge_policy = edge_policy;
    return params;
}

bool isNaN(float value) {
    return std::isnan(value);
}

}// anonymous namespace

// ============================================================================
// Math Tests
// ============================================================================

TEST_CASE("AnalogDifference backward difference window=1",
          "[transforms][v2][analog_difference][math]") {
    auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 5);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE_THAT(out[1], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE_THAT(out[4], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
}

TEST_CASE("AnalogDifference forward difference window=1",
          "[transforms][v2][analog_difference][math]") {
    auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    auto const params = makeParams(DifferenceMethod::Forward, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 5);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE_THAT(out[4], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
}

TEST_CASE("AnalogDifference central difference window=1",
          "[transforms][v2][analog_difference][math]") {
    auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    auto const params = makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 4);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE_THAT(out[3], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
}

TEST_CASE("AnalogDifference backward difference window=2",
          "[transforms][v2][analog_difference][math]") {
    auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    auto const ctx = makeCtx();

    SECTION("Default PerClockTick scaling divides by exact elapsed ticks") {
        auto const params = makeParams(DifferenceMethod::Backward, 2, DifferenceEdgePolicy::Skip);
        auto const result = analogDifference(*input, params, ctx);
        REQUIRE(result != nullptr);
        REQUIRE(result->getNumSamples() == 4);

        auto const out = result->getAnalogTimeSeries();
        REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        REQUIRE_THAT(out[3], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    }

    SECTION("Opt-in PerSample scaling computes raw discrete index difference") {
        auto params = makeParams(DifferenceMethod::Backward, 2, DifferenceEdgePolicy::Skip);
        params.scaling = DerivativeScaling::PerSample;
        auto const result = analogDifference(*input, params, ctx);
        REQUIRE(result != nullptr);
        REQUIRE(result->getNumSamples() == 4);

        auto const out = result->getAnalogTimeSeries();
        REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
        REQUIRE_THAT(out[3], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
    }
}

TEST_CASE("AnalogDifference central difference window=2",
          "[transforms][v2][analog_difference][math]") {
    auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f});
    auto const params = makeParams(DifferenceMethod::Central, 2, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 2);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    REQUIRE_THAT(out[1], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
}

// ============================================================================
// Edge Policy Tests
// ============================================================================

TEST_CASE("AnalogDifference Skip edge policy omits boundary samples",
          "[transforms][v2][analog_difference][edge]") {
    auto const input = makeATS({10.0f, 20.0f, 30.0f});
    auto const params = makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 1);
    REQUIRE_THAT(result->getAnalogTimeSeries()[0], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
}

TEST_CASE("AnalogDifference NaN edge policy fills incomplete windows",
          "[transforms][v2][analog_difference][edge]") {
    auto const input = makeATS({10.0f, 20.0f, 30.0f});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::NaN);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 3);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE(isNaN(out[0]));
    REQUIRE_THAT(out[1], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
    REQUIRE_THAT(out[2], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
}

TEST_CASE("AnalogDifference Zero edge policy fills incomplete windows",
          "[transforms][v2][analog_difference][edge]") {
    auto const input = makeATS({10.0f, 20.0f, 30.0f});
    auto const params = makeParams(DifferenceMethod::Forward, 1, DifferenceEdgePolicy::Zero);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 3);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
    REQUIRE_THAT(out[1], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
    REQUIRE_THAT(out[2], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
}

TEST_CASE("AnalogDifference Clamp edge policy uses boundary samples",
          "[transforms][v2][analog_difference][edge]") {
    auto const input = makeATS({10.0f, 20.0f, 30.0f});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Clamp);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 3);

    auto const out = result->getAnalogTimeSeries();
    REQUIRE_THAT(out[0], Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    REQUIRE_THAT(out[1], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
    REQUIRE_THAT(out[2], Catch::Matchers::WithinAbs(10.0f, 1e-5f));
}

// ============================================================================
// Irregular Time Indices
// ============================================================================

TEST_CASE("AnalogDifference irregular TimeFrameIndex and ClockTicks gap splitting",
          "[transforms][v2][analog_difference][time][gaps]") {
    std::vector<float> const data = {0.0f, 5.0f, 10.0f, 15.0f};
    std::vector<TimeFrameIndex> const times = {
            TimeFrameIndex(0),
            TimeFrameIndex(10),
            TimeFrameIndex(25),
            TimeFrameIndex(100)};

    auto const input = makeATSWithTimes(data, times);
    auto const ctx = makeCtx();

    SECTION("Default respect_gaps=true splits at gaps and refuses to difference across them") {
        auto const params_skip = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip);
        CHECK(analogDifference(*input, params_skip, ctx) == nullptr);

        auto const params_nan = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::NaN);
        auto const res_nan = analogDifference(*input, params_nan, ctx);
        REQUIRE(res_nan != nullptr);
        REQUIRE(res_nan->getNumSamples() == 4U);
        for (float const v: res_nan->getAnalogTimeSeries()) {
            CHECK(isNaN(v));
        }
    }

    SECTION("Opting out via respect_gaps=false preserves irregular indices with PerClockTick scaling") {
        auto params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip);
        params.gap_policy.respect_gaps = false;

        auto const result = analogDifference(*input, params, ctx);
        REQUIRE(result != nullptr);
        REQUIRE(result->getNumSamples() == 3);

        auto const out_times = result->getTimeSeries();
        REQUIRE(out_times[0].getValue() == 10);
        REQUIRE(out_times[1].getValue() == 25);
        REQUIRE(out_times[2].getValue() == 100);

        auto const out_vals = result->getAnalogTimeSeries();
        CHECK_THAT(out_vals[0], Catch::Matchers::WithinAbs(5.0f / 10.0f, 1e-5f));
        CHECK_THAT(out_vals[1], Catch::Matchers::WithinAbs(5.0f / 15.0f, 1e-5f));
        CHECK_THAT(out_vals[2], Catch::Matchers::WithinAbs(5.0f / 75.0f, 1e-5f));
    }
}

TEST_CASE("AnalogDifference non-uniform clock jitter, hardware dropout, and segment-local Clamp",
          "[transforms][v2][analog_difference][gaps][clockticks]") {
    auto const ctx = makeCtx();

    SECTION("Within-segment jitter: PerClockTick yields exact physical velocity vs PerSample") {
        // 30 fps camera with +-1 ms jitter; constant physical velocity = 1.0 unit/tick
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 32, 66, 99, 133});
        auto input = makeATS({0.0f, 32.0f, 66.0f, 99.0f, 133.0f});
        input->setTimeFrame(tf);

        auto params_tick = makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::Skip);
        auto const res_tick = analogDifference(*input, params_tick, ctx);
        REQUIRE(res_tick != nullptr);
        REQUIRE(res_tick->getNumSamples() == 3U);
        for (float const v: res_tick->getAnalogTimeSeries()) {
            CHECK_THAT(v, Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        }

        auto params_sample = params_tick;
        params_sample.scaling = DerivativeScaling::PerSample;
        auto const res_sample = analogDifference(*input, params_sample, ctx);
        REQUIRE(res_sample != nullptr);
        // At index 2: (99 - 32) / 2 = 33.5
        CHECK_THAT(res_sample->getAnalogTimeSeries()[1], Catch::Matchers::WithinAbs(33.5f, 1e-5f));
    }

    SECTION("Hardware dropout splits dense series into two segments with segment-local Clamp") {
        // Dropout between frame 2 (20) and frame 3 (200); segment 1 has slope 1.0, segment 2 has slope 2.0
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 200, 210, 220});
        auto input = makeATS({0.0f, 10.0f, 20.0f, 1000.0f, 1020.0f, 1040.0f});
        input->setTimeFrame(tf);

        // NaN policy: segment boundary frames (0, 2, 3, 5) are NaN; interior frames (1, 4) are exact
        auto const res_nan = analogDifference(
                *input,
                makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::NaN),
                ctx);
        REQUIRE(res_nan != nullptr);
        auto const nan_vals = res_nan->getAnalogTimeSeries();
        CHECK(isNaN(nan_vals[0]));
        CHECK_THAT(nan_vals[1], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        CHECK(isNaN(nan_vals[2]));
        CHECK(isNaN(nan_vals[3]));
        CHECK_THAT(nan_vals[4], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
        CHECK(isNaN(nan_vals[5]));

        // Segment-local Clamp: frame 2 clamps to segment 1 (never reads 1000.0f), frame 3 clamps to segment 2
        auto const res_clamp = analogDifference(
                *input,
                makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::Clamp),
                ctx);
        REQUIRE(res_clamp != nullptr);
        auto const clamp_vals = res_clamp->getAnalogTimeSeries();
        CHECK_THAT(clamp_vals[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(clamp_vals[1], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(clamp_vals[2], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(clamp_vals[3], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
        CHECK_THAT(clamp_vals[4], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
        CHECK_THAT(clamp_vals[5], Catch::Matchers::WithinAbs(2.0f, 1e-5f));

        // Skip policy keeps only interior samples (indices 1 and 4)
        auto const res_skip = analogDifference(
                *input,
                makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::Skip),
                ctx);
        REQUIRE(res_skip != nullptr);
        REQUIRE(res_skip->getNumSamples() == 2U);
        CHECK(res_skip->getTimeSeries()[0] == TimeFrameIndex(1));
        CHECK(res_skip->getTimeSeries()[1] == TimeFrameIndex(4));
        CHECK_THAT(res_skip->getAnalogTimeSeries()[0], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        CHECK_THAT(res_skip->getAnalogTimeSeries()[1], Catch::Matchers::WithinAbs(2.0f, 1e-5f));
    }

    SECTION("Duplicate timestamps return NaN under PerClockTick") {
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{10, 10, 20});
        auto input = makeATS({1.0f, 5.0f, 15.0f});
        input->setTimeFrame(tf);

        auto const res = analogDifference(
                *input,
                makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip),
                ctx);
        REQUIRE(res != nullptr);
        REQUIRE(res->getNumSamples() == 2U);
        CHECK(isNaN(res->getAnalogTimeSeries()[0]));
        CHECK_THAT(res->getAnalogTimeSeries()[1], Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    }

    SECTION("DerivedPropertyCache caches GapSegmentsTag once per hosted container") {
        DataManager dm;
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 200, 210, 220});
        REQUIRE(dm.setTime(TimeKey("cam"), tf));
        auto sig = makeATS({0.f, 10.f, 20.f, 100.f, 110.f, 120.f});
        dm.setData<AnalogTimeSeries>("sig", sig, TimeKey("cam"));

        ComputeContext cached_ctx;
        cached_ctx.property_cache = &dm.propertyCache();
        REQUIRE(dm.propertyCache().entryCount() == 0U);

        auto const res = analogDifference(
                *sig,
                makeParams(DifferenceMethod::Central, 1, DifferenceEdgePolicy::NaN),
                cached_ctx);
        REQUIRE(res != nullptr);
        CHECK(dm.propertyCache().entryCount() == 1U);
    }
}

TEST_CASE("SegmentedExecution executeSegmentedAnalog short-chunk policies",
          "[transforms][v2][segmented_execution]") {
    // Two segments: [0, 2) (length 2, short) and [2, 6) (length 4, viable for min_len=4)
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 200, 210, 220, 230});
    auto input = makeATS({1.f, 2.f, 3.f, 4.f, 5.f, 6.f});
    input->setTimeFrame(tf);
    auto const & ts = *input->getTimeStorage();
    auto const vals = input->getAnalogTimeSeries();
    ComputeContext const ctx;

    auto scale_kernel = [&](Neuralyzer::Time::ContiguousIndexSegment const & seg,
                            std::vector<float> & out_vals,
                            std::vector<TimeFrameIndex> & out_times) -> bool {
        for (std::size_t i = seg.begin_idx; i < seg.end_idx; ++i) {
            out_vals.push_back(vals[i] * 10.0f);
            out_times.push_back(ts.getTimeFrameIndexAt(i));
        }
        return true;
    };

    SECTION("FillNaN fills short chunk with NaN and processes viable chunk") {
        SegmentGapPolicy policy;
        policy.short_chunk_policy = ShortChunkPolicy::FillNaN;
        auto const res = detail::executeSegmentedAnalog(*input, policy, 4U, ctx, scale_kernel);
        REQUIRE(res != nullptr);
        REQUIRE(res->getNumSamples() == 6U);
        CHECK(isNaN(res->getAnalogTimeSeries()[0]));
        CHECK(isNaN(res->getAnalogTimeSeries()[1]));
        CHECK(res->getAnalogTimeSeries()[2] == 30.0f);
        CHECK(res->getAnalogTimeSeries()[5] == 60.0f);
    }

    SECTION("FillZero fills short chunk with 0.0f") {
        SegmentGapPolicy policy;
        policy.short_chunk_policy = ShortChunkPolicy::FillZero;
        auto const res = detail::executeSegmentedAnalog(*input, policy, 4U, ctx, scale_kernel);
        REQUIRE(res != nullptr);
        REQUIRE(res->getNumSamples() == 6U);
        CHECK(res->getAnalogTimeSeries()[0] == 0.0f);
        CHECK(res->getAnalogTimeSeries()[1] == 0.0f);
        CHECK(res->getAnalogTimeSeries()[2] == 30.0f);
    }

    SECTION("DropChunk omits short chunk timestamps") {
        SegmentGapPolicy policy;
        policy.short_chunk_policy = ShortChunkPolicy::DropChunk;
        auto const res = detail::executeSegmentedAnalog(*input, policy, 4U, ctx, scale_kernel);
        REQUIRE(res != nullptr);
        REQUIRE(res->getNumSamples() == 4U);
        CHECK(res->getTimeSeries()[0] == TimeFrameIndex(2));
        CHECK(res->getAnalogTimeSeries()[0] == 30.0f);
    }
}

// ============================================================================
// Edge Cases
// ============================================================================

TEST_CASE("AnalogDifference empty input returns nullptr",
          "[transforms][v2][analog_difference][edge_case]") {
    auto const input = makeATS({});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    REQUIRE(analogDifference(*input, params, ctx) == nullptr);
}

TEST_CASE("AnalogDifference Skip with insufficient samples returns nullptr",
          "[transforms][v2][analog_difference][edge_case]") {
    auto const input = makeATS({42.0f});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::Skip);
    auto const ctx = makeCtx();

    REQUIRE(analogDifference(*input, params, ctx) == nullptr);
}

TEST_CASE("AnalogDifference NaN with single sample returns one output",
          "[transforms][v2][analog_difference][edge_case]") {
    auto const input = makeATS({42.0f});
    auto const params = makeParams(DifferenceMethod::Backward, 1, DifferenceEdgePolicy::NaN);
    auto const ctx = makeCtx();

    auto const result = analogDifference(*input, params, ctx);
    REQUIRE(result != nullptr);
    REQUIRE(result->getNumSamples() == 1);
    REQUIRE(isNaN(result->getAnalogTimeSeries()[0]));
}

// ============================================================================
// JSON Parameter Tests
// ============================================================================

TEST_CASE("AnalogDifference JSON parameter round-trip",
          "[transforms][v2][analog_difference][json]") {
    SECTION("Serialize and deserialize") {
        AnalogDifferenceParams original;
        original.method = DifferenceMethod::Central;
        original.window = 2;
        original.edge_policy = DifferenceEdgePolicy::Clamp;

        std::string const json = saveParametersToJson(original);
        auto result = loadParametersFromJson<AnalogDifferenceParams>(json);
        REQUIRE(result);

        auto const recovered = result.value();
        REQUIRE(recovered.method == DifferenceMethod::Central);
        REQUIRE(recovered.window.value() == 2);
        REQUIRE(recovered.edge_policy == DifferenceEdgePolicy::Clamp);
    }

    SECTION("Registry-based loadParametersForTransform works") {
        std::string const json = R"({"method": "Forward", "window": 3, "edge_policy": "NaN"})";
        auto params_any = loadParametersForTransform("AnalogDifference", json);
        REQUIRE(params_any.has_value());

        auto const params = std::any_cast<AnalogDifferenceParams>(params_any);
        REQUIRE(params.method == DifferenceMethod::Forward);
        REQUIRE(params.window.value() == 3);
        REQUIRE(params.edge_policy == DifferenceEdgePolicy::NaN);
    }

    SECTION("Empty JSON uses defaults") {
        auto params_any = loadParametersForTransform("AnalogDifference", "{}");
        REQUIRE(params_any.has_value());

        auto const params = std::any_cast<AnalogDifferenceParams>(params_any);
        REQUIRE(params.method == DifferenceMethod::Backward);
        REQUIRE(params.window.value() == 1);
        REQUIRE(params.edge_policy == DifferenceEdgePolicy::Skip);
    }
}

// ============================================================================
// Registry Integration Tests
// ============================================================================

TEST_CASE("AnalogDifference registry integration",
          "[transforms][v2][analog_difference][registry][container]") {
    auto & registry = ElementRegistry::instance();

    SECTION("Transform is registered as container transform") {
        REQUIRE(registry.isContainerTransform("AnalogDifference"));
        REQUIRE_FALSE(registry.hasElementTransform("AnalogDifference"));
    }

    SECTION("Can retrieve container metadata") {
        auto const * metadata = registry.getContainerMetadata("AnalogDifference");
        REQUIRE(metadata != nullptr);
        REQUIRE(metadata->name == "AnalogDifference");
        REQUIRE(metadata->category == "Signal Processing");
        REQUIRE(metadata->is_deterministic == true);
        REQUIRE(metadata->supports_cancellation == true);
    }

    SECTION("Can find transform by input type") {
        auto transforms = registry.getContainerTransformsForInputType(typeid(AnalogTimeSeries));
        REQUIRE(std::find(transforms.begin(), transforms.end(), "AnalogDifference") != transforms.end());
    }

    SECTION("Parameter schema contains expected fields") {
        auto const * schema = registry.getParameterSchema("AnalogDifference");
        REQUIRE(schema != nullptr);
        auto const * method = schema->field("method");
        auto const * window = schema->field("window");
        auto const * edge_policy = schema->field("edge_policy");
        auto const * scaling = schema->field("scaling");
        auto const * gap_policy = schema->field("gap_policy");
        REQUIRE(method != nullptr);
        REQUIRE(window != nullptr);
        REQUIRE(edge_policy != nullptr);
        REQUIRE(scaling != nullptr);
        REQUIRE(gap_policy != nullptr);
        REQUIRE(static_cast<bool>(gap_policy->nested_schema));
        CHECK_FALSE(method->tooltip.empty());
        CHECK_FALSE(window->tooltip.empty());
        CHECK_FALSE(edge_policy->tooltip.empty());
        CHECK_FALSE(scaling->tooltip.empty());
        CHECK_FALSE(gap_policy->tooltip.empty());
    }

    SECTION("Can execute via registry") {
        auto const input = makeATS({0.0f, 1.0f, 2.0f, 3.0f});
        AnalogDifferenceParams params;
        ComputeContext const ctx;

        auto result = registry.executeContainerTransform<
                AnalogTimeSeries, AnalogTimeSeries, AnalogDifferenceParams>(
                "AnalogDifference", *input, params, ctx);

        REQUIRE(result != nullptr);
        REQUIRE(result->getNumSamples() == 3);
    }
}

// ============================================================================
// Pipeline Loader Tests
// ============================================================================

TEST_CASE("AnalogDifference loadPipelineFromJson",
          "[transforms][v2][analog_difference][pipeline_loader]") {
    std::string const json = R"({
        "steps": [{
            "step_id": "step_1",
            "transform_name": "AnalogDifference",
            "parameters": {
                "method": "Central",
                "window": 1,
                "edge_policy": "Skip"
            }
        }]
    })";

    auto pipeline_result = loadPipelineFromJson(json);
    INFO("Error: " << (pipeline_result ? "" : pipeline_result.error().what()));
    REQUIRE(pipeline_result);
}
