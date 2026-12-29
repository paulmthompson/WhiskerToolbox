// Unit tests for V2 Pipeline Loader
// Tests JSON loading, validation, and error handling

#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "ParameterSchema/FieldTypes.hpp"
#include "TransformsV2/algorithms/MaskArea/MaskArea.hpp"
#include "TransformsV2/core/ElementRegistryRegistration.hpp"
#include "TransformsV2/core/RangeReductionRegistryRegistration.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <rfl/Validator.hpp>
#include <rfl/json.hpp>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

// ============================================================================
// Pipeline Descriptor Tests
// ============================================================================

TEST_CASE("PipelineDescriptor can be serialized to JSON", "[pipeline][json]") {
    PipelineDescriptor descriptor;
    descriptor.metadata = PipelineMetadata{
            .name = "Test Pipeline",
            .version = "1.0"};

    descriptor.steps = {
            PipelineStepDescriptor{
                    .step_id = "step1",
                    .transform_name = "CalculateMaskArea"}};

    auto json = savePipelineToJson(descriptor);
    REQUIRE(!json.empty());
    REQUIRE(json.find("Test Pipeline") != std::string::npos);
    REQUIRE(json.find("CalculateMaskArea") != std::string::npos);
}

TEST_CASE("PipelineDescriptor can be deserialized from JSON", "[pipeline][json]") {
    std::string const json = R"({
        "metadata": {
            "name": "Test Pipeline",
            "version": "1.0"
        },
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ]
    })";

    auto result = rfl::json::read<PipelineDescriptor>(json);
    REQUIRE(result);

    auto desc = result.value();
    REQUIRE(desc.metadata.has_value());
    REQUIRE(desc.metadata->name == "Test Pipeline");
    REQUIRE(desc.steps.size() == 1);
    REQUIRE(desc.steps[0].step_id == "step1");
    REQUIRE(desc.steps[0].transform_name == "CalculateMaskArea");
}

// ============================================================================
// Step Loading Tests
// ============================================================================

TEST_CASE("loadStepFromDescriptor loads valid step with no parameters", "[pipeline][step]") {
    PipelineStepDescriptor const descriptor{
            .step_id = "test_step",
            .transform_name = "CalculateMaskArea"};

    auto result = loadStepFromDescriptor(descriptor);
    REQUIRE(result);

    auto step = result.value();
    REQUIRE(step.transform_name == "CalculateMaskArea");
}

TEST_CASE("loadStepFromDescriptor loads valid step with parameters", "[pipeline][step]") {
    // Create parameters as rfl::Generic (simulating JSON parse)
    std::string const param_json = R"({"scale_factor": 2.5, "min_area": 10.0})";
    auto param_generic = rfl::json::read<rfl::Generic>(param_json).value();

    PipelineStepDescriptor const descriptor{
            .step_id = "test_step",
            .transform_name = "CalculateMaskArea",
            .parameters = param_generic};

    auto result = loadStepFromDescriptor(descriptor);
    REQUIRE(result);

    auto step = result.value();
    REQUIRE(step.transform_name == "CalculateMaskArea");

    // Verify parameters were loaded correctly
    auto const & params = std::any_cast<MaskAreaParams const &>(step.params);
    REQUIRE(params.scale_factor.value() == 2.5f);
    REQUIRE(params.min_area.value() == 10.0f);
}

TEST_CASE("loadStepFromDescriptor rejects unknown transform", "[pipeline][step][error]") {
    PipelineStepDescriptor const descriptor{
            .step_id = "test_step",
            .transform_name = "NonExistentTransform"};

    auto result = loadStepFromDescriptor(descriptor);
    REQUIRE(!result);
    REQUIRE(std::string(result.error().what()).find("not found") != std::string::npos);
}

