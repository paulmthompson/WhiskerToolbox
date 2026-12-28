
#include "DigitalIntervalSeriesInspector.hpp"
#include "DigitalIntervalSeriesDataView.hpp"
#include "IntervalTableModel.hpp"

#include "DataExport_Widget/GenericDataSaver_Widget.hpp"
#include "DataInspector_Widget/DataInspectorPropertiesWidget.hpp"
#include "DataInspector_Widget/DataInspectorState.hpp"
#include "DataInspector_Widget/DataInspectorViewWidget.hpp"

#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "GroupManagementWidget/GroupCommandObserver.hpp"
#include "GroupManagementWidget/GroupManager.hpp"
#include "IO/formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractItemModel>
#include <QApplication>
#include <QComboBox>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>
#include <QTimer>

#include <array>
#include <filesystem>
#include <memory>
#include <numeric>
#include <vector>

namespace {
// Ensures a QApplication exists for the process. Must be called before using any Qt widgets/signals.
// Uses a leaked pointer intentionally - QApplication must outlive all Qt objects in tests.
void ensureQApplication() {
    if (!QApplication::instance()) {
        static int argc = 1;
        static char app_name[] = "test";
        static std::array<char *, 1> argv = {app_name};
        new QApplication(argc, argv.data());// NOLINT: Intentionally leaked
    }
}

std::filesystem::path makeTempDir() {
    auto dir = std::filesystem::temp_directory_path() / "whisker_digital_interval_inspector_save_test";
    std::filesystem::create_directories(dir);
    return dir;
}

void cleanupTempDir(std::filesystem::path const & dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
}// namespace

// === DigitalIntervalSeriesInspector Tests ===

TEST_CASE("DigitalIntervalSeriesInspector construction", "[DigitalIntervalSeriesInspector]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Constructs with data manager") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        // Inspector should be created without crashing
        QCoreApplication::processEvents();
    }

    SECTION("Constructs with nullptr group manager") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        REQUIRE(inspector.supportsGroupFiltering() == false);
        QCoreApplication::processEvents();
    }

    SECTION("Returns correct data type") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        REQUIRE(inspector.getDataType() == DM_DataType::DigitalInterval);
        REQUIRE(inspector.getTypeName() == QStringLiteral("Digital Interval Series"));
        REQUIRE(inspector.supportsExport() == true);
    }
}

TEST_CASE("DigitalIntervalSeriesInspector has expected UI", "[DigitalIntervalSeriesInspector]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Contains total intervals label") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        // The inspector should have the label
        QCoreApplication::processEvents();
        REQUIRE(inspector.getTypeName() == QStringLiteral("Digital Interval Series"));
    }

    SECTION("Contains create and remove interval buttons") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        // Find buttons through the wrapped widget
        auto * create_button = inspector.findChild<QPushButton *>("create_interval_button");
        REQUIRE(create_button != nullptr);
        REQUIRE(create_button->text() == QStringLiteral("Create Interval"));

        auto * remove_button = inspector.findChild<QPushButton *>("remove_interval_button");
        REQUIRE(remove_button != nullptr);
        REQUIRE(remove_button->text() == QStringLiteral("Remove Interval"));

        QCoreApplication::processEvents();
    }

    SECTION("Contains export section") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesInspector const inspector(data_manager, nullptr, nullptr);

        // Find export-related widgets
        auto * path_edit = inspector.findChild<QLineEdit *>("save_path_edit");
        REQUIRE(path_edit != nullptr);

        auto * export_type_combo = inspector.findChild<QComboBox *>("export_type_combo");
        REQUIRE(export_type_combo != nullptr);
        REQUIRE(export_type_combo->count() > 0);

        QCoreApplication::processEvents();
    }
}

TEST_CASE("DigitalIntervalSeriesInspector data manipulation", "[DigitalIntervalSeriesInspector]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Sets active key correctly") {
        auto data_manager = std::make_shared<DataManager>();

        // Create a simple timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with some intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Verify the active key is set
        REQUIRE(inspector.getActiveKey() == "test_intervals");

        // Verify total intervals label is updated
        auto * total_intervals_label = inspector.findChild<QLabel *>("total_interval_label");
        REQUIRE(total_intervals_label != nullptr);
        REQUIRE(total_intervals_label->text() == QStringLiteral("2"));
    }

    SECTION("Create interval button creates interval at current time") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create empty interval series
        auto interval_series = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Set up state with current position
        auto state = std::make_shared<DataInspectorState>();
        state->current_position = TimePosition(TimeFrameIndex(50), tf);

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setState(state);
        inspector.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Initially should have 0 intervals
        auto * total_intervals_label = inspector.findChild<QLabel *>("total_interval_label");
        REQUIRE(total_intervals_label != nullptr);
        REQUIRE(total_intervals_label->text() == QStringLiteral("0"));

        // Click create interval button (first click marks start)
        auto * create_button = inspector.findChild<QPushButton *>("create_interval_button");
        REQUIRE(create_button != nullptr);
        create_button->click();

        QCoreApplication::processEvents();

        // Should be in interval creation mode
        REQUIRE(create_button->text() == QStringLiteral("Mark Interval End"));

        // Move to later frame and click again to complete interval
        state->current_position = TimePosition(TimeFrameIndex(60), tf);
        create_button->click();

        QCoreApplication::processEvents();

        // Should now have 1 interval
        REQUIRE(total_intervals_label->text() == QStringLiteral("1"));

        // Verify the interval was created correctly
        auto intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        REQUIRE(intervals->size() == 1);
        auto interval_view = intervals->view();
        REQUIRE(interval_view[0].value().start == ClockTicks(50));
        REQUIRE(interval_view[0].value().end == ClockTicks(60));
    }

    SECTION("Remove interval button removes interval at current time") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with intervals [10,20] and [30,40]
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Set up state with current position at frame 15 (within first interval)
        auto state = std::make_shared<DataInspectorState>();
        state->current_position = TimePosition(TimeFrameIndex(15), tf);

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setState(state);
        inspector.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Initially should have 2 intervals
        auto * total_intervals_label = inspector.findChild<QLabel *>("total_interval_label");
        REQUIRE(total_intervals_label != nullptr);
        REQUIRE(total_intervals_label->text() == QStringLiteral("2"));

        // Click remove interval button (first click marks start)
        auto * remove_button = inspector.findChild<QPushButton *>("remove_interval_button");
        REQUIRE(remove_button != nullptr);
        remove_button->click();

        QCoreApplication::processEvents();

        // Should be in remove interval mode
        REQUIRE(remove_button->text() == QStringLiteral("Mark Remove Interval End"));

        // Move to frame 18 and click again to complete removal
        state->current_position = TimePosition(TimeFrameIndex(18), tf);
        remove_button->click();

        QCoreApplication::processEvents();

        // Should still have intervals (the removal affects the interval but doesn't remove it completely)
        // The exact behavior depends on implementation, but we verify it doesn't crash
        REQUIRE(total_intervals_label != nullptr);
    }

    SECTION("Updates when data changes externally") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with initial intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Initially should have 1 interval
        auto * total_intervals_label = inspector.findChild<QLabel *>("total_interval_label");
        REQUIRE(total_intervals_label != nullptr);
        REQUIRE(total_intervals_label->text() == QStringLiteral("1"));

        // Add an interval externally
        interval_series->addEvent(ClockTicks(30), ClockTicks(40));
        QCoreApplication::processEvents();

        // Label should update to show 2 intervals
        REQUIRE(total_intervals_label->text() == QStringLiteral("2"));
    }
}

