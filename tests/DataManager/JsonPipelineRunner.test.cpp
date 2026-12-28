/**
 * @file JsonPipelineRunner.test.cpp
 * @brief Tests for the DataManager JSON pipeline runner.
 */

#include "JsonPipeline/JsonPipelineRunner.hpp"

#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "CoreUtilities/NeuralyzerVersion.hpp"
#include "DataManager.hpp"
#include "DataManager/IO/JsonConfigLoading.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Points/Point_Data.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace {

/**
 * @brief RAII helper that sets a process environment variable and restores it on destruction.
 */
class ScopedEnvVar {
public:
    ScopedEnvVar(std::string name, std::string const & value)
        : _name(std::move(name)) {
        if (char const * existing = std::getenv(_name.c_str()); existing != nullptr) {
            _previous = std::string(existing);
        }
        setEnv(_name, value);
    }

    ~ScopedEnvVar() {
        if (_previous.has_value()) {
            setEnv(_name, *_previous);
        } else {
            unsetEnv(_name);
        }
    }

    ScopedEnvVar(ScopedEnvVar const &) = delete;
    ScopedEnvVar & operator=(ScopedEnvVar const &) = delete;

private:
    static void setEnv(std::string const & name, std::string const & value) {
#if defined(_WIN32)
        _putenv_s(name.c_str(), value.c_str());
#else
        setenv(name.c_str(), value.c_str(), 1);
#endif
    }

    static void unsetEnv(std::string const & name) {
#if defined(_WIN32)
        _putenv_s(name.c_str(), "");
#else
        unsetenv(name.c_str());
#endif
    }

    std::string _name;
    std::optional<std::string> _previous;
};

/**
 * @brief RAII helper for a unique temporary pipeline test directory.
 */
class TempPipelineDirectory {
public:
    /**
     * @brief Create a unique temporary directory.
     * @post path() refers to an existing directory.
     */
    TempPipelineDirectory() {
        static int counter = 0;
        auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        _path = std::filesystem::temp_directory_path() /
                ("whiskertoolbox_json_pipeline_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        std::filesystem::create_directories(_path);
    }

    /**
     * @brief Remove the temporary directory and its contents.
     */
    ~TempPipelineDirectory() {
        std::error_code error;
        std::filesystem::remove_all(_path, error);
    }

    /**
     * @brief Get the temporary directory path.
     * @return Filesystem path for this test directory.
     * @post Returned path is the directory created by the constructor.
     */
    [[nodiscard]] std::filesystem::path const & path() const {
        return _path;
    }

private:
    std::filesystem::path _path;
};

/**
 * @brief Write a simple CSV point file used by the JSON loader.
 * @param filepath Destination CSV path.
 * @post The file contains two point rows with a header.
 */
void writeSimplePointCsv(std::filesystem::path const & filepath) {
    std::ofstream output(filepath);
    output << "frame,x,y\n";
    output << "0,1.5,2.5\n";
    output << "5,3.5,4.5\n";
}

}// namespace

TEST_CASE("JsonPipelineRunner loads object-root data config",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    auto const csv_path = temp_dir.path() / "points.csv";
    auto const json_path = temp_dir.path() / "pipeline.json";
    writeSimplePointCsv(csv_path);

    nlohmann::json const config = {
            {"variables", {{"root", temp_dir.path().string()}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "tracked_points"},
                                     {"filepath", "${root}/points.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","}}})}};

    {
        std::ofstream output(json_path);
        output << config.dump(2);
    }

    DataManager data_manager;
    data_manager.setTime(TimeKey("time"),
                         std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3, 4, 5}),
                         /*overwrite=*/true);
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
            data_manager,
            json_path.string());

    REQUIRE(result.m_success);
    REQUIRE(result.m_failed_phase == Neuralyzer::DataManagerPipeline::JsonPipelinePhase::None);

    auto loaded = data_manager.getData<PointData>("tracked_points");
    REQUIRE(loaded != nullptr);

    auto points_at_zero = loaded->getAtTime(ClockTicks{0});
    REQUIRE(points_at_zero.size() == 1);
    REQUIRE(points_at_zero.front().x == Catch::Approx(1.5f));
    REQUIRE(points_at_zero.front().y == Catch::Approx(2.5f));
}

TEST_CASE("JsonPipelineRunner expands loops in object-root data config",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    for (int whisker_id = 0; whisker_id <= 2; ++whisker_id) {
        writeSimplePointCsv(temp_dir.path() / ("whisker_" + std::to_string(whisker_id) + ".csv"));
    }

    auto const json_path = temp_dir.path() / "loop_pipeline.json";
    nlohmann::json const config = {
            {"loops", {{"whisker_id", {{"from", 0}, {"to", 2}}}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "whisker_{whisker_id}"},
                                     {"filepath", "whisker_{whisker_id}.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","}}})}};

    {
        std::ofstream output(json_path);
        output << config.dump(2);
    }

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
            data_manager,
            json_path.string());

    REQUIRE(result.m_success);

    for (int whisker_id = 0; whisker_id <= 2; ++whisker_id) {
        auto const key = "whisker_" + std::to_string(whisker_id);
        auto loaded = data_manager.getData<PointData>(key);
        REQUIRE(loaded != nullptr);
    }
}

TEST_CASE("JsonPipelineRunner preserves legacy array config loading",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    auto const csv_path = temp_dir.path() / "legacy_points.csv";
    writeSimplePointCsv(csv_path);

    nlohmann::json const config = nlohmann::json::array({{{"data_type", "points"},
                                                          {"name", "legacy_points"},
                                                          {"filepath", csv_path.string()},
                                                          {"format", "csv"},
                                                          {"csv_layout", "simple"},
                                                          {"frame_column", 0},
                                                          {"x_column", 1},
                                                          {"y_column", 2},
                                                          {"delimiter", ","}}});

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            config,
            temp_dir.path().string());

    REQUIRE(result.m_success);
    auto loaded = data_manager.getData<PointData>("legacy_points");
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->getTimeCount() == 2);
}

TEST_CASE("JsonPipelineRunner accepts root-level transformations section",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    nlohmann::json const config = {
            {"transformations", {{"steps", nlohmann::json::array()}}}};

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            config,
            temp_dir.path().string());

    REQUIRE(result.m_success);
    REQUIRE(result.m_failed_phase == Neuralyzer::DataManagerPipeline::JsonPipelinePhase::None);
}

TEST_CASE("JsonPipelineRunner executes root-level saves",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    auto const csv_path = temp_dir.path() / "points.csv";
    auto const json_path = temp_dir.path() / "pipeline_with_save.json";
    auto const save_path = temp_dir.path() / "saved_points.csv";
    writeSimplePointCsv(csv_path);

    nlohmann::json const config = {
            {"variables", {{"root", temp_dir.path().string()}, {"output_name", "saved_points.csv"}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "tracked_points"},
                                     {"filepath", "${root}/points.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "tracked_points"},
                                     {"format", "csv"},
                                     {"path", "${output_name}"}}})}};

    {
        std::ofstream output(json_path);
        output << config.dump(2);
    }

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
            data_manager,
            json_path.string());

    REQUIRE(result.m_success);
    REQUIRE(result.m_saved_paths.size() == 1);
    REQUIRE(result.m_saved_paths.front() == save_path.lexically_normal().string());
    REQUIRE(std::filesystem::exists(save_path));
}