TEST_CASE("loadStepFromDescriptor rejects invalid parameters", "[pipeline][step][error]") {
    // Negative scale_factor should fail validation
    std::string const param_json = R"({"scale_factor": -1.0})";
    auto param_generic = rfl::json::read<rfl::Generic>(param_json).value();

    PipelineStepDescriptor const descriptor{
            .step_id = "test_step",
            .transform_name = "CalculateMaskArea",
            .parameters = param_generic};

    auto result = loadStepFromDescriptor(descriptor);
    REQUIRE(!result);
}

TEST_CASE("loadStepFromDescriptor skips disabled steps", "[pipeline][step]") {
    PipelineStepDescriptor const descriptor{
            .step_id = "test_step",
            .transform_name = "CalculateMaskArea",
            .enabled = false};

    auto result = loadStepFromDescriptor(descriptor);
    REQUIRE(!result);
    REQUIRE(std::string(result.error().what()).find("disabled") != std::string::npos);
}

// ============================================================================
// Pipeline Loading Tests
// ============================================================================

TEST_CASE("loadPipelineFromJson loads minimal valid pipeline", "[pipeline][json]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);
}

TEST_CASE("loadPipelineFromJson loads pipeline with metadata", "[pipeline][json]") {
    std::string const json = R"({
        "metadata": {
            "name": "Test Pipeline",
            "description": "A test pipeline",
            "version": "1.0",
            "author": "Test Author"
        },
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);
}

TEST_CASE("loadPipelineFromJson loads pipeline with parameters", "[pipeline][json]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "calculate_area",
                "transform_name": "CalculateMaskArea",
                "parameters": {
                    "scale_factor": 1.5,
                    "min_area": 5.0,
                    "exclude_holes": true
                }
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);
}

TEST_CASE("loadPipelineFromJson loads multi-step pipeline", "[pipeline][json]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea",
                "parameters": {
                    "scale_factor": 1.5
                }
            },
            {
                "step_id": "step2",
                "transform_name": "SumReduction",
                "parameters": {
                    "ignore_nan": true
                }
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);
}

TEST_CASE("loadPipelineFromJson rejects empty pipeline", "[pipeline][json][error]") {
    std::string const json = R"({
        "steps": []
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(!result);
    REQUIRE(std::string(result.error().what()).find("at least one step") != std::string::npos);
}

TEST_CASE("loadPipelineFromJson rejects malformed JSON", "[pipeline][json][error]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1"
                // Missing transform_name - invalid JSON
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(!result);
}

TEST_CASE("loadPipelineFromJson rejects pipeline with invalid step", "[pipeline][json][error]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "NonExistentTransform"
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(!result);
    REQUIRE(std::string(result.error().what()).find("not found") != std::string::npos);
}

TEST_CASE("loadPipelineFromJson rejects pipeline with invalid parameters", "[pipeline][json][error]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea",
                "parameters": {
                    "scale_factor": -1.0
                }
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(!result);
}

TEST_CASE("loadPipelineFromJson handles optional fields", "[pipeline][json]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea",
                "description": "Calculate mask area",
                "enabled": true,
                "tags": ["analysis", "masks"]
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);
}

// ============================================================================
// File Loading Tests
// ============================================================================

TEST_CASE("loadPipelineFromFile handles missing file", "[pipeline][file][error]") {
    auto result = loadPipelineFromFile("/nonexistent/path/pipeline.json");
    REQUIRE(!result);
    REQUIRE(std::string(result.error().what()).find("open") != std::string::npos);
}

// ============================================================================
// Round-Trip Tests
// ============================================================================

