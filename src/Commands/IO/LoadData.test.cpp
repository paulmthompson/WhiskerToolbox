/**
 * @file LoadData.test.cpp
 * @brief Unit tests for the LoadData command
 */

#include "Commands/IO/LoadData.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandFactory.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/DataObjects/ChangeImageSize.hpp"
#include "Commands/IO/SaveData.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/IO/SavePathResolver.hpp"
#include "Commands/Identity/RenameData.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <nlohmann/json.hpp>

#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"

#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <rfl/json.hpp>

#include <filesystem>
#include <fstream>

using namespace commands;

// ============================================================================
// Helper: ensure internal loaders are registered on the global singleton
// ============================================================================
namespace {

struct RegistryInitializer {
    RegistryInitializer() {
        static bool initialized = false;
        if (!initialized) {
            registerInternalLoaders();
            initialized = true;
        }
    }
};

[[maybe_unused]] RegistryInitializer const g_init{};

/// Create a CSV file with known point data and return its path
std::filesystem::path writeTestPointCSV(std::filesystem::path const & dir) {
    auto const filepath = dir / "test_points.csv";
    std::ofstream ofs(filepath);
    ofs << "0 1.0 2.0\n";
    ofs << "5 3.0 4.0\n";
    ofs << "10 5.0 6.0\n";
    return filepath;
}

/// Create a unique temp directory and return its path
std::filesystem::path makeTempDir() {
    auto dir = std::filesystem::temp_directory_path() / "whisker_load_data_test";
    std::filesystem::create_directories(dir);
    return dir;
}

/// Remove the temp directory if it exists
void cleanupTempDir(std::filesystem::path const & dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

}// namespace

// ============================================================================
// Factory tests
// ============================================================================

TEST_CASE("createCommand creates LoadData from valid params",
          "[commands][LoadData][factory]") {
    auto const json = R"({
        "data_key": "my_points",
        "data_type": "PointData",
        "filepath": "/tmp/test.csv",
        "format": "csv"
    })";
    auto const generic = rfl::json::read<rfl::Generic>(json).value();
    auto cmd = createCommand("LoadData", generic);
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->commandName() == "LoadData");
    REQUIRE(cmd->isUndoable());
}

TEST_CASE("createCommand creates LoadData with format_options",
          "[commands][LoadData][factory]") {
    auto const json = R"({
        "data_key": "my_points",
        "data_type": "PointData",
        "filepath": "/tmp/test.csv",
        "format": "csv",
        "format_options": {"delimiter": ";"}
    })";
    auto const generic = rfl::json::read<rfl::Generic>(json).value();
    auto cmd = createCommand("LoadData", generic);
    REQUIRE(cmd != nullptr);
}

TEST_CASE("createCommand applies DefaultIfMissing when unknown fields are present",
          "[commands][LoadData][factory]") {
    auto const json = R"({"not_a_valid_field": 42})";
    auto const generic = rfl::json::read<rfl::Generic>(json).value();
    auto cmd = createCommand("LoadData", generic);
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->commandName() == "LoadData");
}

TEST_CASE("isKnownCommandName recognizes LoadData",
          "[commands][LoadData][factory]") {
    REQUIRE(isKnownCommandName("LoadData"));
}

// ============================================================================
// Execution tests
// ============================================================================