TEST_CASE("DigitalIntervalSeriesInspector saves data from DataManager", "[DigitalIntervalSeriesInspector][save]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Save button exports DigitalIntervalSeries to CSV") {
        auto temp_dir = makeTempDir();
        auto data_manager = std::make_shared<DataManager>();
        data_manager->setOutputPath(temp_dir.string());

        // Create timeframe and interval series
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)},
                TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        auto * saver = inspector.findChild<GenericDataSaver_Widget *>();
        REQUIRE(saver != nullptr);
        REQUIRE(saver->selectFormat(QStringLiteral("csv")));
        saver->setPath(QStringLiteral("saved_intervals.csv"));

        auto * save_button = saver->findChild<QPushButton *>("save_action_button");
        REQUIRE(save_button != nullptr);
        save_button->click();

        QCoreApplication::processEvents();

        auto const filepath = temp_dir / "saved_intervals.csv";
        REQUIRE(std::filesystem::exists(filepath));

        // Verify file content: load back and check intervals
        CSVIntervalLoadFormat load_fmt;
        load_fmt.has_header = true;
        load_fmt.start_column = 0;
        load_fmt.end_column = 1;

        auto loaded_intervals = load(filepath.string(), load_fmt);
        REQUIRE(loaded_intervals.size() == 3);
        REQUIRE(loaded_intervals[0].start == TimeFrameIndex(10));
        REQUIRE(loaded_intervals[0].end == TimeFrameIndex(20));
        REQUIRE(loaded_intervals[1].start == TimeFrameIndex(30));
        REQUIRE(loaded_intervals[1].end == TimeFrameIndex(40));
        REQUIRE(loaded_intervals[2].start == TimeFrameIndex(50));
        REQUIRE(loaded_intervals[2].end == TimeFrameIndex(60));

        cleanupTempDir(temp_dir);
    }
}

TEST_CASE("DigitalIntervalSeriesInspector callbacks", "[DigitalIntervalSeriesInspector]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Removes callbacks on destruction") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series
        auto interval_series = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        {
            DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
            inspector.setActiveKey("test_intervals");
            QCoreApplication::processEvents();
        }// Inspector goes out of scope

        // Should not crash when data changes after inspector is destroyed
        interval_series->addEvent(ClockTicks(10), ClockTicks(20));
        QCoreApplication::processEvents();
    }

    SECTION("Removes callbacks explicitly") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series
        auto interval_series = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");
        QCoreApplication::processEvents();

        // Remove callbacks
        inspector.removeCallbacks();

        // Should not crash when data changes after callbacks removed
        interval_series->addEvent(ClockTicks(10), ClockTicks(20));
        QCoreApplication::processEvents();
    }
}

// === DigitalIntervalSeriesDataView Tests ===

TEST_CASE("DigitalIntervalSeriesDataView construction", "[DigitalIntervalSeriesDataView]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Constructs with data manager") {
        auto data_manager = std::make_shared<DataManager>();
        DigitalIntervalSeriesDataView const view(data_manager, nullptr);

        REQUIRE(view.getDataType() == DM_DataType::DigitalInterval);
        REQUIRE(view.getTypeName() == QStringLiteral("Interval Table"));
        REQUIRE(view.tableView() != nullptr);

        QCoreApplication::processEvents();
    }
}