TEST_CASE("Pipeline descriptor round-trips through JSON", "[pipeline][json][roundtrip]") {
    PipelineDescriptor original;
    original.metadata = PipelineMetadata{
            .name = "Test Pipeline",
            .version = "1.0"};

    std::string const param_json = R"({"scale_factor": 2.5})";
    auto param_generic = rfl::json::read<rfl::Generic>(param_json).value();

    original.steps = {
            PipelineStepDescriptor{
                    .step_id = "step1",
                    .transform_name = "CalculateMaskArea",
                    .parameters = param_generic}};

    // Serialize
    auto json = savePipelineToJson(original);

    // Deserialize
    auto result = rfl::json::read<PipelineDescriptor>(json);
    REQUIRE(result);

    auto recovered = result.value();
    REQUIRE(recovered.metadata.has_value());
    REQUIRE(recovered.metadata->name == "Test Pipeline");
    REQUIRE(recovered.steps.size() == 1);
    REQUIRE(recovered.steps[0].step_id == "step1");
    REQUIRE(recovered.steps[0].transform_name == "CalculateMaskArea");
    REQUIRE(recovered.steps[0].parameters.has_value());
}

// ============================================================================
// Range Reduction Loading Tests
// ============================================================================

TEST_CASE("loadPipelineFromJson loads pipeline with range reduction", "[pipeline][json][range_reduction]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ],
        "range_reduction": {
            "reduction_name": "EventCount"
        }
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);

    auto pipeline = result.value();
    REQUIRE(pipeline.hasRangeReduction());

    auto const & reduction = pipeline.getRangeReduction();
    REQUIRE(reduction.has_value());
    REQUIRE(reduction->reduction_name == "EventCount");
}

TEST_CASE("loadPipelineFromJson loads pipeline with parameterized range reduction", "[pipeline][json][range_reduction]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ],
        "range_reduction": {
            "reduction_name": "EventCountInWindow",
            "parameters": {
                "window_start": -0.5,
                "window_end": 1.0
            }
        }
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);

    auto pipeline = result.value();
    REQUIRE(pipeline.hasRangeReduction());

    auto const & reduction = pipeline.getRangeReduction();
    REQUIRE(reduction.has_value());
    REQUIRE(reduction->reduction_name == "EventCountInWindow");
    REQUIRE(reduction->params.has_value());
}

TEST_CASE("loadPipelineFromJson loads pipeline without range reduction", "[pipeline][json][range_reduction]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ]
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);

    auto pipeline = result.value();
    REQUIRE_FALSE(pipeline.hasRangeReduction());
}

TEST_CASE("loadPipelineFromJson rejects unknown range reduction", "[pipeline][json][range_reduction][error]") {
    std::string const json = R"({
        "steps": [
            {
                "step_id": "step1",
                "transform_name": "CalculateMaskArea"
            }
        ],
        "range_reduction": {
            "reduction_name": "NonExistentReduction"
        }
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE_FALSE(result);
    REQUIRE(std::string(result.error().what()).find("not found") != std::string::npos);
}

TEST_CASE("loadRangeReductionFromDescriptor loads stateless reduction", "[pipeline][range_reduction]") {
    RangeReductionStepDescriptor const descriptor{
            .reduction_name = "EventCount"};

    auto result = loadRangeReductionFromDescriptor(descriptor);
    REQUIRE(result);

    auto const & [name, params] = result.value();
    REQUIRE(name == "EventCount");
    REQUIRE(params.has_value());
}

TEST_CASE("loadRangeReductionFromDescriptor loads parameterized reduction", "[pipeline][range_reduction]") {
    std::string const param_json = R"({"window_start": 0.0, "window_end": 2.0})";
    auto param_generic = rfl::json::read<rfl::Generic>(param_json).value();

    RangeReductionStepDescriptor const descriptor{
            .reduction_name = "EventCountInWindow",
            .parameters = param_generic};

    auto result = loadRangeReductionFromDescriptor(descriptor);
    REQUIRE(result);

    auto const & [name, params] = result.value();
    REQUIRE(name == "EventCountInWindow");
    REQUIRE(params.has_value());
}

TEST_CASE("loadRangeReductionFromDescriptor rejects unknown reduction", "[pipeline][range_reduction][error]") {
    RangeReductionStepDescriptor const descriptor{
            .reduction_name = "UnknownReduction"};

    auto result = loadRangeReductionFromDescriptor(descriptor);
    REQUIRE_FALSE(result);
    REQUIRE(std::string(result.error().what()).find("not found") != std::string::npos);
}

