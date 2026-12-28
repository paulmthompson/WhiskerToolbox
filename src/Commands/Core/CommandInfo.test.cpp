/**
 * @file CommandInfo.test.cpp
 * @brief Unit tests for CommandInfo and factory query functions
 */

#include "Commands/Core/CommandInfo.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandFactory.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeController/TimeController.hpp"

#include <rfl/json.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace commands;

// -- getAvailableCommands tests --

TEST_CASE("getAvailableCommands returns all known commands", "[commands][introspection]") {
    auto const all = getAvailableCommands();

    std::vector<std::string> const expected_names = {
            "MoveByTimeRange", "CopyByTimeRange", "AddInterval", "ForEachKey",
            "SaveData", "LoadData", "SynthesizeData", "AdvanceFrame",
            "SetEventAtTime", "ClearLineDataAtTime", "FlipEventAtTime",
            "UpsampleTimeFrame", "RunTransformsV2PipelineAtTime", "RunTransformsV2Pipeline",
            "ChangeImageSize", "SetImageSize", "CreateData", "SetDigitalEventAtTime",
            "ClearIntervalRange", "RenameData", "RenameTimeFrame", "SetTimeFrame",
            "DeleteData", "MoveByEntityIds", "DeleteByEntityIds",
            "CloneData", "CopyByEntityIds", "DeclareTimeFrame",
            "CreateLinearTimeFrame", "CreateDerivedTimeFrame", "CreateMaxValueTimeFrame"};

    REQUIRE(all.size() == expected_names.size());

    for (auto const & expected: expected_names) {
        auto const it = std::find_if(
                all.begin(), all.end(),
                [&](CommandInfo const & info) { return info.name == expected; });
        REQUIRE(it != all.end());
    }
}

TEST_CASE("getAvailableCommands entries have non-empty descriptions", "[commands][introspection]") {
    auto const all = getAvailableCommands();
    for (auto const & info: all) {
        REQUIRE_FALSE(info.name.empty());
        REQUIRE_FALSE(info.description.empty());
        REQUIRE_FALSE(info.category.empty());
    }
}

// -- getCommandInfo tests --

TEST_CASE("getCommandInfo returns correct info for MoveByTimeRange", "[commands][introspection]") {
    auto const info = getCommandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    CHECK(info->name == "MoveByTimeRange");
    CHECK(info->category == "data_mutation");
    CHECK(info->supports_undo == true);
    CHECK_FALSE(info->supported_data_types.empty());
}

TEST_CASE("getCommandInfo returns correct info for CopyByTimeRange", "[commands][introspection]") {
    auto const info = getCommandInfo("CopyByTimeRange");
    REQUIRE(info.has_value());
    CHECK(info->name == "CopyByTimeRange");
    CHECK(info->category == "data_mutation");
    CHECK(info->supports_undo == false);
}

TEST_CASE("getCommandInfo returns correct info for AddInterval", "[commands][introspection]") {
    auto const info = getCommandInfo("AddInterval");
    REQUIRE(info.has_value());
    CHECK(info->name == "AddInterval");
    CHECK(info->category == "data_mutation");
    CHECK(info->supports_undo == false);
}

TEST_CASE("getCommandInfo returns correct info for ForEachKey", "[commands][introspection]") {
    auto const info = getCommandInfo("ForEachKey");
    REQUIRE(info.has_value());
    CHECK(info->name == "ForEachKey");
    CHECK(info->category == "meta");
}

TEST_CASE("getCommandInfo returns nullopt for unknown command", "[commands][introspection]") {
    auto const info = getCommandInfo("NonExistentCommand");
    REQUIRE_FALSE(info.has_value());
}

TEST_CASE("getCommandInfo returns nullopt for empty name", "[commands][introspection]") {
    auto const info = getCommandInfo("");
    REQUIRE_FALSE(info.has_value());
}

// -- ParameterSchema correctness tests --

TEST_CASE("MoveByTimeRange schema has correct field count", "[commands][introspection]") {
    auto const info = getCommandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    REQUIRE(schema.fields.size() == 4);
    CHECK(schema.field("source_key") != nullptr);
    CHECK(schema.field("destination_key") != nullptr);
    CHECK(schema.field("start_frame") != nullptr);
    CHECK(schema.field("end_frame") != nullptr);
}

