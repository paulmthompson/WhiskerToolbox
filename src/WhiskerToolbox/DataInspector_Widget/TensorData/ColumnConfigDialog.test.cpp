/**
 * @file ColumnConfigDialog.test.cpp
 * @brief Unit and integration tests for `ColumnConfigDialog` and `TensorDesigner`
 */

#include "TensorData/ColumnConfigDialog.hpp"
#include "TensorData/TensorDataView.hpp"
#include "TensorData/TensorDesigner.hpp"
#include "TensorData/TensorInspector.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataInspector_Widget/DataInspectorPropertiesWidget.hpp"
#include "DataInspector_Widget/DataInspectorState.hpp"
#include "DataInspector_Widget/DataInspectorViewWidget.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "EditorState/SelectionContext.hpp"
#include "EditorState/StrongTypes.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/io/PipelineLibrary.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTimer>

#include <iostream>
#include <memory>
#include <sstream>
#include <vector>

using Catch::Matchers::WithinAbs;
using Neuralyzer::TensorDesign::ColumnSpec;
using Neuralyzer::TensorDesign::RowSourceKind;
using Neuralyzer::TensorDesign::RowSourceSpec;
using namespace Neuralyzer::Transforms::V2::Examples;

namespace {

class QtAppFixture {
public:
    QtAppFixture() {
        if (QApplication::instance() == nullptr) {
            int argc = 0;
            char * argv[] = {nullptr};
            _app = std::make_unique<QApplication>(argc, argv);
        }
    }

    std::unique_ptr<QApplication> _app;
};

std::shared_ptr<TimeFrame> makeIdentityTimeFrame(int64_t const max_index) {
    std::vector<int> times;
    times.reserve(static_cast<std::size_t>(max_index + 1));
    for (int64_t i = 0; i <= max_index; ++i) {
        times.push_back(static_cast<int>(i));
    }
    return std::make_shared<TimeFrame>(times);
}

std::shared_ptr<AnalogTimeSeries> makeLinearAnalog(std::size_t const count) {
    std::vector<float> values;
    std::vector<TimeFrameIndex> times;
    values.reserve(count);
    times.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        values.push_back(static_cast<float>(i));
        times.emplace_back(static_cast<int64_t>(i));
    }
    return std::make_shared<AnalogTimeSeries>(std::move(values), std::move(times));
}

std::shared_ptr<DigitalIntervalSeries> makeIntervals(
        std::vector<std::pair<int64_t, int64_t>> const & intervals) {
    std::vector<TimeFrameInterval> values;
    values.reserve(intervals.size());
    for (auto const & [start, end]: intervals) {
        values.emplace_back(TimeFrameIndex(start), TimeFrameIndex(end));
    }
    return std::make_shared<DigitalIntervalSeries>(std::move(values));
}

std::shared_ptr<DigitalEventSeries> makeEventSeries(std::vector<int64_t> const & times) {
    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(times.size());
    for (auto const time: times) {
        event_times.emplace_back(time);
    }
    return std::make_shared<DigitalEventSeries>(std::move(event_times));
}

[[nodiscard]] QPushButton * findBuildTensorButton(TensorDesigner & designer) {
    for (auto * button: designer.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Build Tensor")) {
            return button;
        }
    }
    return nullptr;
}

void drainDeferredQtEvents() {
    for (int i = 0; i < 4; ++i) {
        QApplication::processEvents();
    }
}

std::shared_ptr<TensorData> makePlaceholderTensor() {
    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{
            .name = "value",
            .provider = []() { return std::vector<float>{0.0F}; },
            .cache = {}});
    return std::make_shared<TensorData>(
            TensorData::createFromLazyColumns(1, std::move(cols), RowDescriptor::ordinal(1)));
}

class CoutCapture {
public:
    CoutCapture() {
        _old_buf = std::cout.rdbuf(_buffer.rdbuf());
    }

    ~CoutCapture() {
        std::cout.rdbuf(_old_buf);
    }

