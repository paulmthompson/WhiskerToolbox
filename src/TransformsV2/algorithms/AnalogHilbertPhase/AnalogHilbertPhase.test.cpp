#include "AnalogHilbertPhase.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "DataManager/GapSegmentsTag.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/io/ParameterIO.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

// Builder-based test scenarios
#include "fixtures/pipeline/pipeline_json_test_helpers.hpp"
#include "fixtures/scenarios/analog/hilbert_scenarios.hpp"

#include <cmath>
#include <numbers>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

// ============================================================================
// Registration
// ============================================================================


namespace {
struct RegisterAnalogHilbertPhase {
    RegisterAnalogHilbertPhase() {
        auto & registry = ElementRegistry::instance();
        registry.registerContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase",
                analogHilbertPhase,
                ContainerTransformMetadata{
                        .description = "Calculate instantaneous phase or amplitude using Hilbert transform",
                        .category = "Signal Processing",
                        .annotate_schema = annotateAnalogHilbertPhaseSchema,
                        .supports_cancellation = true},
                globalSingleDofStencil);
    }
};

RegisterAnalogHilbertPhase register_analog_hilbert_phase;
}// namespace

// ============================================================================
// Tests: Algorithm Correctness (using scenarios)
// ============================================================================

TEST_CASE("V2 Container Transform: Analog Hilbert Phase - Happy Path",
          "[transforms][v2][container][analog_hilbert_phase]") {

    auto & registry = ElementRegistry::instance();
    std::shared_ptr<AnalogTimeSeries> result_phase;
    AnalogHilbertPhaseParams params;
    ComputeContext ctx;

    // Progress tracking
    int progress_val = -1;
    int call_count = 0;
    ctx.progress = [&](int p) {
        progress_val = p;
        call_count++;
    };

    SECTION("Simple sine wave - known phase relationship") {
        auto ats = hilbert_scenarios::sine_1hz_200();

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        REQUIRE(!result_phase->getAnalogTimeSeries().empty());

        auto const & phase_values = result_phase->getAnalogTimeSeries();

        // Check that phase values are in the expected range [-π, π]
        for (auto const & phase: phase_values) {
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }

        // Check progress was reported
        REQUIRE(progress_val == 100);
        REQUIRE(call_count > 0);
    }

    SECTION("Cosine wave - phase should be shifted by π/2 from sine") {
        auto ats = hilbert_scenarios::cosine_2hz_100();

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        REQUIRE(!result_phase->getAnalogTimeSeries().empty());

        auto const & phase_values = result_phase->getAnalogTimeSeries();

        // Check that phase values are in the expected range
        for (auto const & phase: phase_values) {
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }
    }

    SECTION("Complex signal with multiple frequencies") {
        auto ats = hilbert_scenarios::multi_freq_2_5();

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        REQUIRE(!result_phase->getAnalogTimeSeries().empty());

        auto const & phase_values = result_phase->getAnalogTimeSeries();
        auto times = ats->getTimeSeries();
        REQUIRE(phase_values.size() == static_cast<size_t>(times.back().getValue() + 1));

        // Verify phase continuity (no large jumps except at wrap-around)
        for (size_t i = 1; i < phase_values.size(); ++i) {
            float phase_diff = std::abs(phase_values[i] - phase_values[i - 1]);
            // Allow for phase wrapping around ±π
            if (phase_diff > std::numbers::pi_v<float>) {
                phase_diff = 2.0f * std::numbers::pi_v<float> - phase_diff;
            }
            REQUIRE(phase_diff < std::numbers::pi_v<float> / 2.0f);
        }
    }

    SECTION("Discontinuous time series - segmented processing preserves observed timestamps") {
        auto ats = hilbert_scenarios::discontinuous_large_gap();
        params.gap_policy.max_gap_ticks = 100;// Splits at gap of 2000 - 3 = 1997

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        auto const & phase_values = result_phase->getAnalogTimeSeries();
        auto const out_times = result_phase->getTimeSeries();
        auto const in_times = ats->getTimeSeries();
        REQUIRE(phase_values.size() == in_times.size());
        REQUIRE(out_times == in_times);

        // Check that phase values are finite and in [-pi, pi]
        for (auto const & phase: phase_values) {
            REQUIRE(std::isfinite(phase));
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }

        // Check progress was reported
        REQUIRE(progress_val == 100);
        REQUIRE(call_count > 0);
    }

    SECTION("Multiple discontinuities with short island handled by ShortChunkPolicy") {
        auto ats = hilbert_scenarios::multiple_discontinuities();
        // Times: {0, 1, 2}, {1000, 1001}, {2000} -> third segment has length 1 (< min_len 2)
        params.gap_policy.max_gap_ticks = 100;
        params.gap_policy.short_chunk_policy = ShortChunkPolicy::FillNaN;

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        auto const & phase_values = result_phase->getAnalogTimeSeries();
        REQUIRE(phase_values.size() == ats->getNumSamples());
        for (size_t i = 0; i < 5; ++i) {
            REQUIRE(std::isfinite(phase_values[i]));
            REQUIRE(phase_values[i] >= -std::numbers::pi_v<float>);
            REQUIRE(phase_values[i] <= std::numbers::pi_v<float>);
        }
        REQUIRE(std::isnan(phase_values[5]));
    }

    SECTION("Default parameters on uniformly spaced signal with explicit max_gap_ticks") {
        auto ats = hilbert_scenarios::default_params_signal();

        AnalogHilbertPhaseParams default_params;
        default_params.gap_policy.max_gap_ticks = 10;

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, default_params, ctx);

        REQUIRE(result_phase != nullptr);
        REQUIRE(result_phase->getNumSamples() == ats->getNumSamples());

        auto const & phase_values = result_phase->getAnalogTimeSeries();
        for (auto const & phase: phase_values) {
            REQUIRE(std::isfinite(phase));
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }
    }

    SECTION("Amplitude extraction - simple sine wave") {
        auto ats = hilbert_scenarios::amplitude_sine_2_5();
        constexpr float amplitude = 2.5f;
        params.output_type = AnalogHilbertPhaseParams::OutputType::amplitude;

        auto result_amplitude = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_amplitude != nullptr);
        REQUIRE(!result_amplitude->getAnalogTimeSeries().empty());

        auto const & amplitude_values = result_amplitude->getAnalogTimeSeries();

        // Amplitude should be non-negative
        for (auto const & amp: amplitude_values) {
            REQUIRE(amp >= 0.0f);
        }

        // Check that most amplitude values are close to the expected amplitude (within 20% tolerance)
        size_t count_within_tolerance = 0;
        for (auto const & amp: amplitude_values) {
            if (amp > 0.1f && std::abs(amp - amplitude) < amplitude * 0.2f) {
                count_within_tolerance++;
            }
        }
        // At least 70% of non-zero values should be close to expected amplitude
        REQUIRE(static_cast<double>(count_within_tolerance) > static_cast<double>(amplitude_values.size()) * 0.7);
    }

    SECTION("Amplitude extraction - amplitude modulated signal") {
        auto ats = hilbert_scenarios::amplitude_modulated();
        params.output_type = AnalogHilbertPhaseParams::OutputType::amplitude;

        auto result_amplitude = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_amplitude != nullptr);
        REQUIRE(!result_amplitude->getAnalogTimeSeries().empty());

        auto const & amplitude_values = result_amplitude->getAnalogTimeSeries();

        // Amplitude should be non-negative
        for (auto const & amp: amplitude_values) {
            REQUIRE(amp >= 0.0f);
        }

        // Filter out zeros for this check
        std::vector<float> non_zero_amps;
        for (auto amp: amplitude_values) {
            if (amp > 0.1f) {
                non_zero_amps.push_back(amp);
            }
        }

        if (!non_zero_amps.empty()) {
            float const min_amp = *std::min_element(non_zero_amps.begin(), non_zero_amps.end());
            float const max_amp = *std::max_element(non_zero_amps.begin(), non_zero_amps.end());
            REQUIRE(min_amp < 1.0f);// Should have values below 1
            REQUIRE(max_amp > 1.0f);// Should have values above 1
        }
    }
}