TEST_CASE("LoadData loads PointData from CSV file",
          "[commands][LoadData]") {
    auto temp_dir = makeTempDir();
    auto const filepath = writeTestPointCSV(temp_dir);

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    LoadData cmd(LoadDataParams{
            .data_key = "loaded_pts",
            .data_type = "PointData",
            .filepath = filepath.string(),
            .format = "csv",
    });

    auto result = cmd.execute(ctx);
    REQUIRE(result.success);
    REQUIRE(result.affected_keys[0] == "loaded_pts");

    // Verify data was loaded into DataManager
    auto pts = dm->getData<PointData>("loaded_pts");
    REQUIRE(pts != nullptr);

    // Verify the data content
    REQUIRE(pts->getTimeCount() == 3);

    EntityId const loaded_cid = dm->resolveDataKey("loaded_pts");
    REQUIRE(loaded_cid.isValid());
    auto const origin = dm->getEntityRegistry()->fileOrigin(loaded_cid);
    REQUIRE(origin.has_value());
    if (origin.has_value()) {
        REQUIRE(origin->filepath ==
                std::filesystem::absolute(filepath).lexically_normal().string());
        REQUIRE(origin->format == "csv");
        REQUIRE(origin->data_type == "PointData");

        // RenameData preserves FileOriginRecord and SavePathResolver provenance
        RenameData rename_cmd(
                RenameDataParams{.old_key = "loaded_pts", .new_key = "renamed_pts"});
        REQUIRE(rename_cmd.execute(ctx).success);
        auto const renamed_res =
                resolveDefaultSavePath(*dm, "renamed_pts", "csv", "fallback.csv");
        CHECK(renamed_res.m_using_file_origin);
        CHECK(renamed_res.m_path == origin->filepath);
    }

    // WholesaleReplacement (Mode 3) mints a new ContainerEntity and clears FileOrigin on that key
    dm->setData<PointData>("renamed_pts", std::make_shared<PointData>(), TimeKey("time"));
    auto const replaced_res = resolveDefaultSavePath(*dm, "renamed_pts", "csv", "fallback.csv");
    CHECK_FALSE(replaced_res.m_using_file_origin);

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData errors on unknown data_type",
          "[commands][LoadData]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    LoadData cmd(LoadDataParams{
            .data_key = "pts",
            .data_type = "UnknownType",
            .filepath = "/tmp/nonexistent.csv",
            .format = "csv",
    });

    auto result = cmd.execute(ctx);
    REQUIRE_FALSE(result.success);
    REQUIRE(result.error_message.find("Unknown data_type") != std::string::npos);
}

TEST_CASE("LoadData with nonexistent file either fails or loads empty data",
          "[commands][LoadData]") {
    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    LoadData cmd(LoadDataParams{
            .data_key = "pts",
            .data_type = "PointData",
            .filepath = "/tmp/definitely_does_not_exist_12345.csv",
            .format = "csv",
    });

    auto result = cmd.execute(ctx);
    // Behavior is loader-dependent: some loaders fail, others return empty data
    if (result.success) {
        auto pts = dm->getData<PointData>("pts");
        REQUIRE(pts != nullptr);
        REQUIRE(pts->getTimeCount() == 0);
    } else {
        REQUIRE_FALSE(result.error_message.empty());
    }
}

TEST_CASE("LoadData errors on unknown format",
          "[commands][LoadData]") {
    auto temp_dir = makeTempDir();
    auto const filepath = writeTestPointCSV(temp_dir);

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    LoadData cmd(LoadDataParams{
            .data_key = "pts",
            .data_type = "PointData",
            .filepath = filepath.string(),
            .format = "totally_fake_format",
    });

    auto result = cmd.execute(ctx);
    REQUIRE_FALSE(result.success);

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData undo removes loaded data",
          "[commands][LoadData]") {
    auto temp_dir = makeTempDir();
    auto const filepath = writeTestPointCSV(temp_dir);

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    LoadData cmd(LoadDataParams{
            .data_key = "loaded_pts",
            .data_type = "PointData",
            .filepath = filepath.string(),
            .format = "csv",
    });

    auto result = cmd.execute(ctx);
    REQUIRE(result.success);
    REQUIRE(dm->getData<PointData>("loaded_pts") != nullptr);

    // Undo should remove the data
    auto undo_result = cmd.undo(ctx);
    REQUIRE(undo_result.success);
    REQUIRE(dm->getData<PointData>("loaded_pts") == nullptr);

    cleanupTempDir(temp_dir);
}

// ============================================================================
// Serialization tests
// ============================================================================

TEST_CASE("LoadData toJson produces valid JSON",
          "[commands][LoadData]") {
    LoadData const cmd(LoadDataParams{
            .data_key = "my_points",
            .data_type = "PointData",
            .filepath = "/tmp/input.csv",
            .format = "csv",
    });

    auto const json_str = cmd.toJson();
    REQUIRE_FALSE(json_str.empty());

    // Should be parseable
    auto parsed = rfl::json::read<LoadDataParams>(json_str);
    REQUIRE(parsed);

    auto const & val = parsed.value();
    REQUIRE(val.data_key == "my_points");
    REQUIRE(val.data_type == "PointData");
    REQUIRE(val.filepath == "/tmp/input.csv");
    REQUIRE(val.format == "csv");
}

// ============================================================================
// Integration tests
// ============================================================================