TEST_CASE("JsonPipelineRunner executes root-level command sequences",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    nlohmann::json const config = {
            {"variables", {{"interval_key", "review_intervals"}}},
            {"commands",
             nlohmann::json::array({{{"command_name", "AddInterval"},
                                     {"parameters",
                                      {{"interval_key", "${interval_key}"},
                                       {"start_frame", 3},
                                       {"end_frame", 7},
                                       {"create_if_missing", true}}}}})}};

    DataManager data_manager;
    data_manager.setTime(TimeKey("time"), createLinearTimeFrame(20), /*overwrite=*/true);
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            config,
            temp_dir.path().string());

    REQUIRE(result.m_success);
    REQUIRE(result.m_command_affected_keys.size() == 1);
    REQUIRE(result.m_command_affected_keys.front() == "review_intervals");

    auto intervals = data_manager.getData<DigitalIntervalSeries>("review_intervals");
    REQUIRE(intervals != nullptr);
    REQUIRE(intervals->size() == 1);
}

TEST_CASE("JsonPipelineRunner reports command sequence failures",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    nlohmann::json const config = {
            {"commands",
             nlohmann::json::array({{{"command_name", "UnknownCommand"},
                                     {"parameters", nlohmann::json::object()}}})}};

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            config,
            temp_dir.path().string());

    REQUIRE_FALSE(result.m_success);
    REQUIRE(result.m_failed_phase == Neuralyzer::DataManagerPipeline::JsonPipelinePhase::Command);
    REQUIRE(result.m_failed_command_index == 0);
    REQUIRE(result.m_error_message.find("UnknownCommand") != std::string::npos);
}

TEST_CASE("JsonPipelineRunner reports save command failures",
          "[DataManager][JsonPipelineRunner]") {
    TempPipelineDirectory const temp_dir;
    nlohmann::json const config = {
            {"saves",
             nlohmann::json::array({{{"data_key", "missing_points"},
                                     {"format", "csv"},
                                     {"path", "missing.csv"}}})}};

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            config,
            temp_dir.path().string());

    REQUIRE_FALSE(result.m_success);
    REQUIRE(result.m_failed_phase == Neuralyzer::DataManagerPipeline::JsonPipelinePhase::Save);
    REQUIRE(result.m_error_message.find("missing_points") != std::string::npos);
}

TEST_CASE("JsonPipelineRunner reports normalize errors",
          "[DataManager][JsonPipelineRunner]") {
    DataManager data_manager;
    nlohmann::json const scalar_root = 42;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            data_manager,
            scalar_root,
            ".");

    REQUIRE_FALSE(result.m_success);
    REQUIRE(result.m_failed_phase == Neuralyzer::DataManagerPipeline::JsonPipelinePhase::Normalize);
    REQUIRE_FALSE(result.m_error_message.empty());
}

TEST_CASE("JsonPipelineRunner resolves relative LoadData and SaveData paths in commands JSON",
          "[DataManager][JsonPipelineRunner][commands]") {
    TempPipelineDirectory const temp_dir;

    auto const input_csv = temp_dir.path() / "pts.csv";
    {
        std::ofstream ofs(input_csv);
        ofs << "0 1.0 2.0\n";
        ofs << "5 3.0 4.0\n";
    }

    auto const pipeline_json_path = temp_dir.path() / "commands_only.json";
    {
        nlohmann::json const pipeline = {
                {"name", "commands_relative_replay"},
                {"commands",
                 nlohmann::json::array({
                         {{"command_name", "LoadData"},
                          {"parameters",
                           {{"data_key", "pts"},
                            {"data_type", "PointData"},
                            {"filepath", "pts.csv"},
                            {"format", "csv"}}}},
                         {{"command_name", "SaveData"},
                          {"parameters",
                           {{"data_key", "pts"},
                            {"format", "csv"},
                            {"path", "pts_out.csv"}}}},
                 })}};
        std::ofstream ofs(pipeline_json_path);
        ofs << pipeline.dump(2);
    }

    DataManager data_manager;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
            data_manager,
            pipeline_json_path.string());

    INFO(result.m_error_message);
    REQUIRE(result.m_success);
    REQUIRE(data_manager.getData<PointData>("pts") != nullptr);
    CHECK(data_manager.getData<PointData>("pts")->getTimeCount() == 2);
    CHECK(std::filesystem::exists(temp_dir.path() / "pts_out.csv"));
}

// =============================================================================
// Step 1.2: Unified Variable Resolution, Path Baking, Provenance & Fixes
// =============================================================================

