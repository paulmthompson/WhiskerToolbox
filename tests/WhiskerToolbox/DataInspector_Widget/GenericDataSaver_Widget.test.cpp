/**
 * @file GenericDataSaver_Widget.test.cpp
 * @brief Unit and integration tests for GenericDataSaver_Widget and TensorInspector export routing.
 */

#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Common/Collapsible_Widget/Section.hpp"
#include "DataInspector_Widget/AnalogTimeSeries/AnalogTimeSeriesInspector.hpp"
#include "DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.hpp"
#include "DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.hpp"
#include "DataInspector_Widget/LineData/LineInspector.hpp"
#include "DataInspector_Widget/MaskData/MaskInspector.hpp"
#include "DataInspector_Widget/PointData/PointInspector.hpp"
#include "DataInspector_Widget/TensorData/TensorInspector.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QApplication>
#include <QSignalSpy>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace {

void ensureQtApp() {
    if (QApplication::instance() == nullptr) {
        static int argc = 1;
        static char const * argv[] = {"GenericDataSaver_Widget_test"};
        new QApplication(argc, const_cast<char **>(argv));
    }
}

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_generic_saver_" + suffix)) {
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

}// namespace

TEST_CASE("GenericDataSaver_Widget populates all 7 data types from LoaderRegistry",
          "[DataExport_Widget][GenericDataSaver_Widget]") {
    ensureQtApp();
    registerAllLoaders();
    auto dm = std::make_shared<DataManager>();

    constexpr std::array<DM_DataType, 7> kTypes = {
            DM_DataType::Analog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::Points,
            DM_DataType::Tensor,
    };

    for (auto const type: kTypes) {
        GenericDataSaver_Widget widget(type, dm);
        auto const expected = LoaderRegistry::getInstance().getSupportedSaveFormats(type);
        REQUIRE_FALSE(expected.empty());
        CHECK(widget.formatCount() == static_cast<int>(expected.size()));
        CHECK(widget.autoParamWidget() != nullptr);
    }
}

TEST_CASE("GenericDataSaver_Widget uses SavePathResolver provenance, backup, and CommandRecorder",
          "[DataExport_Widget][GenericDataSaver_Widget][commands]") {
    ensureQtApp();
    registerAllLoaders();
    TempDirGuard const temp("provenance");

    auto const origin_file = temp.dir / "origin_points.csv";
    {
        std::ofstream out(origin_file);
        out << "0,1.0,2.0\n";
    }

    auto dm = std::make_shared<DataManager>();
    auto points_builder = PointData::builder();
    points_builder.append(TimeFrameIndex(0), Point2D<float>{10.0f, 20.0f});
    auto points = std::move(points_builder).build();
    dm->setData<PointData>("pts", points, TimeKey("time"));

    EntityId const pts_cid = dm->resolveDataKey("pts");
    REQUIRE(pts_cid.isValid());
    dm->getEntityRegistry()->setFileOrigin(
            pts_cid,
            Neuralyzer::Entity::Lineage::FileOriginRecord{
                    .filepath = origin_file.string(),
                    .format = "csv",
                    .data_type = "PointData",
                    .load_params_json = R"({"format": "csv"})"});

    commands::CommandRecorder recorder;
    commands::CommandDispatcher dispatcher(dm);
    dispatcher.addObserver(&recorder);
    GenericDataSaver_Widget widget(DM_DataType::Points, dm, &dispatcher);
    REQUIRE(widget.selectFormat(QStringLiteral("csv")));
    widget.setActiveKey("pts");

    CHECK(widget.path() == QString::fromStdString(origin_file.string()));
    CHECK(widget.backupExisting());

    // Overwrite disabled should refuse to overwrite existing file
    widget.setOverwriteExisting(false);
    CHECK_FALSE(widget.executeSave());
    CHECK(recorder.empty());

    // Re-enable overwrite and execute save with backup
    widget.setOverwriteExisting(true);
    QSignalSpy spy(&widget, &GenericDataSaver_Widget::saveCompleted);
    REQUIRE(widget.executeSave());

    REQUIRE(spy.count() == 1);
    CHECK(spy.at(0).at(0).toString() == QString::fromStdString(origin_file.string()));
    CHECK(spy.at(0).at(2).toString() == QStringLiteral("csv"));

    // Verify backup file was created alongside overwritten file
    auto const backup_file = std::filesystem::path(origin_file.string() + ".bak");
    CHECK(std::filesystem::exists(backup_file));

    REQUIRE(recorder.size() == 1);
    CHECK(recorder.trace().at(0).command_name == "SaveData");
}

TEST_CASE("TensorInspector saves TensorData via GenericDataSaver_Widget and records SaveData",
          "[TensorInspector][GenericDataSaver_Widget][commands]") {
    ensureQtApp();
    registerAllLoaders();
    TempDirGuard const temp("tensor_save");

    auto dm = std::make_shared<DataManager>();
    dm->setOutputPath(temp.dir.string());

    std::vector<float> flat_data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(flat_data, 2, 2, {"c0", "c1"}));
    dm->setData<TensorData>("my_tensor", tensor, TimeKey("time"));

    commands::CommandRecorder recorder;
    commands::CommandDispatcher dispatcher(dm);
    dispatcher.addObserver(&recorder);
    TensorInspector inspector(dm, nullptr, nullptr);
    inspector.setCommandDispatcher(&dispatcher);
    inspector.setActiveKey("my_tensor");

    auto * saver = inspector.findChild<GenericDataSaver_Widget *>();
    REQUIRE(saver != nullptr);
    REQUIRE(saver->selectFormat(QStringLiteral("csv")));
    saver->setPath(QStringLiteral("exported_tensor.csv"));

    REQUIRE(saver->executeSave());

    auto const out_path = temp.dir / "exported_tensor.csv";
    REQUIRE(std::filesystem::exists(out_path));
    REQUIRE(recorder.size() == 1);
    CHECK(recorder.trace().at(0).command_name == "SaveData");
}

