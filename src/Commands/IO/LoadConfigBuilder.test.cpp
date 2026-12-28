/**
 * @file LoadConfigBuilder.test.cpp
 * @brief Unit and round-trip replay tests for LoadConfigBuilder.
 */

#include "IO/LoadConfigBuilder.hpp"

#include "Core/CommandContext.hpp"
#include "Core/CommandDescriptor.hpp"
#include "Core/CommandRecorder.hpp"
#include "Core/SequenceExecution.hpp"
#include "DataObjects/ChangeImageSize.hpp"
#include "IO/LoadData.hpp"
#include "UpsampleTimeFrame.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace commands;

namespace {

CommandDescriptor makeDesc(std::string const & name, nlohmann::json const & params) {
    CommandDescriptor desc;
    desc.command_name = name;
    desc.parameters = rfl::json::read<rfl::Generic>(params.dump()).value();
    return desc;
}

class TempDirGuard {
public:
    explicit TempDirGuard(std::string const & suffix)
        : _dir(std::filesystem::temp_directory_path() / ("wt_load_cfg_builder_" + suffix)) {
        std::filesystem::remove_all(_dir);
        std::filesystem::create_directories(_dir);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(_dir, ec);
    }

    [[nodiscard]] std::filesystem::path const & path() const { return _dir; }

private:
    std::filesystem::path _dir;
};

void writePointCsv(std::filesystem::path const & file_path) {
    std::ofstream out(file_path);
    out << "0,10.0,20.0\n";
    out << "1,30.0,40.0\n";
    out << "2,50.0,60.0\n";
}

void writeUint16ClockFile(std::filesystem::path const & file_path, std::size_t num_samples) {
    std::ofstream out(file_path, std::ios::binary);
    std::vector<uint16_t> samples(num_samples, 0);
    out.write(reinterpret_cast<char const *>(samples.data()),
              static_cast<std::streamsize>(samples.size() * sizeof(uint16_t)));
}

void writeBinaryAnalogFile(std::filesystem::path const & file_path) {
    // 2 interleaved int16 channels, 4 samples each
    std::vector<int16_t> const interleaved = {
            10,
            100,
            20,
            200,
            30,
            300,
            40,
            400,
    };
    std::ofstream out(file_path, std::ios::binary);
    out.write(reinterpret_cast<char const *>(interleaved.data()),
              static_cast<std::streamsize>(interleaved.size() * sizeof(int16_t)));
}

}// namespace