    [[nodiscard]] std::string str() const {
        return _buffer.str();
    }

private:
    std::stringstream _buffer;
    std::streambuf * _old_buf{nullptr};
};

}// namespace

TEST_CASE("ColumnConfigDialog exposes Load from Library when library dir is set",
          "[DataInspector][ColumnConfigDialog][library]") {
    QtAppFixture const qt;

    auto const config_dir =
            QDir::temp().filePath(QStringLiteral("wt_column_config_%1")
                                          .arg(QDateTime::currentMSecsSinceEpoch()));
    auto const dir_result = ensureUserPipelineDirectory(config_dir.toStdString());
    REQUIRE(dir_result);

    auto data_manager = std::make_shared<DataManager>();
    ColumnConfigDialog dialog(
            data_manager,
            nullptr,
            QString::fromStdString(dir_result.value().string()));
    dialog.show();
    QApplication::processEvents();

    bool found = false;
    for (auto * button: dialog.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Load from Library...")) {
            found = true;
            CHECK(button->isEnabled());
        }
    }
    CHECK(found);
}

TEST_CASE("ColumnConfigDialog disables Load from Library without library dir",
          "[DataInspector][ColumnConfigDialog][library]") {
    QtAppFixture const qt;

    auto data_manager = std::make_shared<DataManager>();
    ColumnConfigDialog dialog(data_manager);
    dialog.show();
    QApplication::processEvents();

    for (auto * button: dialog.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Load from Library...")) {
            CHECK_FALSE(button->isEnabled());
        }
    }
}

TEST_CASE("ColumnConfigDialog validates ColumnSpec pipelines against describeRowSource and TypeChainResolver",
          "[DataInspector][ColumnConfigDialog][TypeChainResolver]") {
    QtAppFixture const qt;

    auto dm = std::make_shared<DataManager>();
    REQUIRE(dm->setTime(TimeKey("cam"), makeIdentityTimeFrame(50), true));
    dm->setData<AnalogTimeSeries>("lfp", makeLinearAnalog(50), TimeKey("cam"));
    auto lines = std::make_shared<LineData>();
    lines->setTimeFrame(dm->getTime(TimeKey("cam")));
    lines->addAtTime(
            ClockTicks{0},
            Line2D{{Point2D<float>{0.0f, 0.0f}, Point2D<float>{3.0f, 4.0f}}},
            NotifyObservers::No);
    dm->setData<LineData>("whiskers", lines, TimeKey("cam"));

    RowSourceSpec row_source;
    row_source.kind = RowSourceKind::DataContainer;
    row_source.data_key = "whiskers";

    // 1. Valid direct Line2D -> CalculateLineLength scalar column
    ColumnSpec valid_len;
    valid_len.name = "whisker_length";
    valid_len.pipeline.steps.push_back(
            PipelineStepDescriptor{.step_id = "len", .transform_name = "CalculateLineLength"});
    {
        ColumnConfigDialog dialog(dm, row_source, valid_len);
        QString diag;
        CHECK(dialog.validateCurrentSpec(&diag));
        auto const roundtrip = dialog.getColumnSpec();
        CHECK(roundtrip.name == "whisker_length");
        CHECK(roundtrip.source_key.empty());
        REQUIRE(roundtrip.pipeline.steps.size() == 1U);
        CHECK(roundtrip.pipeline.steps[0].transform_name == "CalculateLineLength");
    }

    // 2. Invalid direct step on LineData rows (IntervalMetric expects ClockTicksInterval, not Line2D)
    ColumnSpec invalid_metric;
    invalid_metric.name = "bad_metric";
    invalid_metric.pipeline.steps.push_back(
            PipelineStepDescriptor{.step_id = "m", .transform_name = "IntervalMetric"});
    {
        ColumnConfigDialog dialog(dm, row_source, invalid_metric);
        QString diag;
        CHECK_FALSE(dialog.validateCurrentSpec(&diag));
    }

    // 3. External AnalogTimeSeries source on non-interval LineData rows requires a window_pipeline
    ColumnSpec missing_win;
    missing_win.name = "bad_gather";
    missing_win.source_key = "lfp";
    missing_win.pipeline.range_reduction = RangeReductionStepDescriptor{.reduction_name = "MeanValue"};
    {
        ColumnConfigDialog dialog(dm, row_source, missing_win);
        CHECK_FALSE(dialog.validateCurrentSpec());
    }

    // 4. Adding EntityTimestamp -> TickToInterval window_pipeline makes external gather valid
    ColumnSpec valid_win = missing_win;
    PipelineDescriptor win_desc;
    win_desc.steps.push_back(PipelineStepDescriptor{.step_id = "ts", .transform_name = "EntityTimestamp"});
    win_desc.steps.push_back(PipelineStepDescriptor{.step_id = "w", .transform_name = "TickToInterval"});
    valid_win.window_pipeline = std::move(win_desc);
    valid_win.half_open = true;
    {
        ColumnConfigDialog dialog(dm, row_source, valid_win);
        CHECK(dialog.validateCurrentSpec());
        CHECK(dialog.getColumnSpec().half_open);
    }
}