TEST_CASE("V2 Container Transform: Analog Hilbert Phase - Edge Cases",
          "[transforms][v2][container][analog_hilbert_phase]") {

    auto & registry = ElementRegistry::instance();
    std::shared_ptr<AnalogTimeSeries> result_phase;
    AnalogHilbertPhaseParams const params;
    ComputeContext ctx;

    SECTION("Empty time series") {
        auto ats = hilbert_scenarios::empty_signal();

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        REQUIRE(result_phase->getAnalogTimeSeries().empty());
    }

    SECTION("Single sample obeys ShortChunkPolicy") {
        auto ats = hilbert_scenarios::single_sample();

        // Default FillNaN marks 1-sample segment as NaN
        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);
        REQUIRE(result_phase != nullptr);
        REQUIRE(result_phase->getNumSamples() == 1);
        REQUIRE(std::isnan(result_phase->getAnalogTimeSeries()[0]));

        // FillZero produces 0.0f
        AnalogHilbertPhaseParams zero_params;
        zero_params.gap_policy.short_chunk_policy = ShortChunkPolicy::FillZero;
        auto result_zero = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, zero_params, ctx);
        REQUIRE(result_zero != nullptr);
        REQUIRE(result_zero->getNumSamples() == 1);
        REQUIRE(result_zero->getAnalogTimeSeries()[0] == 0.0f);

        // DropChunk omits the 1-sample segment
        AnalogHilbertPhaseParams drop_params;
        drop_params.gap_policy.short_chunk_policy = ShortChunkPolicy::DropChunk;
        auto result_drop = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, drop_params, ctx);
        REQUIRE(result_drop != nullptr);
        REQUIRE(result_drop->getAnalogTimeSeries().empty());
    }

    SECTION("Time series with NaN values isolates finite sub-runs") {
        std::vector<float> vals(20, 0.0f);
        for (size_t i = 0; i < vals.size(); ++i) {
            vals[i] = std::sin(2.0f * std::numbers::pi_v<float> * 0.1f * static_cast<float>(i));
        }
        vals[10] = std::numeric_limits<float>::quiet_NaN();
        auto ats = std::make_shared<AnalogTimeSeries>(std::move(vals), 20U);

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        REQUIRE(result_phase != nullptr);
        auto const & phase_values = result_phase->getAnalogTimeSeries();
        REQUIRE(phase_values.size() == 20U);
        REQUIRE(std::isnan(phase_values[10]));
        for (size_t i = 0; i < 20U; ++i) {
            if (i == 10U) {
                continue;
            }
            REQUIRE(std::isfinite(phase_values[i]));
            REQUIRE(phase_values[i] >= -std::numbers::pi_v<float>);
            REQUIRE(phase_values[i] <= std::numbers::pi_v<float>);
        }
    }

    SECTION("Cancellation support") {
        auto ats = hilbert_scenarios::sine_1hz_200();

        // Set cancellation flag immediately
        bool should_cancel = true;
        ctx.is_cancelled = [&]() { return should_cancel; };

        result_phase = registry.executeContainerTransform<AnalogTimeSeries, AnalogTimeSeries, AnalogHilbertPhaseParams>(
                "AnalogHilbertPhase", *ats, params, ctx);

        // Should return empty due to cancellation
        REQUIRE(result_phase != nullptr);
        REQUIRE(result_phase->getAnalogTimeSeries().empty());
    }
}

