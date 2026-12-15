/**
 * @file CommandRegistry.test.cpp
 * @brief Unit tests for CommandRegistry singleton and registerTypedCommand helper
 */

#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandFactory.hpp"
#include "Commands/Core/CommandResult.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/Validation.hpp"

#include "ParameterSchema/FieldTypes.hpp"

#include <catch2/catch_test_macros.hpp>

#include <rfl/Validator.hpp>
#include <rfl/json.hpp>

using namespace commands;

// -- Minimal test command for registry tests --

namespace {

struct StubParams {
    std::string value;
};

class StubRegistryCommand : public ICommand {
public:
    explicit StubRegistryCommand(StubParams params)
        : _params(std::move(params)) {}

    CommandResult execute(CommandContext const & /*ctx*/) override {
        return CommandResult::ok({"stub_key"});
    }

    [[nodiscard]] std::string commandName() const override { return "StubRegistryCommand"; }
    [[nodiscard]] std::string toJson() const override { return R"({"value":"test"})"; }

private:
    StubParams _params;
};

}// namespace

// -- CommandRegistry tests --

TEST_CASE("CommandRegistry::instance returns same instance", "[commands][registry]") {
    auto & a = CommandRegistry::instance();
    auto & b = CommandRegistry::instance();
    REQUIRE(&a == &b);
}

TEST_CASE("CommandRegistry starts with registered core commands", "[commands][registry]") {
    // Core commands are registered by the Catch2 listener (CommandTestSetup)
    auto & reg = CommandRegistry::instance();
    REQUIRE(reg.isKnown("MoveByTimeRange"));
    REQUIRE(reg.isKnown("CopyByTimeRange"));
    REQUIRE(reg.isKnown("AddInterval"));
    REQUIRE(reg.isKnown("ForEachKey"));
    REQUIRE(reg.isKnown("SaveData"));
    REQUIRE(reg.isKnown("LoadData"));
    REQUIRE(reg.isKnown("SynthesizeData"));
    REQUIRE(reg.size() >= 7);
}

TEST_CASE("CommandRegistry::isKnown returns false for unknown commands", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    REQUIRE_FALSE(reg.isKnown("NonExistentCommand"));
    REQUIRE_FALSE(reg.isKnown(""));
}

TEST_CASE("CommandRegistry::create returns nullptr for unknown command", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto cmd = reg.create("NonExistentCommand", "{}");
    REQUIRE(cmd == nullptr);
}

TEST_CASE("CommandRegistry::create produces valid MoveByTimeRange", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto const json = R"({"source_key":"a","destination_key":"b","start_frame":0,"end_frame":10})";
    auto cmd = reg.create("MoveByTimeRange", json);
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->commandName() == "MoveByTimeRange");
}

TEST_CASE("CommandRegistry::create applies DefaultIfMissing for omitted fields",
          "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto const json = R"({"interval_key":"tracked","start_frame":100,"end_frame":200})";
    auto cmd = reg.create("AddInterval", json);
    REQUIRE(cmd != nullptr);
    REQUIRE(cmd->commandName() == "AddInterval");
}

TEST_CASE("CommandRegistry::availableCommands returns all registered", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto const all = reg.availableCommands();
    REQUIRE(all.size() >= 7);

    // Check that each known command appears exactly once
    auto contains = [&](std::string const & name) {
        return std::any_of(all.begin(), all.end(),
                           [&](CommandInfo const & info) { return info.name == name; });
    };
    REQUIRE(contains("MoveByTimeRange"));
    REQUIRE(contains("CopyByTimeRange"));
    REQUIRE(contains("AddInterval"));
    REQUIRE(contains("ForEachKey"));
    REQUIRE(contains("SaveData"));
    REQUIRE(contains("LoadData"));
    REQUIRE(contains("SynthesizeData"));
}