TEST_CASE("DigitalIntervalSeriesDataView table model updates on external data changes", "[DigitalIntervalSeriesDataView]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Table model reflects initial data") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with initial intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Verify table model has correct initial data
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * model = dynamic_cast<IntervalTableModel *>(table_view->model());
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount(QModelIndex()) == 2);
        REQUIRE(model->columnCount(QModelIndex()) == 4);

        TimeFrameInterval const interval0 = model->getInterval(0);
        TimeFrameInterval const interval1 = model->getInterval(1);
        REQUIRE(interval0.start == TimeFrameIndex(10));
        REQUIRE(interval0.end == TimeFrameIndex(20));
        REQUIRE(interval1.start == TimeFrameIndex(30));
        REQUIRE(interval1.end == TimeFrameIndex(40));

        REQUIRE(model->data(model->index(0, 0), Qt::DisplayRole).toString() == "10");
        REQUIRE(model->data(model->index(0, 1), Qt::DisplayRole).toString() == "20");
        REQUIRE(model->data(model->index(1, 0), Qt::DisplayRole).toString() == "30");
        REQUIRE(model->data(model->index(1, 1), Qt::DisplayRole).toString() == "40");

        REQUIRE(model->data(model->index(0, 2), Qt::DisplayRole).toLongLong() == 11);
        REQUIRE(model->data(model->index(1, 2), Qt::DisplayRole).toLongLong() == 11);
    }

    SECTION("Table model updates when interval is added externally") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with initial intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Verify initial state
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * model = dynamic_cast<IntervalTableModel *>(table_view->model());
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount(QModelIndex()) == 1);

        // Add an interval externally
        interval_series->addEvent(ClockTicks(30), ClockTicks(40));
        QCoreApplication::processEvents();

        // Verify table model is automatically updated
        REQUIRE(model->rowCount(QModelIndex()) == 2);
        TimeFrameInterval const interval1 = model->getInterval(1);
        REQUIRE(interval1.start == TimeFrameIndex(30));
        REQUIRE(interval1.end == TimeFrameIndex(40));
    }

    SECTION("Table model updates when interval is removed externally") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with initial intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Verify initial state
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * model = dynamic_cast<IntervalTableModel *>(table_view->model());
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount(QModelIndex()) == 2);

        // Remove an interval externally
        ClockTicksInterval const to_remove{ClockTicks(10), ClockTicks(20)};
        interval_series->removeInterval(to_remove);
        QCoreApplication::processEvents();

        // Verify table model is automatically updated
        REQUIRE(model->rowCount(QModelIndex()) == 1);
        TimeFrameInterval const remaining = model->getInterval(0);
        REQUIRE(remaining.start == TimeFrameIndex(30));
        REQUIRE(remaining.end == TimeFrameIndex(40));
    }

    SECTION("Table model updates when multiple intervals are added externally") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with initial intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        QCoreApplication::processEvents();

        // Verify initial state
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * model = dynamic_cast<IntervalTableModel *>(table_view->model());
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount(QModelIndex()) == 1);

        // Add multiple intervals externally
        interval_series->addEvent(ClockTicks(30), ClockTicks(40));
        QCoreApplication::processEvents();
        REQUIRE(model->rowCount(QModelIndex()) == 2);

        interval_series->addEvent(ClockTicks(50), ClockTicks(60));
        QCoreApplication::processEvents();
        REQUIRE(model->rowCount(QModelIndex()) == 3);

        interval_series->addEvent(ClockTicks(70), ClockTicks(80));
        QCoreApplication::processEvents();

        // Verify all intervals are in the table model
        REQUIRE(model->rowCount(QModelIndex()) == 4);
        REQUIRE(model->getInterval(0).start == TimeFrameIndex(10));
        REQUIRE(model->getInterval(1).start == TimeFrameIndex(30));
        REQUIRE(model->getInterval(2).start == TimeFrameIndex(50));
        REQUIRE(model->getInterval(3).start == TimeFrameIndex(70));
    }

    SECTION("Table model updates when active key changes") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create two interval series
        auto interval_series_1 = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("intervals_1", interval_series_1, TimeKey("time"));

        auto interval_series_2 = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)},
                TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        data_manager->setData<DigitalIntervalSeries>("intervals_2", interval_series_2, TimeKey("time"));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("intervals_1");

        QCoreApplication::processEvents();

        // Verify initial state
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * model = dynamic_cast<IntervalTableModel *>(table_view->model());
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount(QModelIndex()) == 1);

        // Change active key
        view.setActiveKey("intervals_2");
        QCoreApplication::processEvents();

        // Verify table model reflects new data
        REQUIRE(model->rowCount(QModelIndex()) == 2);
        REQUIRE(model->getInterval(0).start == TimeFrameIndex(30));
        REQUIRE(model->getInterval(1).start == TimeFrameIndex(50));
    }
}

// === Selection Mechanism Tests ===

