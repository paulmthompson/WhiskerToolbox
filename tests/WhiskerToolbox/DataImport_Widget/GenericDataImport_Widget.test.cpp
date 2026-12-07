/**
 * @file GenericDataImport_Widget.test.cpp
 * @brief Unit and integration tests for GenericDataImport_Widget and DataImport_Widget routing.
 */

#include "DataImport_Widget/GenericDataImport_Widget.hpp"
#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "DataImport_Widget/DataImportWidgetState.hpp"
#include "DataImport_Widget/DataImport_Widget.hpp"
#include "DataManager/DataManager.hpp"
#include "EditorState/SelectionContext.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "ImportPreview/IImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "Scaling_Widget/Scaling_Widget.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QSignalSpy>
#include <QSpinBox>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"GenericDataImport_Widget_test"};
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_qt_guard;

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_generic_import_" + suffix)) {
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

}// namespace

TEST_CASE("GenericDataImport_Widget populates all 8 standard data types from LoaderRegistry",
          "[DataImport_Widget][GenericDataImport_Widget]") {
    registerAllLoaders();
    auto dm = std::make_shared<DataManager>();

    struct TypeSpec {
        DM_DataType dm_type;
        char const * name;
        bool expect_spatial;
        bool expect_time_selector;
    };

    constexpr std::array<TypeSpec, 8> kSpecs = {{
            {.dm_type = DM_DataType::Time, .name = "TimeFrame", .expect_spatial = false, .expect_time_selector = false},
            {.dm_type = DM_DataType::Analog, .name = "AnalogTimeSeries", .expect_spatial = false, .expect_time_selector = true},
            {.dm_type = DM_DataType::DigitalEvent, .name = "DigitalEventSeries", .expect_spatial = false, .expect_time_selector = true},
            {.dm_type = DM_DataType::DigitalInterval, .name = "DigitalIntervalSeries", .expect_spatial = false, .expect_time_selector = true},
            {.dm_type = DM_DataType::Line, .name = "LineData", .expect_spatial = true, .expect_time_selector = true},
            {.dm_type = DM_DataType::Mask, .name = "MaskData", .expect_spatial = true, .expect_time_selector = true},
            {.dm_type = DM_DataType::Points, .name = "PointData", .expect_spatial = true, .expect_time_selector = true},
            {.dm_type = DM_DataType::Tensor, .name = "TensorData", .expect_spatial = false, .expect_time_selector = true},
    }};

    for (auto const & spec: kSpecs) {
        INFO("Data type: " << spec.name);
        GenericDataImport_Widget widget(spec.dm_type, QString::fromLatin1(spec.name), dm);

        auto const expected_formats =
                LoaderRegistry::getInstance().getSupportedLoadFormats(spec.dm_type);
        REQUIRE_FALSE(expected_formats.empty());
        CHECK(widget.formatCount() == static_cast<int>(expected_formats.size()));
        CHECK((widget.scalingWidget() != nullptr) == spec.expect_spatial);
        CHECK(widget.isTimeKeySelectorVisible() == spec.expect_time_selector);
        CHECK(widget.autoParamWidget() != nullptr);
    }
}

TEST_CASE("GenericDataImport_Widget refreshes TimeKey combo when new TimeFrame is added",
          "[DataImport_Widget][GenericDataImport_Widget]") {
    registerAllLoaders();
    auto dm = std::make_shared<DataManager>();

    GenericDataImport_Widget widget(DM_DataType::Points, QStringLiteral("PointData"), dm);
    CHECK(widget.selectedTimeKey() == QStringLiteral("time"));
    CHECK_FALSE(widget.setTimeKey(QStringLiteral("camera_clock")));

    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    REQUIRE(dm->setTime(TimeKey("camera_clock"), tf));

    CHECK(widget.setTimeKey(QStringLiteral("camera_clock")));
    CHECK(widget.selectedTimeKey() == QStringLiteral("camera_clock"));
}

TEST_CASE("GenericDataImport_Widget imports TimeFrame and records LoadData command",
          "[DataImport_Widget][GenericDataImport_Widget][commands]") {
    registerAllLoaders();
    TempDirGuard const temp("timeframe");

    auto const bin_path = temp.dir / "clock.dat";
    {
        std::ofstream out(bin_path, std::ios::binary);
        std::array<std::uint16_t, 5> samples{0, 0, 1, 1, 0};
        out.write(reinterpret_cast<char const *>(samples.data()),
                  static_cast<std::streamsize>(samples.size() * sizeof(std::uint16_t)));
    }

    auto dm = std::make_shared<DataManager>();
    commands::CommandRecorder recorder;

    GenericDataImport_Widget widget(
            DM_DataType::Time, QStringLiteral("TimeFrame"), dm, &recorder);
    REQUIRE(widget.selectFormat(QStringLiteral("uint16_length")));
    widget.setDataKey(QStringLiteral("master_clock"));
    widget.setFilePath(QString::fromStdString(bin_path.string()));

    QSignalSpy spy(&widget, &GenericDataImport_Widget::importCompleted);
    REQUIRE(widget.executeImport());

    REQUIRE(spy.count() == 1);
    CHECK(spy.at(0).at(0).toString() == QStringLiteral("master_clock"));
    CHECK(spy.at(0).at(1).toString() == QStringLiteral("TimeFrame"));

    auto loaded_tf = dm->getTime(TimeKey("master_clock"));
    REQUIRE(loaded_tf != nullptr);
    CHECK(loaded_tf->getTotalFrameCount() == 5);

    REQUIRE(recorder.size() == 1);
    CHECK(recorder.trace().at(0).command_name == "LoadData");
}