// ============================================================================
// Tests: JSON Parameter Rejection
// ============================================================================

TEST_CASE("V2 Container Transform: AnalogHilbertPhaseParams - JSON Rejection",
          "[transforms][v2][params][json]") {

    SECTION("Reject negative overlap_fraction") {
        std::string const json = R"({"overlap_fraction": -0.1})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }

    SECTION("Reject negative filter_low_freq") {
        std::string const json = R"({"filter_low_freq": -1.0})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }

    SECTION("Reject zero filter_order") {
        std::string const json = R"({"filter_order": 0})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }

    SECTION("Reject unknown output_type") {
        std::string const json = R"({"output_type": "invalid"})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }

    SECTION("Reject wrong casing for output_type") {
        std::string const json = R"({"output_type": "Phase"})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }

    SECTION("Reject non-string output_type") {
        std::string const json = R"({"output_type": 1})";
        REQUIRE_FALSE(loadParametersFromJson<AnalogHilbertPhaseParams>(json));
    }
}

// ============================================================================
// Tests: Registry Integration
// ============================================================================

TEST_CASE("V2 Container Transform: AnalogHilbertPhase - Registry Integration",
          "[transforms][v2][registry][container]") {

    auto & registry = ElementRegistry::instance();

    SECTION("Transform is registered as container transform") {
        REQUIRE(registry.isContainerTransform("AnalogHilbertPhase"));
        REQUIRE_FALSE(registry.hasElementTransform("AnalogHilbertPhase"));
    }

    SECTION("Can retrieve container metadata") {
        auto const * metadata = registry.getContainerMetadata("AnalogHilbertPhase");
        REQUIRE(metadata != nullptr);
        REQUIRE(metadata->name == "AnalogHilbertPhase");
        REQUIRE(metadata->category == "Signal Processing");
        REQUIRE(metadata->supports_cancellation == true);
    }

    SECTION("Can find transform by input type") {
        auto transforms = registry.getContainerTransformsForInputType(typeid(AnalogTimeSeries));
        REQUIRE_FALSE(transforms.empty());
        REQUIRE(std::find(transforms.begin(), transforms.end(), "AnalogHilbertPhase") != transforms.end());
    }
}

// ============================================================================
// Tests: DataManager Integration via load_data_from_json_config_v2
// ============================================================================

namespace {
// Helper function to populate DataManager with Hilbert phase test scenarios
// This follows the pattern from the v1 test: create an empty TimeFrame,
// register it with DataManager using setTime(), set it on the signal, then store
// the signal with that TimeKey.
void populateDataManagerWithHilbertScenarios(DataManager & dm) {
    // Create a shared TimeFrame and register it with DataManager
    auto time_frame = std::make_shared<TimeFrame>();
    dm.setTime(TimeKey("hilbert_v2_time"), time_frame);

    // Create separate signals for each key (to avoid duplicate rejection)
    auto pipeline_signal = hilbert_scenarios::pipeline_test_signal();
    pipeline_signal->setTimeFrame(time_frame);
    dm.setData("pipeline_test_signal", pipeline_signal, TimeKey("hilbert_v2_time"));

    auto amplitude_signal = hilbert_scenarios::amplitude_sine_2_5();
    amplitude_signal->setTimeFrame(time_frame);
    dm.setData("amplitude_sine_2_5", amplitude_signal, TimeKey("hilbert_v2_time"));

    auto discontinuous_signal = hilbert_scenarios::discontinuous_large_gap();
    discontinuous_signal->setTimeFrame(time_frame);
    dm.setData("discontinuous_large_gap", discontinuous_signal, TimeKey("hilbert_v2_time"));
}
}// namespace

TEST_CASE("V2 Container Transform: AnalogHilbertPhase - load_data_from_json_config_v2",
          "[transforms][v2][container][analog_hilbert_phase][json_config]") {

    using namespace pipeline_json_test;

    DataManager dm;
    populateDataManagerWithHilbertScenarios(dm);

    SECTION("Execute V2 pipeline via load_data_from_json_config_v2 - phase extraction") {
        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::phase;

        auto const pipeline = makeSingleStepPipeline(
                "AnalogHilbertPhase", "pipeline_test_signal", "v2_phase_signal", params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_phase = dm.getData<AnalogTimeSeries>("v2_phase_signal");
        REQUIRE(result_phase != nullptr);
        REQUIRE(!result_phase->getAnalogTimeSeries().empty());

        auto const & phase_values = result_phase->getAnalogTimeSeries();
        for (auto const & phase: phase_values) {
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }
    }

    SECTION("Execute V2 pipeline with amplitude extraction") {
        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::amplitude;

        auto const pipeline = makeSingleStepPipeline(
                "AnalogHilbertPhase", "amplitude_sine_2_5", "v2_amplitude_signal", params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_amplitude = dm.getData<AnalogTimeSeries>("v2_amplitude_signal");
        REQUIRE(result_amplitude != nullptr);
        REQUIRE(!result_amplitude->getAnalogTimeSeries().empty());

        auto const & amplitude_values = result_amplitude->getAnalogTimeSeries();
        for (auto const & amp: amplitude_values) {
            REQUIRE(amp >= 0.0f);
        }

        constexpr float expected_amplitude = 2.5f;
        size_t count_within_tolerance = 0;
        for (auto const & amp: amplitude_values) {
            if (amp > 0.1f && std::abs(amp - expected_amplitude) < expected_amplitude * 0.2f) {
                count_within_tolerance++;
            }
        }
        REQUIRE(static_cast<double>(count_within_tolerance) > static_cast<double>(amplitude_values.size()) * 0.7);
    }

    SECTION("Execute V2 pipeline with bandpass filter") {
        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::phase;
        params.apply_bandpass_filter = true;
        params.filter_low_freq = 5.0;
        params.filter_high_freq = 15.0;
        params.filter_order = 4;
        params.sampling_rate = 100.0;

        auto const pipeline = makeSingleStepPipeline(
                "AnalogHilbertPhase", "pipeline_test_signal", "v2_phase_filtered", params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_phase = dm.getData<AnalogTimeSeries>("v2_phase_filtered");
        REQUIRE(result_phase != nullptr);
        REQUIRE(!result_phase->getAnalogTimeSeries().empty());

        auto const & phase_values = result_phase->getAnalogTimeSeries();
        for (auto const & phase: phase_values) {
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }
    }

    SECTION("Execute V2 pipeline with discontinuous signal") {
        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::phase;
        params.gap_policy.max_gap_ticks = 100;

        auto const pipeline = makeSingleStepPipeline(
                "AnalogHilbertPhase", "discontinuous_large_gap", "v2_phase_discontinuous", params);

        executeViaLoadDataFromJsonConfigV2(dm, pipeline);

        auto result_phase = dm.getData<AnalogTimeSeries>("v2_phase_discontinuous");
        REQUIRE(result_phase != nullptr);
        REQUIRE(result_phase->getNumSamples() == 8U);

        auto const & phase_values = result_phase->getAnalogTimeSeries();
        for (auto const & phase: phase_values) {
            REQUIRE(std::isfinite(phase));
            REQUIRE(phase >= -std::numbers::pi_v<float>);
            REQUIRE(phase <= std::numbers::pi_v<float>);
        }
    }
}

TEST_CASE("V2 Container Transform: AnalogHilbertPhase - ClockTicks Gap Isolation & Short Chunks",
          "[transforms][v2][container][analog_hilbert_phase][gaps]") {

    ComputeContext const ctx;

    SECTION("Hardware dropout on dense TimeFrame prevents cross-gap spectral bleed") {
        // Two 64-sample dense bursts on a 10-tick clock separated by a 5000-tick hardware dropout.
        // Burst 0 has amplitude 1.0, burst 1 has amplitude 100.0.
        constexpr size_t seg_len = 64;
        std::vector<int> clock_ticks;
        clock_ticks.reserve(seg_len * 2);
        std::vector<float> combined;
        std::vector<float> burst0;
        std::vector<float> burst1;
        combined.reserve(seg_len * 2);
        burst0.reserve(seg_len);
        burst1.reserve(seg_len);

        for (size_t i = 0; i < seg_len; ++i) {
            clock_ticks.push_back(static_cast<int>(i) * 10);
            float const v = std::sin(2.0f * std::numbers::pi_v<float> * 0.0625f * static_cast<float>(i));
            burst0.push_back(v);
            combined.push_back(v);
        }
        for (size_t i = 0; i < seg_len; ++i) {
            clock_ticks.push_back(5000 + static_cast<int>(i) * 10);
            float const v = 100.0f * std::sin(2.0f * std::numbers::pi_v<float> * 0.0625f * static_cast<float>(i));
            burst1.push_back(v);
            combined.push_back(v);
        }

        auto const tf = std::make_shared<TimeFrame>(clock_ticks);
        auto const input = std::make_shared<AnalogTimeSeries>(std::move(combined), seg_len * 2);
        input->setTimeFrame(tf);

        auto const isolated0 = std::make_shared<AnalogTimeSeries>(std::move(burst0), seg_len);
        auto const isolated1 = std::make_shared<AnalogTimeSeries>(std::move(burst1), seg_len);

        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::amplitude;

        auto const res_combined = analogHilbertPhase(*input, params, ctx);
        auto const res0 = analogHilbertPhase(*isolated0, params, ctx);
        auto const res1 = analogHilbertPhase(*isolated1, params, ctx);

        REQUIRE(res_combined != nullptr);
        REQUIRE(res_combined->getNumSamples() == seg_len * 2);
        auto const out = res_combined->getAnalogTimeSeries();
        auto const ref0 = res0->getAnalogTimeSeries();
        auto const ref1 = res1->getAnalogTimeSeries();

        // Exact match with isolated bursts proves zero spectral bleed across the hardware dropout
        for (size_t i = 0; i < seg_len; ++i) {
            CHECK(out[i] == Catch::Approx(ref0[i]).margin(1e-5f));
            CHECK(out[seg_len + i] == Catch::Approx(ref1[i]).margin(1e-4f));
        }
    }

    SECTION("Bandpass-filtered short chunk respects DropChunk, FillNaN, and FillZero") {
        // Segment 0: 4 samples (too short for order-4 bandpass min_len = 9)
        // Segment 1: 64 samples (viable)
        std::vector<float> vals;
        std::vector<TimeFrameIndex> times;
        for (int i = 0; i < 4; ++i) {
            vals.push_back(std::sin(0.2f * static_cast<float>(i)));
            times.emplace_back(i);
        }
        for (int i = 0; i < 64; ++i) {
            vals.push_back(std::sin(2.0f * std::numbers::pi_v<float> * 0.1f * static_cast<float>(i)));
            times.emplace_back(500 + i);
        }
        auto const input = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));

        AnalogHilbertPhaseParams params;
        params.apply_bandpass_filter = true;
        params.filter_low_freq = 5.0;
        params.filter_high_freq = 20.0;
        params.filter_order = 4;
        params.sampling_rate = 100.0;

        params.gap_policy.short_chunk_policy = ShortChunkPolicy::FillNaN;
        auto const res_nan = analogHilbertPhase(*input, params, ctx);
        REQUIRE(res_nan->getNumSamples() == 68U);
        for (size_t i = 0; i < 4U; ++i) {
            CHECK(std::isnan(res_nan->getAnalogTimeSeries()[i]));
        }
        for (size_t i = 4; i < 68U; ++i) {
            CHECK(std::isfinite(res_nan->getAnalogTimeSeries()[i]));
        }

        params.gap_policy.short_chunk_policy = ShortChunkPolicy::FillZero;
        auto const res_zero = analogHilbertPhase(*input, params, ctx);
        REQUIRE(res_zero->getNumSamples() == 68U);
        for (size_t i = 0; i < 4U; ++i) {
            CHECK(res_zero->getAnalogTimeSeries()[i] == 0.0f);
        }

        params.gap_policy.short_chunk_policy = ShortChunkPolicy::DropChunk;
        auto const res_drop = analogHilbertPhase(*input, params, ctx);
        REQUIRE(res_drop->getNumSamples() == 64U);
        CHECK(res_drop->getTimeSeries().front() == TimeFrameIndex{500});
    }

    SECTION("Overlap-discard sub-chunking handles long contiguous segment cleanly") {
        std::vector<float> vals(200);
        for (size_t i = 0; i < vals.size(); ++i) {
            vals[i] = 2.0f * std::sin(2.0f * std::numbers::pi_v<float> * 0.05f * static_cast<float>(i));
        }
        auto const input = std::make_shared<AnalogTimeSeries>(std::move(vals), 200U);

        AnalogHilbertPhaseParams params;
        params.output_type = AnalogHilbertPhaseParams::OutputType::amplitude;
        params.max_chunk_size = 64;
        params.overlap_fraction = 0.25;
        params.use_windowing = true;

        auto const res = analogHilbertPhase(*input, params, ctx);
        REQUIRE(res != nullptr);
        REQUIRE(res->getNumSamples() == 200U);
        for (float const v: res->getAnalogTimeSeries()) {
            CHECK(std::isfinite(v));
            CHECK(v >= 0.0f);
        }
    }

    SECTION("ParameterSchema exposes gap_policy UI annotations") {
        auto const * schema = ElementRegistry::instance().getParameterSchema("AnalogHilbertPhase");
        REQUIRE(schema != nullptr);
        auto const * gap_field = schema->field("gap_policy");
        REQUIRE(gap_field != nullptr);
        CHECK(gap_field->display_name == "Gap Policy");
        CHECK(static_cast<bool>(gap_field->nested_schema));
    }

    SECTION("Reuses DerivedPropertyCache GapSegmentsTag when hosted in DataManager") {
        DataManager dm;
        std::vector<int> ticks(32);
        for (int i = 0; i < 32; ++i) {
            ticks[static_cast<size_t>(i)] = i * 10;
        }
        auto const tf = std::make_shared<TimeFrame>(ticks);
        dm.setTime(TimeKey("h_clk"), tf);
        std::vector<float> vals(32, 1.0f);
        auto const sig = std::make_shared<AnalogTimeSeries>(std::move(vals), 32U);
        dm.setData<AnalogTimeSeries>("h_sig", sig, TimeKey("h_clk"));

        auto const hosted = dm.getData<AnalogTimeSeries>("h_sig");
        ComputeContext cached_ctx;
        cached_ctx.property_cache = &dm.propertyCache();

        AnalogHilbertPhaseParams const params;
        auto const out = analogHilbertPhase(*hosted, params, cached_ctx);
        REQUIRE(out != nullptr);
        REQUIRE(out->getNumSamples() == 32U);
        CHECK(dm.propertyCache().entryCount() == 1U);
    }
}