TEST_CASE("RangeReductionStepDescriptor can be serialized to JSON", "[pipeline][json][range_reduction]") {
    PipelineDescriptor descriptor;
    descriptor.metadata = PipelineMetadata{
            .name = "Reduction Pipeline",
            .version = "1.0"};

    descriptor.steps = {
            PipelineStepDescriptor{
                    .step_id = "step1",
                    .transform_name = "CalculateMaskArea"}};

    descriptor.range_reduction = RangeReductionStepDescriptor{
            .reduction_name = "FirstPositiveLatency",
            .description = "First spike latency"};

    auto json = savePipelineToJson(descriptor);
    REQUIRE(!json.empty());
    REQUIRE(json.find("FirstPositiveLatency") != std::string::npos);
    REQUIRE(json.find("range_reduction") != std::string::npos);
}

TEST_CASE("Pipeline descriptor with range reduction round-trips through JSON", "[pipeline][json][range_reduction][roundtrip]") {
    PipelineDescriptor original;
    original.metadata = PipelineMetadata{
            .name = "Reduction Pipeline",
            .version = "1.0"};

    original.steps = {
            PipelineStepDescriptor{
                    .step_id = "step1",
                    .transform_name = "CalculateMaskArea"}};

    std::string const param_json = R"({"window_start": -1.0, "window_end": 1.0})";
    auto param_generic = rfl::json::read<rfl::Generic>(param_json).value();

    original.range_reduction = RangeReductionStepDescriptor{
            .reduction_name = "EventCountInWindow",
            .parameters = param_generic,
            .description = "Count events in window"};

    // Serialize
    auto json = savePipelineToJson(original);

    // Deserialize
    auto result = rfl::json::read<PipelineDescriptor>(json);
    REQUIRE(result);

    auto recovered = result.value();
    REQUIRE(recovered.range_reduction.has_value());
    REQUIRE(recovered.range_reduction->reduction_name == "EventCountInWindow");
    REQUIRE(recovered.range_reduction->parameters.has_value());
    REQUIRE(recovered.range_reduction->description.has_value());
    REQUIRE(recovered.range_reduction->description.value() == "Count events in window");
}

TEST_CASE("Pipeline with only range reduction (no steps) can be loaded", "[pipeline][json][range_reduction]") {
    std::string const json = R"({
        "steps": [],
        "range_reduction": {
            "reduction_name": "EventCount"
        }
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE(result);

    auto pipeline = result.value();
    REQUIRE(pipeline.hasRangeReduction());
}

TEST_CASE("Pipeline with no steps and no range reduction is rejected", "[pipeline][json][error]") {
    std::string const json = R"({
        "steps": []
    })";

    auto result = loadPipelineFromJson(json);
    REQUIRE_FALSE(result);
    REQUIRE(std::string(result.error().what()).find("at least one step or a range reduction") != std::string::npos);
}

// ============================================================================
// Detailed Parameter Validation Diagnostics (Step 2.1)
// ============================================================================

namespace {

struct ConstrainedV2TestParams {
    rfl::Validator<int, rfl::Minimum<1>> window = 1;
    parameter_schema::NonNegativeInt offset{0};
    parameter_schema::PositiveInt stride{1};
};

}// namespace