TEST_CASE("GenericDataImport_Widget imports PointData with custom TimeKey and ChangeImageSize scaling",
          "[DataImport_Widget][GenericDataImport_Widget][commands]") {
    registerAllLoaders();
    TempDirGuard const temp("points_scale");

    auto const csv_path = temp.dir / "points.csv";
    {
        std::ofstream out(csv_path);
        out << "0,10,20\n";
        out << "1,30,40\n";
    }

    auto dm = std::make_shared<DataManager>();
    REQUIRE(dm->setTime(TimeKey("cam"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20})));
    commands::CommandRecorder recorder;

    GenericDataImport_Widget widget(
            DM_DataType::Points, QStringLiteral("PointData"), dm, &recorder);
    REQUIRE(widget.selectFormat(QStringLiteral("csv")));
    REQUIRE(widget.setTimeKey(QStringLiteral("cam")));
    widget.setDataKey(QStringLiteral("whisker_tip"));
    widget.setFilePath(QString::fromStdString(csv_path.string()));
    REQUIRE(widget.autoParamWidget()->fromJson(R"({"delimiter": ","})"));

    // Enable 2x scaling (100x100 -> 200x200)
    auto * scaling = widget.scalingWidget();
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
    REQUIRE(scaling->isScalingEnabled());
    scaled_w->setValue(200);
    scaled_h->setValue(200);

    REQUIRE(widget.executeImport());

    auto points = dm->getData<PointData>("whisker_tip");
    REQUIRE(points != nullptr);
    CHECK(dm->getTimeKey("whisker_tip") == TimeKey("cam"));
    CHECK(points->getImageSize().width == 200);
    CHECK(points->getImageSize().height == 200);

    auto const frame0 = points->getAtTime(TimeFrameIndex(0));
    REQUIRE(frame0.size() == 1);
    CHECK(frame0[0].x == Catch::Approx(20.0f));
    CHECK(frame0[0].y == Catch::Approx(40.0f));

    REQUIRE(recorder.size() == 2);
    CHECK(recorder.trace().at(0).command_name == "LoadData");
    CHECK(recorder.trace().at(1).command_name == "ChangeImageSize");
}

TEST_CASE("DataImport_Widget routes standard types to GenericDataImport_Widget and forwards importCompleted",
          "[DataImport_Widget][GenericDataImport_Widget]") {
    registerAllLoaders();
    TempDirGuard const temp("container");

    auto const csv_path = temp.dir / "analog.csv";
    {
        std::ofstream out(csv_path);
        out << "0,1.5\n";
        out << "1,2.5\n";
    }

    auto dm = std::make_shared<DataManager>();
    auto state = std::make_shared<DataImportWidgetState>();
    SelectionContext selection_context;
    commands::CommandRecorder recorder;

    DataImport_Widget container(state, dm, &selection_context, nullptr, &recorder);
    state->setSelectedImportType(QStringLiteral("AnalogTimeSeries"));

    auto * generic = container.currentGenericWidget();
    REQUIRE(generic != nullptr);
    REQUIRE(generic->selectFormat(QStringLiteral("csv")));
    generic->setDataKey(QStringLiteral("trace_a"));
    generic->setFilePath(QString::fromStdString(csv_path.string()));
    REQUIRE(generic->autoParamWidget()->fromJson(R"({"delimiter": ",", "has_header": false, "single_column_format": false, "time_column": 0, "data_column": 1})"));

    QSignalSpy spy(&container, &DataImport_Widget::importCompleted);
    REQUIRE(generic->executeImport());

    REQUIRE(spy.count() == 1);
    CHECK(spy.at(0).at(0).toString() == QStringLiteral("trace_a"));
    CHECK(spy.at(0).at(1).toString() == QStringLiteral("AnalogTimeSeries"));
    REQUIRE(recorder.size() == 1);
    CHECK(recorder.trace().at(0).command_name == "LoadData");
}

