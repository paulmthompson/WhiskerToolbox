/**
 * @file CommandLogWidget.test.cpp
 * @brief Unit tests for reactive CommandLogWidget push notifications and observer teardown.
 */

#include "CommandLog_Widget/UI/CommandLogWidget.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include <QApplication>
#include <QLabel>
#include <QListWidget>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <rfl/json.hpp>

#include <memory>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"CommandLogWidget_test"};
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_qt_guard;

}// namespace

TEST_CASE("CommandLogWidget uses zero QTimer instances", "[CommandLog_Widget]") {
    commands::CommandRecorder recorder;
    CommandLogWidget widget(&recorder);

    auto const timers = widget.findChildren<QTimer *>();
    REQUIRE(timers.isEmpty());
}

TEST_CASE("CommandLogWidget updates synchronously on record, executeSequence, and clear",
          "[CommandLog_Widget]") {
    commands::register_core_commands();

    auto dm = std::make_shared<DataManager>();
    dm->setData<DigitalIntervalSeries>("intervals", TimeKey("time"));

    commands::CommandRecorder recorder;
    CommandLogWidget widget(&recorder, dm);

    auto * list = widget.findChild<QListWidget *>();
    REQUIRE(list != nullptr);
    REQUIRE(list->count() == 0);

    // Direct record() updates synchronously without event loop polling
    commands::CommandDescriptor manual;
    manual.command_name = "ManualStep";
    manual.description = "Initial step";
    recorder.record(manual);

    REQUIRE(list->count() == 1);
    REQUIRE(list->item(0)->text().contains(QStringLiteral("ManualStep")));
    REQUIRE(list->item(0)->text().contains(QStringLiteral("Initial step")));

    // executeSequence via ctx.observer updates synchronously
    commands::CommandSequenceDescriptor seq;
    commands::CommandDescriptor add_cmd;
    add_cmd.command_name = "AddInterval";
    add_cmd.description = "Tracked bout";
    add_cmd.parameters = rfl::json::read<rfl::Generic>(R"({
        "interval_key": "intervals",
        "start_frame": 10,
        "end_frame": 20,
        "create_if_missing": false
    })")
                                 .value();
    seq.commands.push_back(add_cmd);

    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = &recorder;
    auto const res = commands::executeSequence(seq, ctx);
    REQUIRE(res.result.success);

    REQUIRE(list->count() == 2);
    REQUIRE(list->item(1)->text().contains(QStringLiteral("AddInterval")));
    REQUIRE(list->item(1)->text().contains(QStringLiteral("Tracked bout")));

    // External recorder.clear() clears the list synchronously
    recorder.clear();
    REQUIRE(list->count() == 0);

    // Subsequent recording works cleanly after clear
    recorder.record(manual);
    REQUIRE(list->count() == 1);
}

TEST_CASE("CommandLogWidget populates pre-existing trace entries on construction",
          "[CommandLog_Widget]") {
    commands::CommandRecorder recorder;
    commands::CommandDescriptor desc;
    desc.command_name = "PreExistingCommand";
    recorder.record(desc);

    CommandLogWidget widget(&recorder);
    auto * list = widget.findChild<QListWidget *>();
    REQUIRE(list != nullptr);
    REQUIRE(list->count() == 1);
    REQUIRE(list->item(0)->text().contains(QStringLiteral("PreExistingCommand")));
}

TEST_CASE("CommandLogWidget unregisters observer cleanly on destruction",
          "[CommandLog_Widget]") {
    commands::CommandRecorder recorder;
    {
        CommandLogWidget widget(&recorder);
        commands::CommandDescriptor desc;
        desc.command_name = "BeforeDestroy";
        recorder.record(desc);
        auto * list = widget.findChild<QListWidget *>();
        REQUIRE(list != nullptr);
        REQUIRE(list->count() == 1);
    }

    // Mutating recorder after widget destruction must not invoke a dangling callback
    commands::CommandDescriptor after;
    after.command_name = "AfterDestroy";
    recorder.record(after);
    recorder.clear();
    REQUIRE(recorder.empty());
}

TEST_CASE("CommandLogWidget handles null recorder safely", "[CommandLog_Widget]") {
    CommandLogWidget widget(nullptr);
    widget.refresh();
    auto * list = widget.findChild<QListWidget *>();
    REQUIRE(list != nullptr);
    REQUIRE(list->count() == 0);
}
