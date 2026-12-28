/**
 * @file VariableSubstitution.test.cpp
 * @brief Unit tests for variable substitution and sequence execution
 */

#include "Commands/Core/VariableSubstitution.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandFactory.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/SequenceExecution.hpp"

#include "DataManager/DataManager.hpp"
#include "Lines/Line_Data.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <rfl.hpp>
#include <rfl/json.hpp>

using namespace commands;

// ============================================================================
// Variable Substitution Tests
// ============================================================================

TEST_CASE("substituteVariables replaces a single variable", "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"source", "pred_w0"}};
    auto const result = substituteVariables("${source}", vars);
    REQUIRE(result == "pred_w0");
}

TEST_CASE("substituteVariables replaces multiple variables in one string",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {
            {"source", "pred_w0"},
            {"dest", "gt_w0"}};
    auto const result = substituteVariables("from ${source} to ${dest}", vars);
    REQUIRE(result == "from pred_w0 to gt_w0");
}

TEST_CASE("substituteVariables leaves unresolved variables intact",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"source", "pred_w0"}};
    auto const result = substituteVariables("${source} and ${unknown}", vars);
    REQUIRE(result == "pred_w0 and ${unknown}");
}

TEST_CASE("substituteVariables handles empty variables map",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars;
    auto const result = substituteVariables("${source}", vars);
    REQUIRE(result == "${source}");
}

TEST_CASE("substituteVariables handles string with no variables",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"source", "pred_w0"}};
    auto const result = substituteVariables("plain text", vars);
    REQUIRE(result == "plain text");
}

TEST_CASE("substituteVariables handles empty input string",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"source", "pred_w0"}};
    auto const result = substituteVariables("", vars);
    REQUIRE(result.empty());
}

TEST_CASE("substituteVariables handles malformed variable (no closing brace)",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"source", "pred_w0"}};
    auto const result = substituteVariables("${source", vars);
    REQUIRE(result == "${source");
}

TEST_CASE("substituteVariables handles adjacent variables",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {
            {"a", "hello"},
            {"b", "world"}};
    auto const result = substituteVariables("${a}${b}", vars);
    REQUIRE(result == "helloworld");
}

TEST_CASE("substituteVariables handles numeric values as strings",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {{"start", "42000"}};
    auto const result = substituteVariables("frame_${start}", vars);
    REQUIRE(result == "frame_42000");
}

TEST_CASE("substituteVariables handles variable value containing ${ pattern",
          "[commands][variable-substitution]") {
    // A replacement value that itself looks like a variable should NOT be re-expanded
    std::map<std::string, std::string> const vars = {
            {"a", "${b}"},
            {"b", "actual"}};
    auto const result = substituteVariables("${a}", vars);
    // The substitution for ${a} yields "${b}" and then the cursor advances past it.
    // The ${b} in the replacement should not be re-expanded in a single pass.
    REQUIRE(result == "${b}");
}

// ============================================================================
// Sequence Execution Tests (using StubCommand infrastructure)
// ============================================================================

// Since no concrete commands are registered yet, sequence execution with real commands
// will produce "unknown command" errors. These tests verify the execution infrastructure.

TEST_CASE("executeSequence succeeds on empty command list", "[commands][sequence]") {
    CommandSequenceDescriptor seq;
    seq.name = "Empty Sequence";
    seq.commands = {};

    CommandContext const ctx;
    auto result = executeSequence(seq, ctx);

    REQUIRE(result.result.success);
    REQUIRE(result.executed_commands.empty());
    REQUIRE(result.failed_index == -1);
}

TEST_CASE("executeSequence fails on unknown command (stop_on_error=true)",
          "[commands][sequence]") {
    CommandDescriptor cmd;
    cmd.command_name = "NonExistentCommand";

    CommandSequenceDescriptor seq;
    seq.commands = {cmd};

    CommandContext const ctx;
    auto result = executeSequence(seq, ctx, true);

    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.failed_index == 0);
    REQUIRE(result.executed_commands.empty());
}