TEST_CASE("ElementRegistry and PipelineLoader preserve rfl::Error and FieldTypes diagnostics",
          "[pipeline][json][validation]") {
    SECTION("Out-of-range rfl::Validator on CalculateMaskArea names scale_factor") {
        auto & reg = ElementRegistry::instance();
        auto const res = reg.deserializeParametersWithError(
                "CalculateMaskArea", R"({"scale_factor": -1.0})");
        REQUIRE_FALSE(res.has_value());
        INFO(res.error);
        CHECK(res.error.find("scale_factor") != std::string::npos);

        auto const val_err = reg.validateParametersJson(
                "CalculateMaskArea", R"({"scale_factor": -1.0})");
        REQUIRE(val_err.has_value());
        CHECK(val_err->find("scale_factor") != std::string::npos);

        auto const io_res = loadParametersForTransformWithResult(
                "CalculateMaskArea", R"({"scale_factor": -1.0})");
        REQUIRE_FALSE(io_res);
        CHECK(std::string(io_res.error().what()).find("scale_factor") != std::string::npos);

        std::string const pipeline_json = R"({
            "steps": [
                {
                    "step_id": "area_step",
                    "transform_name": "CalculateMaskArea",
                    "parameters": {"scale_factor": -1.0}
                }
            ]
        })";
        auto const loaded = loadPipelineFromJson(pipeline_json);
        REQUIRE_FALSE(loaded);
        INFO(loaded.error().what());
        CHECK(std::string(loaded.error().what()).find("scale_factor") != std::string::npos);
    }

    SECTION("Invalid parameter type on CalculateMaskArea names scale_factor") {
        std::string const pipeline_json = R"({
            "steps": [
                {
                    "step_id": "area_step",
                    "transform_name": "CalculateMaskArea",
                    "parameters": {"scale_factor": "not_a_float"}
                }
            ]
        })";
        auto const loaded = loadPipelineFromJson(pipeline_json);
        REQUIRE_FALSE(loaded);
        INFO(loaded.error().what());
        CHECK(std::string(loaded.error().what()).find("scale_factor") != std::string::npos);
    }

    SECTION("Isolated ElementRegistry validates rfl::Validator and ParameterSchema FieldTypes") {
        ElementRegistry local_reg;
        local_reg.registerTransform<float, float, ConstrainedV2TestParams>(
                "ConstrainedScalar",
                [](float const & x, ConstrainedV2TestParams const & p) -> float {
                    return x * static_cast<float>(p.stride.value);
                });

        CHECK_FALSE(local_reg.validateParametersJson(
                                     "ConstrainedScalar",
                                     R"({"window": 3, "offset": 0, "stride": 2})")
                            .has_value());

        auto const bad_window = local_reg.validateParametersJson(
                "ConstrainedScalar", R"({"window": 0, "offset": 0, "stride": 2})");
        REQUIRE(bad_window.has_value());
        INFO(*bad_window);
        CHECK(bad_window->find("window") != std::string::npos);

        auto const bad_offset = local_reg.validateParametersJson(
                "ConstrainedScalar", R"({"window": 1, "offset": -3, "stride": 2})");
        REQUIRE(bad_offset.has_value());
        INFO(*bad_offset);
        CHECK(bad_offset->find("offset") != std::string::npos);

        auto const bad_stride = local_reg.validateParametersJson(
                "ConstrainedScalar", R"({"window": 1, "offset": 0, "stride": 0})");
        REQUIRE(bad_stride.has_value());
        INFO(*bad_stride);
        CHECK(bad_stride->find("stride") != std::string::npos);

        auto const bad_type = local_reg.validateParametersJson(
                "ConstrainedScalar", R"({"window": "wrong", "offset": 0, "stride": 1})");
        REQUIRE(bad_type.has_value());
        INFO(*bad_type);
        CHECK(bad_type->find("window") != std::string::npos);
    }
}