TEST_CASE("LoadData in a command sequence via factory",
          "[commands][LoadData]") {
    auto temp_dir = makeTempDir();
    auto const filepath = writeTestPointCSV(temp_dir);

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // Create via factory (as would happen in a pipeline)
    auto const json = R"({
        "data_key": "factory_pts",
        "data_type": "PointData",
        "filepath": ")" +
                      filepath.string() +
                      R"(",
        "format": "csv"
    })";
    auto const generic = rfl::json::read<rfl::Generic>(json).value();
    auto cmd = createCommand("LoadData", generic);
    REQUIRE(cmd != nullptr);

    auto result = cmd->execute(ctx);
    REQUIRE(result.success);
    REQUIRE(dm->getData<PointData>("factory_pts") != nullptr);

    cleanupTempDir(temp_dir);
}

TEST_CASE("getCommandInfo returns metadata for LoadData",
          "[commands][LoadData][factory]") {
    auto info = getCommandInfo("LoadData");
    REQUIRE(info.has_value());
    REQUIRE(info->name == "LoadData");
    REQUIRE(info->category == "persistence");
    REQUIRE(info->supports_undo);
    REQUIRE_FALSE(info->parameter_schema.fields.empty());
}

TEST_CASE("LoadData + SaveData round-trip via command sequence",
          "[commands][LoadData]") {
    auto temp_dir = makeTempDir();
    auto const input_filepath = writeTestPointCSV(temp_dir);
    auto const output_filepath = (temp_dir / "roundtrip_output.csv").string();

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // Load
    LoadData load_cmd(LoadDataParams{
            .data_key = "roundtrip_pts",
            .data_type = "PointData",
            .filepath = input_filepath.string(),
            .format = "csv",
    });

    auto load_result = load_cmd.execute(ctx);
    REQUIRE(load_result.success);

    // Save
    SaveData save_cmd(SaveDataParams{
            .data_key = "roundtrip_pts",
            .format = "csv",
            .path = output_filepath,
    });

    auto save_result = save_cmd.execute(ctx);
    REQUIRE(save_result.success);

    // Verify saved file exists and has content
    REQUIRE(std::filesystem::exists(output_filepath));
    std::ifstream ifs(output_filepath);
    std::string const content((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    REQUIRE_FALSE(content.empty());

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData supports TimeFrame loading, custom time_key, and undo",
          "[commands][LoadData][TimeFrame]") {
    auto temp_dir = makeTempDir();
    auto const bin_path = temp_dir / "clock.bin";
    {
        std::ofstream ofs(bin_path, std::ios::binary);
        std::vector<uint16_t> const words = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        ofs.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
    }
    auto const pts_path = writeTestPointCSV(temp_dir);

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    // 1. Load TimeFrame via LoadData
    LoadData load_tf(LoadDataParams{
            .data_key = "cam_clock",
            .data_type = "TimeFrame",
            .filepath = bin_path.string(),
            .format = "uint16_length",
    });
    auto tf_res = load_tf.execute(ctx);
    REQUIRE(tf_res.success);
    auto tf = dm->getTime(TimeKey("cam_clock"));
    REQUIRE(tf != nullptr);
    CHECK(tf->getTotalFrameCount() == 11);

    // 2. Load PointData onto custom time_key
    LoadData load_pts(LoadDataParams{
            .data_key = "cam_pts",
            .data_type = "PointData",
            .filepath = pts_path.string(),
            .format = "csv",
            .time_key = std::string("cam_clock"),
    });
    auto pts_res = load_pts.execute(ctx);
    REQUIRE(pts_res.success);
    CHECK(dm->getTimeKey("cam_pts") == TimeKey("cam_clock"));

    // 3. Undo TimeFrame load removes the newly added clock
    REQUIRE(load_tf.undo(ctx).success);
    CHECK(dm->getTime(TimeKey("cam_clock")) == nullptr);

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData supports batch binary loading (including tensor-backed) and batch undo",
          "[commands][LoadData][batch]") {
    auto temp_dir = makeTempDir();
    auto const bin_path = temp_dir / "two_ch.bin";
    {
        std::ofstream ofs(bin_path, std::ios::binary);
        std::vector<int16_t> const interleaved = {10, 100, 20, 200, 30, 300};
        ofs.write(reinterpret_cast<char const *>(interleaved.data()),
                  static_cast<std::streamsize>(interleaved.size() * sizeof(int16_t)));
    }

    auto dm = std::make_shared<DataManager>();
    CommandContext ctx;
    ctx.data_manager = dm;

    auto const opts_generic =
            rfl::json::read<rfl::Generic>(
                    R"({"num_channels": 2, "binary_data_type": "int16", "use_tensor_backed": true})")
                    .value();

    LoadData batch_cmd(LoadDataParams{
            .data_key = "ephys",
            .data_type = "AnalogTimeSeries",
            .filepath = bin_path.string(),
            .format = "binary",
            .format_options = opts_generic,
    });

    auto res = batch_cmd.execute(ctx);
    REQUIRE(res.success);
    REQUIRE(res.affected_keys.size() == 3);
    CHECK(dm->getData<TensorData>("ephys_tensor") != nullptr);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_0") != nullptr);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_1") != nullptr);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_0")->getNumSamples() == 3);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_1")->getNumSamples() == 3);

    // Undo removes all 3 batch-created keys
    auto undo_res = batch_cmd.undo(ctx);
    REQUIRE(undo_res.success);
    CHECK(dm->getData<TensorData>("ephys_tensor") == nullptr);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_0") == nullptr);
    CHECK(dm->getData<AnalogTimeSeries>("ephys_1") == nullptr);

    cleanupTempDir(temp_dir);
}