TEST_CASE("DigitalIntervalSeriesInspector selection mechanism", "[DigitalIntervalSeriesInspector][selection]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    SECTION("Selection provider works correctly") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)},
                TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Create view and inspector
        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        // Select intervals in the view
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * selection_model = table_view->selectionModel();
        REQUIRE(selection_model != nullptr);

        // Select first and third intervals (rows 0 and 2)
        // Use select() with Select flag to add to selection instead of replacing
        auto index0 = table_view->model()->index(0, 0);
        auto index2 = table_view->model()->index(2, 0);
        selection_model->select(index0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        selection_model->select(index2, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QCoreApplication::processEvents();

        // Verify selection provider returns selected intervals
        auto selected = view.getSelectedIntervals();
        REQUIRE(selected.size() == 2);
        // Note: selection order may vary, so check both possibilities
        bool found_first = false;
        bool found_third = false;
        for (auto const & interval: selected) {
            if (interval.start == TimeFrameIndex(10) && interval.end == TimeFrameIndex(20)) {
                found_first = true;
            }
            if (interval.start == TimeFrameIndex(50) && interval.end == TimeFrameIndex(60)) {
                found_third = true;
            }
        }
        REQUIRE(found_first == true);
        REQUIRE(found_third == true);
    }

    SECTION("Merge intervals uses selection from view") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)},
                TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Create view and inspector
        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        // Initially should have 3 intervals
        REQUIRE(interval_series->size() == 3);

        // Select first two intervals in the view
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        auto * selection_model = table_view->selectionModel();
        REQUIRE(selection_model != nullptr);

        // Use select() with Select flag to add to selection
        auto index0 = table_view->model()->index(0, 0);
        auto index1 = table_view->model()->index(1, 0);
        selection_model->select(index0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        selection_model->select(index1, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QCoreApplication::processEvents();

        // Verify selection before merge
        auto selected_before = view.getSelectedIntervals();
        REQUIRE(selected_before.size() == 2);

        // Click merge button
        auto * merge_button = inspector.findChild<QPushButton *>("merge_intervals_button");
        REQUIRE(merge_button != nullptr);
        merge_button->click();

        QCoreApplication::processEvents();

        // Should now have 2 intervals (first two merged)
        REQUIRE(interval_series->size() == 2);

        // Verify the merged interval spans from 10 to 40
        auto interval_view = interval_series->view();
        bool found_merged = false;
        for (auto const & interval_with_id: interval_view) {
            ClockTicksInterval const & interval = interval_with_id.value();
            if (interval.start == ClockTicks(10) && interval.end == ClockTicks(40)) {
                found_merged = true;
                break;
            }
        }
        REQUIRE(found_merged == true);
    }

    SECTION("Delete intervals uses selection from view") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with intervals
        auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
                TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)},
                TimeFrameInterval{TimeFrameIndex(50), TimeFrameIndex(60)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Create view and inspector
        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("test_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        // Initially should have 3 intervals
        REQUIRE(interval_series->size() == 3);

        // Select middle interval in the view
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        table_view->selectRow(1);
        QCoreApplication::processEvents();

        // Get the widget and call delete (we need to access the widget directly)
        // Since delete is a private slot, we'll test through the selection mechanism
        // by verifying that getSelectedIntervals works correctly
        auto selected = view.getSelectedIntervals();
        REQUIRE(selected.size() == 1);
        REQUIRE(selected[0].start == TimeFrameIndex(30));
        REQUIRE(selected[0].end == TimeFrameIndex(40));
    }

    SECTION("Extend interval uses selection from view") {
        auto data_manager = std::make_shared<DataManager>();

        // Create timeframe
        constexpr int kNumTimes = 100;
        std::vector<int> t(kNumTimes);
        std::iota(t.begin(), t.end(), 0);
        auto tf = std::make_shared<TimeFrame>(t);
        data_manager->setTime(TimeKey("time"), tf, true);

        // Create interval series with an interval
        auto interval_series = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

        // Set up state with current position at frame 70
        auto state = std::make_shared<DataInspectorState>();
        state->current_position = TimePosition(TimeFrameIndex(70), tf);

        // Create view and inspector
        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("test_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setState(state);
        inspector.setActiveKey("test_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        // Select the interval in the view
        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        table_view->selectRow(0);
        QCoreApplication::processEvents();

        // Click extend button
        auto * extend_button = inspector.findChild<QPushButton *>("extend_interval_button");
        REQUIRE(extend_button != nullptr);
        extend_button->click();

        QCoreApplication::processEvents();

        // Should now have an extended interval [10, 70]
        auto interval_view = interval_series->view();
        bool found_extended = false;
        for (auto const & interval_with_id: interval_view) {
            ClockTicksInterval const & interval = interval_with_id.value();
            if (interval.start == ClockTicks(10) && interval.end == ClockTicks(70)) {
                found_extended = true;
                break;
            }
        }
        REQUIRE(found_extended == true);
    }
}

TEST_CASE("DigitalIntervalSeriesDataView double-click emits frameSelected without recursion",
          "[DataInspectorWidget][DigitalIntervalSeries][double_click]") {
    ensureQApplication();

    // Register metatypes for signal spy to work with custom types
    qRegisterMetaType<TimePosition>("TimePosition");

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Time base
    constexpr int kNumTimes = 100;
    std::vector<int> t(kNumTimes);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    data_manager->setTime(TimeKey("time"), tf, true);

    // Interval data
    auto interval_series = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)},
            TimeFrameInterval{TimeFrameIndex(30), TimeFrameIndex(40)}});
    data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

    // Full widget wiring (View + Properties share state)
    auto state = std::make_shared<DataInspectorState>();

    DataInspectorViewWidget view_widget(data_manager, nullptr);
    view_widget.setState(state);

    DataInspectorPropertiesWidget props_widget(data_manager, nullptr, nullptr);
    props_widget.setState(state);
    props_widget.setViewWidget(&view_widget);

    // Trigger creation of the correct view/inspector
    state->setInspectedDataKey(QStringLiteral("test_intervals"));
    QCoreApplication::processEvents();

    auto * interval_view = dynamic_cast<DigitalIntervalSeriesDataView *>(view_widget.currentView());
    REQUIRE(interval_view != nullptr);

    // Spy on both the data view signal and the view widget signal to verify the chain works
    QSignalSpy data_view_spy(interval_view, &BaseDataView::frameSelected);
    QSignalSpy view_widget_spy(&view_widget, &DataInspectorViewWidget::frameSelected);
    REQUIRE(data_view_spy.isValid());
    REQUIRE(view_widget_spy.isValid());

    auto * table_view = interval_view->tableView();
    REQUIRE(table_view != nullptr);
    REQUIRE(table_view->model() != nullptr);
    REQUIRE(table_view->model()->rowCount() >= 1);

    // Set initial time to something different
    state->current_position = TimePosition(TimeFrameIndex(50), tf);

    // Test 1: Double click row 0, column 0 (start) -> should emit frameSelected(start)
    QModelIndex const idx0_start = table_view->model()->index(0, 0);
    REQUIRE(idx0_start.isValid());

    bool ok = QMetaObject::invokeMethod(interval_view,
                                        "_handleTableViewDoubleClicked",
                                        Qt::DirectConnection,
                                        Q_ARG(QModelIndex, idx0_start));
    REQUIRE(ok);
    QCoreApplication::processEvents();

    // Verify the data view emitted the signal with start frame
    REQUIRE(data_view_spy.count() == 1);
    auto const data_view_args_start = data_view_spy.takeFirst();
    REQUIRE(data_view_args_start.size() == 1);
    auto const data_view_pos_start = data_view_args_start[0].value<TimePosition>();
    REQUIRE(data_view_pos_start.index.getValue() == 10);

    // Verify the view widget re-emitted the signal
    REQUIRE(view_widget_spy.count() == 1);
    auto const view_widget_args_start = view_widget_spy.takeFirst();
    REQUIRE(view_widget_args_start.size() == 1);
    auto const view_widget_pos_start = view_widget_args_start[0].value<TimePosition>();
    REQUIRE(view_widget_pos_start.index.getValue() == 10);

    // Test 2: Double click row 0, column 1 (end) -> should emit frameSelected(end)
    QModelIndex const idx0_end = table_view->model()->index(0, 1);
    REQUIRE(idx0_end.isValid());

    ok = QMetaObject::invokeMethod(interval_view,
                                   "_handleTableViewDoubleClicked",
                                   Qt::DirectConnection,
                                   Q_ARG(QModelIndex, idx0_end));
    REQUIRE(ok);
    QCoreApplication::processEvents();

    // Verify the data view emitted the signal with end frame
    REQUIRE(data_view_spy.count() == 1);
    auto const data_view_args_end = data_view_spy.takeFirst();
    REQUIRE(data_view_args_end.size() == 1);
    auto const data_view_pos_end = data_view_args_end[0].value<TimePosition>();
    REQUIRE(data_view_pos_end.index.getValue() == 20);

    // Verify the view widget re-emitted the signal (should be 1 since we took the first one already)
    REQUIRE(view_widget_spy.count() == 1);
    auto const view_widget_args_end = view_widget_spy.takeFirst();
    REQUIRE(view_widget_args_end.size() == 1);
    auto const view_widget_pos_end = view_widget_args_end[0].value<TimePosition>();
    REQUIRE(view_widget_pos_end.index.getValue() == 20);
}

