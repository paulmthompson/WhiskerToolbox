/**
 * @file test_tensor_whisker_contact_scenario.cpp
 * @brief Integration tests building tensors from the whisker-contact scenario via TensorDesign.
 */

#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"

#include "fixtures/whisker_contact_test_fixture.hpp"

#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>

using namespace Neuralyzer::TensorDesign;

namespace {

template<typename T>
T requireValue(std::optional<T> const & opt) {
    if (!opt.has_value()) {
        throw std::runtime_error("expected optional value");
    }
    return opt.value();
}

std::string whiskerContactDesignSpecJson(
        std::string const & contact_key,
        std::string const & curvature_key,
        std::string const & angle_key,
        std::string const & spikes_key,
        std::int64_t const one_frame_ticks) {
    return R"({
  "tensor_key": "contact_features",
  "row_source": {
    "kind": "DataContainer",
    "data_key": ")" +
           contact_key + R"("
  },
  "columns": [
    {
      "name": "mean_curvature",
      "source_key": ")" +
           curvature_key + R"(",
      "pipeline": { "steps": [], "range_reduction": { "reduction_name": "MeanValue" } }
    },
    {
      "name": "spike_count",
      "source_key": ")" +
           spikes_key + R"(",
      "pipeline": { "steps": [], "range_reduction": { "reduction_name": "EventCount" } }
    },
    {
      "name": "onset_spike_present",
      "source_key": ")" +
           spikes_key + R"(",
      "window_pipeline": {
        "steps": [
          { "step_id": "contact_start", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "onset_window",  "transform_name": "TickToInterval", "parameters": { "pre": 0, "post": )" +
           std::to_string(one_frame_ticks) + R"( } }
        ]
      },
      "pipeline": { "steps": [], "range_reduction": { "reduction_name": "EventPresence" } }
    },
    {
      "name": "angle_at_onset",
      "source_key": ")" +
           angle_key + R"(",
      "window_pipeline": {
        "steps": [
          { "step_id": "contact_start", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "point_window",  "transform_name": "TickToInterval", "parameters": { "pre": 0, "post": 0 } }
        ]
      },
      "pipeline": { "steps": [], "range_reduction": { "reduction_name": "FirstValue" } }
    }
  ]
})";
}

/**
 * @brief Compute whether the scenario has any spike in the first contact frame.
 * @pre scenario.contact and scenario.spikes must have valid TimeFrames.
 * @param scenario Generated whisker-contact data.
 * @param contact_interval Contact interval in clock-tick space (from @c contact->view()).
 * @return 1.0 when at least one spike falls in the one-frame onset window
 *         [start_index, start_index + 1], otherwise 0.0.
 * @post Does not mutate scenario data.
 */
[[nodiscard]] float expectedOnsetSpikePresence(
        WhiskerContactScenario const & scenario,
        ClockTicksInterval const & contact_interval) {
    auto const time_frame = scenario.contact->getTimeFrame();
    if (!time_frame) {
        throw std::runtime_error("expected contact TimeFrame");
    }

    TimeFrameIndex const start_index = time_frame->getIndexAtTime(contact_interval.start, false);
    TimeFrameIndex const end_index(start_index.getValue() + 1);

    ClockTicksInterval const onset_window{
            time_frame->getTimeAtIndex(start_index),
            time_frame->getTimeAtIndex(end_index)};
    auto const onset_events = scenario.spikes->viewInRange(onset_window);

    for ([[maybe_unused]] auto const & event: onset_events) {
        return 1.0f;
    }
    return 0.0f;
}

}// namespace