TEST_CASE("extractLoadConfigItems filters non-load commands, deduplicates reloads, and collapses resizes",
          "[commands][LoadConfigBuilder]") {
    CommandRecorder recorder;

    // 1. Initial PointData load + resize
    recorder.record(makeDesc("LoadData", {
                                                 {"data_key", "nose"},
                                                 {"data_type", "PointData"},
                                                 {"filepath", "/data/session1/nose.csv"},
                                                 {"format", "csv"},
                                                 {"format_options", {{"delimiter", " "}}},
                                         }));
    recorder.record(makeDesc("ChangeImageSize", {
                                                        {"data_key", "nose"},
                                                        {"width", 320},
                                                        {"height", 240},
                                                        {"original_width", 100},
                                                        {"original_height", 100},
                                                }));

    // 2. Non-load commands that must be ignored
    recorder.record(makeDesc("SaveData", {
                                                 {"data_key", "nose"},
                                                 {"format", "csv"},
                                                 {"path", "/data/session1/out.csv"},
                                         }));
    recorder.record(makeDesc("AddInterval", {
                                                    {"interval_key", "bouts"},
                                                    {"start_frame", 10},
                                                    {"end_frame", 20},
                                            }));

    // 3. Reload "nose" with corrected delimiter (should drop the pre-reload resize)
    recorder.record(makeDesc("LoadData", {
                                                 {"data_key", "nose"},
                                                 {"data_type", "PointData"},
                                                 {"filepath", "/data/session1/nose.csv"},
                                                 {"format", "csv"},
                                                 {"format_options", {{"delimiter", ","}}},
                                         }));

    // 4. Two consecutive resizes on reloaded "nose" (should collapse into one)
    recorder.record(makeDesc("ChangeImageSize", {
                                                        {"data_key", "nose"},
                                                        {"width", 200},
                                                        {"height", 400},
                                                        {"original_width", 100},
                                                        {"original_height", 100},
                                                }));
    recorder.record(makeDesc("ChangeImageSize", {
                                                        {"data_key", "nose"},
                                                        {"width", 640},
                                                        {"height", 480},
                                                }));

    // 5. Resize for a key never loaded via LoadData (must be ignored)
    recorder.record(makeDesc("ChangeImageSize", {
                                                        {"data_key", "orphan"},
                                                        {"width", 100},
                                                        {"height", 100},
                                                }));

    // 6. TimeFrame loaded *after* PointData, plus UpsampleTimeFrame (must sort before data!)
    recorder.record(makeDesc("LoadData", {
                                                 {"data_key", "master_clock"},
                                                 {"data_type", "TimeFrame"},
                                                 {"filepath", "/data/session1/clock.bin"},
                                                 {"format", "uint16_length"},
                                         }));
    recorder.record(makeDesc("UpsampleTimeFrame", {
                                                          {"source_time_key", "master_clock"},
                                                          {"output_time_key", "master_clock_2x"},
                                                          {"upsampling_factor", 2},
                                                  }));

    auto const items = extractLoadConfigItems(recorder);
    REQUIRE(items.size() == 3);

    // Topological order: LoadData(TimeFrame) -> UpsampleTimeFrame -> LoadData(PointData)
    CHECK(items[0].data_key == "master_clock");
    CHECK(items[0].data_type == "TimeFrame");
    CHECK(items[0].format == "uint16_length");
    CHECK_FALSE(items[0].resize_command.has_value());

    CHECK(items[1].data_key == "master_clock_2x");
    CHECK(items[1].data_type == "TimeFrame");
    CHECK(items[1].format == "upsample");
    CHECK(items[1].time_key.value_or("") == "master_clock");

    CHECK(items[2].data_key == "nose");
    CHECK(items[2].data_type == "PointData");
    REQUIRE(items[2].resize_command.has_value());

    // Verify reloaded delimiter was kept
    REQUIRE(items[2].load_command.parameters.has_value());
    auto const load_json = nlohmann::json::parse(rfl::json::write(items[2].load_command.parameters.value()));
    CHECK(load_json["format_options"]["delimiter"] == ",");

    // Verify collapsed resize kept initial original dims (100x100) and final target dims (640x480)
    auto const & resize_cmd = items[2].resize_command.value();
    REQUIRE(resize_cmd.parameters.has_value());
    auto const resize_json = nlohmann::json::parse(rfl::json::write(resize_cmd.parameters.value()));
    CHECK(resize_json["width"] == 640);
    CHECK(resize_json["height"] == 480);
    CHECK(resize_json["original_width"] == 100);
    CHECK(resize_json["original_height"] == 100);
}

TEST_CASE("findCommonParentDir handles nested dirs, unrelated roots, and selection",
          "[commands][LoadConfigBuilder]") {
    std::vector<LoadConfigItem> items;

    LoadConfigItem a;
    a.filepath = "/data/exp_01/video/points.csv";
    a.selected = true;
    items.push_back(a);

    LoadConfigItem b;
    b.filepath = "/data/exp_01/ephys/analog.bin";
    b.selected = true;
    items.push_back(b);

    auto const common = findCommonParentDir(items);
    REQUIRE(common.has_value());
    CHECK(common.value_or(std::filesystem::path{}).generic_string() == "/data/exp_01");

    // Adding an unrelated root collapses common ancestor to "/" -> returns nullopt
    LoadConfigItem c;
    c.filepath = "/tmp/other/file.csv";
    c.selected = true;
    items.push_back(c);
    CHECK_FALSE(findCommonParentDir(items).has_value());

    // Deselecting the unrelated item restores "/data/exp_01"
    items.back().selected = false;
    auto const restored = findCommonParentDir(items);
    REQUIRE(restored.has_value());
    CHECK(restored.value_or(std::filesystem::path{}).generic_string() == "/data/exp_01");
}