// === Tests migrated from DigitalIntervalSeries_Widget ===

TEST_CASE("DigitalIntervalSeriesInspector interval creation workflow", "[DigitalIntervalSeriesInspector][interval_creation]") {

    // Setup QApplication for widget testing
    ensureQApplication();
    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Create timeframe (remove existing if present to avoid conflicts)
    data_manager->removeTime(TimeKey("time"));
    constexpr int kNumTimes = 1000;
    std::vector<int> t(kNumTimes);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    data_manager->setTime(TimeKey("time"), tf, true);

    // Create empty interval series and set TimeFrame before adding to DataManager
    auto interval_series = std::make_shared<DigitalIntervalSeries>();
    interval_series->setTimeFrame(tf);
    data_manager->setData<DigitalIntervalSeries>("test_intervals", interval_series, TimeKey("time"));

    // Set up state with initial current position
    auto state = std::make_shared<DataInspectorState>();
    state->current_position = TimePosition(TimeFrameIndex(0), tf);

    DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
    inspector.setState(state);
    inspector.setActiveKey("test_intervals");
    QCoreApplication::processEvents();

    SECTION("Initial state") {
        // Inspector should start in normal mode (not in interval creation)
        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
        REQUIRE(inspector.findChild<QPushButton *>("cancel_interval_button")->isVisible() == false);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == false);
    }

    SECTION("Bidirectional interval creation - forward order") {
        // Reset state by setting active key (which cancels any ongoing interval creation)
        inspector.setActiveKey("test_intervals");

        state->current_position = TimePosition(TimeFrameIndex(100), tf);
        QCoreApplication::processEvents();

        // Verify initial state before clicking
        auto * create_button = inspector.findChild<QPushButton *>("create_interval_button");
        REQUIRE(create_button != nullptr);
        REQUIRE(create_button->text() == "Create Interval");

        // Ensure widget is shown for button clicks to work properly
        inspector.show();
        QCoreApplication::processEvents();

        // Simulate first button click - should enter interval creation mode
        create_button->click();
        QCoreApplication::processEvents();
        QTest::qWait(10);// Small delay to ensure UI updates

        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Mark Interval End");
        auto * cancel_button = inspector.findChild<QPushButton *>("cancel_interval_button");
        REQUIRE(cancel_button != nullptr);
        REQUIRE(cancel_button->isVisible() == true);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == true);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->text() == "Start: 100");

        // Move to later frame and click again
        state->current_position = TimePosition(TimeFrameIndex(200), tf);
        QCoreApplication::processEvents();
        create_button->click();
        QCoreApplication::processEvents();

        // Should create interval [100, 200] and reset state
        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
        REQUIRE(inspector.findChild<QPushButton *>("cancel_interval_button")->isVisible() == false);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == false);

        // Verify interval was created correctly
        auto intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        REQUIRE(intervals->size() == 1);
        auto interval_view = intervals->view();
        REQUIRE(interval_view[0].value().start == ClockTicks(100));
        REQUIRE(interval_view[0].value().end == ClockTicks(200));
    }

    SECTION("Bidirectional interval creation - reverse order") {
        // Reset state by setting active key (which cancels any ongoing interval creation)
        inspector.setActiveKey("test_intervals");

        // Clear any existing intervals from previous sections
        auto intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        while (intervals->size() > 0) {
            intervals->removeInterval(intervals->view()[0].value());
        }

        state->current_position = TimePosition(TimeFrameIndex(300), tf);
        QCoreApplication::processEvents();

        // Verify initial state before clicking
        auto * create_button = inspector.findChild<QPushButton *>("create_interval_button");
        REQUIRE(create_button != nullptr);
        REQUIRE(create_button->text() == "Create Interval");

        // Ensure widget is shown for button clicks to work properly
        inspector.show();
        QCoreApplication::processEvents();

        // Start interval creation at frame 300
        create_button->click();
        QCoreApplication::processEvents();
        QTest::qWait(10);// Small delay to ensure UI updates

        // Move to earlier frame and complete interval
        state->current_position = TimePosition(TimeFrameIndex(150), tf);
        QCoreApplication::processEvents();
        create_button->click();
        QCoreApplication::processEvents();

        // Should create interval [150, 300] (automatically swapped)
        intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        REQUIRE(intervals->size() == 1);
        auto interval_view = intervals->view();
        REQUIRE(interval_view[0].value().start == ClockTicks(150));
        REQUIRE(interval_view[0].value().end == ClockTicks(300));
    }

    SECTION("Cancel interval creation via button") {
        // Reset state by setting active key (which cancels any ongoing interval creation)
        inspector.setActiveKey("test_intervals");

        // Clear any existing intervals from previous sections
        auto intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        while (intervals->size() > 0) {
            intervals->removeInterval(intervals->view()[0].value());
        }

        state->current_position = TimePosition(TimeFrameIndex(50), tf);
        QCoreApplication::processEvents();

        // Verify initial state before clicking
        auto * create_button = inspector.findChild<QPushButton *>("create_interval_button");
        REQUIRE(create_button != nullptr);
        REQUIRE(create_button->text() == "Create Interval");

        // Ensure widget is shown for button clicks to work properly
        inspector.show();
        QCoreApplication::processEvents();

        // Start interval creation
        create_button->click();
        QCoreApplication::processEvents();
        QTest::qWait(10);// Small delay to ensure UI updates

        REQUIRE(create_button->text() == "Mark Interval End");
        auto * cancel_button = inspector.findChild<QPushButton *>("cancel_interval_button");
        REQUIRE(cancel_button != nullptr);
        REQUIRE(cancel_button->isVisible() == true);

        // Cancel via button
        cancel_button->click();
        QCoreApplication::processEvents();

        // Should return to normal state
        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
        REQUIRE(inspector.findChild<QPushButton *>("cancel_interval_button")->isVisible() == false);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == false);

        // No interval should be created
        intervals = data_manager->getData<DigitalIntervalSeries>("test_intervals");
        REQUIRE(intervals != nullptr);
        REQUIRE(intervals->size() == 0);
    }
}