TEST_CASE("executeSequence continues past unknown command (stop_on_error=false)",
          "[commands][sequence]") {
    CommandDescriptor cmd1;
    cmd1.command_name = "NonExistent1";

    CommandDescriptor cmd2;
    cmd2.command_name = "NonExistent2";

    CommandSequenceDescriptor seq;
    seq.commands = {cmd1, cmd2};

    CommandContext const ctx;
    auto result = executeSequence(seq, ctx, false);

    // Both commands are unknown, but execution continues
    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.executed_commands.empty());
}

TEST_CASE("executeSequence applies static variable substitution to parameters",
          "[commands][sequence]") {
    // Create a sequence with static variables and verify substitution produces valid params
    // (The command itself will be unknown, but we can verify via the error message that
    //  the command name is correctly resolved)
    CommandDescriptor cmd;
    cmd.command_name = "${operation}";

    CommandSequenceDescriptor seq;
    seq.variables = std::map<std::string, std::string>{{"operation", "MoveByTimeRange"}};
    seq.commands = {cmd};

    CommandContext const ctx;
    auto result = executeSequence(seq, ctx);

    // Fails because MoveByTimeRange is not yet registered, but the variable was substituted
    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.result.error_message.find("MoveByTimeRange") != std::string::npos);
}

TEST_CASE("executeSequence applies runtime variable substitution to command name",
          "[commands][sequence]") {
    CommandDescriptor cmd;
    cmd.command_name = "${runtime_cmd}";

    CommandSequenceDescriptor seq;
    seq.commands = {cmd};

    CommandContext ctx;
    ctx.runtime_variables = {{"runtime_cmd", "SaveData"}};

    auto result = executeSequence(seq, ctx);

    // Fails because SaveData is not registered, but the variable was substituted
    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.result.error_message.find("SaveData") != std::string::npos);
}

TEST_CASE("executeSequence applies both static and runtime variable substitution",
          "[commands][sequence]") {
    // Static variable in one place, runtime in another
    CommandDescriptor cmd;
    cmd.command_name = "${static_name}";

    auto params_json = R"({"source_key": "${runtime_key}"})";
    cmd.parameters = rfl::json::read<rfl::Generic>(params_json).value();

    CommandSequenceDescriptor seq;
    seq.variables = std::map<std::string, std::string>{{"static_name", "MoveByTimeRange"}};
    seq.commands = {cmd};

    CommandContext ctx;
    ctx.data_manager = std::make_shared<DataManager>();
    ctx.runtime_variables = {{"runtime_key", "pred_w0"}};

    auto result = executeSequence(seq, ctx);

    // Substitution succeeded; execute fails because keys are missing in DataManager
    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.result.error_message.find("Key not found") != std::string::npos);
}

TEST_CASE("executeSequence reports correct failed_index for second command",
          "[commands][sequence]") {
    CommandDescriptor cmd1;
    cmd1.command_name = "Unknown1";

    CommandDescriptor cmd2;
    cmd2.command_name = "Unknown2";

    CommandSequenceDescriptor seq;
    seq.commands = {cmd1, cmd2};

    CommandContext const ctx;

    // stop_on_error=true: should fail at index 0
    auto result = executeSequence(seq, ctx, true);
    REQUIRE(result.failed_index == 0);

    // stop_on_error=false: should report last failure
    auto result2 = executeSequence(seq, ctx, false);
    REQUIRE(result2.failed_index == 1);
}

TEST_CASE("executeSequence with no parameters on command descriptor",
          "[commands][sequence]") {
    CommandDescriptor cmd;
    cmd.command_name = "SomeCommand";
    // No parameters set

    CommandSequenceDescriptor seq;
    seq.commands = {cmd};

    CommandContext const ctx;
    auto result = executeSequence(seq, ctx);

    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.result.error_message.find("SomeCommand") != std::string::npos);
}