TEST_CASE("buildLoadConfigSequence supports all 3 path modes and clean JSON serialization",
          "[commands][LoadConfigBuilder]") {
    CommandRecorder recorder;
    recorder.record(makeDesc("LoadData", {
                                                 {"data_key", "pts"},
                                                 {"data_type", "PointData"},
                                                 {"filepath", "/data/session_a/sub/pts.csv"},
                                                 {"format", "csv"},
                                                 {"format_options", {{"frame_column", 0}, {"delimiter", ","}}},
                                         }));
    recorder.record(makeDesc("LoadData", {
                                                 {"data_key", "clk"},
                                                 {"data_type", "TimeFrame"},
                                                 {"filepath", "/data/session_a/clk.bin"},
                                                 {"format", "uint16_length"},
                                         }));

    auto items = extractLoadConfigItems(recorder);
    REQUIRE(items.size() == 2);

    SECTION("RelativeToOutputFile") {
        LoadConfigBuildOptions opts;
        opts.path_mode = LoadConfigPathMode::RelativeToOutputFile;
        opts.output_json_dir = "/data/session_a";
        opts.sequence_name = "Session A Load";

        auto const seq = buildLoadConfigSequence(items, opts);
        auto const json_str = serializeLoadConfigJson(seq);
        auto const j = nlohmann::json::parse(json_str);

        CHECK(j["name"] == "Session A Load");
        CHECK_FALSE(j.contains("variables"));
        REQUIRE(j["commands"].size() == 2);
        CHECK(j["commands"][0]["parameters"]["filepath"] == "clk.bin");
        CHECK(j["commands"][1]["parameters"]["filepath"] == "sub/pts.csv");
        // Verify integral number normalization (0, not 0.0)
        CHECK(j["commands"][1]["parameters"]["format_options"]["frame_column"].is_number_integer());
        CHECK(j["commands"][1]["parameters"]["format_options"]["frame_column"] == 0);
    }

    SECTION("ParameterizeCommonRoot") {
        LoadConfigBuildOptions opts;
        opts.path_mode = LoadConfigPathMode::ParameterizeCommonRoot;
        opts.root_variable_name = "session_dir";

        auto const seq = buildLoadConfigSequence(items, opts);
        auto const json_str = serializeLoadConfigJson(seq);
        auto const j = nlohmann::json::parse(json_str);

        REQUIRE(j.contains("variables"));
        CHECK(j["variables"]["session_dir"] == "/data/session_a");
        REQUIRE(j["commands"].size() == 2);
        CHECK(j["commands"][0]["parameters"]["filepath"] == "${session_dir}/clk.bin");
        CHECK(j["commands"][1]["parameters"]["filepath"] == "${session_dir}/sub/pts.csv");
    }

    SECTION("Absolute and deselected item filtering") {
        items[1].selected = false;// Deselect "pts"

        LoadConfigBuildOptions opts;
        opts.path_mode = LoadConfigPathMode::Absolute;

        auto const seq = buildLoadConfigSequence(items, opts);
        REQUIRE(seq.commands.size() == 1);
        auto const j = nlohmann::json::parse(serializeLoadConfigJson(seq));
        CHECK(j["commands"][0]["parameters"]["filepath"] == "/data/session_a/clk.bin");
    }
}