TEST_CASE("Whisker contact scenario builds tensor from design JSON",
          "[TensorDesign][whisker_contact]") {
    WhiskerContactScenarioConfig cfg;
    cfg.duration_sec = 10.0;
    WhiskerContactTestFixture fixture(cfg);

    auto const & scenario = fixture.scenario();
    auto const num_rows = scenario.contact->size();
    REQUIRE(num_rows > 0);

    auto const one_frame_ticks = static_cast<std::int64_t>(scenario.config.samplesPerTimeFrame());
    auto const json = whiskerContactDesignSpecJson(
            scenario.config.contact_key,
            scenario.config.curvature_key,
            scenario.config.angle_key,
            scenario.config.spikes_key,
            one_frame_ticks);

    auto const built = requireValue(buildTensorFromDesignSpecJson(fixture.dm(), json));
    CHECK(built.rowType() == ::RowType::EntityId);
    REQUIRE(built.numRows() == num_rows);
    REQUIRE(built.numColumns() == 4);

    auto const mean_curvature = built.getColumn(0);
    auto const spike_counts = built.getColumn(1);
    auto const onset_spike_present = built.getColumn(2);
    auto const angle_at_onset = built.getColumn(3);
    REQUIRE(mean_curvature.size() == num_rows);
    REQUIRE(spike_counts.size() == num_rows);
    REQUIRE(onset_spike_present.size() == num_rows);
    REQUIRE(angle_at_onset.size() == num_rows);

    double onset_spike_contacts = 0.0;
    for (std::size_t row_index = 0; row_index < num_rows; ++row_index) {
        REQUIRE(std::isfinite(mean_curvature[row_index]));
        REQUIRE(spike_counts[row_index] >= 0.0f);
        REQUIRE((onset_spike_present[row_index] == 0.0f ||
                 onset_spike_present[row_index] == 1.0f));
        REQUIRE(std::isfinite(angle_at_onset[row_index]));
    }

    std::size_t row_index = 0;
    REQUIRE(scenario.contact->getTimeFrame() != nullptr);
    for (auto const & contact_with_id: scenario.contact->view()) {
        auto const expected_presence = expectedOnsetSpikePresence(
                scenario, contact_with_id.interval);
        REQUIRE(onset_spike_present[row_index] == expected_presence);

        auto const expected_angle = scenario.angle->getAtTime(
                contact_with_id.interval.start, ClockLookupMode::Exact);
        REQUIRE(expected_angle.has_value());
        REQUIRE(angle_at_onset[row_index] == expected_angle.value());

        onset_spike_contacts += static_cast<double>(onset_spike_present[row_index]);
        ++row_index;
    }
    REQUIRE(row_index == num_rows);

    double const total_spikes = std::accumulate(
            spike_counts.begin(), spike_counts.end(), 0.0);
    REQUIRE(total_spikes > 0.0);

    double const mean_spikes_per_contact = total_spikes / static_cast<double>(num_rows);
    REQUIRE(mean_spikes_per_contact > 1.0);
    REQUIRE(onset_spike_contacts > 0.0);

    // Verify top-level preset JSON -> populateDataManager -> OpNode -> CompiledTensorDesignShadowOp replay parity
    std::string const preset_json = R"({
      "tensor_key": "preset_contact_features",
      "preset": "whisker_contact_feature_table",
      "parameters": {
        "row_source_key": ")" + scenario.config.contact_key +
                                    R"(",
        "curvature_source_key": ")" +
                                    scenario.config.curvature_key + R"(",
        "spike_source_key": ")" + scenario.config.spikes_key +
                                    R"(",
        "angle_source_key": ")" + scenario.config.angle_key +
                                    R"(",
        "onset_pre": 0,
        "onset_post": )" + std::to_string(one_frame_ticks) +
                                    R"(
      }
    })";
    auto const preset_spec = requireValue(parseAndExpandDesignSpecJson(preset_json));
    REQUIRE(populateDataManager(fixture.dm(), preset_spec));

    auto const hosted = fixture.dm().getData<TensorData>("preset_contact_features");
    REQUIRE(hosted != nullptr);
    CHECK(hosted->rowType() == ::RowType::EntityId);
    CHECK(hosted->materializeFlat() == built.materializeFlat());

    auto const * const reg = fixture.dm().getEntityRegistry();
    REQUIRE(reg != nullptr);
    auto const op = reg->findProducerOp(reg->versionedId(hosted->containerId()));
    REQUIRE(op.has_value());
    auto const shadow_op = CompiledTensorDesignShadowOp::compile(*op, fixture.dm());
    REQUIRE(shadow_op.has_value());
    OverlayPayloadProvider const overlay(&fixture.dm());
    auto const replayed = shadow_op->evaluate(overlay);
    REQUIRE(replayed.has_value());
    CHECK((*replayed)->materializeFlat() == hosted->materializeFlat());
}
