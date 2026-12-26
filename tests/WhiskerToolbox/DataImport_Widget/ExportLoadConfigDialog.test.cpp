/**
 * @file ExportLoadConfigDialog.test.cpp
 * @brief End-to-end GUI import -> ExportLoadConfigDialog -> Relative & Template JSON replay
 *        (GUI executeSequence + headless JsonPipelineRunner) and LayoutSanityChecker tests.
 */

#include "DataImport_Widget/ExportLoadConfigDialog.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/IO/LoadConfigBuilder.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "DataImport_Widget/GenericDataImport_Widget.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "LayoutTesting/LayoutSanityChecker.hpp"
#include "Points/Point_Data.hpp"
#include "Scaling_Widget/Scaling_Widget.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QSpinBox>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"ExportLoadConfigDialog_test"};
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_qt_guard;

struct TempSessionDir {
    std::filesystem::path dir;
    explicit TempSessionDir(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_export_cfg_dlg_" + suffix)) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
    }
    ~TempSessionDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void verifyReplayedDataManager(DataManager & dm) {
    // 1. TimeFrame
    auto tf = dm.getTime(TimeKey("master_clock"));
    REQUIRE(tf != nullptr);
    CHECK(tf->getTotalFrameCount() == 8);

    // 2. Rescaled PointData bound to master_clock
    auto pts = dm.getData<PointData>("whisker_pts");
    REQUIRE(pts != nullptr);
    CHECK(dm.getTimeKey("whisker_pts") == TimeKey("master_clock"));
    CHECK(pts->getImageSize().width == 200);
    CHECK(pts->getImageSize().height == 400);

    auto const p0 = pts->getAtTime(tf->getTimeAtIndex(TimeFrameIndex(0)));
    REQUIRE(p0.size() == 1);
    CHECK(p0[0].x == Catch::Approx(20.0f));
    CHECK(p0[0].y == Catch::Approx(80.0f));

    // 3. Deleted throwaway key must not reappear
    CHECK_FALSE(dm.getDataVariant("throwaway_pts").has_value());

    // 4. Batch-loaded 2-channel binary AnalogTimeSeries (tensor + 2 channels)
    auto tensor = dm.getData<TensorData>("ephys_tensor");
    auto ch0 = dm.getData<AnalogTimeSeries>("ephys_0");
    auto ch1 = dm.getData<AnalogTimeSeries>("ephys_1");
    REQUIRE(tensor != nullptr);
    REQUIRE(ch0 != nullptr);
    REQUIRE(ch1 != nullptr);
    CHECK(dm.getTimeKey("ephys_0") == TimeKey("master_clock"));
    CHECK(dm.getTimeKey("ephys_1") == TimeKey("master_clock"));
    REQUIRE(ch0->getNumSamples() == 8);
    REQUIRE(ch1->getNumSamples() == 8);
}

void replayAndVerify(std::filesystem::path const & json_file) {
    // Path A: GUI replay (resolveSequenceRelativePaths + executeSequence)
    {
        std::ifstream ifs(json_file);
        REQUIRE(ifs.is_open());
        std::stringstream buf;
        buf << ifs.rdbuf();

        auto parsed = rfl::json::read<commands::CommandSequenceDescriptor>(buf.str());
        REQUIRE(parsed);

        auto const resolved = commands::resolveSequenceRelativePaths(
                parsed.value(), json_file.parent_path());

        auto gui_dm = std::make_shared<DataManager>();
        commands::CommandContext ctx;
        ctx.data_manager = gui_dm;
        auto const res = commands::executeSequence(resolved, ctx, /*stop_on_error=*/true);
        INFO("GUI replay error: " << res.result.error_message);
        REQUIRE(res.result.success);
        verifyReplayedDataManager(*gui_dm);
    }

    // Path B: Headless CLI JsonPipelineRunner replay
    {
        auto cli_dm = std::make_shared<DataManager>();
        auto const cli_res = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
                *cli_dm, json_file.string());
        INFO("CLI replay error: " << cli_res.m_error_message);
        REQUIRE(cli_res.m_success);
        verifyReplayedDataManager(*cli_dm);
    }
}

}// namespace