TEST_CASE("executeSequence JSON round-trip with variables",
          "[commands][sequence]") {
    // Verify that a CommandSequenceDescriptor with variables serializes and
    // deserializes correctly, and then executes with substitution

    auto const json_str = R"({
        "name": "Test Pipeline",
        "variables": {"whisker": "w0"},
        "commands": [
            {
                "command_name": "MoveByTimeRange",
                "parameters": {
                    "source_key": "pred_${whisker}",
                    "dest_key": "gt_${whisker}"
                },
                "description": "Move whisker data"
            }
        ]
    })";

    auto seq = rfl::json::read<CommandSequenceDescriptor>(json_str);
    REQUIRE(seq);

    CommandContext ctx;
    ctx.data_manager = std::make_shared<DataManager>();
    ctx.runtime_variables = {{"start_frame", "1000"}, {"end_frame", "2000"}};

    auto result = executeSequence(seq.value(), ctx);

    // Variable substitution in source_key succeeds; execute fails on missing keys
    REQUIRE_FALSE(result.result.success);
    REQUIRE(result.result.error_message.find("Key not found") != std::string::npos);
}

TEST_CASE("substituteVariables preserves quotes on leading-zero digit strings while unquoting RFC 8259 numbers",
          "[commands][variable-substitution]") {
    std::map<std::string, std::string> const vars = {
            {"session", "0424"},
            {"padded", "007"},
            {"neg_padded", "-01"},
            {"zero", "0"},
            {"int_val", "42"},
            {"neg_float", "-1.5"},
            {"sci", "1e-3"},
            {"flag", "true"}};

    auto const input =
            R"({"session": "${session}", "padded": "${padded}", "neg_padded": "${neg_padded}", "zero": "${zero}", "int_val": "${int_val}", "neg_float": "${neg_float}", "sci": "${sci}", "flag": "${flag}"})";

    auto const result = substituteVariables(input, vars);
    auto const parsed = rfl::json::read<rfl::Generic>(result);
    REQUIRE(parsed);

    CHECK(result.find(R"("session": "0424")") != std::string::npos);
    CHECK(result.find(R"("padded": "007")") != std::string::npos);
    CHECK(result.find(R"("neg_padded": "-01")") != std::string::npos);
    CHECK(result.find(R"("zero": 0)") != std::string::npos);
    CHECK(result.find(R"("int_val": 42)") != std::string::npos);
    CHECK(result.find(R"("neg_float": -1.5)") != std::string::npos);
    CHECK(result.find(R"("sci": 1e-3)") != std::string::npos);
    CHECK(result.find(R"("flag": true)") != std::string::npos);
}

TEST_CASE("resolveSequenceRelativePaths and relativizeSequencePaths handle RunTransformsV2Pipeline and RunTransformsV2PipelineAtTime",
          "[commands][sequence]") {
    auto const json_str = R"({
        "commands": [
            {
                "command_name": "RunTransformsV2Pipeline",
                "parameters": {
                    "input_key": "w0",
                    "output_key": "w0_curv",
                    "pipeline_path": "pipelines/curvature.json"
                }
            },
            {
                "command_name": "RunTransformsV2PipelineAtTime",
                "parameters": {
                    "input_key": "w0",
                    "output_key": "w0_curv_t",
                    "time": 10,
                    "pipeline_path": "pipelines/at_time.json"
                }
            },
            {
                "command_name": "ForEachKey",
                "parameters": {
                    "items": ["w0", "w1"],
                    "variable": "item",
                    "commands": [
                        {
                            "command_name": "RunTransformsV2Pipeline",
                            "parameters": {
                                "input_key": "${item}",
                                "output_key": "${item}_out",
                                "pipeline_path": "pipelines/nested.json"
                            }
                        },
                        {
                            "command_name": "RunTransformsV2Pipeline",
                            "parameters": {
                                "input_key": "${item}",
                                "output_key": "${item}_tpl",
                                "pipeline_path": "${item}/tpl.json"
                            }
                        }
                    ]
                }
            }
        ]
    })";

    auto const parsed = rfl::json::read<CommandSequenceDescriptor>(json_str);
    REQUIRE(parsed);

    std::filesystem::path const base_dir = "/tmp/wt_seq_base";
    auto const resolved = resolveSequenceRelativePaths(parsed.value(), base_dir);

    auto const extract_path = [](CommandDescriptor const & d) -> std::string {
        REQUIRE(d.parameters.has_value());
        auto const s = rfl::json::write(d.parameters.value());
        auto const pos = s.find(R"("pipeline_path":")");
        REQUIRE(pos != std::string::npos);
        auto const start = pos + std::string(R"("pipeline_path":")").size();
        auto const end = s.find('"', start);
        REQUIRE(end != std::string::npos);
        return s.substr(start, end - start);
    };

    CHECK(extract_path(resolved.commands[0]) == "/tmp/wt_seq_base/pipelines/curvature.json");
    CHECK(extract_path(resolved.commands[1]) == "/tmp/wt_seq_base/pipelines/at_time.json");

    REQUIRE(resolved.commands[2].parameters.has_value());
    auto const nested_str = rfl::json::write(resolved.commands[2].parameters.value());
    CHECK(nested_str.find("/tmp/wt_seq_base/pipelines/nested.json") != std::string::npos);
    CHECK(nested_str.find("${item}/tpl.json") != std::string::npos);

    // Round-trip back via relativizeSequencePaths
    auto const relativized = relativizeSequencePaths(resolved, base_dir);
    CHECK(extract_path(relativized.commands[0]) == "pipelines/curvature.json");
    CHECK(extract_path(relativized.commands[1]) == "pipelines/at_time.json");
    REQUIRE(relativized.commands[2].parameters.has_value());
    auto const rel_nested_str = rfl::json::write(relativized.commands[2].parameters.value());
    CHECK(rel_nested_str.find("\"pipeline_path\":\"pipelines/nested.json\"") != std::string::npos);
    CHECK(rel_nested_str.find("\"pipeline_path\":\"${item}/tpl.json\"") != std::string::npos);
}