TEST_CASE("RangeReductionRegistry and PipelineLoader preserve rfl::Error and FieldTypes diagnostics",
          "[pipeline][json][range_reduction][validation]") {
    SECTION("Invalid parameter type on EventCountInWindow surfaces field name through PipelineLoader") {
        std::string const pipeline_json = R"({
            "steps": [],
            "range_reduction": {
                "reduction_name": "EventCountInWindow",
                "parameters": {
                    "window_start": "not_a_number",
                    "window_end": 100.0
                }
            }
        })";
        auto const loaded = loadPipelineFromJson(pipeline_json);
        REQUIRE_FALSE(loaded);
        INFO(loaded.error().what());
        CHECK(std::string(loaded.error().what()).find("window_start") != std::string::npos);
    }

    SECTION("Isolated RangeReductionRegistry validates rfl::Validator, FieldTypes, and types") {
        RangeReductionRegistry local_reg;
        local_reg.registerReduction<float, float, ConstrainedV2TestParams>(
                "ConstrainedReduce",
                [](std::span<float const> vals, ConstrainedV2TestParams const & p) -> float {
                    return vals.empty() ? 0.0f : vals.front() * static_cast<float>(p.stride.value);
                });

        CHECK_FALSE(local_reg.validateParametersJson(
                                     "ConstrainedReduce",
                                     R"({"window": 2, "offset": 1, "stride": 3})")
                            .has_value());

        auto const bad_window = local_reg.validateParametersJson(
                "ConstrainedReduce", R"({"window": 0, "offset": 0, "stride": 1})");
        REQUIRE(bad_window.has_value());
        INFO(*bad_window);
        CHECK(bad_window->find("window") != std::string::npos);

        auto const bad_offset = local_reg.validateParametersJson(
                "ConstrainedReduce", R"({"window": 1, "offset": -1, "stride": 1})");
        REQUIRE(bad_offset.has_value());
        INFO(*bad_offset);
        CHECK(bad_offset->find("offset") != std::string::npos);

        auto const bad_stride = local_reg.validateParametersJson(
                "ConstrainedReduce", R"({"window": 1, "offset": 0, "stride": 0})");
        REQUIRE(bad_stride.has_value());
        INFO(*bad_stride);
        CHECK(bad_stride->find("stride") != std::string::npos);

        auto const bad_type = local_reg.validateParametersJson(
                "ConstrainedReduce", R"({"window": "bad_type", "offset": 0, "stride": 1})");
        REQUIRE(bad_type.has_value());
        INFO(*bad_type);
        CHECK(bad_type->find("window") != std::string::npos);
    }
}