TEST_CASE("CopyByTimeRange schema has correct field count", "[commands][introspection]") {
    auto const info = getCommandInfo("CopyByTimeRange");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    REQUIRE(schema.fields.size() == 4);
    CHECK(schema.field("source_key") != nullptr);
    CHECK(schema.field("destination_key") != nullptr);
    CHECK(schema.field("start_frame") != nullptr);
    CHECK(schema.field("end_frame") != nullptr);
}

TEST_CASE("AddInterval schema has correct field count", "[commands][introspection]") {
    auto const info = getCommandInfo("AddInterval");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    REQUIRE(schema.fields.size() == 4);
    CHECK(schema.field("interval_key") != nullptr);
    CHECK(schema.field("start_frame") != nullptr);
    CHECK(schema.field("end_frame") != nullptr);
    CHECK(schema.field("create_if_missing") != nullptr);
}

TEST_CASE("ForEachKey schema has correct field count", "[commands][introspection]") {
    auto const info = getCommandInfo("ForEachKey");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    REQUIRE(schema.fields.size() == 3);
    CHECK(schema.field("items") != nullptr);
    CHECK(schema.field("variable") != nullptr);
    CHECK(schema.field("commands") != nullptr);
}

// -- ParameterUIHints tests --

TEST_CASE("MoveByTimeRange schema fields have tooltips from UIHints", "[commands][introspection]") {
    auto const info = getCommandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    CHECK_FALSE(schema.field("source_key")->tooltip.empty());
    CHECK_FALSE(schema.field("destination_key")->tooltip.empty());
    CHECK_FALSE(schema.field("start_frame")->tooltip.empty());
    CHECK_FALSE(schema.field("end_frame")->tooltip.empty());
}

TEST_CASE("AddInterval schema fields have tooltips from UIHints", "[commands][introspection]") {
    auto const info = getCommandInfo("AddInterval");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    CHECK_FALSE(schema.field("interval_key")->tooltip.empty());
    CHECK_FALSE(schema.field("create_if_missing")->tooltip.empty());
}

TEST_CASE("ForEachKey commands field is marked advanced", "[commands][introspection]") {
    auto const info = getCommandInfo("ForEachKey");
    REQUIRE(info.has_value());
    auto const * commands_field = info->parameter_schema.field("commands");
    REQUIRE(commands_field != nullptr);
    CHECK(commands_field->is_advanced == true);
}

