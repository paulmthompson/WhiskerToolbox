/**
 * @file CommandDispatcher.test.cpp
 * @brief Unit tests for CommandDispatcher session execution, observers, and undo sink.
 */

#include "Commands/Core/CommandDispatcher.hpp"

#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <memory>
#include <string>
#include <vector>

using namespace commands;

TEST_CASE("CommandDispatcher::makeContext populates DataManager, TimeController, runtime vars, and observer hub",
          "[commands][dispatcher]") {
    auto dm = std::make_shared<DataManager>();
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});
    dm->setTime(TimeKey("cam"), tf);

    TimeController tc;
    tc.setCurrentTime(TimePosition(TimeFrameIndex(7), tf));
    tc.setActiveTimeKey(TimeKey("cam"));

    CommandDispatcher dispatcher(dm, &tc);
    auto const ctx = dispatcher.makeContext({{"extra_key", "42"}, {"current_frame", "99"}});

    REQUIRE(ctx.data_manager == dm);
    REQUIRE(ctx.time_controller == &tc);
    REQUIRE(ctx.observer == dispatcher.observerHub());
    CHECK(ctx.runtime_variables.at("current_time_key") == "cam");
    CHECK(ctx.runtime_variables.at("extra_key") == "42");
    // Extra runtime vars override defaults
    CHECK(ctx.runtime_variables.at("current_frame") == "99");
}

TEST_CASE("CommandDispatcher fans out notifications to multiple observers and supports removeObserver",
          "[commands][dispatcher]") {
    auto dm = std::make_shared<DataManager>();
    dm->setData<DigitalIntervalSeries>("intervals", TimeKey("time"));

    struct CountingObserver final : ICommandObserver {
        int before_count = 0;
        int after_count = 0;
        void beforeExecute(CommandDispatchInfo const & /*info*/,
                           CommandContext const & /*ctx*/) override {
            ++before_count;
        }
        void afterExecute(CommandDispatchInfo const & /*info*/,
                          ICommand const & /*command*/,
                          CommandResult const & /*result*/,
                          CommandContext const & /*ctx*/) override {
            ++after_count;
        }
    };

    CommandDispatcher dispatcher(dm);
    CommandRecorder recorder;
    CountingObserver counter;
    dispatcher.addObserver(&recorder);
    dispatcher.addObserver(&counter);

    auto const res1 = dispatcher.dispatchSingle(
            "AddInterval",
            R"({"interval_key": "intervals", "start_frame": 1, "end_frame": 5, "create_if_missing": false})");
    REQUIRE(res1.success);
    REQUIRE(recorder.size() == 1U);
    REQUIRE(counter.before_count == 1);
    REQUIRE(counter.after_count == 1);

    dispatcher.removeObserver(&counter);

    auto const res2 = dispatcher.dispatchSingle(
            "AddInterval",
            R"({"interval_key": "intervals", "start_frame": 10, "end_frame": 15, "create_if_missing": false})");
    REQUIRE(res2.success);
    REQUIRE(recorder.size() == 2U);
    REQUIRE(counter.before_count == 1);
    REQUIRE(counter.after_count == 1);
}

