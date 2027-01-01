/**
 * @file test_column_recipe_preset_registry.cpp
 * @brief Tests for `TensorDesign` column preset lowering to `ColumnSpec` descriptors.
 */

#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/Presets/BuiltInPresets.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

using Neuralyzer::TensorDesign::ColumnRecipePresetArgs;
using Neuralyzer::TensorDesign::ColumnRecipePresetSource;
using Neuralyzer::TensorDesign::createBuiltInColumnRecipePresetRegistry;
using Neuralyzer::TensorDesign::expandPresetJsonToColumnSpecs;
using Neuralyzer::TensorDesign::expandPresetToColumnSpecs;

namespace {

template<typename T>
T requireValue(std::optional<T> const & opt) {
    if (!opt.has_value()) {
        throw std::runtime_error("expected optional value");
    }
    return opt.value();
}

}// namespace

TEST_CASE("mean_value, event_count, and event_presence lower directly to ColumnSpec",
          "[TensorDesign][presets]") {
    auto const registry = createBuiltInColumnRecipePresetRegistry();
    auto const * mean_desc = registry.find("mean_value");
    REQUIRE(mean_desc != nullptr);
    CHECK(mean_desc->id() == "mean_value");
    CHECK(mean_desc->display_name() == "Mean Value");
    CHECK(mean_desc->source() == ColumnRecipePresetSource::BuiltIn);
    REQUIRE(mean_desc->parameters().field("output_name") != nullptr);
    REQUIRE(mean_desc->parameters().field("source_key") != nullptr);

    auto const mean_cols = requireValue(expandPresetToColumnSpecs(
            "mean_value",
            ColumnRecipePresetArgs{
                    .output_name = "mean_curvature",
                    .source_key = "Curvature"}));
    REQUIRE(mean_cols.size() == 1U);
    CHECK(mean_cols[0].name == "mean_curvature");
    CHECK(mean_cols[0].source_key == "Curvature");
    CHECK_FALSE(mean_cols[0].window_pipeline.has_value());
    CHECK(mean_cols[0].pipeline.steps.empty());
    auto const mean_rr = requireValue(mean_cols[0].pipeline.range_reduction);
    CHECK(mean_rr.reduction_name == "MeanValue");

    auto const count_cols = requireValue(expandPresetToColumnSpecs(
            "event_count",
            ColumnRecipePresetArgs{
                    .output_name = "spike_count",
                    .source_key = "Spikes"}));
    REQUIRE(count_cols.size() == 1U);
    CHECK(count_cols[0].name == "spike_count");
    CHECK(count_cols[0].source_key == "Spikes");
    CHECK_FALSE(count_cols[0].window_pipeline.has_value());
    auto const count_rr = requireValue(count_cols[0].pipeline.range_reduction);
    CHECK(count_rr.reduction_name == "EventCount");

    // window_around_interval_start attaches IntervalToTick(Start) -> TickToInterval(pre, post)
    auto const onset_presence = requireValue(expandPresetToColumnSpecs(
            "event_presence",
            ColumnRecipePresetArgs{
                    .output_name = "onset_spike",
                    .source_key = "Spikes",
                    .pre = 2,
                    .post = 3},
            "window_around_interval_start"));
    REQUIRE(onset_presence.size() == 1U);
    auto const onset_wp = requireValue(onset_presence[0].window_pipeline);
    REQUIRE(onset_wp.steps.size() == 2U);
    CHECK(onset_wp.steps[0].transform_name == "IntervalToTick");
    CHECK(onset_wp.steps[1].transform_name == "TickToInterval");
    auto const onset_rr = requireValue(onset_presence[0].pipeline.range_reduction);
    CHECK(onset_rr.reduction_name == "EventPresence");

    CHECK_FALSE(expandPresetToColumnSpecs(
                        "event_presence",
                        ColumnRecipePresetArgs{
                                .output_name = "bad_pre",
                                .source_key = "Spikes",
                                .pre = -1,
                                .post = 3},
                        "window_around_interval_start")
                        .has_value());
}