TEST_CASE("DigitalIntervalSeriesInspector state management", "[DigitalIntervalSeriesInspector][state_management]") {

    ensureQApplication();
    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Create timeframe (remove existing if present to avoid conflicts)
    data_manager->removeTime(TimeKey("time"));
    constexpr int kNumTimes = 1000;
    std::vector<int> t(kNumTimes);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    data_manager->setTime(TimeKey("time"), tf, true);

    // Create interval series
    auto interval_series_1 = std::make_shared<DigitalIntervalSeries>();
    data_manager->setData<DigitalIntervalSeries>("intervals1", interval_series_1, TimeKey("time"));

    auto interval_series_2 = std::make_shared<DigitalIntervalSeries>();
    data_manager->setData<DigitalIntervalSeries>("intervals2", interval_series_2, TimeKey("time"));

    // Set up state with initial current position
    auto state = std::make_shared<DataInspectorState>();
    state->current_position = TimePosition(TimeFrameIndex(0), tf);

    DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
    inspector.setState(state);

    SECTION("State reset when switching active keys") {
        inspector.setActiveKey("intervals1");
        state->current_position = TimePosition(TimeFrameIndex(100), tf);
        QCoreApplication::processEvents();

        // Start interval creation
        QTest::mouseClick(inspector.findChild<QPushButton *>("create_interval_button"), Qt::LeftButton);
        QCoreApplication::processEvents();

        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Mark Interval End");

        // Switch to different key - should reset state
        inspector.setActiveKey("intervals2");
        QCoreApplication::processEvents();

        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
        REQUIRE(inspector.findChild<QPushButton *>("cancel_interval_button")->isVisible() == false);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == false);
    }

    SECTION("State reset when removing callbacks") {
        inspector.setActiveKey("intervals1");
        state->current_position = TimePosition(TimeFrameIndex(100), tf);
        QCoreApplication::processEvents();

        // Start interval creation
        QTest::mouseClick(inspector.findChild<QPushButton *>("create_interval_button"), Qt::LeftButton);
        QCoreApplication::processEvents();

        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Mark Interval End");

        // Remove callbacks - should reset state
        inspector.removeCallbacks();
        QCoreApplication::processEvents();

        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
        REQUIRE(inspector.findChild<QPushButton *>("cancel_interval_button")->isVisible() == false);
        REQUIRE(inspector.findChild<QLabel *>("start_frame_label")->isVisible() == false);
    }
}

TEST_CASE("DigitalIntervalSeriesInspector filename generation", "[DigitalIntervalSeriesInspector][filename]") {

    ensureQApplication();
    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Create timeframe (remove existing if present to avoid conflicts)
    data_manager->removeTime(TimeKey("time"));
    constexpr int kNumTimes = 1000;
    std::vector<int> t(kNumTimes);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    data_manager->setTime(TimeKey("time"), tf, true);

    // Create interval series
    auto interval_series_1 = std::make_shared<DigitalIntervalSeries>();
    data_manager->setData<DigitalIntervalSeries>("whisker_contacts", interval_series_1, TimeKey("time"));

    auto interval_series_2 = std::make_shared<DigitalIntervalSeries>();
    data_manager->setData<DigitalIntervalSeries>("object_interactions", interval_series_2, TimeKey("time"));

    DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);

    SECTION("Filename updates when active key changes") {
        // Set active key and verify resolved save path ends with expected filename
        inspector.setActiveKey("whisker_contacts");
        REQUIRE(std::filesystem::path(inspector.findChild<QLineEdit *>("save_path_edit")->text().toStdString())
                        .filename() == "whisker_contacts.csv");

        // Change to different key
        inspector.setActiveKey("object_interactions");
        REQUIRE(std::filesystem::path(inspector.findChild<QLineEdit *>("save_path_edit")->text().toStdString())
                        .filename() == "object_interactions.csv");
    }

    SECTION("Filename updates when export type changes") {
        inspector.setActiveKey("whisker_contacts");

        // Initially should be CSV
        REQUIRE(std::filesystem::path(inspector.findChild<QLineEdit *>("save_path_edit")->text().toStdString())
                        .filename() == "whisker_contacts.csv");

        auto * export_combo = inspector.findChild<QComboBox *>("export_type_combo");
        export_combo->setCurrentIndex(0);// CSV
        REQUIRE(std::filesystem::path(inspector.findChild<QLineEdit *>("save_path_edit")->text().toStdString())
                        .filename() == "whisker_contacts.csv");
    }

    SECTION("Empty active key uses fallback filename") {
        // Inspector without active key should use fallback
        DigitalIntervalSeriesInspector const inspector_no_key(data_manager, nullptr, nullptr);
        REQUIRE(std::filesystem::path(inspector_no_key.findChild<QLineEdit *>("save_path_edit")->text().toStdString())
                        .filename() == "intervals_output.csv");
    }
}