TEST_CASE("GenericDataImport_Widget hosts cached preview panels and merges suggested parameters",
          "[DataImport_Widget][GenericDataImport_Widget][ImportPreview]") {
    class MockPanel : public ImportPreview::IImportPreviewPanel {
    public:
        using IImportPreviewPanel::IImportPreviewPanel;

        void updatePreview(std::string const & filepath,
                           DM_DataType data_type,
                           std::string const & format,
                           nlohmann::json const & format_options) override {
            last_filepath = filepath;
            last_type = data_type;
            last_format = format;
            last_options = format_options;
            ++update_count;
        }

        void clearPreview() override {
            last_filepath.clear();
            ++clear_count;
        }

        void emitPatch(nlohmann::json const & patch) {
            emit suggestedParametersChanged(patch);
        }

        std::string last_filepath;
        DM_DataType last_type = DM_DataType::Unknown;
        std::string last_format;
        nlohmann::json last_options;
        int update_count = 0;
        int clear_count = 0;
    };

    struct CleanupGuard {
        ~CleanupGuard() {
            ImportPreview::ImportPreviewRegistry::instance().unregisterPanel("mock_csv_test");
        }
    } const guard;

    ImportPreview::ImportPreviewRegistry::instance().registerPanel(
            "mock_csv_test",
            {"csv", "dlc_csv"},
            [](QWidget * parent) -> ImportPreview::IImportPreviewPanel * {
                return new MockPanel(parent);
            });

    registerInternalLoaders();
    auto dm = std::make_shared<DataManager>();
    GenericDataImport_Widget widget(DM_DataType::Points, QStringLiteral("PointData"), dm);
    REQUIRE(widget.selectFormat(QStringLiteral("csv")));

    // Empty filepath -> preview stays hidden and panel is cleared
    CHECK_FALSE(widget.isPreviewVisible());
    auto * panel_csv = dynamic_cast<MockPanel *>(widget.activePreviewPanel());
    REQUIRE(panel_csv != nullptr);

    // Set filepath -> immediate refresh displays preview and passes options
    widget.setFilePath(QStringLiteral("/tmp/example_points.csv"));
    widget.refreshPreviewNow();
    CHECK(widget.isPreviewVisible());
    CHECK(panel_csv->update_count >= 1);
    CHECK(panel_csv->last_filepath == "/tmp/example_points.csv");
    CHECK(panel_csv->last_type == DM_DataType::Points);
    CHECK(panel_csv->last_format == "csv");

    // Two-way suggestion merges into AutoParamWidget without triggering a feedback loop
    int const updates_before = panel_csv->update_count;
    panel_csv->emitPatch(nlohmann::json{{"frame_column", 2}, {"delimiter", ";"}});
    CHECK(panel_csv->update_count == updates_before + 1);
    CHECK(panel_csv->last_options["frame_column"] == 2);
    CHECK(panel_csv->last_options["delimiter"] == ";");

    auto const merged = nlohmann::json::parse(widget.autoParamWidget()->toJson());
    CHECK(merged["frame_column"] == 2);
    CHECK(merged["delimiter"] == ";");

    // Switching to another format under the same panel_id reuses the cached panel instance
    REQUIRE(widget.selectFormat(QStringLiteral("dlc_csv")));
    CHECK(widget.activePreviewPanel() == panel_csv);
    CHECK(panel_csv->last_format == "dlc_csv");
}

TEST_CASE("GenericDataImport_Widget testParameters runs dry-run without mutating DataManager or CommandRecorder",
          "[DataImport_Widget][GenericDataImport_Widget][TestParameters]") {
    registerInternalLoaders();
    TempDirGuard const temp("test_params");
    auto const csv_path = temp.dir / "sample_pts.csv";
    {
        std::ofstream f(csv_path);
        f << "0,10.5,20.5\n";
        f << "1,30.0,40.0\n";
        f << "2,50.0,60.0\n";
    }

    auto dm = std::make_shared<DataManager>();
    auto const initial_key_count = dm->getAllKeys().size();
    commands::CommandRecorder recorder;
    GenericDataImport_Widget widget(DM_DataType::Points, QStringLiteral("PointData"), dm, &recorder);

    REQUIRE(widget.selectFormat(QStringLiteral("csv")));
    widget.setDataKey(QStringLiteral("dry_run_pts"));
    widget.setFilePath(QString::fromStdString(csv_path.string()));
    REQUIRE(widget.autoParamWidget()->fromJson(R"({"delimiter": ","})"));

    // Valid dry run succeeds and reports parsed counts without mutating DM or recorder
    REQUIRE(widget.testParameters());
    CHECK(widget.statusText().contains(QStringLiteral("Test OK")));
    CHECK(widget.statusText().contains(QStringLiteral("3 point(s)")));
    CHECK(dm->getAllKeys().size() == initial_key_count);
    CHECK_FALSE(dm->getDataVariant("dry_run_pts").has_value());
    CHECK(recorder.empty());

    // Nonexistent file fails cleanly with error banner and leaves DM untouched
    widget.setFilePath(QString::fromStdString((temp.dir / "missing_file.csv").string()));
    CHECK_FALSE(widget.testParameters());
    CHECK(widget.statusText().startsWith(QStringLiteral("\u2717")));
    CHECK(dm->getAllKeys().size() == initial_key_count);
    CHECK(recorder.empty());

    // Empty filepath fails cleanly
    widget.setFilePath(QString());
    CHECK_FALSE(widget.testParameters());
    CHECK(widget.statusText().startsWith(QStringLiteral("\u2717")));
}