TEST_CASE("validateJsonPipeline validates TransformsV2 sub-pipelines and TypeChainResolver compatibility",
          "[pipeline][json][validate][TypeChainResolver]") {
    using namespace Neuralyzer::DataManagerPipeline;

    register_transformsv2_commands();

    auto const temp_dir = std::filesystem::temp_directory_path() / "wt_v2_subpipeline_validate_test";
    std::filesystem::remove_all(temp_dir);
    std::filesystem::create_directories(temp_dir);

    struct CleanupGuard {
        std::filesystem::path dir;
        ~CleanupGuard() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } const cleanup{temp_dir};

    // Valid curvature sub-pipeline: LineData -> RaggedAnalogTimeSeries -> AnalogTimeSeries
    auto const curvature_path = temp_dir / "curvature.json";
    {
        std::ofstream ofs(curvature_path);
        ofs << R"({
            "steps": [
                {
                    "step_id": "curv",
                    "transform_name": "CalculateLineCurvature",
                    "parameters": {
                        "position": 0.5,
                        "method": "PolynomialFit",
                        "polynomial_order": 3,
                        "fitting_window_percentage": 0.9
                    }
                },
                {
                    "step_id": "reduce",
                    "transform_name": "SumReduction"
                }
            ]
        })";
    }

    // Valid sinc upsample sub-pipeline: AnalogTimeSeries -> AnalogTimeSeries
    auto const sinc_path = temp_dir / "sinc.json";
    {
        std::ofstream ofs(sinc_path);
        ofs << R"({
            "steps": [
                {
                    "step_id": "up",
                    "transform_name": "SincInterpolation",
                    "parameters": {
                        "upsampling_factor": 4
                    }
                }
            ]
        })";
    }

    // Bad sub-pipeline: invalid parameter (scale_factor < 0 on CalculateMaskArea)
    auto const bad_param_path = temp_dir / "bad_param.json";
    {
        std::ofstream ofs(bad_param_path);
        ofs << R"({
            "steps": [
                {
                    "step_id": "area",
                    "transform_name": "CalculateMaskArea",
                    "parameters": {
                        "scale_factor": -1.0
                    }
                }
            ]
        })";
    }

    ValidatePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_base_path = temp_dir.string();

    SECTION("Valid chained Line -> Curvature(Analog) -> SincInterpolation(Analog) -> CSV save passes") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"data",
                 nlohmann::json::array({{{"data_type", "line"},
                                         {"name", "whisker_0"},
                                         {"filepath", "nonexistent_whisker.csv"},
                                         {"format", "csv"}}})},
                {"commands",
                 nlohmann::json::array({{{"command_name", "RunTransformsV2Pipeline"},
                                         {"parameters",
                                          {{"input_key", "whisker_0"},
                                           {"output_key", "curv"},
                                           {"pipeline_path", "curvature.json"}}}},
                                        {{"command_name", "RunTransformsV2Pipeline"},
                                         {"parameters",
                                          {{"input_key", "curv"},
                                           {"output_key", "curv_4x"},
                                           {"pipeline_path", "sinc.json"}}}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "curv_4x"},
                                         {"format", "csv"},
                                         {"path", "curv_4x.csv"},
                                         {"format_options", {{"precision", 4}}}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK(res.m_valid);
        CHECK(res.m_errors.empty());
    }

    SECTION("Incompatible input container type (Analog fed to CalculateLineCurvature) is rejected by TypeChainResolver") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"data",
                 nlohmann::json::array({{{"data_type", "analog"},
                                         {"name", "sig"},
                                         {"filepath", "nonexistent_sig.csv"},
                                         {"format", "csv"}}})},
                {"commands",
                 nlohmann::json::array({{{"command_name", "RunTransformsV2Pipeline"},
                                         {"parameters",
                                          {{"input_key", "sig"},
                                           {"output_key", "bad_out"},
                                           {"pipeline_path", "curvature.json"}}}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK_FALSE(res.m_valid);
        REQUIRE_FALSE(res.m_errors.empty());
        CHECK(res.m_errors.front().find("CalculateLineCurvature") != std::string::npos);
        CHECK(res.m_errors.front().find("AnalogTimeSeries") != std::string::npos);
    }

    SECTION("Sub-pipeline with out-of-range parameter surfaces field diagnostic") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"data",
                 nlohmann::json::array({{{"data_type", "mask"},
                                         {"name", "m"},
                                         {"filepath", "nonexistent_mask.hdf5"},
                                         {"format", "hdf5"}}})},
                {"commands",
                 nlohmann::json::array({{{"command_name", "RunTransformsV2Pipeline"},
                                         {"parameters",
                                          {{"input_key", "m"},
                                           {"output_key", "area"},
                                           {"pipeline_path", "bad_param.json"}}}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK_FALSE(res.m_valid);
        REQUIRE_FALSE(res.m_errors.empty());
        CHECK(res.m_errors.front().find("scale_factor") != std::string::npos);
    }
}

TEST_CASE("loadPipelineFromDescriptor compiles standalone PipelineDescriptor directly",
          "[pipeline][descriptor]") {
    PipelineDescriptor empty_desc;
    CHECK_FALSE(loadPipelineFromDescriptor(empty_desc, /*allow_empty=*/false));
    auto const allowed_empty = loadPipelineFromDescriptor(empty_desc, /*allow_empty=*/true);
    REQUIRE(allowed_empty);
    CHECK(allowed_empty.value().empty());
    CHECK_FALSE(allowed_empty.value().hasRangeReduction());

    PipelineDescriptor desc;
    desc.steps.push_back(PipelineStepDescriptor{
            .step_id = "area",
            .transform_name = "CalculateMaskArea"});
    desc.range_reduction = RangeReductionStepDescriptor{
            .reduction_name = "FirstValue"};

    auto const compiled = loadPipelineFromDescriptor(desc);
    REQUIRE(compiled);
    CHECK(compiled.value().size() == 1U);
    CHECK(compiled.value().hasRangeReduction());
}