TEST_CASE("TensorDesigner loads shifted interval-start DesignSpec and builds expected tensor",
          "[DataInspector][TensorDesigner]") {
    QtAppFixture const qt;

    auto data_manager = std::make_shared<DataManager>();
    REQUIRE(data_manager->setTime(TimeKey("time"), makeIdentityTimeFrame(100), true));
    data_manager->setData<AnalogTimeSeries>("signal", makeLinearAnalog(100), TimeKey("time"));
    data_manager->setData<DigitalIntervalSeries>(
            "intervals",
            makeIntervals({{10, 20}, {50, 60}}),
            TimeKey("time"));

    TensorDesigner designer(data_manager);
    designer.show();
    QApplication::processEvents();

    std::string const json = R"({
        "tensor_key": "ui_shifted_onset_tensor",
        "row_source": { "kind": "DataContainer", "data_key": "intervals" },
        "columns": [
            {
                "name": "signal_at_shifted_start",
                "pipeline": {
                    "steps": [
                        { "step_id": "start", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 2 } },
                        { "step_id": "smp",   "transform_name": "SampleAtTick",   "parameters": { "source_key": "signal", "offset": 0 } }
                    ]
                }
            }
        ]
    })";

    REQUIRE(designer.fromJson(json));
    REQUIRE(designer.tensorKey() == "ui_shifted_onset_tensor");

    QSignalSpy spy(&designer, &TensorDesigner::tensorCreated);
    auto * build_button = findBuildTensorButton(designer);
    REQUIRE(build_button != nullptr);

    build_button->click();
    drainDeferredQtEvents();

    REQUIRE(spy.count() == 1);
    auto tensor = data_manager->getData<TensorData>("ui_shifted_onset_tensor");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == 2U);
    REQUIRE(tensor->numColumns() == 1U);

    auto const values = tensor->getColumn(0);
    REQUIRE(values.size() == 2U);
    CHECK_THAT(values[0], WithinAbs(12.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(52.0, 0.01));

    // Committed provenance OpNode uses canonical DesignSpec JSON
    auto const * reg = data_manager->getEntityRegistry();
    REQUIRE(reg != nullptr);
    auto const op = reg->findProducerOp(reg->versionedId(data_manager->resolveDataKey("ui_shifted_onset_tensor")));
    REQUIRE(op.has_value());
    if (op.has_value()) {
        CHECK(Neuralyzer::TensorDesign::parseDesignSpecJson(op->steps.front().params_json).has_value());
    }
}