TEST_CASE("analog_sample, point_xy, and multi_point_xy lower for timestamp and interval_start rows",
          "[TensorDesign][presets]") {
    // 1. Timestamp rows (empty modifier -> bulk sampling)
    auto const bulk_analog = requireValue(expandPresetToColumnSpecs(
            "analog_sample",
            ColumnRecipePresetArgs{.output_name = "lfp_val", .source_key = "lfp"}));
    REQUIRE(bulk_analog.size() == 1U);
    CHECK(bulk_analog[0].name == "lfp_val");
    CHECK(bulk_analog[0].source_key == "lfp");
    CHECK_FALSE(bulk_analog[0].window_pipeline.has_value());
    CHECK(bulk_analog[0].pipeline.steps.empty());
    CHECK_FALSE(bulk_analog[0].pipeline.range_reduction.has_value());

    auto const xy = requireValue(expandPresetToColumnSpecs(
            "point_xy",
            ColumnRecipePresetArgs{.source_key = "Nose", .name_prefix = "nose"}));
    REQUIRE(xy.size() == 2U);
    CHECK(xy[0].name == "nose_x");
    CHECK(xy[0].source_key == "Nose");
    CHECK_FALSE(xy[0].window_pipeline.has_value());
    REQUIRE(xy[0].pipeline.steps.size() == 1U);
    CHECK(xy[0].pipeline.steps[0].transform_name == "PointCoordinateReduction");
    CHECK(xy[1].name == "nose_y");
    CHECK(xy[1].source_key == "Nose");

    auto const multi_xy = requireValue(expandPresetToColumnSpecs(
            "multi_point_xy",
            ColumnRecipePresetArgs{.source_keys = {"Nose", "Paw"}}));
    REQUIRE(multi_xy.size() == 4U);
    CHECK(multi_xy[0].name == "Nose_x");
    CHECK(multi_xy[1].name == "Nose_y");
    CHECK(multi_xy[2].name == "Paw_x");
    CHECK(multi_xy[3].name == "Paw_y");

    // 2. Interval rows with interval_start modifier -> 1-tick window + FirstValue
    auto const onset_analog = requireValue(expandPresetToColumnSpecs(
            "analog_sample",
            ColumnRecipePresetArgs{.output_name = "angle_at_onset", .source_key = "angle"},
            "interval_start"));
    REQUIRE(onset_analog.size() == 1U);
    auto const onset_analog_wp = requireValue(onset_analog[0].window_pipeline);
    CHECK(onset_analog_wp.steps.size() == 2U);
    auto const onset_analog_rr = requireValue(onset_analog[0].pipeline.range_reduction);
    CHECK(onset_analog_rr.reduction_name == "FirstValue");

    auto const onset_xy = requireValue(expandPresetJsonToColumnSpecs(
            "point_xy",
            nlohmann::json{{"source_key", "Nose"}, {"name_prefix", "nose"}},
            "interval_start"));
    REQUIRE(onset_xy.size() == 2U);
    REQUIRE(onset_xy[0].window_pipeline.has_value());
    REQUIRE(onset_xy[0].pipeline.steps.size() == 1U);
    CHECK(onset_xy[0].pipeline.steps[0].transform_name == "PointCoordinate");
    auto const onset_xy_rr = requireValue(onset_xy[0].pipeline.range_reduction);
    CHECK(onset_xy_rr.reduction_name == "FirstValue");
}