TEST_CASE("ChangeImageSize rescales PointData and validates inputs",
          "[commands][ChangeImageSize]") {
    auto dm = std::make_shared<DataManager>();
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2}), /*overwrite=*/true);
    dm->setData<PointData>("pts", TimeKey("time"));
    auto pts = dm->getData<PointData>("pts");
    pts->addEntryAtTime(TimeFrameIndex(0), Point2D<float>{10.0f, 20.0f}, EntityId(1), NotifyObservers::No);

    CommandContext ctx;
    ctx.data_manager = dm;

    ChangeImageSize cmd(ChangeImageSizeParams{
            .data_key = "pts",
            .width = 200,
            .height = 300,
            .original_width = 100,
            .original_height = 100,
    });
    auto res = cmd.execute(ctx);
    REQUIRE(res.success);
    CHECK(pts->getImageSize().width == 200);
    CHECK(pts->getImageSize().height == 300);

    auto const view = pts->getAtTime(ClockTicks{0});
    REQUIRE(view.size() == 1);
    CHECK(view[0].x == 20.0f);
    CHECK(view[0].y == 60.0f);

    // Invalid dimensions rejected
    ChangeImageSize bad_dims(ChangeImageSizeParams{.data_key = "pts", .width = 0, .height = 100});
    CHECK_FALSE(bad_dims.execute(ctx).success);

    // Non-spatial data rejected
    dm->setData<AnalogTimeSeries>("sig", TimeKey("time"));
    ChangeImageSize bad_type(ChangeImageSizeParams{.data_key = "sig", .width = 100, .height = 100});
    CHECK_FALSE(bad_type.execute(ctx).success);
}

TEST_CASE("SaveData metadata includes TensorData and rejects load-only formats",
          "[commands][SaveData]") {
    auto info = getCommandInfo("SaveData");
    REQUIRE(info.has_value());
    CHECK(std::ranges::find(info->supported_data_types, "TensorData") !=
          info->supported_data_types.end());

    auto dm = std::make_shared<DataManager>();
    dm->setData<AnalogTimeSeries>("sig", TimeKey("time"));
    CommandContext ctx;
    ctx.data_manager = dm;

    SaveData cmd(SaveDataParams{
            .data_key = "sig",
            .format = "binary",
            .path = "/tmp/should_not_save.bin",
    });
    CHECK_FALSE(cmd.execute(ctx).success);
}

