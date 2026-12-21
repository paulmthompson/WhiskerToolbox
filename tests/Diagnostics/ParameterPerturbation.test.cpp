/**
 * @file ParameterPerturbation.test.cpp
 * @brief Unit tests for Diagnostics SobolSequence, intrinsic FieldTypes role handling,
 *        injected exclusion policies, and TransformSensitivityRegistry coupled overrides.
 */
#include "Diagnostics/Sampling/ParameterPerturbation.hpp"
#include "Diagnostics/Sampling/SobolSequence.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rfl.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace {

struct SubFilterParams {
    parameter_schema::PositiveDouble smoothing_sigma{2.0};
    double hardware_gain = 100.0;
};

struct ButterworthAlt {
    int order = 4;
    double cutoff_ratio = 0.25;
};

struct SavitzkyGolayAlt {
    int window_length = 15;
    int poly_order = 3;
};

using FilterModelUnion = rfl::TaggedUnion<"model", ButterworthAlt, SavitzkyGolayAlt>;

struct SyntheticGotcha9PipelineParams {
    rfl::Validator<double, rfl::ExclusiveMinimum<0.0>, rfl::Maximum<1.0>> threshold = 0.96;
    rfl::Validator<double, rfl::ExclusiveMinimum<0.0>, rfl::Maximum<1.0>> tiny_eps = 1.0e-5;
    int window_size = 20;
    parameter_schema::SampleRateHz sampling_rate_hz{30000.0};
    parameter_schema::ChannelIndex electrode_channel{3};
    parameter_schema::RandomSeed realization_seed{77ULL};
    double pixel_size_um = 1.25;
    double runtime_bound_offset = 42.0;
    double hidden_internal_bias = -7.5;
    std::string source_key = "whisker_curv";
    std::string calibration_file = "/tmp/calib.json";
    std::string polarity = "positive";
    std::vector<float> kernel_weights = {0.25f, 0.50f, 0.25f};
    SubFilterParams nested{};
    FilterModelUnion filter_variant = FilterModelUnion{SavitzkyGolayAlt{}};
};

void annotateSyntheticGotcha9Schema(ParameterSchema & schema) {
    using Neuralyzer::Diagnostics::FixedParameterTag;
    using parameter_schema::detail::requireField;

    auto & win = requireField(schema, "window_size");
    win.min_value = 5.0;
    win.max_value = 21.0;

    // Demonstrate Diagnostics-owned FixedParameterTag inside open FieldAnnotations
    requireField(schema, "pixel_size_um").annotations.set(FixedParameterTag{});
    requireField(schema, "runtime_bound_offset").is_bound = true;
    requireField(schema, "hidden_internal_bias").is_hidden = true;
    requireField(schema, "calibration_file").path_field_kind = PathFieldKind::FilePath;
    requireField(schema, "polarity").allowed_values = {"positive", "negative", "absolute"};

    auto & weights = requireField(schema, "kernel_weights");
    weights.min_value = 0.0;
    weights.max_value = 1.0;
}

struct CoupledBandpassParams {
    parameter_schema::SampleRateHz sampling_rate_hz{1000.0};
    double low_cut_hz = 280.0;
    double high_cut_hz = 300.0;
    parameter_schema::ChannelIndex channel{2};
};

}// namespace

TEST_CASE("Diagnostics SobolSequence - Dyadic 1D stratification, multi-D coverage, and scrambling",
          "[diagnostics][sampling][sobol]") {
    using Neuralyzer::Diagnostics::fillSobolPoint;
    using Neuralyzer::Diagnostics::sobolCoordinate;

    std::array<int, 8> bin_hits{};
    for (std::uint32_t idx = 1U; idx <= 8U; ++idx) {
        double const u = sobolCoordinate(idx, 0U, 0ULL);
        REQUIRE(u >= 0.0);
        REQUIRE(u < 1.0);
        auto const bin = static_cast<std::size_t>(u * 8.0);
        REQUIRE(bin < 8U);
        ++bin_hits[bin];
    }
    for (int const count: bin_hits) {
        CHECK(count == 1);
    }

    std::array<double, 24> pt_unscrambled{};
    std::array<double, 24> pt_scrambled{};
    fillSobolPoint(5U, pt_unscrambled, 0ULL);
    fillSobolPoint(5U, pt_scrambled, 0xCAFEBABE1234ULL);
    bool any_shifted = false;
    for (std::size_t d = 0U; d < pt_unscrambled.size(); ++d) {
        CHECK(pt_unscrambled[d] >= 0.0);
        CHECK(pt_unscrambled[d] < 1.0);
        CHECK(pt_scrambled[d] >= 0.0);
        CHECK(pt_scrambled[d] < 1.0);
        any_shifted = any_shifted || (pt_unscrambled[d] != pt_scrambled[d]);
    }
    CHECK(any_shifted);
}