TEST_CASE("All 7 inspectors parent GenericDataSaver_Widget inside Section contentArea cleanly",
          "[DataInspector_Widget][GenericDataSaver_Widget][layout]") {
    ensureQtApp();
    registerAllLoaders();
    auto dm = std::make_shared<DataManager>();

    auto verifyInspector = [&](BaseInspector & inspector, char const * name) {
        INFO("Inspector: " << name);
        inspector.resize(400, 600);
        inspector.show();

        auto * saver = inspector.findChild<GenericDataSaver_Widget *>();
        REQUIRE(saver != nullptr);
        // Must NOT be parented directly to the inspector (which would cause overlapping)
        CHECK(saver->parentWidget() != &inspector);

        // Must live inside a Section's content layout, and expand to non-trivial height
        Section * section = nullptr;
        for (QWidget * p = saver->parentWidget(); p != nullptr; p = p->parentWidget()) {
            if (auto * s = dynamic_cast<Section *>(p)) {
                section = s;
                break;
            }
        }
        REQUIRE(section != nullptr);
        section->toggle(true);
        QApplication::processEvents();

        CHECK(saver->sizeHint().height() > 50);
        CHECK(saver->sizeHint().width() > 50);
        // Animation completes asynchronously; verify the Section has non-collapsed geometry/target
        CHECK(section->sizeHint().height() > 0);
        CHECK(saver->isVisible());
    };

    AnalogTimeSeriesInspector analog(dm);
    verifyInspector(analog, "AnalogTimeSeriesInspector");

    DigitalEventSeriesInspector events(dm);
    verifyInspector(events, "DigitalEventSeriesInspector");

    DigitalIntervalSeriesInspector intervals(dm);
    verifyInspector(intervals, "DigitalIntervalSeriesInspector");

    PointInspector points(dm);
    verifyInspector(points, "PointInspector");

    LineInspector lines(dm);
    verifyInspector(lines, "LineInspector");

    MaskInspector masks(dm);
    verifyInspector(masks, "MaskInspector");

    TensorInspector tensors(dm);
    verifyInspector(tensors, "TensorInspector");
}

TEST_CASE("GenericDataSaver_Widget backs up existing CSV on overwrite even without FileOrigin",
          "[DataExport_Widget][GenericDataSaver_Widget][backup]") {
    ensureQtApp();
    registerAllLoaders();
    TempDirGuard const temp("interval_backup");

    auto readFileText = [](std::filesystem::path const & p) {
        std::ifstream in(p);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };

    auto dm = std::make_shared<DataManager>();
    dm->setOutputPath(temp.dir.string());

    std::vector<int> times(100);
    std::ranges::iota(times, 0);
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), /*overwrite=*/true);

    // Newly created interval series (no FileOriginRecord)
    auto intervals = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
    dm->setData<DigitalIntervalSeries>("my_intervals", intervals, TimeKey("time"));

    GenericDataSaver_Widget saver(DM_DataType::DigitalInterval, dm);
    REQUIRE(saver.selectFormat(QStringLiteral("csv")));
    saver.setActiveKey("my_intervals");
    saver.setPath(QStringLiteral("intervals.csv"));

    // Backup before overwrite defaults to enabled for single-file formats
    CHECK(saver.backupExisting());

    auto const csv_path = temp.dir / "intervals.csv";
    auto const bak_path = temp.dir / "intervals.csv.bak";

    // First save to a new file: creates CSV, no .bak needed since target did not exist
    REQUIRE(saver.executeSave());
    REQUIRE(std::filesystem::exists(csv_path));
    CHECK_FALSE(std::filesystem::exists(bak_path));
    std::string const first_contents = readFileText(csv_path);
    REQUIRE_FALSE(first_contents.empty());

    // Edit and save again to the same existing file: creates .bak with first-save contents
    intervals->addEvent(ClockTicks(30), ClockTicks(40));
    REQUIRE(saver.executeSave());
    REQUIRE(std::filesystem::exists(bak_path));
    CHECK(readFileText(bak_path) == first_contents);
    std::string const second_contents = readFileText(csv_path);
    CHECK(second_contents != first_contents);

    // Edit and save a third time: refreshes .bak with second-save contents
    intervals->addEvent(ClockTicks(50), ClockTicks(60));
    REQUIRE(saver.executeSave());
    CHECK(readFileText(bak_path) == second_contents);
    std::string const third_contents = readFileText(csv_path);
    CHECK(third_contents != second_contents);

    // Explicit opt-out is respected: .bak stays unchanged
    saver.setBackupExisting(false);
    intervals->addEvent(ClockTicks(70), ClockTicks(80));
    REQUIRE(saver.executeSave());
    CHECK(readFileText(bak_path) == second_contents);
}
