#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "DataManager/DataManager.hpp"
#include "OpenGLWidget.hpp"
#include "SVGExporter.hpp"
#include "TransformComposers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CorePlotting/Layout/LayoutTransform.hpp"
#include "CorePlotting/Layout/SeriesLayout.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <QApplication>
#include <QSignalSpy>

#include <cmath>
#include <memory>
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