TEST_CASE("ExportLoadConfigDialog end-to-end GUI session export and replay",
          "[DataImport_Widget][ExportLoadConfigDialog][integration]") {
    registerInternalLoaders();
    commands::register_core_commands();

    TempSessionDir const temp("e2e");
    auto const data_dir = temp.dir / "recording_01";
    std::filesystem::create_directories(data_dir);

    // Create sample session files on disk
    auto const clock_file = data_dir / "clock.bin";
    {
        std::array<uint16_t, 8> const samples = {0, 1, 2, 3, 4, 5, 6, 7};
        std::ofstream f(clock_file, std::ios::binary);
        f.write(reinterpret_cast<char const *>(samples.data()),
                static_cast<std::streamsize>(samples.size() * sizeof(uint16_t)));
    }

    auto const points_file = data_dir / "points.csv";
    {
        std::ofstream f(points_file);
        f << "0,10.0,20.0\n";
        f << "2,30.0,40.0\n";
    }

    auto const throwaway_file = data_dir / "throwaway.csv";
    {
        std::ofstream f(throwaway_file);
        f << "0,1.0,2.0\n";
    }

    auto const analog_file = data_dir / "ephys.bin";
    {
        std::vector<int16_t> interleaved;
        interleaved.reserve(16);
        for (int i = 1; i <= 8; ++i) {
            interleaved.push_back(static_cast<int16_t>(i * 10));
            interleaved.push_back(static_cast<int16_t>(i * 100));
        }
        std::ofstream f(analog_file, std::ios::binary);
        f.write(reinterpret_cast<char const *>(interleaved.data()),
                static_cast<std::streamsize>(interleaved.size() * sizeof(int16_t)));
    }

    // --- Interactive GUI session ---
    auto dm = std::make_shared<DataManager>();
    commands::CommandRecorder recorder;
    commands::CommandDispatcher dispatcher(dm);
    dispatcher.addObserver(&recorder);

    // 1. Load TimeFrame
    {
        GenericDataImport_Widget tf_import(
                DM_DataType::Time, QStringLiteral("TimeFrame"), dm, &dispatcher);
        REQUIRE(tf_import.selectFormat(QStringLiteral("uint16_length")));
        tf_import.setFilePath(QString::fromStdString(clock_file.string()));
        tf_import.setDataKey(QStringLiteral("master_clock"));
        REQUIRE(tf_import.executeImport());
    }

    // 2. Load scaled PointData
    {
        GenericDataImport_Widget pt_import(
                DM_DataType::Points, QStringLiteral("PointData"), dm, &dispatcher);
        REQUIRE(pt_import.selectFormat(QStringLiteral("csv")));
        REQUIRE(pt_import.setTimeKey(QStringLiteral("master_clock")));
        pt_import.setFilePath(QString::fromStdString(points_file.string()));
        pt_import.setDataKey(QStringLiteral("whisker_pts"));
        REQUIRE(pt_import.autoParamWidget()->fromJson(R"({"delimiter": ","})"));

        auto * scaling = pt_import.scalingWidget();
        REQUIRE(scaling != nullptr);
        auto * enable_cb = scaling->findChild<QCheckBox *>(QStringLiteral("enable_image_scaling"));
        auto * orig_w = scaling->findChild<QSpinBox *>(QStringLiteral("original_width_spin"));
        auto * orig_h = scaling->findChild<QSpinBox *>(QStringLiteral("original_height_spin"));
        auto * scaled_w = scaling->findChild<QSpinBox *>(QStringLiteral("scaled_width_spin"));
        auto * scaled_h = scaling->findChild<QSpinBox *>(QStringLiteral("scaled_height_spin"));
        REQUIRE(enable_cb != nullptr);
        REQUIRE(orig_w != nullptr);
        REQUIRE(orig_h != nullptr);
        REQUIRE(scaled_w != nullptr);
        REQUIRE(scaled_h != nullptr);

        orig_w->setValue(100);
        orig_h->setValue(100);
        enable_cb->click();
        scaled_w->setValue(200);
        scaled_h->setValue(400);
        REQUIRE(pt_import.executeImport());
    }

    // 3. Load throwaway PointData and delete it from DataManager
    {
        GenericDataImport_Widget pt_import(
                DM_DataType::Points, QStringLiteral("PointData"), dm, &dispatcher);
        REQUIRE(pt_import.selectFormat(QStringLiteral("csv")));
        pt_import.setFilePath(QString::fromStdString(throwaway_file.string()));
        pt_import.setDataKey(QStringLiteral("throwaway_pts"));
        REQUIRE(pt_import.autoParamWidget()->fromJson(R"({"delimiter": ","})"));
        REQUIRE(pt_import.executeImport());
        REQUIRE(dm->deleteData("throwaway_pts"));
    }

    // 4. Batch-load 2-channel binary AnalogTimeSeries
    {
        GenericDataImport_Widget analog_import(
                DM_DataType::Analog, QStringLiteral("AnalogTimeSeries"), dm, &dispatcher);
        REQUIRE(analog_import.selectFormat(QStringLiteral("binary")));
        REQUIRE(analog_import.setTimeKey(QStringLiteral("master_clock")));
        analog_import.setFilePath(QString::fromStdString(analog_file.string()));
        analog_import.setDataKey(QStringLiteral("ephys"));
        REQUIRE(analog_import.autoParamWidget()->fromJson(
                R"({"num_channels": 2, "binary_data_type": "int16", "header_size": 0, "use_tensor_backed": true})"));
        REQUIRE(analog_import.executeImport());
    }

    // 5. Also run a SaveData command to verify the exporter ignores non-load commands
    {
        GenericDataSaver_Widget saver(DM_DataType::Points, dm, &dispatcher);
        REQUIRE(saver.selectFormat(QStringLiteral("csv")));
        saver.setActiveKey("whisker_pts");
        saver.setPath(QString::fromStdString((data_dir / "scratch_save.csv").string()));
        REQUIRE(saver.executeSave());
    }

    // --- ExportLoadConfigDialog verification ---
    ExportLoadConfigDialog dialog(&recorder, dm.get());
    REQUIRE(dialog.itemCount() == 3);
    CHECK(dialog.selectedItemCount() == 3);
    CHECK(dialog.outputFilePath().endsWith(QStringLiteral("session_load.json")));

    // Toggle selection updates count and live JSON preview
    dialog.setItemSelected(2, false);
    CHECK(dialog.selectedItemCount() == 2);
    CHECK(dialog.previewJson().indexOf(QStringLiteral("ephys")) == -1);
    dialog.setItemSelected(2, true);
    CHECK(dialog.selectedItemCount() == 3);
    CHECK(dialog.previewJson().indexOf(QStringLiteral("ephys")) != -1);

    // Non-load commands and deleted keys are excluded
    CHECK(dialog.previewJson().indexOf(QStringLiteral("SaveData")) == -1);
    CHECK(dialog.previewJson().indexOf(QStringLiteral("throwaway_pts")) == -1);

    SECTION("Export with RelativeToOutputFile and replay via GUI & CLI") {
        auto const out_json = data_dir / "session_relative.json";
        dialog.setSequenceName(QStringLiteral("Relative Session"));
        dialog.setPathMode(commands::LoadConfigPathMode::RelativeToOutputFile);
        dialog.setOutputFilePath(QString::fromStdString(out_json.string()));

        QString err;
        REQUIRE(dialog.saveToFile(QString::fromStdString(out_json.string()), &err));
        REQUIRE(err.isEmpty());

        auto const j = nlohmann::json::parse(dialog.previewJson().toStdString());
        CHECK(j["name"] == "Relative Session");
        REQUIRE(j["commands"].size() == 4);// TimeFrame + PointData + ChangeImageSize + Analog batch
        CHECK(j["commands"][0]["parameters"]["filepath"] == "clock.bin");
        CHECK(j["commands"][1]["parameters"]["filepath"] == "points.csv");
        CHECK(j["commands"][2]["command_name"] == "ChangeImageSize");
        CHECK(j["commands"][3]["parameters"]["filepath"] == "ephys.bin");

        replayAndVerify(out_json);
    }

    SECTION("Export with ParameterizeCommonRoot (${session_dir}) and replay via GUI & CLI") {
        auto const template_dir = temp.dir / "templates";
        auto const out_json = template_dir / "session_template.json";

        dialog.setSequenceName(QStringLiteral("Template Session"));
        dialog.setPathMode(commands::LoadConfigPathMode::ParameterizeCommonRoot);
        dialog.setRootVariableName(QStringLiteral("session_dir"));
        dialog.setOutputFilePath(QString::fromStdString(out_json.string()));

        QString err;
        REQUIRE(dialog.saveToFile(QString::fromStdString(out_json.string()), &err));
        REQUIRE(err.isEmpty());

        auto const j = nlohmann::json::parse(dialog.previewJson().toStdString());
        REQUIRE(j.contains("variables"));
        CHECK(j["variables"]["session_dir"] == data_dir.generic_string());
        CHECK(j["commands"][0]["parameters"]["filepath"] == "${session_dir}/clock.bin");
        CHECK(j["commands"][1]["parameters"]["filepath"] == "${session_dir}/points.csv");
        CHECK(j["commands"][3]["parameters"]["filepath"] == "${session_dir}/ephys.bin");

        replayAndVerify(out_json);
    }

    SECTION("LayoutSanityChecker reports zero critical/warning violations in both path modes") {
        auto significantViolations = [](QWidget * root) {
            auto all = LayoutSanityChecker::getViolations(root);
            std::erase_if(all, [](LayoutViolation const & v) {
                // Skip Info-level anomalies and Qt's QHeaderView (inherits QAbstractScrollArea's
                // 68x68 minimumSizeHint even though horizontal table headers are ~18-26px tall).
                return v.severity == LayoutViolation::Severity::Info ||
                       v.className == QStringLiteral("QHeaderView");
            });
            return all;
        };

        dialog.show();
        QApplication::processEvents();

        auto const rel_violations = significantViolations(&dialog);
        for (auto const & v: rel_violations) {
            UNSCOPED_INFO("Relative mode violation: " << v.widgetPath.toStdString()
                                                      << " - " << v.description.toStdString()
                                                      << " (actual: " << v.actual.width() << "x" << v.actual.height()
                                                      << ", expected: " << v.expected.width() << "x" << v.expected.height() << ")");
        }
        CHECK(rel_violations.empty());

        dialog.setPathMode(commands::LoadConfigPathMode::ParameterizeCommonRoot);
        QApplication::processEvents();

        auto const tmpl_violations = significantViolations(&dialog);
        for (auto const & v: tmpl_violations) {
            UNSCOPED_INFO("Template mode violation: " << v.widgetPath.toStdString()
                                                      << " - " << v.description.toStdString()
                                                      << " (actual: " << v.actual.width() << "x" << v.actual.height()
                                                      << ", expected: " << v.expected.width() << "x" << v.expected.height() << ")");
        }
        CHECK(tmpl_violations.empty());
    }
}

TEST_CASE("ExportLoadConfigDialog handles empty session gracefully",
          "[DataImport_Widget][ExportLoadConfigDialog]") {
    commands::CommandRecorder const empty_recorder;
    ExportLoadConfigDialog dialog(&empty_recorder, nullptr);

    CHECK(dialog.itemCount() == 0);
    CHECK(dialog.selectedItemCount() == 0);

    QString err;
    CHECK_FALSE(dialog.saveToFile(QStringLiteral("/tmp/should_not_exist.json"), &err));
    CHECK_FALSE(err.isEmpty());
}