TEST_CASE("TensorDesigner loads TimeFrame and EntityGroup row configs and builds expected tensors",
          "[DataInspector][TensorDesigner]") {
    QtAppFixture const qt;

    auto data_manager = std::make_shared<DataManager>();
    REQUIRE(data_manager->setTime(TimeKey("frame"), makeIdentityTimeFrame(4), true));
    data_manager->setData<AnalogTimeSeries>("signal", makeLinearAnalog(5), TimeKey("frame"));
    data_manager->setData<DigitalEventSeries>("u0", makeEventSeries({0, 1}), TimeKey("frame"));
    data_manager->setData<DigitalEventSeries>("u1", makeEventSeries({1, 2, 3}), TimeKey("frame"));

    TensorDesigner designer(data_manager);
    designer.show();
    QApplication::processEvents();

    // 1. TimeFrame row source
    std::string const tf_json = R"({
        "tensor_key": "ui_timeframe_tensor",
        "row_source": { "kind": "TimeFrame", "time_key": "frame" },
        "columns": [
            {
                "name": "signal_value",
                "source_key": "signal",
                "pipeline": { "steps": [] }
            }
        ]
    })";

    REQUIRE(designer.fromJson(tf_json));
    REQUIRE(designer.tensorKey() == "ui_timeframe_tensor");

    QSignalSpy spy(&designer, &TensorDesigner::tensorCreated);
    auto * build_button = findBuildTensorButton(designer);
    REQUIRE(build_button != nullptr);

    build_button->click();
    drainDeferredQtEvents();

    REQUIRE(spy.count() == 1);
    auto tensor = data_manager->getData<TensorData>("ui_timeframe_tensor");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == 5U);
    CHECK(tensor->getColumn(0) == std::vector<float>{0.0f, 1.0f, 2.0f, 3.0f, 4.0f});

    // 2. EntityGroup ContainerCohort row source
    auto * groups = data_manager->getEntityGroupManager();
    REQUIRE(groups != nullptr);
    GroupId const cohort_id = groups->createContainerCohort("units", DM_DataType::DigitalEvent);
    groups->addEntitiesToGroup(
            cohort_id,
            std::vector<EntityId>{
                    data_manager->resolveDataKey("u0"),
                    data_manager->resolveDataKey("u1")});

    std::string const grp_json =
            R"({"tensor_key":"ui_cohort_tensor","row_source":{"kind":"EntityGroup","group_id":)" +
            std::to_string(cohort_id.id) +
            R"(},"columns":[{"name":"spike_count","pipeline":{"range_reduction":{"reduction_name":"EventCount"}}}]})";

    spy.clear();
    REQUIRE(designer.fromJson(grp_json));
    build_button->click();
    drainDeferredQtEvents();

    REQUIRE(spy.count() == 1);
    auto cohort_tensor = data_manager->getData<TensorData>("ui_cohort_tensor");
    REQUIRE(cohort_tensor != nullptr);
    CHECK(cohort_tensor->getColumn("spike_count") == std::vector<float>{2.0f, 3.0f});
}