TEST_CASE("LoadConfigBuilder live DataManager reconciliation and full replay round-trip",
          "[commands][LoadConfigBuilder][integration]") {
    TempDirGuard const temp("replay");
    auto const data_dir = temp.path() / "session_data";
    std::filesystem::create_directories(data_dir);

    auto const clock_file = data_dir / "clock.bin";
    auto const points_file = data_dir / "whisker_pts.csv";
    auto const throwaway_file = data_dir / "throwaway_pts.csv";
    auto const analog_file = data_dir / "ephys.bin";

    writeUint16ClockFile(clock_file, 10);
    writePointCsv(points_file);
    writePointCsv(throwaway_file);
    writeBinaryAnalogFile(analog_file);

    auto dm = std::make_shared<DataManager>();
    CommandRecorder recorder;
    CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = &recorder;

    // 1. Load TimeFrame
    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{
                            {"data_key", "master_clock"},
                            {"data_type", "TimeFrame"},
                            {"filepath", clock_file.string()},
                            {"format", "uint16_length"},
                    }
                            .dump(),
                    ctx)
                    .success);

    // 2. Load PointData + ChangeImageSize
    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{
                            {"data_key", "whisker_pts"},
                            {"data_type", "PointData"},
                            {"filepath", points_file.string()},
                            {"format", "csv"},
                            {"time_key", "master_clock"},
                            {"format_options", {{"delimiter", ","}}},
                    }
                            .dump(),
                    ctx)
                    .success);
    REQUIRE(executeSingleCommand(
                    "ChangeImageSize",
                    nlohmann::json{
                            {"data_key", "whisker_pts"},
                            {"width", 200},
                            {"height", 400},
                            {"original_width", 100},
                            {"original_height", 100},
                    }
                            .dump(),
                    ctx)
                    .success);

    // 3. Load throwaway PointData and then delete it from DataManager
    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{
                            {"data_key", "deleted_pts"},
                            {"data_type", "PointData"},
                            {"filepath", throwaway_file.string()},
                            {"format", "csv"},
                            {"format_options", {{"delimiter", ","}}},
                    }
                            .dump(),
                    ctx)
                    .success);
    REQUIRE(dm->deleteData("deleted_pts"));

    // 4. Batch-load 2-channel tensor-backed binary AnalogTimeSeries
    REQUIRE(executeSingleCommand(
                    "LoadData",
                    nlohmann::json{
                            {"data_key", "ephys"},
                            {"data_type", "AnalogTimeSeries"},
                            {"filepath", analog_file.string()},
                            {"format", "binary"},
                            {"time_key", "master_clock"},
                            {"format_options", {
                                                       {"num_channels", 2},
                                                       {"binary_data_type", "int16"},
                                                       {"use_tensor_backed", true},
                                               }},
                    }
                            .dump(),
                    ctx)
                    .success);

    auto const items = extractLoadConfigItems(recorder, dm.get());
    REQUIRE(items.size() == 3);// deleted_pts must be excluded!
    CHECK(items[0].data_key == "master_clock");
    CHECK(items[1].data_key == "whisker_pts");
    CHECK(items[1].resize_command.has_value());
    CHECK(items[2].data_key == "ephys");
    CHECK(items[2].is_batch);

    auto verifyReplay = [&](LoadConfigBuildOptions const & opts) {
        auto const seq = buildLoadConfigSequence(items, opts);
        auto const json_str = serializeLoadConfigJson(seq);

        auto parsed = rfl::json::read<CommandSequenceDescriptor>(json_str);
        REQUIRE(parsed);

        auto const resolved = opts.output_json_dir.has_value()
                                      ? resolveSequenceRelativePaths(parsed.value(), *opts.output_json_dir)
                                      : parsed.value();

        auto fresh_dm = std::make_shared<DataManager>();
        CommandContext replay_ctx;
        replay_ctx.data_manager = fresh_dm;

        auto const res = executeSequence(resolved, replay_ctx, /*stop_on_error=*/true);
        INFO("Replay error: " << res.result.error_message);
        REQUIRE(res.result.success);

        REQUIRE(fresh_dm->getTime(TimeKey("master_clock")) != nullptr);
        CHECK(fresh_dm->getTime(TimeKey("master_clock"))->getTotalFrameCount() == 10);

        auto pts = fresh_dm->getData<PointData>("whisker_pts");
        REQUIRE(pts != nullptr);
        CHECK(fresh_dm->getTimeKey("whisker_pts") == TimeKey("master_clock"));
        CHECK(pts->getImageSize().width == 200);
        CHECK(pts->getImageSize().height == 400);
        auto const frame0_pts = pts->getAtTime(ClockTicks{0});
        REQUIRE(frame0_pts.size() == 1);
        CHECK(frame0_pts[0].x == Catch::Approx(20.0f));
        CHECK(frame0_pts[0].y == Catch::Approx(80.0f));

        CHECK_FALSE(fresh_dm->getDataVariant("deleted_pts").has_value());

        auto tensor = fresh_dm->getData<TensorData>("ephys_tensor");
        auto ch0 = fresh_dm->getData<AnalogTimeSeries>("ephys_0");
        auto ch1 = fresh_dm->getData<AnalogTimeSeries>("ephys_1");
        REQUIRE(tensor != nullptr);
        REQUIRE(ch0 != nullptr);
        REQUIRE(ch1 != nullptr);
        CHECK(fresh_dm->getTimeKey("ephys_0") == TimeKey("master_clock"));
        CHECK(ch0->getNumSamples() == 4);
        CHECK(ch1->getNumSamples() == 4);
    };

    SECTION("Replay exported JSON with RelativeToOutputFile") {
        LoadConfigBuildOptions opts;
        opts.path_mode = LoadConfigPathMode::RelativeToOutputFile;
        opts.output_json_dir = temp.path();
        verifyReplay(opts);
    }

    SECTION("Replay exported JSON with ParameterizeCommonRoot (${session_dir})") {
        LoadConfigBuildOptions opts;
        opts.path_mode = LoadConfigPathMode::ParameterizeCommonRoot;
        opts.root_variable_name = "session_dir";
        verifyReplay(opts);
    }
}