TEST_CASE("CommandDispatcher forwards undoable commands to UndoableCommandSink from dispatchSingle and dispatchSequence",
          "[commands][dispatcher][undo]") {
    auto dm = std::make_shared<DataManager>();
    dm->setData<DigitalIntervalSeries>("orig_name", TimeKey("time"));

    CommandDispatcher dispatcher(dm);
    CommandRecorder recorder;
    dispatcher.addObserver(&recorder);

    std::vector<std::unique_ptr<ICommand>> undo_stack;
    dispatcher.setUndoableCommandSink([&undo_stack](std::unique_ptr<ICommand> cmd) {
        undo_stack.push_back(std::move(cmd));
    });

    // dispatchSingle with an undoable command (RenameData) transfers ownership to sink
    auto const single_res = dispatcher.dispatchSingle(
            "RenameData",
            R"({"old_key": "orig_name", "new_key": "renamed_key"})");
    INFO("Error: " << single_res.error_message);
    REQUIRE(single_res.success);
    REQUIRE(recorder.size() == 1U);
    REQUIRE(undo_stack.size() == 1U);
    CHECK(undo_stack[0]->commandName() == "RenameData");
    CHECK(dm->getData<DigitalIntervalSeries>("renamed_key") != nullptr);

    // dispatchSequence with mixed non-undoable (AddInterval) and undoable (RenameData)
    CommandSequenceDescriptor seq;
    seq.commands.push_back(CommandDescriptor{
            .command_name = "AddInterval",
            .parameters = rfl::json::read<rfl::Generic>(
                                  R"({"interval_key": "renamed_key", "start_frame": 1, "end_frame": 4, "create_if_missing": false})")
                                  .value(),
    });
    seq.commands.push_back(CommandDescriptor{
            .command_name = "RenameData",
            .parameters = rfl::json::read<rfl::Generic>(
                                  R"({"old_key": "renamed_key", "new_key": "final_key"})")
                                  .value(),
    });

    auto const seq_res = dispatcher.dispatchSequence(seq);
    INFO("Error: " << seq_res.result.error_message);
    REQUIRE(seq_res.result.success);
    REQUIRE(undo_stack.size() == 2U);
    CHECK(undo_stack[1]->commandName() == "RenameData");
    // Only non-undoable AddInterval remains in executed_commands
    REQUIRE(seq_res.executed_commands.size() == 1U);
    CHECK(seq_res.executed_commands[0]->commandName() == "AddInterval");

    // Failed dispatch must NOT push to UndoableCommandSink
    auto const fail_res = dispatcher.dispatchSingle(
            "RenameData",
            R"({"old_key": "does_not_exist", "new_key": "nope"})");
    REQUIRE_FALSE(fail_res.success);
    REQUIRE(undo_stack.size() == 2U);

    // Verify captured undo handles actually revert DataManager state via undoCommand()
    auto ctx = dispatcher.makeContext();
    REQUIRE(undoCommand(*undo_stack[1], ctx).success);
    CHECK(dm->getData<DigitalIntervalSeries>("renamed_key") != nullptr);
    REQUIRE(undoCommand(*undo_stack[0], ctx).success);
    CHECK(dm->getData<DigitalIntervalSeries>("orig_name") != nullptr);
}