TEST_CASE("Recorded IO command sequence relativizes paths and replays cleanly into fresh DataManager",
          "[commands][SequenceExecution][LoadData][ChangeImageSize][SaveData]") {
    auto temp_dir = makeTempDir();
    auto const bin_path = temp_dir / "session_clock.bin";
    {
        std::ofstream ofs(bin_path, std::ios::binary);
        std::vector<uint16_t> const words = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        ofs.write(reinterpret_cast<char const *>(words.data()),
                  static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
    }
    auto const pts_path = writeTestPointCSV(temp_dir);
    auto const out_csv = temp_dir / "scaled_out.csv";

    auto dm1 = std::make_shared<DataManager>();
    CommandRecorder recorder;
    CommandContext ctx1;
    ctx1.data_manager = dm1;
    ctx1.observer = &recorder;

    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{{"data_key", "cam_clock"},
                                   {"data_type", "TimeFrame"},
                                   {"filepath", bin_path.string()},
                                   {"format", "uint16_length"}}
                            .dump(),
                    ctx1)
                    .success);

    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{{"data_key", "pts"},
                                   {"data_type", "PointData"},
                                   {"filepath", pts_path.string()},
                                   {"format", "csv"},
                                   {"time_key", "cam_clock"}}
                            .dump(),
                    ctx1)
                    .success);

    REQUIRE(executeSingleCommand(
                    "ChangeImageSize",
                    nlohmann::json{{"data_key", "pts"},
                                   {"original_width", 100},
                                   {"original_height", 100},
                                   {"width", 200},
                                   {"height", 200}}
                            .dump(),
                    ctx1)
                    .success);

    REQUIRE(executeSingleCommand(
                    "SaveData",
                    nlohmann::json{{"data_key", "pts"},
                                   {"format", "csv"},
                                   {"path", out_csv.string()}}
                            .dump(),
                    ctx1)
                    .success);

    REQUIRE(recorder.size() == 4);

    // Export portable sequence with relative paths
    auto const recorded_seq = recorder.toSequence("session_replay");
    auto const portable_seq = relativizeSequencePaths(recorded_seq, temp_dir);

    auto const portable_json = nlohmann::json::parse(rfl::json::write(portable_seq));
    CHECK(portable_json["commands"][0]["parameters"]["filepath"] == "session_clock.bin");
    CHECK(portable_json["commands"][1]["parameters"]["filepath"] == "test_points.csv");
    CHECK(portable_json["commands"][3]["parameters"]["path"] == "scaled_out.csv");

    // Remove output CSV, then replay portable JSON into a completely fresh DataManager
    std::filesystem::remove(out_csv);

    auto parsed_back = rfl::json::read<CommandSequenceDescriptor>(portable_json.dump());
    REQUIRE(parsed_back);

    auto const resolved_seq = resolveSequenceRelativePaths(parsed_back.value(), temp_dir);
    auto dm2 = std::make_shared<DataManager>();
    CommandContext ctx2;
    ctx2.data_manager = dm2;

    auto const replay = executeSequence(resolved_seq, ctx2);
    INFO(replay.result.error_message);
    REQUIRE(replay.result.success);
    REQUIRE(dm2->getTime(TimeKey("cam_clock")) != nullptr);
    CHECK(dm2->getTime(TimeKey("cam_clock"))->getTotalFrameCount() == 11);
    REQUIRE(dm2->getData<PointData>("pts") != nullptr);
    CHECK(dm2->getTimeKey("pts") == TimeKey("cam_clock"));
    CHECK(dm2->getData<PointData>("pts")->getImageSize().width == 200);
    CHECK(std::filesystem::exists(out_csv));

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData normalizes float-widened integer format_options and honors tensor_key override",
          "[commands][LoadData][batch][tensor_key]") {
    auto info = getCommandInfo("LoadData");
    REQUIRE(info.has_value());
    if (info.has_value()) {
        auto const * tk_field = info->parameter_schema.field("tensor_key");
        REQUIRE(tk_field != nullptr);
        if (tk_field != nullptr) {
            CHECK_FALSE(tk_field->tooltip.empty());
            CHECK(tk_field->is_advanced);
            CHECK(tk_field->is_hidden);
        }
    }

    auto temp_dir = makeTempDir();
    auto const bin_path = temp_dir / "two_ch_float_opts.bin";
    {
        std::ofstream ofs(bin_path, std::ios::binary);
        std::vector<int16_t> const interleaved = {10, 100, 20, 200, 30, 300};
        ofs.write(reinterpret_cast<char const *>(interleaved.data()),
                  static_cast<std::streamsize>(interleaved.size() * sizeof(int16_t)));
    }

    // Integer options widened to JSON floats (simulating rfl::Generic round-trip)
    auto const float_opts =
            rfl::json::read<rfl::Generic>(
                    R"({"num_channels": 2.0, "header_size": 0.0, "binary_data_type": "int16", "use_tensor_backed": true})")
                    .value();

    SECTION("Explicit non-empty tensor_key stores TensorData under tensor_key") {
        auto dm = std::make_shared<DataManager>();
        CommandContext ctx;
        ctx.data_manager = dm;

        LoadData cmd(LoadDataParams{
                .data_key = "ephys",
                .data_type = "AnalogTimeSeries",
                .filepath = bin_path.string(),
                .format = "binary",
                .format_options = float_opts,
                .tensor_key = std::string("ephys"),
        });

        auto res = cmd.execute(ctx);
        INFO(res.error_message);
        REQUIRE(res.success);
        REQUIRE(res.affected_keys.size() == 3);
        CHECK(dm->getData<TensorData>("ephys") != nullptr);
        CHECK(dm->getData<TensorData>("ephys_tensor") == nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_0") != nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_1") != nullptr);

        auto undo_res = cmd.undo(ctx);
        REQUIRE(undo_res.success);
        CHECK(dm->getData<TensorData>("ephys") == nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_0") == nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_1") == nullptr);
    }

    SECTION("Empty tensor_key falls back to data_key + _tensor") {
        auto dm = std::make_shared<DataManager>();
        CommandContext ctx;
        ctx.data_manager = dm;

        LoadData cmd(LoadDataParams{
                .data_key = "ephys",
                .data_type = "AnalogTimeSeries",
                .filepath = bin_path.string(),
                .format = "binary",
                .format_options = float_opts,
                .tensor_key = std::string(""),
        });

        auto res = cmd.execute(ctx);
        INFO(res.error_message);
        REQUIRE(res.success);
        CHECK(dm->getData<TensorData>("ephys_tensor") != nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_0") != nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("ephys_1") != nullptr);
    }

    cleanupTempDir(temp_dir);
}