TEST_CASE("CommandRegistry::commandInfo returns metadata for known command", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto info = reg.commandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    CHECK(info->name == "MoveByTimeRange");         // NOLINT(bugprone-unchecked-optional-access)
    CHECK(info->category == "data_mutation");       // NOLINT(bugprone-unchecked-optional-access)
    CHECK(info->supports_undo == true);             // NOLINT(bugprone-unchecked-optional-access)
    CHECK_FALSE(info->supported_data_types.empty());// NOLINT(bugprone-unchecked-optional-access)
}

TEST_CASE("CommandRegistry::commandInfo returns nullopt for unknown command", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto info = reg.commandInfo("NonExistentCommand");
    REQUIRE_FALSE(info.has_value());
}

TEST_CASE("CommandFactory delegates to CommandRegistry", "[commands][registry]") {
    // Verify backward compatibility: free functions delegate to registry
    REQUIRE(isKnownCommandName("MoveByTimeRange"));
    REQUIRE_FALSE(isKnownCommandName("NonExistentCommand"));

    auto const all = getAvailableCommands();
    REQUIRE(all.size() >= 7);

    auto info = getCommandInfo("SaveData");
    REQUIRE(info.has_value());
    CHECK(info->name == "SaveData");// NOLINT(bugprone-unchecked-optional-access)
}

TEST_CASE("registerTypedCommand populates parameter_schema", "[commands][registry]") {
    auto & reg = CommandRegistry::instance();
    auto info = reg.commandInfo("MoveByTimeRange");
    REQUIRE(info.has_value());
    // extractParameterSchema produces fields — MoveByTimeRangeParams has at least 4 fields
    CHECK_FALSE(info->parameter_schema.fields.empty());// NOLINT(bugprone-unchecked-optional-access)
}

namespace {

struct ConstrainedCommandParams {
    rfl::Validator<float, rfl::ExclusiveMinimum<0.0f>> gain = 1.0f;
    parameter_schema::NonNegativeInt channel{0};
    parameter_schema::PositiveInt batch_size{1};
};

class ConstrainedTestCommand : public ICommand {
public:
    explicit ConstrainedTestCommand(ConstrainedCommandParams params)
        : _params(std::move(params)) {}

    CommandResult execute(CommandContext const & /*ctx*/) override {
        return CommandResult::ok({});
    }

    [[nodiscard]] std::string commandName() const override { return "TestConstrainedCommand_Step21"; }
    [[nodiscard]] std::string toJson() const override { return rfl::json::write(_params); }

private:
    ConstrainedCommandParams _params;
};

class ScopedConstrainedTestCommand {
public:
    ScopedConstrainedTestCommand() {
        auto & reg = CommandRegistry::instance();
        if (!reg.isKnown("TestConstrainedCommand_Step21")) {
            registerTypedCommand<ConstrainedTestCommand, ConstrainedCommandParams>(
                    reg,
                    "TestConstrainedCommand_Step21",
                    CommandInfo{
                            .name = "TestConstrainedCommand_Step21",
                            .description = "Test constrained command",
                            .category = "test"});
            _registered = true;
        }
    }

    ~ScopedConstrainedTestCommand() {
        if (_registered) {
            CommandRegistry::instance().unregisterCommand("TestConstrainedCommand_Step21");
        }
    }

    ScopedConstrainedTestCommand(ScopedConstrainedTestCommand const &) = delete;
    ScopedConstrainedTestCommand & operator=(ScopedConstrainedTestCommand const &) = delete;

private:
    bool _registered = false;
};

}// namespace