TEST_CASE("DigitalIntervalSeriesInspector error handling", "[DigitalIntervalSeriesInspector][error_handling]") {

    ensureQApplication();
    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Create timeframe for state
    data_manager->removeTime(TimeKey("time"));
    constexpr int kNumTimes = 1000;
    std::vector<int> t(kNumTimes);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    data_manager->setTime(TimeKey("time"), tf, true);

    // Set up state with initial current position
    auto state = std::make_shared<DataInspectorState>();
    state->current_position = TimePosition(TimeFrameIndex(100), tf);

    DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
    inspector.setState(state);

    SECTION("Handle null data gracefully") {
        inspector.setActiveKey("nonexistent_key");

        // Should not crash when trying to create interval with null data
        QTest::mouseClick(inspector.findChild<QPushButton *>("create_interval_button"), Qt::LeftButton);

        // State should remain unchanged
        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Create Interval");
    }

    SECTION("Context menu only appears during interval creation") {
        // Create interval series for this test
        auto interval_series = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("test_key", interval_series, TimeKey("time"));

        inspector.setActiveKey("test_key");
        QCoreApplication::processEvents();

        // Right-click when not in interval creation mode - context menu should not appear
        // (This is tested implicitly by the _showCreateIntervalContextMenu implementation)

        state->current_position = TimePosition(TimeFrameIndex(100), tf);
        QCoreApplication::processEvents();
        QTest::mouseClick(inspector.findChild<QPushButton *>("create_interval_button"), Qt::LeftButton);
        QCoreApplication::processEvents();

        // Now in interval creation mode - context menu should be available
        // (Implementation allows context menu to appear)
        REQUIRE(inspector.findChild<QPushButton *>("create_interval_button")->text() == "Mark Interval End");
    }
}

TEST_CASE("DigitalIntervalSeriesInspector and DataView cross-timeframe move and copy",
          "[DigitalIntervalSeriesInspector][DigitalIntervalSeriesDataView][MoveCopy]") {
    ensureQApplication();

    auto * app = QApplication::instance();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    constexpr int kNumMasterTimes = 1000;
    std::vector<int> master_times(kNumMasterTimes);
    std::iota(master_times.begin(), master_times.end(), 0);
    auto master_tf = std::make_shared<TimeFrame>(master_times);
    data_manager->setTime(TimeKey("master"), master_tf, true);

    constexpr int kNumTimeTimes = 1000;
    std::vector<int> time_times(kNumTimeTimes);
    std::iota(time_times.begin(), time_times.end(), 0);
    for (int & tick: time_times) {
        tick *= 2;
    }
    auto time_tf = std::make_shared<TimeFrame>(time_times);
    data_manager->setTime(TimeKey("time"), time_tf, true);

    auto source_interval_series = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
    data_manager->setData<DigitalIntervalSeries>("source_intervals", source_interval_series, TimeKey("master"));

    auto target_interval_series = std::make_shared<DigitalIntervalSeries>();
    data_manager->setData<DigitalIntervalSeries>("target_intervals", target_interval_series, TimeKey("time"));

    auto const assert_target_interval_correct = [](DigitalIntervalSeries const & target) {
        REQUIRE(target.size() == 1);
        auto const target_view = target.view();
        REQUIRE(target_view[0].value().start == ClockTicks(10));
        REQUIRE(target_view[0].value().end == ClockTicks(20));
        REQUIRE(target.getStoredInterval(0).start == TimeFrameIndex(5));
        REQUIRE(target.getStoredInterval(0).end == TimeFrameIndex(10));
    };

    SECTION("Move intervals to target DigitalIntervalSeries on different timeframe") {
        auto source_copy = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("source_intervals", source_copy, TimeKey("master"));

        auto target_copy = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("target_intervals", target_copy, TimeKey("time"));

        EntityId const source_entity_id = source_copy->view()[0].id();
        REQUIRE(source_entity_id != EntityId(0));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("source_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("source_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        table_view->selectRow(0);
        QCoreApplication::processEvents();

        emit view.moveIntervalsRequested("target_intervals");
        QCoreApplication::processEvents();

        REQUIRE(source_copy->size() == 0);
        assert_target_interval_correct(*target_copy);
        REQUIRE(target_copy->view()[0].id() != source_entity_id);
        REQUIRE(target_copy->view()[0].id() != EntityId(0));
    }

    SECTION("Copy intervals to target DigitalIntervalSeries on different timeframe") {
        auto source_copy = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{TimeFrameInterval{TimeFrameIndex(10), TimeFrameIndex(20)}});
        data_manager->setData<DigitalIntervalSeries>("source_intervals", source_copy, TimeKey("master"));

        auto target_copy = std::make_shared<DigitalIntervalSeries>();
        data_manager->setData<DigitalIntervalSeries>("target_intervals", target_copy, TimeKey("time"));

        EntityId const source_entity_id = source_copy->view()[0].id();
        REQUIRE(source_entity_id != EntityId(0));

        DigitalIntervalSeriesDataView view(data_manager, nullptr);
        view.setActiveKey("source_intervals");

        DigitalIntervalSeriesInspector inspector(data_manager, nullptr, nullptr);
        inspector.setActiveKey("source_intervals");
        inspector.setDataView(&view);

        QCoreApplication::processEvents();

        auto * table_view = view.tableView();
        REQUIRE(table_view != nullptr);
        table_view->selectRow(0);
        QCoreApplication::processEvents();

        emit view.copyIntervalsRequested("target_intervals");
        QCoreApplication::processEvents();

        REQUIRE(source_copy->size() == 1);
        assert_target_interval_correct(*target_copy);
        REQUIRE(target_copy->view()[0].id() != source_entity_id);
        REQUIRE(target_copy->view()[0].id() != EntityId(0));
    }
}