TEST_CASE("LoadData suffixes single-item batches when BatchLoadResult::always_suffix_keys is true",
          "[commands][LoadData][batch][always_suffix_keys]") {
    auto temp_dir = makeTempDir();

    SECTION("1-file multi_file DigitalEventSeries directory registers as data_key_0") {
        auto const spikes_dir = temp_dir / "single_spike_dir";
        std::filesystem::create_directories(spikes_dir);
        {
            std::ofstream ofs(spikes_dir / "only.csv");
            ofs << "42\n84\n";
        }

        auto dm = std::make_shared<DataManager>();
        CommandContext ctx;
        ctx.data_manager = dm;

        auto const opts =
                rfl::json::read<rfl::Generic>(
                        R"({"multi_file": true, "event_column": 0.0, "has_header": false})")
                        .value();

        LoadData cmd(LoadDataParams{
                .data_key = "spikes",
                .data_type = "DigitalEventSeries",
                .filepath = spikes_dir.string(),
                .format = "csv",
                .format_options = opts,
        });

        auto res = cmd.execute(ctx);
        INFO(res.error_message);
        REQUIRE(res.success);
        REQUIRE(res.affected_keys == std::vector<std::string>{"spikes_0"});
        CHECK(dm->getData<DigitalEventSeries>("spikes") == nullptr);
        auto spikes0 = dm->getData<DigitalEventSeries>("spikes_0");
        REQUIRE(spikes0 != nullptr);
        CHECK(spikes0->size() == 2);

        REQUIRE(cmd.undo(ctx).success);
        CHECK(dm->getData<DigitalEventSeries>("spikes_0") == nullptr);
    }

    SECTION("1-bodypart dlc_csv PointData registers as data_key_bodypart") {
        auto const dlc_path = temp_dir / "single_bodypart_dlc.csv";
        {
            std::ofstream ofs(dlc_path);
            ofs << "scorer,dlc_scorer,dlc_scorer,dlc_scorer\n";
            ofs << "bodyparts,nose,nose,nose\n";
            ofs << "coords,x,y,likelihood\n";
            ofs << "0,12.5,34.5,0.99\n";
            ofs << "1,13.5,35.5,0.98\n";
        }

        auto dm = std::make_shared<DataManager>();
        CommandContext ctx;
        ctx.data_manager = dm;

        LoadData cmd(LoadDataParams{
                .data_key = "dlc",
                .data_type = "PointData",
                .filepath = dlc_path.string(),
                .format = "dlc_csv",
        });

        auto res = cmd.execute(ctx);
        INFO(res.error_message);
        REQUIRE(res.success);
        REQUIRE(res.affected_keys == std::vector<std::string>{"dlc_nose"});
        CHECK(dm->getData<PointData>("dlc") == nullptr);
        CHECK(dm->getData<PointData>("dlc_nose") != nullptr);

        REQUIRE(cmd.undo(ctx).success);
        CHECK(dm->getData<PointData>("dlc_nose") == nullptr);
    }

    cleanupTempDir(temp_dir);
}