TEST_CASE("CommandDispatcher::dispatchSequence supports SequenceUndoPolicy AtomicComposite and Suppress",
          "[commands][dispatcher][undo][policy]") {
    SECTION("AtomicComposite bundles chained renames into one LIFO undoable/redoable command") {
        auto dm = std::make_shared<DataManager>();
        dm->setData<DigitalIntervalSeries>("step0", TimeKey("time"));

        CommandDispatcher dispatcher(dm);
        std::vector<std::unique_ptr<ICommand>> undo_stack;
        dispatcher.setUndoableCommandSink([&undo_stack](std::unique_ptr<ICommand> cmd) {
            undo_stack.push_back(std::move(cmd));
        });

        CommandSequenceDescriptor seq;
        seq.name = "ChainedRenames";
        seq.commands = {
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "step0", "new_key": "step1"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "AddInterval",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"interval_key": "step1", "start_frame": 1, "end_frame": 3, "create_if_missing": false})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "step1", "new_key": "step2"})")
                                              .value()}};

        auto seq_res = dispatcher.dispatchSequence(
                seq, /*stop_on_error=*/true, {}, SequenceUndoPolicy::AtomicComposite);
        REQUIRE(seq_res.result.success);
        REQUIRE(undo_stack.size() == 1U);
        CHECK(undo_stack[0]->commandName() == "CompositeUndoCommand");
        CHECK(undo_stack[0]->isUndoable());
        CHECK(undo_stack[0]->isMutating());
        // Non-undoable AddInterval remains in executed_commands
        REQUIRE(seq_res.executed_commands.size() == 1U);
        CHECK(seq_res.executed_commands[0]->commandName() == "AddInterval");

        auto const composite_json = nlohmann::json::parse(undo_stack[0]->toJson(), nullptr, false);
        REQUIRE_FALSE(composite_json.is_discarded());
        CHECK(composite_json["name"] == "ChainedRenames");
        REQUIRE(composite_json["commands"].size() == 2U);

        // LIFO undo must reverse step2 -> step1 -> step0 in one atomic call
        auto ctx = dispatcher.makeContext();
        REQUIRE(undoCommand(*undo_stack[0], ctx).success);
        CHECK(dm->getData<DigitalIntervalSeries>("step0") != nullptr);
        CHECK(dm->getData<DigitalIntervalSeries>("step1") == nullptr);
        CHECK(dm->getData<DigitalIntervalSeries>("step2") == nullptr);

        // Forward redo via execute() replays step0 -> step1 -> step2
        REQUIRE(undo_stack[0]->execute(ctx).success);
        CHECK(dm->getData<DigitalIntervalSeries>("step2") != nullptr);
        CHECK(dm->getData<DigitalIntervalSeries>("step0") == nullptr);
    }

    SECTION("AtomicComposite forwards succeeded commands even on partial failure under stop_on_error=false") {
        auto dm = std::make_shared<DataManager>();
        dm->setData<DigitalIntervalSeries>("x", TimeKey("time"));

        CommandDispatcher dispatcher(dm);
        std::vector<std::unique_ptr<ICommand>> undo_stack;
        dispatcher.setUndoableCommandSink([&undo_stack](std::unique_ptr<ICommand> cmd) {
            undo_stack.push_back(std::move(cmd));
        });

        CommandSequenceDescriptor seq;
        seq.commands = {
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "x", "new_key": "x1"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "missing_key", "new_key": "bad"})")
                                              .value()},
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "x1", "new_key": "x2"})")
                                              .value()}};

        auto seq_res = dispatcher.dispatchSequence(
                seq, /*stop_on_error=*/false, {}, SequenceUndoPolicy::AtomicComposite);
        REQUIRE_FALSE(seq_res.result.success);
        CHECK(seq_res.failed_index == 1);
        CHECK(dm->getData<DigitalIntervalSeries>("x2") != nullptr);

        REQUIRE(undo_stack.size() == 1U);
        auto ctx = dispatcher.makeContext();
        REQUIRE(undoCommand(*undo_stack[0], ctx).success);
        CHECK(dm->getData<DigitalIntervalSeries>("x") != nullptr);
        CHECK(dm->getData<DigitalIntervalSeries>("x2") == nullptr);
    }

    SECTION("Suppress never invokes UndoableCommandSink") {
        auto dm = std::make_shared<DataManager>();
        dm->setData<DigitalIntervalSeries>("s0", TimeKey("time"));

        CommandDispatcher dispatcher(dm);
        std::vector<std::unique_ptr<ICommand>> undo_stack;
        dispatcher.setUndoableCommandSink([&undo_stack](std::unique_ptr<ICommand> cmd) {
            undo_stack.push_back(std::move(cmd));
        });

        CommandSequenceDescriptor seq;
        seq.commands = {
                CommandDescriptor{
                        .command_name = "RenameData",
                        .parameters = rfl::json::read<rfl::Generic>(
                                              R"({"old_key": "s0", "new_key": "s1"})")
                                              .value()}};

        auto seq_res = dispatcher.dispatchSequence(
                seq, /*stop_on_error=*/true, {}, SequenceUndoPolicy::Suppress);
        REQUIRE(seq_res.result.success);
        CHECK(dm->getData<DigitalIntervalSeries>("s1") != nullptr);
        CHECK(undo_stack.empty());
        CHECK(seq_res.executed_commands.size() == 1U);
    }
}