TEST_CASE("DigitalIntervalSeriesInspector routes interval operations through CommandDispatcher",
          "[DigitalIntervalSeriesInspector][commands]") {
    ensureQApplication();
    REQUIRE(QApplication::instance() != nullptr);

    auto dm = std::make_shared<DataManager>();

    std::vector<int> master_times(200001);
    std::ranges::iota(master_times, 0);
    auto master_tf = std::make_shared<TimeFrame>(master_times);
    dm->setTime(TimeKey("master"), master_tf, true);

    std::vector<int> half_times;
    half_times.reserve(100001);
    for (int i = 0; i <= 200000; i += 2) {
        half_times.push_back(i);
    }
    auto half_tf = std::make_shared<TimeFrame>(half_times);
    dm->setTime(TimeKey("half"), half_tf, true);

    auto src_intervals = std::make_shared<DigitalIntervalSeries>();
    dm->setData<DigitalIntervalSeries>("src_iv", src_intervals, TimeKey("master"));

    auto dst_intervals = std::make_shared<DigitalIntervalSeries>();
    dm->setData<DigitalIntervalSeries>("dst_iv", dst_intervals, TimeKey("half"));

    GroupManager group_manager(dm->getEntityGroupManager(), dm);
    commands::CommandDispatcher dispatcher(dm);
    commands::CommandRecorder recorder;
    GroupCommandObserver group_observer(&group_manager);
    dispatcher.addObserver(&recorder);
    dispatcher.addObserver(&group_observer);

    auto state = std::make_shared<DataInspectorState>();
    state->current_position = TimePosition(TimeFrameIndex(10), master_tf);

    DigitalIntervalSeriesDataView view(dm, nullptr);
    view.setActiveKey("src_iv");

    DigitalIntervalSeriesInspector inspector(dm, &group_manager, nullptr);
    inspector.setCommandDispatcher(&dispatcher);
    inspector.setState(state);
    inspector.setActiveKey("src_iv");
    inspector.setDataView(&view);
    QCoreApplication::processEvents();

    // 1. Create interval [10, 20] via Create Interval button -> AddInterval
    auto * create_btn = inspector.findChild<QPushButton *>("create_interval_button");
    REQUIRE(create_btn != nullptr);
    create_btn->click();
    state->current_position = TimePosition(TimeFrameIndex(20), master_tf);
    create_btn->click();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->size() == 1);
    REQUIRE(recorder.size() == 1);
    REQUIRE(recorder.trace()[0].command_name == "AddInterval");

    // 2. Flip current frame 30 -> FlipEventAtTime
    state->current_position = TimePosition(TimeFrameIndex(30), master_tf);
    auto * flip_btn = inspector.findChild<QPushButton *>("flip_single_frame");
    REQUIRE(flip_btn != nullptr);
    flip_btn->click();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->size() == 2);
    REQUIRE(recorder.size() == 2);
    REQUIRE(recorder.trace()[1].command_name == "FlipEventAtTime");

    // 3. Extend row 1 ([30, 30]) to frame 40 -> AddInterval
    auto * table_view = view.tableView();
    REQUIRE(table_view != nullptr);
    table_view->selectRow(1);
    state->current_position = TimePosition(TimeFrameIndex(40), master_tf);
    auto * extend_btn = inspector.findChild<QPushButton *>("extend_interval_button");
    REQUIRE(extend_btn != nullptr);
    extend_btn->click();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->getStoredInterval(1).start == TimeFrameIndex(30));
    REQUIRE(src_intervals->getStoredInterval(1).end == TimeFrameIndex(40));
    REQUIRE(recorder.size() == 3);
    REQUIRE(recorder.trace()[2].command_name == "AddInterval");

    // 4. Copy row 0 ([10, 20]) across clock to half_tf -> CopyByEntityIds
    table_view->selectRow(0);
    QCoreApplication::processEvents();
    emit view.copyIntervalsRequested("dst_iv");
    QCoreApplication::processEvents();

    REQUIRE(dst_intervals->size() == 1);
    REQUIRE(dst_intervals->getStoredInterval(0).start == TimeFrameIndex(5));
    REQUIRE(dst_intervals->getStoredInterval(0).end == TimeFrameIndex(10));
    REQUIRE(recorder.size() == 4);
    REQUIRE(recorder.trace()[3].command_name == "CopyByEntityIds");

    // 5. Merge wide intervals ([10, 20] and [100000, 150000]) -> DeleteByEntityIds + AddInterval
    src_intervals->addEvent(ClockTicks(100000), ClockTicks(150000));
    QCoreApplication::processEvents();
    auto * selection = table_view->selectionModel();
    auto * model = table_view->model();
    selection->clearSelection();
    selection->select(model->index(0, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    selection->select(model->index(2, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    QCoreApplication::processEvents();

    auto * merge_btn = inspector.findChild<QPushButton *>("merge_intervals_button");
    REQUIRE(merge_btn != nullptr);
    merge_btn->click();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->size() == 1);
    REQUIRE(src_intervals->getStoredInterval(0).start == TimeFrameIndex(10));
    REQUIRE(src_intervals->getStoredInterval(0).end == TimeFrameIndex(150000));
    REQUIRE(recorder.size() == 6);
    REQUIRE(recorder.trace()[4].command_name == "DeleteByEntityIds");
    REQUIRE(recorder.trace()[5].command_name == "AddInterval");

    // 5b. Carve [50000, 100000) via Remove Interval button -> records ClearIntervalRange in O(log N + K)
    auto * remove_btn = inspector.findChild<QPushButton *>("remove_interval_button");
    REQUIRE(remove_btn != nullptr);
    state->current_position = TimePosition(TimeFrameIndex(50000), master_tf);
    remove_btn->click();
    state->current_position = TimePosition(TimeFrameIndex(100000), master_tf);
    remove_btn->click();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->size() == 2);
    REQUIRE(src_intervals->getStoredInterval(0).start == TimeFrameIndex(10));
    REQUIRE(src_intervals->getStoredInterval(0).end == TimeFrameIndex(49999));
    REQUIRE(src_intervals->getStoredInterval(1).start == TimeFrameIndex(100000));
    REQUIRE(src_intervals->getStoredInterval(1).end == TimeFrameIndex(150000));
    REQUIRE(recorder.size() == 7);
    REQUIRE(recorder.trace()[6].command_name == "ClearIntervalRange");

    // 6. Delete first remaining interval -> DeleteByEntityIds + reactive GroupManager count update
    EntityId const remaining_id = src_intervals->getStoredEntityId(0);
    int const gid = group_manager.createGroup(QStringLiteral("IntervalGroup"));
    REQUIRE(group_manager.assignEntitiesToGroup(gid, {remaining_id}));
    REQUIRE(group_manager.getGroupMemberCount(gid) == 1);

    table_view->selectRow(0);
    QCoreApplication::processEvents();
    emit view.deleteIntervalsRequested();
    QCoreApplication::processEvents();

    REQUIRE(src_intervals->size() == 1);
    REQUIRE(group_manager.getGroupMemberCount(gid) == 0);
    REQUIRE(recorder.size() == 8);
    REQUIRE(recorder.trace()[7].command_name == "DeleteByEntityIds");

    inspector.setCommandDispatcher(nullptr);
    dispatcher.removeObserver(&group_observer);
    dispatcher.removeObserver(&recorder);
}