TEST_CASE("trial_relative_event_count lowers signed onset windows and raster_events_relative is retired on ColumnSpec",
          "[TensorDesign][presets]") {
    auto const rel = requireValue(expandPresetToColumnSpecs(
            "trial_relative_event_count",
            ColumnRecipePresetArgs{
                    .output_name = "early_spike_count",
                    .source_key = "spikes",
                    .window_start = -25.0,
                    .window_end = 75.0},
            "bind_interval_start"));
    REQUIRE(rel.size() == 1U);
    CHECK(rel[0].name == "early_spike_count");
    CHECK(rel[0].source_key == "spikes");
    auto const rel_wp = requireValue(rel[0].window_pipeline);
    REQUIRE(rel_wp.steps.size() == 2U);
    CHECK(rel_wp.steps[0].transform_name == "IntervalToTick");
    CHECK(rel_wp.steps[1].transform_name == "TickToInterval");
    auto const rel_rr = requireValue(rel[0].pipeline.range_reduction);
    CHECK(rel_rr.reduction_name == "EventCount");

    // Reject inverted or non-finite relative windows
    CHECK_FALSE(expandPresetToColumnSpecs(
                        "trial_relative_event_count",
                        ColumnRecipePresetArgs{
                                .output_name = "bad",
                                .source_key = "spikes",
                                .window_start = 20.0,
                                .window_end = 10.0},
                        "bind_interval_start")
                        .has_value());
    CHECK_FALSE(expandPresetToColumnSpecs(
                        "trial_relative_event_count",
                        ColumnRecipePresetArgs{
                                .output_name = "bad_nan",
                                .source_key = "spikes",
                                .window_start = std::numeric_limits<double>::quiet_NaN(),
                                .window_end = 10.0},
                        "bind_interval_start")
                        .has_value());

    // raster_events_relative produces a non-scalar gathered object and is retired
    CHECK_FALSE(expandPresetToColumnSpecs(
                        "raster_events_relative",
                        ColumnRecipePresetArgs{
                                .output_name = "relative_spikes",
                                .source_key = "spikes"},
                        "bind_interval_start")
                        .has_value());
}

TEST_CASE("ColumnRecipePresetRegistry rejects duplicate preset ids and exposes built-in descriptors",
          "[TensorDesign][presets]") {
    auto preset_registry = createBuiltInColumnRecipePresetRegistry();
    CHECK(preset_registry.descriptors().size() == 7U);
    REQUIRE(preset_registry.find("mean_value") != nullptr);
    CHECK(preset_registry.find("raster_events_relative") == nullptr);
    CHECK_FALSE(preset_registry.registerPreset(nullptr));
    CHECK_FALSE(preset_registry.registerPreset(
            std::make_unique<Neuralyzer::TensorDesign::MeanValueAggregator>()));

    auto const expanded_json = requireValue(preset_registry.expandJson(
            "mean_value",
            nlohmann::json{{"name", "mean_lfp"}, {"source_key", "lfp"}}));
    REQUIRE(expanded_json.size() == 1U);
    CHECK(expanded_json[0].name == "mean_lfp");
    CHECK(expanded_json[0].source_key == "lfp");
}

TEST_CASE("Column preset JSON parsing rejects mismatched field types without throwing",
          "[TensorDesign][presets]") {
    using Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson;
    using Neuralyzer::TensorDesign::parseColumnRecipePresetArgs;

    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"window_start", "bad"}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"window_end", true}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"pre", "5"}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"post", 1.5}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"post", true}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(
                        nlohmann::json{{"pre", std::numeric_limits<std::uint64_t>::max()}})
                        .has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"output_name", 42}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"name", nullptr}}).has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"source_key", nlohmann::json::array()}})
                        .has_value());
    CHECK_FALSE(parseColumnRecipePresetArgs(nlohmann::json{{"name_prefix", 0}}).has_value());

    CHECK_FALSE(parseAndExpandDesignSpecJson(
                        R"({"row_source":{"kind":"DataContainer","data_key":"iv"},"columns":[{"preset":"trial_relative_event_count","row_modifier":"bind_interval_start","parameters":{"source_key":"ev","window_start":"bad"}}]})")
                        .has_value());
    CHECK_FALSE(parseAndExpandDesignSpecJson(
                        R"({"row_source":{"kind":"DataContainer","data_key":"iv"},"columns":[{"preset":"event_count","row_modifier":123,"parameters":{"source_key":"ev"}}]})")
                        .has_value());
    CHECK_FALSE(parseAndExpandDesignSpecJson(
                        R"({"row_source":{"kind":"DataContainer","data_key":"iv"},"columns":[{"preset":"event_count","parameters":"not_an_object"}]})")
                        .has_value());
}