TEST_CASE("normalizeJsonNumbers(nlohmann::json&) converts integral doubles in [-2^63, 2^63) without INT64_MAX UB",
          "[commands][variable-substitution]") {
    nlohmann::json root = {
            {"zero", 0.0},
            {"negative", -42.0},
            {"fractional", 10.5},
            {"string_num", "10.0"},
            {"flag", true},
            {"nil", nullptr},
            {"int64_min", -9223372036854775808.0},
            {"max_exact_below_2p63", 9223372036854774784.0},
            {"two_pow_63_out_of_range", 9223372036854775808.0},
            {"nested", {{"arr", nlohmann::json::array({1.0, 2.25, -100.0})}}}};

    normalizeJsonNumbers(root);

    CHECK(root["zero"].is_number_integer());
    CHECK(root["zero"].get<std::int64_t>() == 0);
    CHECK(root["negative"].is_number_integer());
    CHECK(root["negative"].get<std::int64_t>() == -42);
    CHECK(root["fractional"].is_number_float());
    CHECK(root["fractional"].get<double>() == 10.5);
    CHECK(root["string_num"].is_string());
    CHECK(root["string_num"].get<std::string>() == "10.0");
    CHECK(root["flag"].is_boolean());
    CHECK(root["nil"].is_null());

    CHECK(root["int64_min"].is_number_integer());
    CHECK(root["int64_min"].get<std::int64_t>() == std::numeric_limits<std::int64_t>::min());

    CHECK(root["max_exact_below_2p63"].is_number_integer());
    CHECK(root["max_exact_below_2p63"].get<std::int64_t>() == 9223372036854774784LL);

    // +2^63 overflows signed int64_t and must stay a float without UB
    CHECK(root["two_pow_63_out_of_range"].is_number_float());

    CHECK(root["nested"]["arr"][0].is_number_integer());
    CHECK(root["nested"]["arr"][0].get<std::int64_t>() == 1);
    CHECK(root["nested"]["arr"][1].is_number_float());
    CHECK(root["nested"]["arr"][2].is_number_integer());
    CHECK(root["nested"]["arr"][2].get<std::int64_t>() == -100);
}

