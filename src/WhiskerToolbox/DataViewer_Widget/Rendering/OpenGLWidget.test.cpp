#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "DataManager/DataManager.hpp"
#include "OpenGLWidget.hpp"
#include "SVGExporter.hpp"
#include "TransformComposers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "CorePlotting/Interaction/DataCoordinates.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Interaction/DataViewerInteractionManager.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QSignalSpy>

#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

using Catch::Matchers::WithinAbs;

TEST_CASE("DataViewer composeAnalogYTransform ignores intrinsic scale", "[DataViewer][Scaling]") {
    CorePlotting::SeriesLayout const layout{
            "analog_0",
            CorePlotting::LayoutTransform{-0.5f, 0.5f},
            0};

    auto const with_intrinsic_1 = DataViewer::composeAnalogYTransform(
            layout,
            0.0f,
            2.0f,
            1.0f,
            1.0f,
            0.0f,
            1.0f,
            0.8f);

    auto const with_intrinsic_small = DataViewer::composeAnalogYTransform(
            layout,
            0.0f,
            2.0f,
            0.001f,
            1.0f,
            0.0f,
            1.0f,
            0.8f);

    REQUIRE_THAT(with_intrinsic_1.gain, WithinAbs(with_intrinsic_small.gain, 1e-6f));
    REQUIRE_THAT(with_intrinsic_1.offset, WithinAbs(with_intrinsic_small.offset, 1e-6f));
}

TEST_CASE("DataViewer composeAnalogYTransform maps ±3σ to lane amplitude", "[DataViewer][Scaling]") {
    CorePlotting::SeriesLayout const layout{
            "analog_0",
            CorePlotting::LayoutTransform{0.0f, 0.25f},
            0};

    auto const transform = DataViewer::composeAnalogYTransform(
            layout,
            0.0f,
            4.0f,
            1.0f,
            1.0f,
            0.0f,
            1.0f,
            0.8f);

    float const y_low = transform.apply(-12.0f);// -3σ
    float const y_high = transform.apply(12.0f);// +3σ
    float const expected_span = 2.0f * layout.y_transform.gain * 0.8f;

    REQUIRE_THAT(y_high - y_low, WithinAbs(expected_span, 1e-5f));
}

TEST_CASE("DataViewer computeEventGlyphSize keeps event height stable", "[DataViewer][Scaling]") {
    CorePlotting::SeriesLayout const layout{
            "event_0",
            CorePlotting::LayoutTransform{0.0f, 0.2f},
            0};

    auto const y_transform_g1 = DataViewer::composeEventYTransform(layout, 0.95f, 1.0f);
    auto const y_transform_g10 = DataViewer::composeEventYTransform(layout, 0.95f, 10.0f);

    float const glyph_size_g1 = DataViewer::computeEventGlyphSize(
            y_transform_g1,
            layout.y_transform.gain,
            0.05f,
            0.95f,
            1.0f);

    float const glyph_size_g10 = DataViewer::computeEventGlyphSize(
            y_transform_g10,
            layout.y_transform.gain,
            0.05f,
            0.95f,
            1.0f);

    float const world_height_g1 = glyph_size_g1 * y_transform_g1.gain;
    float const world_height_g10 = glyph_size_g10 * y_transform_g10.gain;
    float const expected_world_height = 0.05f * 0.95f;

    REQUIRE_THAT(world_height_g1, WithinAbs(expected_world_height, 1e-6f));
    REQUIRE_THAT(world_height_g10, WithinAbs(expected_world_height, 1e-6f));
}