TEST_CASE("All annotated core commands have tooltips on every field", "[commands][introspection]") {
    std::vector<std::string> const annotated_commands = {
            "MoveByTimeRange",
            "CopyByTimeRange",
            "ClearLineDataAtTime",
            "AddInterval",
            "ForEachKey",
            "SaveData",
            "LoadData",
            "UpsampleTimeFrame",
            "SetImageSize",
            "CreateData",
            "SetDigitalEventAtTime",
            "ClearIntervalRange",
            "DeclareTimeFrame",
            "CreateLinearTimeFrame",
            "CreateDerivedTimeFrame",
            "CreateMaxValueTimeFrame",
    };

    for (auto const & cmd_name: annotated_commands) {
        auto const info = getCommandInfo(cmd_name);
        REQUIRE(info.has_value());
        REQUIRE_FALSE(info->parameter_schema.fields.empty());
        for (auto const & field: info->parameter_schema.fields) {
            INFO("Checking tooltip for " << cmd_name << "." << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

// -- Schema type correctness --

TEST_CASE("MoveByTimeRange schema reports correct field types", "[commands][introspection]") {
    auto const info = getCommandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    auto const & schema = info->parameter_schema;
    CHECK(schema.field("source_key")->type_name == "std::string");
    // int64_t may be reported as "int" (via determineBaseType), "long", or "int64_t" depending on platform
    auto const & frame_type = schema.field("start_frame")->type_name;
    CHECK((frame_type == "int64_t" || frame_type == "long" || frame_type == "int"));
}

TEST_CASE("AddInterval schema reports bool type for create_if_missing", "[commands][introspection]") {
    auto const info = getCommandInfo("AddInterval");
    REQUIRE(info.has_value());
    CHECK(info->parameter_schema.field("create_if_missing")->type_name == "bool");
}

// -- Mutability classification tests --

TEST_CASE("CommandInfo::is_mutating distinguishes read-only and mutating commands",
          "[commands][introspection][mutating]") {
    auto const save_info = getCommandInfo("SaveData");
    REQUIRE(save_info.has_value());
    CHECK_FALSE(save_info->is_mutating);

    auto const nav_info = getCommandInfo("AdvanceFrame");
    REQUIRE(nav_info.has_value());
    CHECK_FALSE(nav_info->is_mutating);

    auto const add_info = getCommandInfo("AddInterval");
    REQUIRE(add_info.has_value());
    CHECK(add_info->is_mutating);

    auto const load_info = getCommandInfo("LoadData");
    REQUIRE(load_info.has_value());
    CHECK(load_info->is_mutating);

    auto const rename_info = getCommandInfo("RenameData");
    REQUIRE(rename_info.has_value());
    CHECK(rename_info->is_mutating);
}

TEST_CASE("ICommand::isMutating reports read-only vs mutating including ForEachKey composition",
          "[commands][mutating]") {
    auto dm = std::make_shared<DataManager>();
    dm->setData<DigitalIntervalSeries>("a", TimeKey("time"));
    dm->setData<DigitalIntervalSeries>("b", TimeKey("time"));

    TimeController tc;
    tc.setCurrentTime(TimePosition(TimeFrameIndex(0), nullptr));

    auto const nav_cmd = createCommandFromJson("AdvanceFrame", R"({"delta": 1})");
    REQUIRE(nav_cmd != nullptr);
    CHECK_FALSE(nav_cmd->isMutating());

    auto const save_cmd = createCommandFromJson(
            "SaveData",
            R"({"data_key": "a", "format": "csv", "path": "out.csv"})");
    REQUIRE(save_cmd != nullptr);
    CHECK_FALSE(save_cmd->isMutating());

    auto const add_cmd = createCommandFromJson(
            "AddInterval",
            R"({"interval_key": "a", "start_frame": 1, "end_frame": 5, "create_if_missing": false})");
    REQUIRE(add_cmd != nullptr);
    CHECK(add_cmd->isMutating());

    // ForEachKey over read-only AdvanceFrame sub-commands reports isMutating() == false
    {
        CommandSequenceDescriptor seq;
        seq.commands.push_back(CommandDescriptor{
                .command_name = "ForEachKey",
                .parameters = rfl::json::read<rfl::Generic>(R"({
                    "items": ["1", "2"],
                    "variable": "d",
                    "commands": [
                        {"command_name": "AdvanceFrame", "parameters": {"delta": "${d}"}}
                    ]
                })")
                                      .value(),
        });

        CommandContext ctx;
        ctx.data_manager = dm;
        ctx.time_controller = &tc;
        auto const res = executeSequence(seq, ctx);
        REQUIRE(res.result.success);
        REQUIRE(res.executed_commands.size() == 1U);
        CHECK_FALSE(res.executed_commands[0]->isMutating());
        CHECK(tc.currentTimeIndex() == TimeFrameIndex(3));
    }

    // ForEachKey over mutating AddInterval sub-commands reports isMutating() == true
    {
        CommandSequenceDescriptor seq;
        seq.commands.push_back(CommandDescriptor{
                .command_name = "ForEachKey",
                .parameters = rfl::json::read<rfl::Generic>(R"({
                    "items": ["a", "b"],
                    "variable": "k",
                    "commands": [
                        {
                            "command_name": "AddInterval",
                            "parameters": {
                                "interval_key": "${k}",
                                "start_frame": 1,
                                "end_frame": 5,
                                "create_if_missing": false
                            }
                        }
                    ]
                })")
                                      .value(),
        });

        CommandContext ctx;
        ctx.data_manager = dm;
        auto const res = executeSequence(seq, ctx);
        REQUIRE(res.result.success);
        REQUIRE(res.executed_commands.size() == 1U);
        CHECK(res.executed_commands[0]->isMutating());
    }
}