TEST_CASE("TensorInspector builds contact_0 spikes_1 cross-timeframe validation scenario",
          "[DataInspector][TensorDesigner][validation][contact_0]") {
    QtAppFixture const qt;

    auto data_manager = std::make_shared<DataManager>();
    REQUIRE(data_manager->setTime(TimeKey("time"), makeIdentityTimeFrame(1000), true));
    REQUIRE(data_manager->setTime(TimeKey("master"), makeIdentityTimeFrame(1000), true));

    auto const contact_0 = makeIntervals({{100, 120}, {200, 230}});
    auto const spikes_1 = makeEventSeries({95, 105, 112, 190, 205, 220});
    data_manager->setData<DigitalIntervalSeries>("contact_0", contact_0, TimeKey("time"));
    data_manager->setData<DigitalEventSeries>("spikes_1", spikes_1, TimeKey("master"));

    auto state = std::make_shared<DataInspectorState>();
    auto view = std::make_unique<DataInspectorViewWidget>(data_manager, nullptr);
    view->setState(state);

    SelectionContext selection_context;
    auto props = std::make_unique<DataInspectorPropertiesWidget>(data_manager, nullptr, nullptr);
    props->setState(state);
    props->setViewWidget(view.get());
    props->setSelectionContext(&selection_context);

    data_manager->setData<TensorData>("placeholder", makePlaceholderTensor(), TimeKey("time"));
    props->inspectData(QStringLiteral("placeholder"));
    drainDeferredQtEvents();

    auto * inspector = props->findChild<TensorInspector *>();
    REQUIRE(inspector != nullptr);
    auto * designer = inspector->designer();
    REQUIRE(designer != nullptr);

    std::string const json = R"({
        "tensor_key": "test",
        "row_source": { "kind": "DataContainer", "data_key": "contact_0" },
        "columns": [
            {
                "preset": "trial_relative_event_count",
                "row_modifier": "bind_interval_start",
                "parameters": {
                    "output_name": "spike_presence",
                    "source_key": "spikes_1",
                    "window_start": 0.0,
                    "window_end": 15.0
                }
            }
        ]
    })";

    REQUIRE(designer->fromJson(json));
    REQUIRE(designer->tensorKey() == "test");

    CoutCapture cout_capture;
    QSignalSpy created_spy(designer, &TensorDesigner::tensorCreated);
    auto * build_button = findBuildTensorButton(*designer);
    REQUIRE(build_button != nullptr);

    SelectionSource const selection_source{
            .editor_instance_id = EditorInstanceId(QStringLiteral("feature_table_test")),
            .widget_id = QStringLiteral("feature_table")};

    build_button->click();
    selection_context.setSelectedData(SelectedDataKey(QStringLiteral("contact_0")), selection_source);
    selection_context.setSelectedData(SelectedDataKey(QStringLiteral("test")), selection_source);
    drainDeferredQtEvents();

    REQUIRE(created_spy.count() == 1);
    REQUIRE(data_manager->getType("test") == DM_DataType::Tensor);
    REQUIRE_FALSE(data_manager->getTimeKey("test").empty());
    REQUIRE(data_manager->getTimeKey("test").str() == "time");
    REQUIRE(state->inspectedDataKey() == QStringLiteral("test"));

    auto * tensor_view = dynamic_cast<TensorDataView *>(view->currentView());
    REQUIRE(tensor_view != nullptr);
    REQUIRE(tensor_view->tableView()->model()->rowCount() == static_cast<int>(contact_0->size()));

    auto tensor = data_manager->getData<TensorData>("test");
    REQUIRE(tensor != nullptr);
    REQUIRE(tensor->numRows() == contact_0->size());
    REQUIRE(tensor->numColumns() == 1U);

    auto const values = tensor->getColumn(0);
    REQUIRE(values.size() == contact_0->size());
    CHECK_THAT(values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(values[1], WithinAbs(1.0, 0.01));

    CHECK(cout_capture.str().find("Unsupported feature type") == std::string::npos);
    REQUIRE(data_manager->getType("test") != DM_DataType::Unknown);

    // Rebuild the same key while inspecting it (exercises CompiledTensorDesignPlan::rebuildLazy).
    created_spy.clear();
    build_button->click();
    drainDeferredQtEvents();

    REQUIRE(created_spy.count() == 1);
    REQUIRE(data_manager->getType("test") == DM_DataType::Tensor);
    REQUIRE(state->inspectedDataKey() == QStringLiteral("test"));
    REQUIRE(props->findChild<TensorInspector *>() != nullptr);

    auto rebuilt = data_manager->getData<TensorData>("test");
    REQUIRE(rebuilt != nullptr);
    auto const rebuilt_values = rebuilt->getColumn(0);
    REQUIRE(rebuilt_values.size() == contact_0->size());
    CHECK_THAT(rebuilt_values[0], WithinAbs(2.0, 0.01));
    CHECK_THAT(rebuilt_values[1], WithinAbs(1.0, 0.01));

    REQUIRE(tensor_view->tableView()->model()->rowCount() == static_cast<int>(contact_0->size()));
}
