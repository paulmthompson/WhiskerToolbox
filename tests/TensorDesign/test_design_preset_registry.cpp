/**
 * @file test_design_preset_registry.cpp
 * @brief Tests for `TensorDesign` full-table preset expansion to `DesignSpec`.
 */

#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/DesignPresetRegistry.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <optional>
#include <stdexcept>

using Neuralyzer::TensorDesign::ColumnRecipePresetArgs;
using Neuralyzer::TensorDesign::createBuiltInDesignPresetRegistry;
using Neuralyzer::TensorDesign::DesignPresetArgs;
using Neuralyzer::TensorDesign::DesignPresetSource;
using Neuralyzer::TensorDesign::expandPresetToColumnSpecs;
using Neuralyzer::TensorDesign::RowSourceKind;

namespace {

template<typename T>
T requireValue(std::optional<T> const & opt) {
    if (!opt.has_value()) {
        throw std::runtime_error("expected optional value");
    }
    return opt.value();
}

}// namespace

TEST_CASE("whisker_contact_feature_table rejects missing required keys", "[TensorDesign][design-presets]") {
    auto const registry = createBuiltInDesignPresetRegistry();

    CHECK_FALSE(registry.expandToDesignSpec("whisker_contact_feature_table", DesignPresetArgs{}).has_value());
    CHECK_FALSE(registry.expandJsonToDesignSpec("whisker_contact_feature_table", nlohmann::json::object()).has_value());
    CHECK_FALSE(registry.expandToDesignSpec("unknown_preset", DesignPresetArgs{}).has_value());
}

TEST_CASE("DesignPresetRegistry and column presets lower directly to DesignSpec and ColumnSpec",
          "[TensorDesign][design-presets][ColumnSpec]") {
    auto const registry = createBuiltInDesignPresetRegistry();
    auto const * descriptor = registry.find("whisker_contact_feature_table");
    REQUIRE(descriptor != nullptr);
    CHECK(descriptor->display_name == "Whisker contact feature table");
    CHECK(descriptor->source == DesignPresetSource::BuiltIn);
    REQUIRE(descriptor->parameters.field("row_source_key") != nullptr);
    REQUIRE(descriptor->parameters.field("keypoint_source_keys") != nullptr);

    auto const spec = requireValue(registry.expandToDesignSpec(
            "whisker_contact_feature_table",
            DesignPresetArgs{
                    .row_source_key = "contacts",
                    .curvature_source_key = "curvature",
                    .spike_source_key = "spikes",
                    .angle_source_key = "angle",
                    .keypoint_source_keys = {"tip"},
                    .onset_pre = 10,
                    .onset_post = 30}));

    CHECK(spec.row_source.kind == RowSourceKind::DataContainer);
    CHECK(spec.row_source.data_key == "contacts");
    REQUIRE(spec.columns.size() == 6U);
    CHECK(spec.columns[0].name == "mean_curvature");
    CHECK(spec.columns[0].source_key == "curvature");
    CHECK_FALSE(spec.columns[0].window_pipeline.has_value());
    CHECK(spec.columns[1].name == "spike_count");
    CHECK(spec.columns[1].source_key == "spikes");
    CHECK(spec.columns[2].name == "spike_presence_at_onset");
    auto const col2_wp = requireValue(spec.columns[2].window_pipeline);
    CHECK(col2_wp.steps.size() == 2U);
    CHECK(spec.columns[3].name == "angle_at_onset");
    REQUIRE(spec.columns[3].window_pipeline.has_value());
    CHECK(spec.columns[4].name == "tip_x");
    CHECK(spec.columns[5].name == "tip_y");

    // Timestamp-row multi_point_xy lowers to bulk PointCoordinateReduction without window_pipeline
    auto const mp = requireValue(expandPresetToColumnSpecs(
            "multi_point_xy",
            ColumnRecipePresetArgs{.source_keys = {"kp1", "kp2"}}));
    REQUIRE(mp.size() == 4U);
    CHECK(mp[0].name == "kp1_x");
    CHECK_FALSE(mp[0].window_pipeline.has_value());
    REQUIRE(mp[0].pipeline.steps.size() == 1U);
    CHECK(mp[0].pipeline.steps[0].transform_name == "PointCoordinateReduction");

    // trial_relative_event_count lowers signed [window_start, window_end] into IntervalToTick + TickToInterval
    auto const rel = requireValue(expandPresetToColumnSpecs(
            "trial_relative_event_count",
            ColumnRecipePresetArgs{
                    .output_name = "pre_post_spikes",
                    .source_key = "spikes",
                    .window_start = -50.0,
                    .window_end = 150.0},
            "bind_interval_start"));
    REQUIRE(rel.size() == 1U);
    auto const rel_wp = requireValue(rel[0].window_pipeline);
    CHECK(rel_wp.steps.size() == 2U);
    auto const rel_rr = requireValue(rel[0].pipeline.range_reduction);
    CHECK(rel_rr.reduction_name == "EventCount");

    // raster_events_relative is retired on ColumnSpec lowering
    CHECK_FALSE(expandPresetToColumnSpecs(
                        "raster_events_relative",
                        ColumnRecipePresetArgs{.output_name = "r", .source_key = "spikes"},
                        "bind_interval_start")
                        .has_value());
}

TEST_CASE("Design preset JSON parsing rejects mismatched field types without throwing",
          "[TensorDesign][design-presets]") {
    using Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson;
    using Neuralyzer::TensorDesign::parseDesignPresetArgs;

    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"row_source_key", 123}}).has_value());
    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"row_source", false}}).has_value());
    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"curvature_source_key", nullptr}}).has_value());
    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"onset_pre", "10"}}).has_value());
    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"onset_post", 2.5}}).has_value());
    CHECK_FALSE(parseDesignPresetArgs(nlohmann::json{{"onset_post", true}}).has_value());
    CHECK_FALSE(parseAndExpandDesignSpecJson(
                        R"({"preset":"whisker_contact_feature_table","parameters":"not_an_object"})")
                        .has_value());
    CHECK_FALSE(parseAndExpandDesignSpecJson(
                        R"({"preset":"whisker_contact_feature_table","tensor_key":99,"parameters":{"row_source_key":"c","curvature_source_key":"k","spike_source_key":"s","angle_source_key":"a"}})")
                        .has_value());
}