TEST_CASE("executeSequence retains only succeeded commands on failure under stop_on_error true and false",
          "[commands][sequence][undo]") {
    SECTION("stop_on_error=true omits the failing command and preserves prior affected_keys") {
        auto dm = std::make_shared<DataManager>();
        dm->setData<LineData>("k0", TimeKey("time"));

        CommandSequenceDescriptor seq;
        seq.commands = {
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "k0", "new_key": "k1"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "does_not_exist", "new_key": "k2"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "k1", "new_key": "k3"})")
                                              .value()}};

        CommandContext ctx;
        ctx.data_manager = dm;

        auto res = executeSequence(seq, ctx, /*stop_on_error=*/true);
        REQUIRE_FALSE(res.result.success);
        CHECK(res.failed_index == 1);
        CHECK(res.result.affected_keys == std::vector<std::string>{"k0", "k1"});
        REQUIRE(res.executed_commands.size() == 1U);
        CHECK(res.executed_commands[0]->commandName() == "RenameData");
        CHECK(dm->getData<LineData>("k1") != nullptr);

        REQUIRE(undoCommand(*res.executed_commands[0], ctx).success);
        CHECK(dm->getData<LineData>("k0") != nullptr);
    }

    SECTION("stop_on_error=false retains only succeeded commands so LIFO undo succeeds cleanly") {
        auto dm = std::make_shared<DataManager>();
        dm->setData<LineData>("a", TimeKey("time"));
        dm->setData<LineData>("b", TimeKey("time"));

        CommandSequenceDescriptor seq;
        seq.commands = {
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "a", "new_key": "a_renamed"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "missing", "new_key": "nope"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "b", "new_key": "b_renamed"})")
                                              .value()}};

        CommandContext ctx;
        ctx.data_manager = dm;

        auto res = executeSequence(seq, ctx, /*stop_on_error=*/false);
        REQUIRE_FALSE(res.result.success);
        CHECK(res.failed_index == 1);
        REQUIRE(res.executed_commands.size() == 2U);
        CHECK(dm->getData<LineData>("a_renamed") != nullptr);
        CHECK(dm->getData<LineData>("b_renamed") != nullptr);

        REQUIRE(undoCommand(*res.executed_commands[1], ctx).success);
        REQUIRE(undoCommand(*res.executed_commands[0], ctx).success);
        CHECK(dm->getData<LineData>("a") != nullptr);
        CHECK(dm->getData<LineData>("b") != nullptr);
    }
}

TEST_CASE("executeSequence polls CommandContext::should_cancel before each step",
          "[commands][sequence][cancel]") {
    auto dm = std::make_shared<DataManager>();
    dm->setData<LineData>("c0", TimeKey("time"));
    dm->setData<LineData>("c1", TimeKey("time"));
    dm->setData<LineData>("c2", TimeKey("time"));

    CommandSequenceDescriptor seq;
    seq.commands = {
            CommandDescriptor{
                    .command_name = "RenameData",
                    .parameters = rfl::json::read<rfl::Generic>(
                                          R"({"old_key": "c0", "new_key": "c0_new"})")
                                          .value()},
            CommandDescriptor{
                    .command_name = "RenameData",
                    .parameters = rfl::json::read<rfl::Generic>(
                                          R"({"old_key": "c1", "new_key": "c1_new"})")
                                          .value()},
            CommandDescriptor{
                    .command_name = "RenameData",
                    .parameters = rfl::json::read<rfl::Generic>(
                                          R"({"old_key": "c2", "new_key": "c2_new"})")
                                          .value()}};

    int poll_count = 0;
    CommandContext ctx;
    ctx.data_manager = dm;
    ctx.should_cancel = [&poll_count]() {
        ++poll_count;
        return poll_count >= 2;// Allow command 0, cancel before command 1
    };

    auto res = executeSequence(seq, ctx, /*stop_on_error=*/false);
    REQUIRE_FALSE(res.result.success);
    CHECK(res.failed_index == 1);
    CHECK(res.result.error_message.find("cancelled") != std::string::npos);
    CHECK(res.result.affected_keys == std::vector<std::string>{"c0", "c0_new"});
    REQUIRE(res.executed_commands.size() == 1U);
    CHECK(dm->getData<LineData>("c0_new") != nullptr);
    CHECK(dm->getData<LineData>("c1") != nullptr);
    CHECK(dm->getData<LineData>("c2") != nullptr);

    REQUIRE(undoCommand(*res.executed_commands[0], ctx).success);
    CHECK(dm->getData<LineData>("c0") != nullptr);
}