TEST_CASE("Diagnostics ParameterPerturbation - Respects intrinsic FieldTypes roles, open annotations, and injected exclusions",
          "[diagnostics][sampling][perturbation]") {
    using Neuralyzer::Diagnostics::applyUnitHypercubePerturbation;
    using Neuralyzer::Diagnostics::discoverPerturbableKnobs;
    using Neuralyzer::Diagnostics::generateSobolPerturbations;
    using Neuralyzer::Diagnostics::KnobPerturbationScale;
    using Neuralyzer::Diagnostics::PerturbationWindowOptions;
    using Neuralyzer::Diagnostics::SobolPerturbationOptions;

    ParameterSchema const schema =
            parameter_schema::detail::extractParameterSchema<SyntheticGotcha9PipelineParams>(
                    annotateSyntheticGotcha9Schema);

    SyntheticGotcha9PipelineParams const baseline{};
    std::string const baseline_json = rfl::json::write(baseline);

    SobolPerturbationOptions opts;
    opts.window = PerturbationWindowOptions{
            .relative_half_width = 0.10,
            .excluded_json_paths = {"nested.hardware_gain"}};
    opts.num_samples = 32U;
    opts.start_index = 1U;
    opts.scramble_seed = 0ULL;

    auto const knobs = discoverPerturbableKnobs(schema, baseline_json, opts.window);
    std::set<std::string> knob_paths;
    for (auto const & k: knobs) {
        knob_paths.insert(k.json_path);
        if (k.json_path == "nested.smoothing_sigma") {
            CHECK(k.scale == KnobPerturbationScale::MultiplicativeLog);
            CHECK(k.window_min == Catch::Approx(2.0 / 1.10));
            CHECK(k.window_max == Catch::Approx(2.0 * 1.10));
        }
    }

    CHECK(knob_paths.contains("threshold"));
    CHECK(knob_paths.contains("tiny_eps"));
    CHECK(knob_paths.contains("window_size"));
    CHECK(knob_paths.contains("kernel_weights[0]"));
    CHECK(knob_paths.contains("kernel_weights[1]"));
    CHECK(knob_paths.contains("kernel_weights[2]"));
    CHECK(knob_paths.contains("nested.smoothing_sigma"));
    CHECK(knob_paths.contains("filter_variant.window_length"));
    CHECK(knob_paths.contains("filter_variant.poly_order"));

    // Intrinsic FieldTypes roles automatically excluded with zero UIHints boilerplate
    CHECK_FALSE(knob_paths.contains("sampling_rate_hz"));
    CHECK_FALSE(knob_paths.contains("electrode_channel"));
    CHECK_FALSE(knob_paths.contains("realization_seed"));
    // Diagnostics::FixedParameterTag + injected excluded_json_paths + structural exclusions
    CHECK_FALSE(knob_paths.contains("pixel_size_um"));
    CHECK_FALSE(knob_paths.contains("nested.hardware_gain"));
    CHECK_FALSE(knob_paths.contains("runtime_bound_offset"));
    CHECK_FALSE(knob_paths.contains("hidden_internal_bias"));
    CHECK_FALSE(knob_paths.contains("source_key"));
    CHECK_FALSE(knob_paths.contains("calibration_file"));
    CHECK_FALSE(knob_paths.contains("polarity"));
    REQUIRE(knobs.size() == 9U);

    // Log-scale PositiveDouble hits exact geometric midpoint (baseline = 2.0) at u = 0.5
    std::vector<double> const midpoint_coords(knobs.size(), 0.5);
    auto const mid_json =
            applyUnitHypercubePerturbation(schema, baseline_json, midpoint_coords, opts.window);
    REQUIRE(mid_json.has_value());
    if (mid_json.has_value()) {
        auto const parsed_mid =
                rfl::json::read<SyntheticGotcha9PipelineParams, rfl::DefaultIfMissing>(*mid_json);
        REQUIRE(parsed_mid);
        CHECK(parsed_mid->nested.smoothing_sigma.value == Catch::Approx(2.0));
    }

    std::vector<double> const upper_corner(knobs.size(), 1.0);
    auto const upper_json =
            applyUnitHypercubePerturbation(schema, baseline_json, upper_corner, opts.window);
    REQUIRE(upper_json.has_value());
    if (upper_json.has_value()) {
        auto const parsed_upper =
                rfl::json::read<SyntheticGotcha9PipelineParams, rfl::DefaultIfMissing>(*upper_json);
        REQUIRE(parsed_upper);
        CHECK(parsed_upper->threshold.value() == Catch::Approx(1.0));
        CHECK(parsed_upper->window_size == 21);
        CHECK(parsed_upper->sampling_rate_hz.value == Catch::Approx(30000.0));
        CHECK(parsed_upper->electrode_channel.value == 3);
        CHECK(parsed_upper->realization_seed.value == 77ULL);
    }

    auto const samples = generateSobolPerturbations(schema, baseline_json, opts);
    REQUIRE(samples.size() == 32U);
    CHECK(samples == generateSobolPerturbations(schema, baseline_json, opts));

    bool saw_threshold_below_base = false;
    bool saw_threshold_above_base = false;
    bool saw_sigma_below_base = false;
    bool saw_sigma_above_base = false;
    std::set<int> observed_window_sizes;

    for (std::size_t i = 0U; i < samples.size(); ++i) {
        INFO("Deserializing Sobol sample[" << i << "]: " << samples[i]);
        auto parsed =
                rfl::json::read<SyntheticGotcha9PipelineParams, rfl::DefaultIfMissing>(samples[i]);
        REQUIRE(parsed);

        double const thr = parsed->threshold.value();
        CHECK(thr >= 0.864 - 1e-9);
        CHECK(thr <= 1.0);
        saw_threshold_below_base = saw_threshold_below_base || (thr < 0.96);
        saw_threshold_above_base = saw_threshold_above_base || (thr > 0.96);

        CHECK(parsed->tiny_eps.value() > 0.0);
        CHECK(parsed->tiny_eps.value() <= 1.1e-5 + 1e-12);

        CHECK(parsed->window_size >= 18);
        CHECK(parsed->window_size <= 21);
        observed_window_sizes.insert(parsed->window_size);

        double const sig = parsed->nested.smoothing_sigma.value;
        CHECK(sig >= (2.0 / 1.10) - 1e-9);
        CHECK(sig <= (2.0 * 1.10) + 1e-9);
        saw_sigma_below_base = saw_sigma_below_base || (sig < 2.0);
        saw_sigma_above_base = saw_sigma_above_base || (sig > 2.0);

        CHECK(parsed->sampling_rate_hz.value == Catch::Approx(30000.0).margin(0.0));
        CHECK(parsed->electrode_channel.value == 3);
        CHECK(parsed->realization_seed.value == 77ULL);
        CHECK(parsed->pixel_size_um == Catch::Approx(1.25).margin(0.0));
        CHECK(parsed->nested.hardware_gain == Catch::Approx(100.0).margin(0.0));
        CHECK(parsed->runtime_bound_offset == Catch::Approx(42.0).margin(0.0));
        CHECK(parsed->hidden_internal_bias == Catch::Approx(-7.5).margin(0.0));
        CHECK(parsed->source_key == "whisker_curv");
        CHECK(parsed->calibration_file == "/tmp/calib.json");
        CHECK(parsed->polarity == "positive");

        auto const * sg = rfl::get_if<SavitzkyGolayAlt>(&parsed->filter_variant.variant());
        REQUIRE(sg != nullptr);
        CHECK(sg->window_length >= 13);
        CHECK(sg->window_length <= 17);
        CHECK(sg->poly_order == 3);
    }

    CHECK(saw_threshold_below_base);
    CHECK(saw_threshold_above_base);
    CHECK(saw_sigma_below_base);
    CHECK(saw_sigma_above_base);
    CHECK(observed_window_sizes.size() >= 3U);
}