TEST_CASE("resolveJsonPipeline performs strict RFC 8259 typed substitution across all sections",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const config = {
            {"variables",
             {{"channel", 1},
              {"header_bytes", "14"},
              {"axis_x_x", -1.0},
              {"axis_y_y", "0.5"},
              {"use_interp", false},
              {"nullable_opt", nullptr},
              {"session", "0424"},
              {"zero_padded", "007"},
              {"neg_leading_zero", "-01"},
              {"whisker_id", "0"},
              {"win_root", R"(C:\Users\wanglab\data)"}}},
            {"data",
             nlohmann::json::array({{{"data_type", "time"},
                                     {"name", "time_${session}"},
                                     {"filepath", "${win_root}/ttl.bin"},
                                     {"channel", "${channel}"},
                                     {"header_size", "${header_bytes}"},
                                     {"session_tag", "${session}"},
                                     {"padded_tag", "${zero_padded}"},
                                     {"neg_padded_tag", "${neg_leading_zero}"}}})},
            {"transformations",
             {{"steps",
               nlohmann::json::array({{{"step_id", "whisker_${whisker_id}_angle"},
                                       {"input_key", "whisker_${whisker_id}"},
                                       {"parameters",
                                        {{"axis_x_x", "${axis_x_x}"},
                                         {"axis_y_y", "${axis_y_y}"},
                                         {"use_interpolation", "${use_interp}"},
                                         {"optional_param", "${nullable_opt}"}}}}})}}},
            {"commands",
             nlohmann::json::array({{{"command_name", "UpsampleTimeFrame"},
                                     {"parameters",
                                      {{"upsampling_factor", "${channel}"},
                                       {"overwrite", "${use_interp}"}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "whisker_${whisker_id}_angle"},
                                     {"format", "csv"},
                                     {"path", "${win_root}/out_${session}.csv"},
                                     {"format_options", {{"precision", "${header_bytes}"}}}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    auto const resolved = resolveJsonPipeline(config, opts);

    INFO(resolved.m_error_message);
    REQUIRE(resolved.m_success);
    REQUIRE(resolved.m_missing_vars.empty());

    auto const & out = resolved.m_resolved_config;
    REQUIRE(out.is_object());

    // data[] typed substitutions & leading-zero string preservation
    auto const & data0 = out["data"][0];
    CHECK(data0["name"] == "time_0424");
    CHECK(data0["filepath"] == "C:/Users/wanglab/data/ttl.bin");
    CHECK(data0["channel"].is_number_integer());
    CHECK(data0["channel"] == 1);
    CHECK(data0["header_size"].is_number_integer());
    CHECK(data0["header_size"] == 14);
    CHECK(data0["session_tag"].is_string());
    CHECK(data0["session_tag"] == "0424");
    CHECK(data0["padded_tag"].is_string());
    CHECK(data0["padded_tag"] == "007");
    CHECK(data0["neg_padded_tag"].is_string());
    CHECK(data0["neg_padded_tag"] == "-01");

    // transformations.steps[].parameters
    auto const & step0 = out["transformations"]["steps"][0];
    CHECK(step0["step_id"] == "whisker_0_angle");
    CHECK(step0["input_key"] == "whisker_0");
    CHECK(step0["parameters"]["axis_x_x"].is_number_float());
    CHECK(step0["parameters"]["axis_x_x"].get<double>() == Catch::Approx(-1.0));
    CHECK(step0["parameters"]["axis_y_y"].is_number_float());
    CHECK(step0["parameters"]["axis_y_y"].get<double>() == Catch::Approx(0.5));
    CHECK(step0["parameters"]["use_interpolation"].is_boolean());
    CHECK(step0["parameters"]["use_interpolation"] == false);
    CHECK(step0["parameters"]["optional_param"].is_null());

    // commands[]
    auto const & cmd0_params = out["commands"][0]["parameters"];
    CHECK(cmd0_params["upsampling_factor"].is_number_integer());
    CHECK(cmd0_params["upsampling_factor"] == 1);
    CHECK(cmd0_params["overwrite"].is_boolean());
    CHECK(cmd0_params["overwrite"] == false);

    // saves[]
    auto const & save0 = out["saves"][0];
    CHECK(save0["data_key"] == "whisker_0_angle");
    CHECK(save0["path"] == "C:/Users/wanglab/data/out_0424.csv");
    CHECK(save0["format_options"]["precision"].is_number_integer());
    CHECK(save0["format_options"]["precision"] == 14);
}

TEST_CASE("resolveJsonPipeline achieves exact parity between JSON variables, params_file, and CLI --var",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const base_template = {
            {"data",
             nlohmann::json::array({{{"data_type", "time"},
                                     {"name", "clock_${whisker_id}"},
                                     {"filepath", "${root}/ttl_${session}.bin"},
                                     {"channel", "${channel}"},
                                     {"header_size", "${header_bytes}"},
                                     {"session", "${session}"}}})},
            {"transformations",
             {{"steps",
               nlohmann::json::array({{{"step_id", "s_${whisker_id}"},
                                       {"parameters",
                                        {{"axis_x_x", "${axis_x_x}"},
                                         {"enabled", "${enabled}"},
                                         {"optional", "${opt_null}"}}}}})}}},
            {"commands",
             nlohmann::json::array({{{"command_name", "UpsampleTimeFrame"},
                                     {"parameters", {{"upsampling_factor", "${factor}"}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "w_${whisker_id}"},
                                     {"format", "csv"},
                                     {"path", "${root}/out_${session}.csv"}}})}};

    nlohmann::json const json_vars = {
            {"channel", 4},
            {"header_bytes", 0},
            {"axis_x_x", -1.25},
            {"enabled", true},
            {"opt_null", nullptr},
            {"factor", 4},
            {"session", "0424"},
            {"whisker_id", "0"},
            {"root", R"(C:\data\sessions)"}};

    // Path 1: template "variables"
    nlohmann::json tpl_with_vars = base_template;
    tpl_with_vars["variables"] = json_vars;
    ResolvePipelineOptions opts_tpl;
    opts_tpl.m_allow_env_fallback = false;
    auto const res_tpl = resolveJsonPipeline(tpl_with_vars, opts_tpl);

    // Path 2: --params-file JSON object
    ResolvePipelineOptions opts_params;
    opts_params.m_allow_env_fallback = false;
    opts_params.m_params_file_vars = json_vars;
    auto const res_params = resolveJsonPipeline(base_template, opts_params);

    // Path 3: CLI --var strings
    ResolvePipelineOptions opts_cli;
    opts_cli.m_allow_env_fallback = false;
    opts_cli.m_cli_vars = {
            {"channel", "4"},
            {"header_bytes", "0"},
            {"axis_x_x", "-1.25"},
            {"enabled", "true"},
            {"opt_null", "null"},
            {"factor", "4"},
            {"session", "0424"},
            {"whisker_id", "0"},
            {"root", R"(C:\data\sessions)"}};
    auto const res_cli = resolveJsonPipeline(base_template, opts_cli);

    REQUIRE(res_tpl.m_success);
    REQUIRE(res_params.m_success);
    REQUIRE(res_cli.m_success);

    CHECK(res_tpl.m_resolved_vars == res_params.m_resolved_vars);
    CHECK(res_tpl.m_resolved_vars == res_cli.m_resolved_vars);
    CHECK(res_tpl.m_resolved_config == res_params.m_resolved_config);
    CHECK(res_tpl.m_resolved_config == res_cli.m_resolved_config);
}

TEST_CASE("resolveJsonPipeline enforces 5-tier variable precedence (env < template < params_file < cli < output_dir)",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    ScopedEnvVar const env_only("WT_TEST_ENV_ONLY", "from_env_only");
    ScopedEnvVar const env_tpl("WT_TEST_TIER_TPL", "from_env");
    ScopedEnvVar const env_params("WT_TEST_TIER_PARAMS", "from_env");
    ScopedEnvVar const env_cli("WT_TEST_TIER_CLI", "from_env");
    ScopedEnvVar const env_outdir("output_dir", "/from_env_out");

    nlohmann::json const config = {
            {"variables",
             {{"WT_TEST_TIER_TPL", "from_template"},
              {"WT_TEST_TIER_PARAMS", "from_template"},
              {"WT_TEST_TIER_CLI", "from_template"},
              {"output_dir", "/from_template_out"}}},
            {"saves",
             nlohmann::json::array({{{"data_key", "k"},
                                     {"format", "csv"},
                                     {"path", "${output_dir}/a.csv"},
                                     {"v_env", "${WT_TEST_ENV_ONLY}"},
                                     {"v_tpl", "${WT_TEST_TIER_TPL}"},
                                     {"v_params", "${WT_TEST_TIER_PARAMS}"},
                                     {"v_cli", "${WT_TEST_TIER_CLI}"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = true;
    opts.m_params_file_vars = nlohmann::json{
            {"WT_TEST_TIER_PARAMS", "from_params"},
            {"WT_TEST_TIER_CLI", "from_params"},
            {"output_dir", "/from_params_out"}};
    opts.m_cli_vars = {
            {"WT_TEST_TIER_CLI", "from_cli"},
            {"output_dir", "/from_cli_out"}};
    opts.m_output_dir = R"(/from_output_dir_flag)";

    auto const res = resolveJsonPipeline(config, opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);
    REQUIRE(res.m_missing_vars.empty());

    auto const & save0 = res.m_resolved_config["saves"][0];
    CHECK(save0["v_env"] == "from_env_only");
    CHECK(save0["v_tpl"] == "from_template");
    CHECK(save0["v_params"] == "from_params");
    CHECK(save0["v_cli"] == "from_cli");
    CHECK(save0["path"] == "/from_output_dir_flag/a.csv");

    // Disabling env fallback causes env-only variable to be reported missing
    opts.m_allow_env_fallback = false;
    auto const res_no_env = resolveJsonPipeline(config, opts);
    CHECK_FALSE(res_no_env.m_success);
    REQUIRE(res_no_env.m_missing_vars == std::vector<std::string>{"WT_TEST_ENV_ONLY"});
}

TEST_CASE("resolveJsonPipeline safely escapes special JSON characters and never unquotes object keys",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const config = {
            {"variables",
             {{"quoted", "say \"hi\"\nline2"},
              {"num_key", 123},
              {"win_path", R"(D:\exp\mouse\file.csv)"}}},
            {"saves",
             nlohmann::json::array({{{"data_key", "k"},
                                     {"format", "csv"},
                                     {"path", "${win_path}"},
                                     {"note", "${quoted}"},
                                     {"${num_key}", "keep_key_intact"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    auto const res = resolveJsonPipeline(config, opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);

    auto const dumped = res.m_resolved_config.dump();
    auto const reparsed = nlohmann::json::parse(dumped, nullptr, false);
    REQUIRE_FALSE(reparsed.is_discarded());
    CHECK(reparsed["saves"][0]["note"] == "say \"hi\"\nline2");
    CHECK(reparsed["saves"][0]["path"] == "D:/exp/mouse/file.csv");
    CHECK(reparsed["saves"][0].contains("${num_key}"));
}

TEST_CASE("resolveJsonPipeline handles missing variables in strict vs permissive mode",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const config = {
            {"variables", {{"known", "ok"}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "${known}"},
                                     {"filepath", "${missing_b}/${missing_a}.csv"}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "${known}"},
                                     {"format", "csv"},
                                     {"path", "${missing_a}.csv"}}})}};

    // Default strict mode fails and reports sorted deduplicated missing_vars
    ResolvePipelineOptions strict_opts;
    strict_opts.m_allow_env_fallback = false;
    auto const strict_res = resolveJsonPipeline(config, strict_opts);
    CHECK_FALSE(strict_res.m_success);
    CHECK(strict_res.m_missing_vars == std::vector<std::string>{"missing_a", "missing_b"});
    CHECK_FALSE(strict_res.m_error_message.empty());

    // Permissive (YOLO) mode succeeds while still populating missing_vars and preserving placeholders
    ResolvePipelineOptions yolo_opts;
    yolo_opts.m_allow_env_fallback = false;
    yolo_opts.m_fail_on_missing_vars = false;
    auto const yolo_res = resolveJsonPipeline(config, yolo_opts);
    INFO(yolo_res.m_error_message);
    REQUIRE(yolo_res.m_success);
    CHECK(yolo_res.m_missing_vars == std::vector<std::string>{"missing_a", "missing_b"});
    CHECK(yolo_res.m_resolved_config["data"][0]["name"] == "ok");
    CHECK(yolo_res.m_resolved_config["data"][0]["filepath"] == "${missing_b}/${missing_a}.csv");

    // runJsonPipeline fails in Resolve phase under default strict mode
    DataManager dm;
    JsonPipelineOptions run_opts;
    run_opts.m_allow_env_fallback = false;
    auto const run_res = runJsonPipeline(dm, config, ".", run_opts);
    CHECK_FALSE(run_res.m_success);
    CHECK(run_res.m_failed_phase == JsonPipelinePhase::Resolve);
    CHECK(run_res.m_missing_vars == std::vector<std::string>{"missing_a", "missing_b"});
}

TEST_CASE("resolveJsonPipeline respects ForEachKey scoped variables and legacy metadata.variables",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const config = {
            {"variables", {{"prefix", "pred"}}},
            {"transformations",
             {{"metadata", {{"variables", {{"local_step_var", "whisker_0"}}}}},
              {"steps",
               nlohmann::json::array({{{"step_id", "s1"},
                                       {"input_key", "${local_step_var}"},
                                       {"output_key", "${prefix}_${local_step_var}"}}})}}},
            {"commands",
             nlohmann::json::array(
                     {{{"command_name", "ForEachKey"},
                       {"parameters",
                        {{"items", nlohmann::json::array({"a", "b"})},
                         {"variable", "item"},
                         {"commands",
                          nlohmann::json::array(
                                  {{{"command_name", "ForEachKey"},
                                    {"parameters",
                                     {{"items", nlohmann::json::array({"x", "y"})},
                                      {"variable", "inner"},
                                      {"commands",
                                       nlohmann::json::array(
                                               {{{"command_name", "AddInterval"},
                                                 {"parameters",
                                                  {{"interval_key", "${prefix}_${item}_${inner}"},
                                                   {"start_frame", 0},
                                                   {"end_frame", 5}}}}})}}}}})}}}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    auto const res = resolveJsonPipeline(config, opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);
    CHECK(res.m_missing_vars.empty());

    // Outer ${prefix} was resolved while ${item} and ${inner} stayed intact for runtime
    auto const & inner_params =
            res.m_resolved_config["commands"][0]["parameters"]["commands"][0]["parameters"]
                                 ["commands"][0]["parameters"];
    CHECK(inner_params["interval_key"] == "pred_${item}_${inner}");

    // Local metadata.variables resolved inside transformations.steps
    CHECK(res.m_resolved_config["transformations"]["steps"][0]["input_key"] == "whisker_0");
    CHECK(res.m_resolved_config["transformations"]["steps"][0]["output_key"] == "pred_whisker_0");

    // Referencing ${item} OUTSIDE ForEachKey IS reported missing
    nlohmann::json leaky = config;
    leaky["saves"] = nlohmann::json::array({{{"data_key", "${item}"},
                                             {"format", "csv"},
                                             {"path", "out.csv"}}});
    auto const leaky_res = resolveJsonPipeline(leaky, opts);
    CHECK_FALSE(leaky_res.m_success);
    CHECK(leaky_res.m_missing_vars == std::vector<std::string>{"item"});
}

TEST_CASE("resolveJsonPipeline preserves brace {loop_var} placeholders and legacy array configs",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const loop_cfg = {
            {"variables", {{"dir", "/tmp/data"}}},
            {"loops", {{"wid", {{"from", 0}, {"to", 1}}}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "whisker_{wid}"},
                                     {"filepath", "${dir}/whisker_{wid}.csv"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    auto const res = resolveJsonPipeline(loop_cfg, opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);
    CHECK(res.m_missing_vars.empty());
    CHECK(res.m_resolved_config["data"][0]["name"] == "whisker_{wid}");
    CHECK(res.m_resolved_config["data"][0]["filepath"] == "/tmp/data/whisker_{wid}.csv");

    // Legacy array root passes through cleanly
    nlohmann::json const array_cfg = nlohmann::json::array(
            {{{"data_type", "points"}, {"name", "p"}, {"filepath", "p.csv"}}});
    opts.m_base_path = "/base/dir";
    auto const arr_res = resolveJsonPipeline(array_cfg, opts);
    INFO(arr_res.m_error_message);
    REQUIRE(arr_res.m_success);
    REQUIRE(arr_res.m_resolved_config.is_array());
    CHECK(arr_res.m_resolved_config[0]["filepath"] == "/base/dir/p.csv");
}

TEST_CASE("resolveJsonPipeline bakes relative paths and emitted JSON with provenance is re-runnable from another directory",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    TempPipelineDirectory const template_dir;
    TempPipelineDirectory const output_dir;
    TempPipelineDirectory const rerun_dir;

    writeSimplePointCsv(template_dir.path() / "points.csv");

    nlohmann::json const config = {
            {"variables", {{"out_file", "saved_points.csv"}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "tracked_points"},
                                     {"filepath", "points.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","}}})},
            {"commands",
             nlohmann::json::array({{{"command_name", "RunTransformsV2Pipeline"},
                                     {"parameters",
                                      {{"input_key", "tracked_points"},
                                       {"output_key", "dummy"},
                                       {"pipeline_path", "sub/pipe.json"}}}},
                                    {{"command_name", "RunTransformsV2PipelineAtTime"},
                                     {"parameters",
                                      {{"input_key", "tracked_points"},
                                       {"output_key", "dummy2"},
                                       {"time", 0},
                                       {"pipeline_path", "sub/pipe_at_time.json"}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "tracked_points"},
                                     {"format", "csv"},
                                     {"path", "${out_file}"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_base_path = template_dir.path().string();
    opts.m_output_dir = output_dir.path().string();

    auto const res = resolveJsonPipeline(config, opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);

    auto const expected_input = (template_dir.path() / "points.csv").lexically_normal().generic_string();
    auto const expected_pipe = (template_dir.path() / "sub/pipe.json").lexically_normal().generic_string();
    auto const expected_pipe_at_time =
            (template_dir.path() / "sub/pipe_at_time.json").lexically_normal().generic_string();
    auto const expected_save = (output_dir.path() / "saved_points.csv").lexically_normal().generic_string();

    CHECK(res.m_resolved_config["data"][0]["filepath"] == expected_input);
    CHECK(res.m_resolved_config["commands"][0]["parameters"]["pipeline_path"] == expected_pipe);
    CHECK(res.m_resolved_config["commands"][1]["parameters"]["pipeline_path"] == expected_pipe_at_time);
    CHECK(res.m_resolved_config["saves"][0]["path"] == expected_save);

    // Build runnable config (drop dummy v2 commands) and test emit + re-run from rerun_dir
    nlohmann::json runnable = config;
    runnable.erase("commands");

    auto const emitted_path = rerun_dir.path() / "nested" / "resolved_pipeline.json";
    {
        DataManager dm1;
        JsonPipelineOptions run_opts;
        run_opts.m_allow_env_fallback = false;
        run_opts.m_output_dir = output_dir.path().string();
        run_opts.m_emit_resolved_json_path = emitted_path.string();
        auto const run1 = runJsonPipeline(dm1, runnable, template_dir.path().string(), run_opts);
        INFO(run1.m_error_message);
        REQUIRE(run1.m_success);
        REQUIRE(std::filesystem::exists(emitted_path));
        REQUIRE(std::filesystem::exists(output_dir.path() / "saved_points.csv"));
    }

    // Verify provenance fields in emitted JSON
    {
        std::ifstream ifs(emitted_path);
        nlohmann::json emitted_json;
        ifs >> emitted_json;
        REQUIRE(emitted_json.contains("provenance"));
        CHECK(emitted_json["provenance"]["neuralyzer_version"] == Neuralyzer::version());
        CHECK(emitted_json["provenance"]["git_sha"] == Neuralyzer::gitSha());
        CHECK(emitted_json["provenance"].contains("timestamp_utc"));
        CHECK_FALSE(emitted_json["provenance"]["timestamp_utc"].get<std::string>().empty());
    }

    // Delete saved CSV and re-run directly from emitted_path (in rerun_dir, NOT template_dir!)
    std::filesystem::remove(output_dir.path() / "saved_points.csv");
    REQUIRE_FALSE(std::filesystem::exists(output_dir.path() / "saved_points.csv"));

    {
        DataManager dm2;
        auto const run2 = runJsonPipelineFile(dm2, emitted_path.string());
        INFO(run2.m_error_message);
        REQUIRE(run2.m_success);
        CHECK(std::filesystem::exists(output_dir.path() / "saved_points.csv"));
        auto pts = dm2.getData<PointData>("tracked_points");
        REQUIRE(pts != nullptr);
        CHECK(pts->getTimeCount() == 2);
    }
}

TEST_CASE("loadParamsFile loads flat scalar JSON objects and rejects invalid files",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    TempPipelineDirectory const temp_dir;

    auto const valid_path = temp_dir.path() / "params.json";
    {
        std::ofstream ofs(valid_path);
        ofs << R"({"channel": 1, "axis_x_x": -1.0, "enabled": true, "session": "0424", "opt": null})";
    }
    std::string err;
    auto const valid = loadParamsFile(valid_path.string(), &err);
    INFO(err);
    REQUIRE(valid.has_value());
    auto const & valid_obj = valid.value();
    CHECK(valid_obj["channel"] == 1);
    CHECK(valid_obj["session"] == "0424");

    auto const nested_path = temp_dir.path() / "nested.json";
    {
        std::ofstream ofs(nested_path);
        ofs << R"({"nested": {"a": 1}})";
    }
    err.clear();
    CHECK_FALSE(loadParamsFile(nested_path.string(), &err).has_value());
    CHECK_FALSE(err.empty());

    auto const array_path = temp_dir.path() / "array.json";
    {
        std::ofstream ofs(array_path);
        ofs << R"([1, 2, 3])";
    }
    err.clear();
    CHECK_FALSE(loadParamsFile(array_path.string(), &err).has_value());
    CHECK_FALSE(err.empty());

    err.clear();
    CHECK_FALSE(loadParamsFile((temp_dir.path() / "does_not_exist.json").string(), &err).has_value());
    CHECK_FALSE(err.empty());
}

TEST_CASE("JsonPipelineRunner forwards top-level clocks and python blocks through normalizeForLegacyLoad",
          "[DataManager][JsonPipelineRunner][resolve]") {
    using namespace Neuralyzer::DataManagerPipeline;

    TempPipelineDirectory const temp_dir;
    auto const time_csv = temp_dir.path() / "cam_time.csv";
    {
        std::ofstream ofs(time_csv);
        ofs << "0\n1\n2\n3\n4\n5\n";
    }
    writeSimplePointCsv(temp_dir.path() / "points.csv");

    bool python_hook_called = false;
    nlohmann::json observed_python_config;
    setJsonPythonEnvironmentConfigurator(
            [&](nlohmann::json const & py_cfg, std::string & /*error_message*/) {
                python_hook_called = true;
                observed_python_config = py_cfg;
                return true;
            });

    struct Guard {
        ~Guard() { setJsonPythonEnvironmentConfigurator({}); }
    } const reset_guard;

    nlohmann::json const config = {
            {"variables", {{"env_name", "test_venv"}}},
            {"python", {{"venv", "${env_name}"}}},
            {"clocks", nlohmann::json::array({"cam_clock"})},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "pts"},
                                     {"filepath", "points.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","},
                                     {"clock", "cam_clock"}},
                                    {{"data_type", "time"},
                                     {"name", "cam_clock"},
                                     {"filepath", "cam_time.csv"},
                                     {"format", "csv"},
                                     {"column", 0},
                                     {"has_header", false}}})}};

    DataManager dm;
    JsonPipelineOptions run_opts;
    run_opts.m_allow_env_fallback = false;
    auto const result = runJsonPipeline(dm, config, temp_dir.path().string(), run_opts);
    INFO(result.m_error_message);
    REQUIRE(result.m_success);
    CHECK(python_hook_called);
    CHECK(observed_python_config == nlohmann::json{{"venv", "test_venv"}});
    CHECK(dm.getTimeKey("pts") == TimeKey("cam_clock"));
}

TEST_CASE("validateJsonPipeline enforces schema_version 1 vs 2 strictness",
          "[DataManager][JsonPipelineRunner][validate]") {
    using namespace Neuralyzer::DataManagerPipeline;

    SECTION("Absent schema_version and schema_version 1 remain lenient for legacy configs") {
        nlohmann::json const legacy_v1 = {
                {"custom_legacy_note", "allowed in v1"},
                {"data",
                 nlohmann::json::array({{{"data_type", "points"},
                                         {"name", "pts"},
                                         {"filepath", "does_not_exist_on_disk.csv"},
                                         {"format", "csv"}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "pts"},
                                         {"format", "csv"},
                                         {"path", "out.csv"},
                                         {"upsample", true}}})}};

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        auto const res = validateJsonPipeline(legacy_v1, opts);
        CHECK(res.m_valid);
        CHECK(res.m_schema_version == 1);
        CHECK(res.m_errors.empty());
    }

    SECTION("schema_version 2 rejects unknown top-level keys and stray saves[] keys") {
        nlohmann::json const strict_bad = {
                {"schema_version", 2},
                {"unknown_root_field", 42},
                {"data",
                 nlohmann::json::array({{{"data_type", "points"},
                                         {"name", "pts"},
                                         {"filepath", "nonexistent.csv"},
                                         {"format", "csv"}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "pts"},
                                         {"format", "csv"},
                                         {"path", "out.csv"},
                                         {"upsample", true}}})}};

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        auto const res = validateJsonPipeline(strict_bad, opts);
        CHECK_FALSE(res.m_valid);
        CHECK(res.m_schema_version == 2);

        bool found_root_err = false;
        bool found_save_err = false;
        for (auto const & err: res.m_errors) {
            if (err.find("unknown_root_field") != std::string::npos) {
                found_root_err = true;
            }
            if (err.find("upsample") != std::string::npos) {
                found_save_err = true;
            }
        }
        CHECK(found_root_err);
        CHECK(found_save_err);

        // Runtime execution also rejects strict schema_version 2 violations in Normalize phase
        DataManager dm;
        JsonPipelineOptions run_opts;
        run_opts.m_allow_env_fallback = false;
        auto const run_res = runJsonPipeline(dm, strict_bad, "", run_opts);
        CHECK_FALSE(run_res.m_success);
        CHECK(run_res.m_failed_phase == JsonPipelinePhase::Normalize);
    }

    SECTION("schema_version 2 accepts valid allowed keys and rejects unsupported version > 2") {
        nlohmann::json const strict_good = {
                {"schema_version", kCurrentSchemaVersion},
                {"metadata", {{"author", "test"}}},
                {"variables", {{"out_name", "pts_out.csv"}}},
                {"clocks", nlohmann::json::array({"cam"})},
                {"data",
                 nlohmann::json::array({{{"data_type", "time"},
                                         {"name", "cam"},
                                         {"filepath", "nonexistent_time.csv"},
                                         {"format", "csv_binary_state"}},
                                        {{"data_type", "points"},
                                         {"name", "pts"},
                                         {"filepath", "nonexistent_pts.csv"},
                                         {"format", "csv"},
                                         {"clock", "cam"}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "pts"},
                                         {"format", "csv"},
                                         {"path", "${out_name}"},
                                         {"format_options", {{"precision", 3}}},
                                         {"backup_existing", false}}})}};

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        auto const ok_res = validateJsonPipeline(strict_good, opts);
        CHECK(ok_res.m_valid);
        CHECK(ok_res.m_schema_version == 2);
        CHECK(ok_res.m_errors.empty());
        CHECK(ok_res.m_warnings.empty());

        nlohmann::json future_ver = strict_good;
        future_ver["schema_version"] = kCurrentSchemaVersion + 1;
        auto const future_res = validateJsonPipeline(future_ver, opts);
        CHECK_FALSE(future_res.m_valid);
        REQUIRE_FALSE(future_res.m_errors.empty());
        CHECK(future_res.m_errors.front().find("Unsupported schema_version") != std::string::npos);
    }
}

TEST_CASE("validateJsonPipeline catches errors across data, transformations, commands, and saves without file I/O",
          "[DataManager][JsonPipelineRunner][validate]") {
    using namespace Neuralyzer::DataManagerPipeline;

    ValidatePipelineOptions opts;
    opts.m_allow_env_fallback = false;

    SECTION("Catches bad data format, bad loader options, and undeclared clock") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"data",
                 nlohmann::json::array({{{"data_type", "points"},
                                         {"name", "bad_fmt_pts"},
                                         {"filepath", "missing.xyz"},
                                         {"format", "nonexistent_format"}},
                                        {{"data_type", "points"},
                                         {"name", "bad_opt_pts"},
                                         {"filepath", "missing.csv"},
                                         {"format", "csv"},
                                         {"frame_column", -5},
                                         {"clock", "undeclared_clock"}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK_FALSE(res.m_valid);
        bool saw_format_err = false;
        bool saw_clock_err = false;
        bool saw_loader_opt_err = false;
        for (auto const & err: res.m_errors) {
            if (err.find("nonexistent_format") != std::string::npos) {
                saw_format_err = true;
            }
            if (err.find("undeclared_clock") != std::string::npos) {
                saw_clock_err = true;
            }
            if (err.find("bad_opt_pts") != std::string::npos && err.find("clock") == std::string::npos) {
                saw_loader_opt_err = true;
            }
        }
        CHECK(saw_format_err);
        CHECK(saw_clock_err);
        CHECK(saw_loader_opt_err);
    }

    SECTION("Catches broken V1 transform name, duplicate step_id, and empty input_key") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"transformations",
                 {{"steps",
                   nlohmann::json::array({{{"step_id", "s1"},
                                           {"transform_name", "DefinitelyNotARealTransform"},
                                           {"input_key", "whisker_0"},
                                           {"output_key", "out1"}},
                                          {{"step_id", "s1"},
                                           {"transform_name", "Calculate Line Angle"},
                                           {"input_key", ""},
                                           {"phase", -1}}})}}}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK_FALSE(res.m_valid);
        bool saw_unknown_tx = false;
        bool saw_dup_id = false;
        bool saw_empty_input = false;
        bool saw_neg_phase = false;
        for (auto const & err: res.m_errors) {
            if (err.find("DefinitelyNotARealTransform") != std::string::npos) {
                saw_unknown_tx = true;
            }
            if (err.find("Duplicate step ID") != std::string::npos) {
                saw_dup_id = true;
            }
            if (err.find("Input key cannot be empty") != std::string::npos) {
                saw_empty_input = true;
            }
            if (err.find("Phase number cannot be negative") != std::string::npos) {
                saw_neg_phase = true;
            }
        }
        CHECK(saw_unknown_tx);
        CHECK(saw_dup_id);
        CHECK(saw_empty_input);
        CHECK(saw_neg_phase);
    }

    SECTION("Catches unknown command name, invalid command parameter, bad save format, and unproduced save key") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"commands",
                 nlohmann::json::array({{{"command_name", "NoSuchCommand"},
                                         {"parameters", nlohmann::json::object()}},
                                        {{"command_name", "AddInterval"},
                                         {"parameters",
                                          {{"interval_key", "iv"},
                                           {"start_frame", "not_an_int"},
                                           {"end_frame", 10}}}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "never_produced_key"},
                                         {"format", "invalid_save_fmt"},
                                         {"path", "out.bin"}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK_FALSE(res.m_valid);
        bool saw_cmd_err = false;
        bool saw_param_err = false;
        bool saw_unproduced_err = false;
        bool saw_save_fmt_err = false;
        for (auto const & err: res.m_errors) {
            if (err.find("NoSuchCommand") != std::string::npos) {
                saw_cmd_err = true;
            }
            if (err.find("start_frame") != std::string::npos) {
                saw_param_err = true;
            }
            if (err.find("never_produced_key") != std::string::npos &&
                err.find("not produced") != std::string::npos) {
                saw_unproduced_err = true;
            }
            if (err.find("invalid_save_fmt") != std::string::npos) {
                saw_save_fmt_err = true;
            }
        }
        CHECK(saw_cmd_err);
        CHECK(saw_param_err);
        CHECK(saw_unproduced_err);
        CHECK(saw_save_fmt_err);
    }

    SECTION("ForEachKey dynamic producer avoids false-positive unproduced save key error") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"commands",
                 nlohmann::json::array({{{"command_name", "ForEachKey"},
                                         {"parameters",
                                          {{"items", nlohmann::json::array({"a", "b"})},
                                           {"variable", "k"},
                                           {"commands",
                                            nlohmann::json::array({{{"command_name", "AddInterval"},
                                                                    {"parameters",
                                                                     {{"interval_key", "iv_${k}"},
                                                                      {"start_frame", 0},
                                                                      {"end_frame", 5}}}}})}}}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "iv_a"},
                                         {"format", "csv"},
                                         {"path", "iv_a.csv"}}})}};

        auto const res = validateJsonPipeline(cfg, opts);
        CHECK(res.m_valid);
        CHECK(res.m_errors.empty());
    }
}

TEST_CASE("validateJsonPipeline handles unbound variables strictly by default and permits template linting with m_allow_unbound_vars",
          "[DataManager][JsonPipelineRunner][validate]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const templated = {
            {"schema_version", 2},
            {"data",
             nlohmann::json::array({{{"data_type", "line"},
                                     {"name", "whisker_${wid}"},
                                     {"filepath", "${data_dir}/whisker_${wid}.csv"},
                                     {"format", "csv"}}})},
            {"transformations",
             {{"steps",
               nlohmann::json::array({{{"step_id", "angle_${wid}"},
                                       {"transform_name", "Calculate Line Angle"},
                                       {"input_key", "whisker_${wid}"},
                                       {"output_key", "whisker_${wid}_angle"}}})}}},
            {"saves",
             nlohmann::json::array({{{"data_key", "whisker_${wid}_angle"},
                                     {"format", "csv"},
                                     {"path", "${output_dir}/angle.csv"}}})}};

    ValidatePipelineOptions strict_opts;
    strict_opts.m_allow_env_fallback = false;
    strict_opts.m_allow_unbound_vars = false;

    auto const strict_res = validateJsonPipeline(templated, strict_opts);
    CHECK_FALSE(strict_res.m_valid);
    CHECK(strict_res.m_missing_vars == std::vector<std::string>{"data_dir", "output_dir", "wid"});

    ValidatePipelineOptions lint_opts = strict_opts;
    lint_opts.m_allow_unbound_vars = true;

    auto const lint_res = validateJsonPipeline(templated, lint_opts);
    CHECK(lint_res.m_valid);
    CHECK(lint_res.m_errors.empty());
    CHECK(lint_res.m_missing_vars == std::vector<std::string>{"data_dir", "output_dir", "wid"});

    // Even with m_allow_unbound_vars=true, structural errors (like a typo in transform_name) MUST still fail.
    nlohmann::json broken = templated;
    broken["transformations"]["steps"][0]["transform_name"] = "Calculate Line Angel";
    auto const broken_res = validateJsonPipeline(broken, lint_opts);
    CHECK_FALSE(broken_res.m_valid);
    CHECK(broken_res.m_missing_vars == std::vector<std::string>{"data_dir", "output_dir", "wid"});
    REQUIRE_FALSE(broken_res.m_errors.empty());
    CHECK(broken_res.m_errors.front().find("Calculate Line Angel") != std::string::npos);
}

TEST_CASE("describeJsonPipelineIO collects deduplicated inputs, loops, sub-pipelines, outputs, and dynamic_io",
          "[DataManager][JsonPipelineRunner][describe_io]") {
    using namespace Neuralyzer::DataManagerPipeline;

    TempPipelineDirectory const temp_dir;
    auto const sub_pipe_a = temp_dir.path() / "pipelines" / "pipe_a.json";
    auto const sub_pipe_b = temp_dir.path() / "pipelines" / "pipe_b.json";
    std::filesystem::create_directories(temp_dir.path() / "pipelines");
    {
        std::ofstream ofs(sub_pipe_a);
        ofs << R"({"steps": []})";
    }
    {
        std::ofstream ofs(sub_pipe_b);
        ofs << R"({"steps": []})";
    }

    SECTION("Static pipeline with loops, LoadData, sub-pipelines, derived time, SaveData, and saves[]") {
        nlohmann::json const cfg = {
                {"schema_version", 2},
                {"loops", {{"wid", {{"from", 0}, {"to", 1}}}}},
                {"data",
                 nlohmann::json::array({{{"data_type", "time"},
                                         {"name", "cam_time"},
                                         {"filepath", "raw\\cam.bin"},
                                         {"format", "binary_length"}},
                                        {{"data_type", "time"},
                                         {"name", "derived_cam"},
                                         {"format", "derived"},
                                         {"source_timeframe", "cam_time"},
                                         {"interval_series", "iv"}},
                                        {{"data_type", "line"},
                                         {"name", "whisker_{wid}"},
                                         {"filepath", "whiskers/whisker_{wid}.csv"},
                                         {"format", "csv"}}})},
                {"commands",
                 nlohmann::json::array({{{"command_name", "LoadData"},
                                         {"parameters",
                                          {{"data_key", "extra_pts"},
                                           {"data_type", "PointData"},
                                           {"filepath", "extra/pts.csv"},
                                           {"format", "csv"}}}},
                                        {{"command_name", "RunTransformsV2Pipeline"},
                                         {"parameters",
                                          {{"input_key", "whisker_0"},
                                           {"output_key", "curv_0"},
                                           {"pipeline_path", "pipelines/pipe_a.json"}}}},
                                        {{"command_name", "RunTransformsV2PipelineAtTime"},
                                         {"parameters",
                                          {{"input_key", "whisker_1"},
                                           {"output_key", "curv_1"},
                                           {"time", 0},
                                           {"pipeline_path", "pipelines/pipe_a.json"}}}},
                                        {{"command_name", "ForEachKey"},
                                         {"parameters",
                                          {{"items", nlohmann::json::array({"a", "b"})},
                                           {"variable", "k"},
                                           {"commands",
                                            nlohmann::json::array({{{"command_name", "SaveData"},
                                                                    {"parameters",
                                                                     {{"data_key", "curv_0"},
                                                                      {"format", "csv"},
                                                                      {"path", "loop_${k}.csv"}}}}})}}}}})},
                {"saves",
                 nlohmann::json::array({{{"data_key", "curv_0"},
                                         {"format", "csv"},
                                         {"path", "curv_0.csv"}},
                                        {{"data_key", "curv_0"},
                                         {"format", "csv"},
                                         {"path", "curv_0.csv"}}})}};

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        opts.m_base_path = temp_dir.path().string();
        opts.m_output_dir = (temp_dir.path() / "out").string();

        auto const desc = describeJsonPipelineIO(cfg, opts);
        CHECK(desc.m_schema_version == 2);
        CHECK_FALSE(desc.m_dynamic_io);
        CHECK(desc.m_dynamic_patterns.empty());
        CHECK(desc.m_missing_vars.empty());

        auto norm = [&](std::string const & rel) {
            return (temp_dir.path() / rel).lexically_normal().generic_string();
        };

        // Derived TimeFrame excluded; duplicate pipe_a.json deduplicated; backslashes normalized.
        std::vector<std::string> const expected_inputs = {
                norm("raw/cam.bin"),
                norm("whiskers/whisker_0.csv"),
                norm("whiskers/whisker_1.csv"),
                norm("extra/pts.csv"),
                norm("pipelines/pipe_a.json")};
        CHECK(desc.m_inputs == expected_inputs);

        // Static ForEachKey SaveData expanded to concrete outputs; duplicate curv_0.csv deduplicated.
        std::vector<std::string> const expected_outputs = {
                norm("out/loop_a.csv"),
                norm("out/loop_b.csv"),
                norm("out/curv_0.csv")};
        CHECK(desc.m_outputs == expected_outputs);
    }

    SECTION("Dynamic ForEachKey and unbound path templates set dynamic_io=true and populate dynamic_patterns") {
        nlohmann::json const cfg = nlohmann::json::parse(R"({
            "schema_version": 2,
            "data": [
                {
                    "data_type": "line",
                    "name": "whisker_${wid}",
                    "filepath": "${data_dir}/whisker_${wid}.csv",
                    "format": "csv"
                }
            ],
            "commands": [
                {
                    "command_name": "ForEachKey",
                    "parameters": {
                        "items": [],
                        "variable": "k",
                        "commands": [
                            {
                                "command_name": "SaveData",
                                "parameters": {
                                    "data_key": "whisker_${k}",
                                    "format": "csv",
                                    "path": "${output_dir}/dyn_${k}.csv"
                                }
                            }
                        ]
                    }
                }
            ],
            "saves": [
                {
                    "data_key": "whisker_${wid}",
                    "format": "csv",
                    "path": "fixed_out.csv"
                }
            ]
        })");

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        opts.m_allow_unbound_vars = true;
        opts.m_base_path = temp_dir.path().string();
        opts.m_output_dir = (temp_dir.path() / "out").string();

        auto const desc = describeJsonPipelineIO(cfg, opts);
        CHECK(desc.m_valid);
        CHECK(desc.m_dynamic_io);
        CHECK(desc.m_missing_vars == std::vector<std::string>{"data_dir", "wid"});
        CHECK(desc.m_inputs.empty());
        CHECK(desc.m_outputs == std::vector<std::string>{
                                        (temp_dir.path() / "out/fixed_out.csv").lexically_normal().generic_string()});
        CHECK(desc.m_dynamic_patterns.size() == 2);
        CHECK(std::ranges::find(desc.m_dynamic_patterns, "${data_dir}/whisker_${wid}.csv") !=
              desc.m_dynamic_patterns.end());
    }

    SECTION("DeepLearning model path fields are discovered as inputs") {
        nlohmann::json const cfg = {
                {"commands",
                 nlohmann::json::array({{{"command_name", "HypotheticalDeepLearningCmd"},
                                         {"parameters",
                                          {{"weights_path", "models/weights.pt"},
                                           {"config_path", "models/spec.json"}}}}})}};

        ValidatePipelineOptions opts;
        opts.m_allow_env_fallback = false;
        opts.m_base_path = temp_dir.path().string();

        auto const desc = describeJsonPipelineIO(cfg, opts);
        CHECK_FALSE(desc.m_valid);// Unknown command still reported in validation errors
        CHECK_FALSE(desc.m_errors.empty());
        CHECK(desc.m_inputs == std::vector<std::string>{
                                       (temp_dir.path() / "models/weights.pt").lexically_normal().generic_string(),
                                       (temp_dir.path() / "models/spec.json").lexically_normal().generic_string()});
    }
}

TEST_CASE("JsonPipelineOptions::m_command_observer observes commands[] and saves[] steps",
          "[DataManager][JsonPipelineRunner][observer]") {
    using namespace Neuralyzer::DataManagerPipeline;

    TempPipelineDirectory const temp_dir;
    writeSimplePointCsv(temp_dir.path() / "points.csv");

    struct StepCollector final : commands::ICommandObserver {
        std::vector<std::string> before_names;
        std::vector<std::string> after_names;
        void beforeExecute(commands::CommandDispatchInfo const & info,
                           commands::CommandContext const & /*ctx*/) override {
            before_names.emplace_back(info.command_name);
        }
        void afterExecute(commands::CommandDispatchInfo const & info,
                          commands::ICommand const & /*command*/,
                          commands::CommandResult const & result,
                          commands::CommandContext const & /*ctx*/) override {
            if (result.success) {
                after_names.emplace_back(info.command_name);
            }
        }
    };

    nlohmann::json const config = {
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "pts"},
                                     {"filepath", "points.csv"},
                                     {"format", "csv"},
                                     {"csv_layout", "simple"},
                                     {"frame_column", 0},
                                     {"x_column", 1},
                                     {"y_column", 2},
                                     {"delimiter", ","}}})},
            {"commands",
             nlohmann::json::array({{{"command_name", "AddInterval"},
                                     {"parameters",
                                      {{"interval_key", "bouts"},
                                       {"start_frame", 1},
                                       {"end_frame", 3},
                                       {"create_if_missing", true}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "pts"},
                                     {"format", "csv"},
                                     {"path", "exported_pts.csv"}}})}};

    DataManager dm;
    StepCollector collector;
    JsonPipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_command_observer = &collector;

    auto const res = runJsonPipeline(dm, config, temp_dir.path().string(), opts);
    INFO(res.m_error_message);
    REQUIRE(res.m_success);
    REQUIRE(collector.before_names == std::vector<std::string>{"AddInterval", "SaveData"});
    REQUIRE(collector.after_names == std::vector<std::string>{"AddInterval", "SaveData"});
}

TEST_CASE("validateJsonPipeline accepts DeclareTimeFrame and Create*TimeFrame commands in commands section",
          "[DataManager][JsonPipeline][validate][TimeFrame]") {
    using namespace Neuralyzer::DataManagerPipeline;

    nlohmann::json const config = {
            {"schema_version", 2},
            {"commands",
             nlohmann::json::array({
                     {{"command_name", "DeclareTimeFrame"},
                      {"parameters", {{"time_key", "synth_max"}}}},
                     {{"command_name", "CreateLinearTimeFrame"},
                      {"parameters",
                       {{"output_time_key", "daq_linear"},
                        {"count", 1000},
                        {"start_tick", 0},
                        {"step_ticks", 10}}}},
                     {{"command_name", "AddInterval"},
                      {"parameters",
                       {{"interval_key", "trials"},
                        {"start_frame", 10},
                        {"end_frame", 20},
                        {"create_if_missing", true}}}},
                     {{"command_name", "CreateMaxValueTimeFrame"},
                      {"parameters",
                       {{"output_time_key", "synth_max"},
                        {"source_data_key", "trials"}}}},
                     {{"command_name", "CreateDerivedTimeFrame"},
                      {"parameters",
                       {{"output_time_key", "trial_starts"},
                        {"source_time_key", "daq_linear"},
                        {"source_series_key", "trials"},
                        {"source_type", "interval"},
                        {"edge", "start"}}}},
             })}};

    ValidatePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    auto const res = validateJsonPipeline(config, opts);
    INFO((res.m_errors.empty() ? std::string{} : res.m_errors.front()));
    CHECK(res.m_valid);
    CHECK(res.m_errors.empty());
}