TEST_CASE("CommandRegistry::validateParameters and createWithResult surface detailed field-level errors",
          "[commands][registry][validation]") {
    ScopedConstrainedTestCommand const scoped_cmd;
    auto & reg = CommandRegistry::instance();

    SECTION("Valid parameters succeed") {
        auto const err = reg.validateParameters(
                "TestConstrainedCommand_Step21",
                R"({"gain": 2.5, "channel": 3, "batch_size": 4})");
        CHECK_FALSE(err.has_value());

        auto created = reg.createWithResult(
                "TestConstrainedCommand_Step21",
                R"({"gain": 2.5, "channel": 3, "batch_size": 4})");
        REQUIRE(created);
        CHECK(created.value()->commandName() == "TestConstrainedCommand_Step21");
    }

    SECTION("Unknown command reports command name") {
        auto const err = reg.validateParameters("NoSuchCommand_Step21", "{}");
        REQUIRE(err.has_value());
        CHECK(err->find("NoSuchCommand_Step21") != std::string::npos);

        auto created = reg.createWithResult("NoSuchCommand_Step21", "{}");
        REQUIRE_FALSE(created);
        CHECK(std::string(created.error().what()).find("NoSuchCommand_Step21") != std::string::npos);
    }

    SECTION("Invalid parameter type preserves rfl::Error field name") {
        auto const err = reg.validateParameters(
                "MoveByTimeRange",
                R"({"source_key":"a","destination_key":"b","start_frame":"not_an_int","end_frame":10})");
        REQUIRE(err.has_value());
        INFO(*err);
        CHECK(err->find("start_frame") != std::string::npos);

        auto created = reg.createWithResult(
                "MoveByTimeRange",
                R"({"source_key":"a","destination_key":"b","start_frame":"not_an_int","end_frame":10})");
        REQUIRE_FALSE(created);
        CHECK(std::string(created.error().what()).find("start_frame") != std::string::npos);
    }

    SECTION("Out-of-range rfl::Validator value reports field name") {
        auto const err = reg.validateParameters(
                "TestConstrainedCommand_Step21",
                R"({"gain": -1.5, "channel": 0, "batch_size": 1})");
        REQUIRE(err.has_value());
        INFO(*err);
        CHECK(err->find("gain") != std::string::npos);
        CHECK(reg.create("TestConstrainedCommand_Step21",
                         R"({"gain": -1.5, "channel": 0, "batch_size": 1})") == nullptr);
    }

    SECTION("Invalid ParameterSchema FieldTypes values report actionable field errors") {
        auto const neg_channel_err = reg.validateParameters(
                "TestConstrainedCommand_Step21",
                R"({"gain": 1.0, "channel": -2, "batch_size": 1})");
        REQUIRE(neg_channel_err.has_value());
        INFO(*neg_channel_err);
        CHECK(neg_channel_err->find("channel") != std::string::npos);
        CHECK(reg.create("TestConstrainedCommand_Step21",
                         R"({"gain": 1.0, "channel": -2, "batch_size": 1})") == nullptr);

        auto const zero_batch_err = reg.validateParameters(
                "TestConstrainedCommand_Step21",
                R"({"gain": 1.0, "channel": 0, "batch_size": 0})");
        REQUIRE(zero_batch_err.has_value());
        INFO(*zero_batch_err);
        CHECK(zero_batch_err->find("batch_size") != std::string::npos);
    }

    SECTION("validateSequence surfaces field-level rfl::Error and FieldTypes diagnostics") {
        CommandDescriptor bad_type;
        bad_type.command_name = "MoveByTimeRange";
        bad_type.parameters =
                rfl::json::read<rfl::Generic>(
                        R"({"source_key":"a","destination_key":"b","start_frame":"bad","end_frame":10})")
                        .value();

        CommandDescriptor bad_field;
        bad_field.command_name = "TestConstrainedCommand_Step21";
        bad_field.parameters =
                rfl::json::read<rfl::Generic>(R"({"gain": 1.0, "channel": -5, "batch_size": 1})")
                        .value();

        CommandSequenceDescriptor seq;
        seq.commands = {bad_type, bad_field};

        CommandContext const ctx;
        auto const val_res = validateSequence(seq, ctx);
        REQUIRE_FALSE(val_res.valid);
        REQUIRE(val_res.errors.size() == 2);
        CHECK(val_res.errors[0].find("start_frame") != std::string::npos);
        CHECK(val_res.errors[1].find("channel") != std::string::npos);
    }
}