TEST_CASE("LoadConfigBuilder post-dedup Tier 0-3 ordering, DeclareTimeFrame synthesis, and synthetic clock replay",
          "[commands][LoadConfigBuilder][TimeFrame]") {
    SECTION("Post-dedup reclassification keeps UpsampleTimeFrame in Tier 1 after source clock redefinition to linear") {
        CommandRecorder recorder;
        // Raw DeclareTimeFrame in trace must be ignored during extraction
        recorder.record(makeDesc("DeclareTimeFrame", {{"time_key", "base_clk"}}));

        // Initial Tier-3 definition of base_clk (derived from intervals)
        recorder.record(makeDesc("CreateDerivedTimeFrame", {
                                                                   {"output_time_key", "base_clk"},
                                                                   {"source_time_key", "time"},
                                                                   {"source_series_key", "trials"},
                                                                   {"source_type", "interval"},
                                                           }));
        recorder.record(makeDesc("UpsampleTimeFrame", {
                                                              {"source_time_key", "base_clk"},
                                                              {"output_time_key", "base_clk_2x"},
                                                              {"upsampling_factor", 2},
                                                      }));
        recorder.record(makeDesc("LoadData", {
                                                     {"data_key", "pts"},
                                                     {"data_type", "PointData"},
                                                     {"filepath", "/data/pts.csv"},
                                                     {"format", "csv"},
                                                     {"time_key", "base_clk_2x"},
                                             }));
        // Later in the session, user redefines base_clk via CreateLinearTimeFrame (Tier 0)!
        recorder.record(makeDesc("CreateLinearTimeFrame", {
                                                                  {"output_time_key", "base_clk"},
                                                                  {"count", 10},
                                                                  {"start_tick", 0},
                                                                  {"step_ticks", 5},
                                                          }));

        auto const items = extractLoadConfigItems(recorder);
        REQUIRE(items.size() == 3);
        // Expected post-dedup order: CreateLinearTimeFrame (Tier 0) -> UpsampleTimeFrame (Tier 1) -> LoadData (Tier 2)
        CHECK(items[0].data_key == "base_clk");
        CHECK(items[0].format == "linear");
        CHECK(items[1].data_key == "base_clk_2x");
        CHECK(items[1].format == "upsample");
        CHECK(items[2].data_key == "pts");

        // No Tier-3 clock remains, so buildLoadConfigSequence must NOT prepend DeclareTimeFrame
        auto const seq = buildLoadConfigSequence(items, {.path_mode = LoadConfigPathMode::Absolute});
        REQUIRE(seq.commands.size() == 3);
        CHECK(seq.commands[0].command_name == "CreateLinearTimeFrame");
        CHECK(seq.commands[1].command_name == "UpsampleTimeFrame");
        CHECK(seq.commands[2].command_name == "LoadData");
    }

    SECTION("Full Tier 0-3 topological replay and conditional DeclareTimeFrame synthesis on selection") {
        TempDirGuard const temp("tier3_replay");
        auto const pts_file = temp.path() / "pts.csv";
        auto const iv_file = temp.path() / "intervals.csv";
        writePointCsv(pts_file);
        {
            std::ofstream out(iv_file);
            out << "0,0\n2,2\n";
        }

        CommandRecorder recorder;
        // Record in arbitrary order (Tier-3 clocks recorded out of topological order!)
        recorder.record(makeDesc("UpsampleTimeFrame", {
                                                              {"source_time_key", "derived_clk"},
                                                              {"output_time_key", "derived_clk_2x"},
                                                              {"upsampling_factor", 2},
                                                      }));
        recorder.record(makeDesc("CreateDerivedTimeFrame", {
                                                                   {"output_time_key", "derived_clk"},
                                                                   {"source_time_key", "max_clk"},
                                                                   {"source_series_key", "bouts"},
                                                                   {"source_type", "interval"},
                                                                   {"edge", "end"},
                                                           }));
        recorder.record(makeDesc("LoadData", {
                                                     {"data_key", "pts"},
                                                     {"data_type", "PointData"},
                                                     {"filepath", pts_file.string()},
                                                     {"format", "csv"},
                                                     {"time_key", "derived_clk_2x"},
                                                     {"format_options", {{"delimiter", ","}}},
                                             }));
        recorder.record(makeDesc("LoadData", {
                                                     {"data_key", "bouts"},
                                                     {"data_type", "DigitalIntervalSeries"},
                                                     {"filepath", iv_file.string()},
                                                     {"format", "csv"},
                                                     {"time_key", "max_clk"},
                                                     {"format_options", {{"delimiter", ","}, {"has_header", false}}},
                                             }));
        recorder.record(makeDesc("CreateMaxValueTimeFrame", {
                                                                    {"output_time_key", "max_clk"},
                                                                    {"source_data_key", "pts"},
                                                            }));

        auto items = extractLoadConfigItems(recorder);
        REQUIRE(items.size() == 5);
        // Tier 2 data loads first, then Tier 3 topologically sorted: max_clk -> derived_clk -> derived_clk_2x
        CHECK(items[0].data_key == "pts");
        CHECK(items[1].data_key == "bouts");
        CHECK(items[2].data_key == "max_clk");
        CHECK(items[3].data_key == "derived_clk");
        CHECK(items[4].data_key == "derived_clk_2x");

        LoadConfigBuildOptions build_opts;
        build_opts.path_mode = LoadConfigPathMode::Absolute;

        auto const full_seq = buildLoadConfigSequence(items, build_opts);
        // Predeclared: derived_clk_2x (for pts) and max_clk (for bouts), NOT derived_clk (no data binds directly to it)
        REQUIRE(full_seq.commands.size() == 7);
        CHECK(full_seq.commands[0].command_name == "DeclareTimeFrame");
        CHECK(full_seq.commands[1].command_name == "DeclareTimeFrame");
        CHECK(full_seq.commands[2].command_name == "LoadData");
        CHECK(full_seq.commands[3].command_name == "LoadData");
        CHECK(full_seq.commands[4].command_name == "CreateMaxValueTimeFrame");
        CHECK(full_seq.commands[5].command_name == "CreateDerivedTimeFrame");
        CHECK(full_seq.commands[6].command_name == "UpsampleTimeFrame");

        // Replay full_seq into a completely fresh DataManager!
        auto fresh_dm = std::make_shared<DataManager>();
        CommandContext replay_ctx;
        replay_ctx.data_manager = fresh_dm;
        auto const replay_res = executeSequence(full_seq, replay_ctx, /*stop_on_error=*/true);
        INFO(replay_res.result.error_message);
        REQUIRE(replay_res.result.success);
        REQUIRE(fresh_dm->getTime(TimeKey("max_clk")) != nullptr);
        CHECK(fresh_dm->getTime(TimeKey("max_clk"))->getTotalFrameCount() == 3);// [0, 1, 2]
        REQUIRE(fresh_dm->getTime(TimeKey("derived_clk")) != nullptr);
        CHECK(fresh_dm->getTime(TimeKey("derived_clk"))->getTotalFrameCount() == 2);// [0, 2]
        REQUIRE(fresh_dm->getTime(TimeKey("derived_clk_2x")) != nullptr);
        CHECK(fresh_dm->getTime(TimeKey("derived_clk_2x"))->getTotalFrameCount() == 3);
        CHECK(fresh_dm->getData<PointData>("pts")->getTimeFrame() ==
              fresh_dm->getTime(TimeKey("derived_clk_2x")));

        // Deselecting Tier-3 derived_clk_2x omits DeclareTimeFrame("derived_clk_2x")
        items[4].selected = false;
        auto const partial_seq = buildLoadConfigSequence(items, build_opts);
        REQUIRE(partial_seq.commands.size() == 5);// Only DeclareTimeFrame("max_clk") + 4 selected items
        CHECK(partial_seq.commands[0].command_name == "DeclareTimeFrame");
        auto const & decl0_params = partial_seq.commands[0].parameters;
        REQUIRE(decl0_params.has_value());
        if (decl0_params.has_value()) {
            auto const decl0_json = nlohmann::json::parse(rfl::json::write(*decl0_params));
            CHECK(decl0_json["time_key"] == "max_clk");
        }
    }
}