TEST_CASE("Diagnostics TransformSensitivityRegistry - Enforces coupled cross-field physics overrides with schema fallback",
          "[diagnostics][sampling][registry]") {
    using Neuralyzer::Diagnostics::CustomPerturbationSpec;
    using Neuralyzer::Diagnostics::PerturbationWindowOptions;
    using Neuralyzer::Diagnostics::SobolPerturbationOptions;
    using Neuralyzer::Diagnostics::TransformSensitivityRegistry;

    ParameterSchema const bp_schema =
            parameter_schema::detail::extractRawParameterSchema<CoupledBandpassParams>();
    CoupledBandpassParams const bp_base{
            .sampling_rate_hz = 1000.0,
            .low_cut_hz = 280.0,
            .high_cut_hz = 300.0,
            .channel = 2};
    std::string const bp_json = rfl::json::write(bp_base);

    TransformSensitivityRegistry sensitivity_reg;

    // Register coupled (center_freq, bandwidth) log-space override so narrow passbands (280..300 Hz)
    // never invert (`low_cut >= high_cut`) or exceed Nyquist (`0.49 * fs`) even under ±25% sweeps!
    sensitivity_reg.registerCustomSpec(
            "BandpassFilter",
            CustomPerturbationSpec{
                    .dimension = 2U,
                    .coordinate_names = {"center_freq_hz", "bandwidth_hz"},
                    .apply_fn = [](std::string const & base_str,
                                   std::span<double const> u,
                                   PerturbationWindowOptions const & win)
                            -> std::optional<std::string> {
                        auto parsed = rfl::json::read<CoupledBandpassParams>(base_str);
                        if (!parsed || u.size() < 2U) {
                            return std::nullopt;
                        }
                        CoupledBandpassParams p = *parsed;
                        double const nyquist_cap = 0.49 * p.sampling_rate_hz.value;
                        double const base_center = 0.5 * (p.low_cut_hz + p.high_cut_hz);
                        double const base_bw = std::max(1e-3, p.high_cut_hz - p.low_cut_hz);
                        double const log_span = std::log(1.0 + std::max(0.0, win.relative_half_width));

                        double const center =
                                base_center * std::exp(((2.0 * u[0]) - 1.0) * log_span);
                        double const bw = base_bw * std::exp(((2.0 * u[1]) - 1.0) * log_span);

                        p.low_cut_hz = std::max(0.1, center - (0.5 * bw));
                        p.high_cut_hz = std::min(nyquist_cap, center + (0.5 * bw));
                        if (p.low_cut_hz >= p.high_cut_hz) {
                            p.low_cut_hz = std::max(0.1, 0.95 * p.high_cut_hz);
                        }
                        return rfl::json::write(p);
                    }});

    SobolPerturbationOptions opts;
    opts.window = PerturbationWindowOptions{.relative_half_width = 0.25};
    opts.num_samples = 64U;

    // 1. Registered operation dispatches through coupled physics adapter
    auto const coupled_draws = sensitivity_reg.generateOperationSobolPerturbations(
            "BandpassFilter", bp_schema, bp_json, opts);
    REQUIRE(coupled_draws.size() == 64U);
    for (std::string const & draw_json: coupled_draws) {
        auto const p = rfl::json::read<CoupledBandpassParams>(draw_json);
        REQUIRE(p);
        CHECK(p->sampling_rate_hz.value == Catch::Approx(1000.0));
        CHECK(p->channel.value == 2);
        CHECK(p->low_cut_hz > 0.0);
        CHECK(p->low_cut_hz < p->high_cut_hz);
        CHECK(p->high_cut_hz <= 490.0);
    }

    // 2. Unregistered operation automatically falls back to generic ParameterSchema + FieldTypes
    auto const fallback_draws = sensitivity_reg.generateOperationSobolPerturbations(
            "UnregisteredGenericFilter", bp_schema, bp_json, opts);
    REQUIRE(fallback_draws.size() == 64U);
}