TEST_CASE("OpenGLWidget coalesces layout flushes and skips Y-layout on X-only playback", "[DataViewer][Layout]") {
    std::unique_ptr<QApplication> local_app;
    if (!QApplication::instance()) {
        static int argc = 1;
        static char app_name[] = "test";
        static char * argv[] = {app_name};// NOLINT(misc-const-correctness) — QApplication requires mutable char**
        local_app = std::make_unique<QApplication>(argc, argv);
    }

    // Widget intentionally never shown: paintGL() will not run
    OpenGLWidget widget;
    widget.resize(400, 300);

    std::vector<int> const times{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    auto const tf = std::make_shared<TimeFrame>(times);
    widget.setMasterTimeFrame(tf);
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents();
    REQUIRE_FALSE(widget.isLayoutDirty());

    QSignalSpy layout_spy(&widget, &OpenGLWidget::layoutUpdated);

    // Adding 3 series in one event-loop turn must coalesce into 1 layout recomputation
    for (int ch = 0; ch < 3; ++ch) {
        std::vector<float> values{0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 0.5f, -0.5f, 1.5f, -1.5f, 0.0f};
        std::vector<TimeFrameIndex> indices;
        indices.reserve(values.size());
        for (size_t i = 0; i < values.size(); ++i) {
            indices.emplace_back(static_cast<int64_t>(i));
        }
        auto series = std::make_shared<AnalogTimeSeries>(std::move(values), std::move(indices));
        series->setTimeFrame(tf);
        widget.addAnalogTimeSeries("ch_" + std::to_string(ch), std::move(series));
    }

    REQUIRE(widget.isLayoutDirty());
    REQUIRE(layout_spy.count() == 0);

    QApplication::processEvents();
    QCoreApplication::sendPostedEvents();
    REQUIRE_FALSE(widget.isLayoutDirty());
    REQUIRE(layout_spy.count() == 1);
    REQUIRE(widget.layoutResponse().layouts.size() == 3);

    // X-only timeline playback must NOT mark Y-layout dirty or emit layoutUpdated
    layout_spy.clear();
    widget.updateCanvas(TimeFrameIndex{5});
    REQUIRE_FALSE(widget.isLayoutDirty());
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents();
    REQUIRE(layout_spy.count() == 0);

    // Synchronous queries while dirty (before processEvents) must demand-flush safely
    widget.state()->setMarginFactor(0.75f);
    REQUIRE(widget.isLayoutDirty());
    float const val = widget.canvasYToAnalogValue(150.0f, "ch_0");
    REQUIRE(std::isfinite(val));
    REQUIRE_FALSE(widget.isLayoutDirty());

    widget.state()->setMarginFactor(0.85f);
    REQUIRE(widget.isLayoutDirty());
    SVGExporter exporter(&widget);
    QString const svg = exporter.exportToSVG();
    REQUIRE_FALSE(svg.isEmpty());
    REQUIRE_FALSE(widget.isLayoutDirty());
}

TEST_CASE("OpenGLWidget routes interval create and modify through CommandDispatcher",
          "[DataViewer][Commands][Intervals]") {
    if (!QApplication::instance()) {
        static int argc = 1;
        static char app_name[] = "test";
        static char * argv[] = {app_name};// NOLINT(misc-const-correctness) — QApplication requires mutable char**
        new QApplication(argc, argv);     // NOLINT — intentionally leaked for process lifetime
    }

    auto dm = std::make_shared<DataManager>();
    // Large timeframe to verify O(log N + K) interval modification without frame-by-frame loops
    std::vector<int> times(200001);
    std::ranges::iota(times, 0);
    auto tf = std::make_shared<TimeFrame>(times);
    dm->setTime(TimeKey("time"), tf, true);

    auto intervals = std::make_shared<DigitalIntervalSeries>();
    dm->setData<DigitalIntervalSeries>("epochs", intervals, TimeKey("time"));

    commands::CommandDispatcher dispatcher(dm);
    commands::CommandRecorder recorder;
    dispatcher.addObserver(&recorder);

    OpenGLWidget widget;
    widget.setDataManager(dm);
    widget.setCommandDispatcher(&dispatcher);
    widget.setMasterTimeFrame(tf);
    widget.addDigitalIntervalSeries("epochs", intervals);
    QCoreApplication::processEvents();

    auto * interaction_mgr = widget.findChild<DataViewer::DataViewerInteractionManager *>();
    REQUIRE(interaction_mgr != nullptr);

    // 1. Create a wide interval [100, 150000] -> routes through AddInterval
    auto const create_coords = CorePlotting::Interaction::DataCoordinates::createInterval(
            "epochs", 100, 150000);
    emit interaction_mgr->interactionCompleted(create_coords);
    QCoreApplication::processEvents();

    REQUIRE(intervals->size() == 1);
    REQUIRE(intervals->getStoredInterval(0).start == TimeFrameIndex(100));
    REQUIRE(intervals->getStoredInterval(0).end == TimeFrameIndex(150000));
    REQUIRE(recorder.size() == 1);
    REQUIRE(recorder.trace()[0].command_name == "AddInterval");

    EntityId const created_id = intervals->getStoredEntityId(0);
    REQUIRE(created_id != EntityId(0));

    // 2. Modify the wide interval to [250, 180000] -> routes through DeleteByEntityIds + AddInterval
    auto const modify_coords = CorePlotting::Interaction::DataCoordinates::modifyInterval(
            "epochs", created_id, 250, 180000);
    emit interaction_mgr->interactionCompleted(modify_coords);
    QCoreApplication::processEvents();

    REQUIRE(intervals->size() == 1);
    REQUIRE(intervals->getStoredInterval(0).start == TimeFrameIndex(250));
    REQUIRE(intervals->getStoredInterval(0).end == TimeFrameIndex(180000));
    REQUIRE(recorder.size() == 3);
    REQUIRE(recorder.trace()[1].command_name == "DeleteByEntityIds");
    REQUIRE(recorder.trace()[2].command_name == "AddInterval");

    widget.setCommandDispatcher(nullptr);
    dispatcher.removeObserver(&recorder);
}

TEST_CASE("SVGExporter honors ClockTicks auto-cadence gap breaks on hardware-dropout clocks",
          "[DataViewer][SVG][GapDetector]") {
    std::unique_ptr<QApplication> local_app;
    if (!QApplication::instance()) {
        static int argc = 1;
        static char app_name[] = "test";
        static char * argv[] = {app_name};// NOLINT(misc-const-correctness)
        local_app = std::make_unique<QApplication>(argc, argv);
    }

    OpenGLWidget widget;
    widget.resize(400, 300);

    // Non-uniform 10-tick clock with a 200-tick hardware dropout between indices 3 and 4
    std::vector<ClockTicks> const times{
            ClockTicks{0}, ClockTicks{10}, ClockTicks{20}, ClockTicks{30},
            ClockTicks{230}, ClockTicks{240}, ClockTicks{250}, ClockTicks{260}};
    auto const tf = std::make_shared<TimeFrame>(times);
    widget.setMasterTimeFrame(tf);

    std::vector<float> const values{0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1.0f, -1.0f, 0.0f};
    auto series = std::make_shared<AnalogTimeSeries>(values, values.size());
    series->setTimeFrame(tf);
    widget.addAnalogTimeSeries("ch_dropout", std::move(series));
    widget.state()->setTimeWindow(0, 7);
    QCoreApplication::processEvents();

    // Default options should now be DetectGaps + auto_gap_threshold = true (not total_frames/1000)
    auto const * opts = widget.state()->seriesOptions().get<AnalogSeriesOptionsData>(QStringLiteral("ch_dropout"));
    REQUIRE(opts != nullptr);
    REQUIRE(opts->gap_handling == AnalogGapHandlingMode::DetectGaps);
    REQUIRE(opts->auto_gap_threshold == true);

    SVGExporter exporter(&widget);
    QString const svg = exporter.exportToSVG();
    REQUIRE_FALSE(svg.isEmpty());
    // Two separate <polyline> elements must be emitted (one per contiguous segment)
    REQUIRE(svg.count(QStringLiteral("<polyline")) == 2);
}
