/**
 * @file MediaLine_Widget.integration.test.cpp
 * @brief Integration tests for MediaLine_Widget line editing functionality
 * 
 * These tests verify that:
 * 1. Points can be added to a line by clicking in the media widget
 */

#include "Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.hpp"
#include "Core/LineEditOperations.hpp"
#include "Media_Widget/Core/MediaWidgetState.hpp"
#include "Media_Widget/MediaWidgetRegistration.hpp"
#include "Media_Widget/Rendering/Media_Window/Media_Window.hpp"
#include "Media_Widget/UI/MediaPropertiesWidget.hpp"
#include "Media_Widget/UI/Media_Widget.hpp"
#include "Media_Widget/UI/Tools/MediaToolId.hpp"

#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "DataManager/DataManager.hpp"
#include "EditorState/EditorRegistry.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Feature_Table_Widget/Feature_Table_Widget.hpp"
#include "Lines/Line_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QComboBox>
#include <QStackedWidget>
#include <QTableWidget>

#include <array>
#include <memory>
#include <numeric>
#include <vector>

namespace {

/**
 * @brief Helper to ensure QApplication exists for GUI tests
 */
QApplication * ensureQApplication() {
    if (!QApplication::instance()) {
        static int argc = 1;
        static char app_name[] = "test";
        static std::array<char *, 1> argv = {app_name};
        new QApplication(argc, argv.data());
    }
    return qobject_cast<QApplication *>(QApplication::instance());
}

/**
 * @brief Helper to create a DataManager with a TimeFrame and LineData
 */
std::shared_ptr<DataManager> createDataManagerWithLine(
        std::string const & line_key,
        int num_frames,
        ImageSize const & image_size) {

    auto dm = std::make_shared<DataManager>();

    // Create timeframe
    std::vector<int> t(num_frames);
    std::iota(t.begin(), t.end(), 0);
    auto tf = std::make_shared<TimeFrame>(t);
    dm->setTime(TimeKey("time"), tf, true);

    // Create line data
    dm->setData<LineData>(line_key, TimeKey("time"));
    auto line_data = dm->getData<LineData>(line_key);
    if (line_data) {
        line_data->setImageSize(image_size);
    }

    return dm;
}

/**
 * @brief Helper to select a line feature in MediaPropertiesWidget
 * @return Pointer to the MediaLine_Widget after selection
 */
MediaLine_Widget * selectLineFeature(
        MediaPropertiesWidget & widget,
        std::string const & line_key,
        QApplication * app) {

    auto feature_table = widget.findChild<Feature_Table_Widget *>("feature_table_widget");
    if (!feature_table) return nullptr;

    feature_table->populateTable();
    app->processEvents();

    auto table = feature_table->findChild<QTableWidget *>("available_features_table");
    if (!table) return nullptr;

    // Find feature column
    int featureColumnIndex = 0;
    for (int c = 0; c < table->columnCount(); ++c) {
        auto * headerItem = table->horizontalHeaderItem(c);
        if (headerItem && headerItem->text() == QString("Feature")) {
            featureColumnIndex = c;
            break;
        }
    }

    // Find line row
    int line_row = -1;
    for (int r = 0; r < table->rowCount(); ++r) {
        auto * item = table->item(r, featureColumnIndex);
        if (item && item->text() == QString::fromStdString(line_key)) {
            line_row = r;
            break;
        }
    }
    if (line_row < 0) return nullptr;

    // Select the feature
    QMetaObject::invokeMethod(
            feature_table,
            "_highlightFeature",
            Qt::DirectConnection,
            Q_ARG(int, line_row),
            Q_ARG(int, featureColumnIndex));
    app->processEvents();

    // Get the line widget from stacked widget (index 2 for lines)
    auto stack = widget.findChild<QStackedWidget *>("stackedWidget");
    if (!stack || stack->currentIndex() != 2) return nullptr;

    auto line_widget = qobject_cast<MediaLine_Widget *>(stack->widget(2));
    if (line_widget) {
        line_widget->show();
        app->processEvents();
    }
    return line_widget;
}

/**
 * @brief Activate the Pen toolbar tool for selected-line editing
 */
void enablePenTool(MediaWidgetState * state) {
    REQUIRE(state != nullptr);
    state->setActiveMediaTool(MediaToolId::Pen);
}

void setPenNewLineTarget(MediaWidgetState * state, std::string const & line_key) {
    REQUIRE(state != nullptr);
    LineInteractionPrefs prefs = state->linePrefs();
    prefs.pen_target_mode = PenLineTargetMode::NewLine;
    prefs.pen_new_line_key = line_key;
    state->setLinePrefs(prefs);
}

EntityId selectedLineEntityId(Media_Window const * media_window) {
    if (media_window == nullptr) {
        return EntityId(0);
    }
    auto const selected = media_window->getSelectedEntities();
    if (selected.empty()) {
        return EntityId(0);
    }
    return *selected.begin();
}

void enableEraserTool(MediaWidgetState * state, int radius_px = 15) {
    REQUIRE(state != nullptr);
    EraserToolPrefs prefs = state->eraserPrefs();
    prefs.radius_px = radius_px;
    state->setEraserPrefs(prefs);
    state->setActiveMediaTool(MediaToolId::Eraser);
}

void enableSmoothTool(MediaWidgetState * state, int radius_px = 15) {
    REQUIRE(state != nullptr);
    SmoothToolPrefs prefs = state->smoothPrefs();
    prefs.radius_px = radius_px;
    prefs.algorithm = LineSmoothAlgorithm::MovingAverage;
    prefs.strength = 2;
    state->setSmoothPrefs(prefs);
    state->setActiveMediaTool(MediaToolId::Smooth);
}

constexpr Qt::KeyboardModifiers kPenAppendModifier = Qt::ControlModifier;

/**
 * @brief Simulate a click with modifiers on a MediaLine_Widget
 * 
 * @param line_widget The MediaLine_Widget to interact with
 * @param x_media X coordinate in media space
 * @param y_media Y coordinate in media space
 * @param modifiers Keyboard modifiers (Ctrl+click append, plain click new line, Alt+click delete)
 */
void simulateLineClick(MediaLine_Widget * line_widget,
                       qreal x_media,
                       qreal y_media,
                       Qt::KeyboardModifiers modifiers) {
    if (!line_widget) return;

    QMetaObject::invokeMethod(line_widget, "_clickedInVideoWithModifiers",
                              Qt::DirectConnection,
                              Q_ARG(qreal, x_media),
                              Q_ARG(qreal, y_media),
                              Q_ARG(Qt::KeyboardModifiers, modifiers));
}

void simulateLineEraserStroke(MediaLine_Widget * line_widget,
                              std::vector<std::pair<qreal, qreal>> const & points) {
    if (!line_widget || points.empty()) {
        return;
    }

    simulateLineClick(line_widget, points.front().first, points.front().second, Qt::NoModifier);

    for (size_t i = 1; i < points.size(); ++i) {
        QMetaObject::invokeMethod(line_widget,
                                  "_mouseMovedInVideo",
                                  Qt::DirectConnection,
                                  Q_ARG(qreal, points[i].first),
                                  Q_ARG(qreal, points[i].second));
    }

    QMetaObject::invokeMethod(line_widget, "_mouseReleasedInVideo", Qt::DirectConnection);
}

void simulateLineSmoothStroke(MediaLine_Widget * line_widget,
                              std::vector<std::pair<qreal, qreal>> const & points) {
    simulateLineEraserStroke(line_widget, points);
}

}// namespace

// ============================================================================
// Line Point Addition Tests
// ============================================================================

TEST_CASE("Points can be added to a line by clicking in media widget",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kNumFrames = 100;
    constexpr int kTargetFrame = 50;

    auto data_manager = createDataManagerWithLine("test_line", kNumFrames, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    // Pre-create a line at the target frame so we can select it
    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    // Create an initial line with a few points
    Line2D initial_line({Point2D<float>{100.0f, 100.0f},
                         Point2D<float>{120.0f, 120.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    // Get the EntityId of the line we just created
    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);

    // Set the current position to the target frame
    TimePosition position(TimeFrameIndex{kTargetFrame}, time_frame);
    state->current_position = position;
    REQUIRE(state->current_position.isValid());
    REQUIRE(state->current_position.index.getValue() == kTargetFrame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        // Activate Pen tool for selected-line editing
        enablePenTool(state.get());

        // Select the line using the scene's selectEntity method
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        // Verify line is selected
        auto selected_entities = media_window->getSelectedEntities();
        REQUIRE_FALSE(selected_entities.empty());
        REQUIRE(selected_entities.count(line_entity_id) > 0);

        // Get initial line point count
        auto line_ref = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref.has_value());
        size_t initial_point_count = line_ref.value().get().size();
        REQUIRE(initial_point_count == 2);

        // Simulate Ctrl+click to append a point with the Pen tool
        constexpr qreal kClickX = 140.0;
        constexpr qreal kClickY = 140.0;
        simulateLineClick(line_widget, kClickX, kClickY, kPenAppendModifier);
        app->processEvents();

        // Verify point was added to the line
        auto line_ref_after = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref_after.has_value());
        size_t final_point_count = line_ref_after.value().get().size();
        REQUIRE(final_point_count > initial_point_count);
        REQUIRE(final_point_count == 3);

        // Verify the new point is at the correct location
        auto const & line = line_ref_after.value().get();
        auto const & last_point = line.back();
        REQUIRE(last_point.x == Catch::Approx(kClickX));
        REQUIRE(last_point.y == Catch::Approx(kClickY));
    }
}

TEST_CASE("Pen tool click can append to the line base",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 50;

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{100.0f, 100.0f},
                         Point2D<float>{120.0f, 120.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    LineInteractionPrefs prefs = state->linePrefs();
    prefs.append_endpoint = LineAppendEndpoint::Base;
    state->setLinePrefs(prefs);

    auto media_window = std::make_unique<Media_Window>(data_manager);
    TimePosition position(TimeFrameIndex{kTargetFrame}, time_frame);
    state->current_position = position;

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        constexpr qreal kClickX = 80.0;
        constexpr qreal kClickY = 80.0;
        simulateLineClick(line_widget, kClickX, kClickY, kPenAppendModifier);
        app->processEvents();

        auto line_ref_after = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref_after.has_value());
        auto const & line = line_ref_after.value().get();
        REQUIRE(line.size() == 3);
        REQUIRE(line.front().x == Catch::Approx(kClickX));
        REQUIRE(line.front().y == Catch::Approx(kClickY));
        REQUIRE(line.back().x == Catch::Approx(120.0f));
        REQUIRE(line.back().y == Catch::Approx(120.0f));
    }
}

TEST_CASE("Eraser tool removes contiguous line vertices within hover radius",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 50;

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{100.0f, 100.0f},
                         Point2D<float>{110.0f, 100.0f},
                         Point2D<float>{120.0f, 100.0f},
                         Point2D<float>{130.0f, 100.0f},
                         Point2D<float>{140.0f, 100.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{kTargetFrame}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enableEraserTool(state.get(), 15);
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        simulateLineEraserStroke(line_widget, {{120.0, 100.0}});
        app->processEvents();

        auto line_ref_after = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref_after.has_value());
        auto const & line = line_ref_after.value().get();
        REQUIRE(line.size() == 2);
        REQUIRE(line.front().x == Catch::Approx(100.0f));
        REQUIRE(line.back().x == Catch::Approx(140.0f));
    }
}

TEST_CASE("Smooth tool smooths selected line vertices within hover radius",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 50;

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{100.0f, 100.0f},
                         Point2D<float>{110.0f, 105.0f},
                         Point2D<float>{120.0f, 100.0f},
                         Point2D<float>{130.0f, 105.0f},
                         Point2D<float>{140.0f, 100.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{kTargetFrame}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enableSmoothTool(state.get(), 15);
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        simulateLineSmoothStroke(line_widget, {{120.0, 102.5}});
        app->processEvents();

        auto line_ref_after = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref_after.has_value());
        auto const & line = line_ref_after.value().get();
        REQUIRE(line.size() == initial_line.size());
        REQUIRE(line.front().x == Catch::Approx(100.0f));
        REQUIRE(line.back().x == Catch::Approx(140.0f));
        REQUIRE(line[2].y != Catch::Approx(100.0f));
    }
}

TEST_CASE("Multiple points can be added to a line",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kNumFrames = 100;
    constexpr int kTargetFrame = 30;

    auto data_manager = createDataManagerWithLine("test_line", kNumFrames, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    // Pre-create a line
    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{50.0f, 50.0f},
                         Point2D<float>{60.0f, 60.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);

    TimePosition position(TimeFrameIndex{kTargetFrame}, time_frame);
    state->current_position = position;

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        // Add first point
        simulateLineClick(line_widget, 70.0, 70.0, kPenAppendModifier);
        app->processEvents();

        // Add second point
        simulateLineClick(line_widget, 80.0, 80.0, kPenAppendModifier);
        app->processEvents();

        // Add third point
        simulateLineClick(line_widget, 90.0, 90.0, kPenAppendModifier);
        app->processEvents();

        // Verify all three points were added
        auto line_ref = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref.has_value());
        REQUIRE(line_ref.value().get().size() == 5);// 2 initial + 3 new
    }
}

TEST_CASE("Adding points to line works at correct time frame",
          "[MediaWidget][MediaLine_Widget][Time][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kNumFrames = 100;
    constexpr int kFrame1 = 20;
    constexpr int kFrame2 = 60;

    auto data_manager = createDataManagerWithLine("test_line", kNumFrames, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    // Pre-create lines at different frames
    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D line1({Point2D<float>{100.0f, 100.0f},
                  Point2D<float>{110.0f, 110.0f}});
    line_data->addAtTime(ClockTicks{kFrame1}, line1, NotifyObservers::No);

    Line2D line2({Point2D<float>{200.0f, 200.0f},
                  Point2D<float>{210.0f, 210.0f}});
    line_data->addAtTime(ClockTicks{kFrame2}, line2, NotifyObservers::No);

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.resize(900, 700);
        props_widget.show();
        app->processEvents();

        auto line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());

        // Add point to line at frame 20
        state->current_position = TimePosition(TimeFrameIndex{kFrame1}, time_frame);
        auto entity_ids_frame1 = line_data->getEntityIdsAtTime(ClockTicks{kFrame1});
        REQUIRE_FALSE(entity_ids_frame1.empty());
        media_window->selectEntity(entity_ids_frame1[0], "test_line", "line");
        app->processEvents();

        simulateLineClick(line_widget, 120.0, 120.0, kPenAppendModifier);
        app->processEvents();

        // Add point to line at frame 60
        state->current_position = TimePosition(TimeFrameIndex{kFrame2}, time_frame);
        auto entity_ids_frame2 = line_data->getEntityIdsAtTime(ClockTicks{kFrame2});
        REQUIRE_FALSE(entity_ids_frame2.empty());
        media_window->selectEntity(entity_ids_frame2[0], "test_line", "line");
        app->processEvents();

        simulateLineClick(line_widget, 220.0, 220.0, kPenAppendModifier);
        app->processEvents();

        // Verify both lines have the correct point counts
        auto line1_ref = line_data->getDataByEntityId(entity_ids_frame1[0]);
        REQUIRE(line1_ref.has_value());
        REQUIRE(line1_ref.value().get().size() == 3);// 2 initial + 1 new

        auto line2_ref = line_data->getDataByEntityId(entity_ids_frame2[0]);
        REQUIRE(line2_ref.has_value());
        REQUIRE(line2_ref.value().get().size() == 3);// 2 initial + 1 new
    }
}

// ============================================================================
// Full Integration Test
// ============================================================================

TEST_CASE("Full integration: EditorRegistry creation with line point addition",
          "[MediaWidget][MediaLine_Widget][EditorRegistry][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kNumFrames = 100;
    constexpr int kTargetFrame = 42;

    auto data_manager = createDataManagerWithLine("test_line", kNumFrames, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));

    // Pre-create a line
    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{150.0f, 150.0f},
                         Point2D<float>{160.0f, 160.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId line_entity_id = entity_ids[0];

    // Use EditorRegistry to create the full widget setup
    EditorRegistry registry(nullptr);
    MediaWidgetModule::registerTypes(&registry, data_manager, nullptr);

    auto instance = registry.createEditor(EditorLib::EditorTypeId("MediaWidget"));
    REQUIRE(instance.state != nullptr);
    REQUIRE(instance.view != nullptr);
    REQUIRE(instance.properties != nullptr);

    auto * view = qobject_cast<Media_Widget *>(instance.view);
    auto * props = qobject_cast<MediaPropertiesWidget *>(instance.properties);
    REQUIRE(view != nullptr);
    REQUIRE(props != nullptr);

    // Verify state sharing
    REQUIRE(view->getState().get() == instance.state.get());

    // Simulate loading frame 42
    TimePosition position(TimeFrameIndex{kTargetFrame}, time_frame);
    view->LoadFrame(position);
    app->processEvents();

    // Verify state was updated
    auto media_state = std::dynamic_pointer_cast<MediaWidgetState>(instance.state);
    REQUIRE(media_state != nullptr);
    REQUIRE(media_state->current_position.isValid());
    REQUIRE(media_state->current_position.index.getValue() == kTargetFrame);

    // Now verify that line editing uses this frame
    props->resize(900, 700);
    props->show();
    app->processEvents();

    auto line_widget = selectLineFeature(*props, "test_line", app);
    REQUIRE(line_widget != nullptr);

    enablePenTool(media_state.get());

    // Get Media_Window from the view
    auto * media_window = view->getMediaWindow();
    REQUIRE(media_window != nullptr);

    // Select the line
    media_window->selectEntity(line_entity_id, "test_line", "line");
    app->processEvents();

    // Add a point
    simulateLineClick(line_widget, 170.0, 170.0, kPenAppendModifier);
    app->processEvents();

    // Verify point was added at frame 42
    auto line_ref = line_data->getDataByEntityId(line_entity_id);
    REQUIRE(line_ref.has_value());
    REQUIRE(line_ref.value().get().size() == 3);// 2 initial + 1 new

    auto const & line = line_ref.value().get();
    auto const & last_point = line.back();
    REQUIRE(last_point.x == Catch::Approx(170.0f));
    REQUIRE(last_point.y == Catch::Approx(170.0f));
}

TEST_CASE("Pen tool Alt+click deletes only the nearest vertex",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 10;

    auto data_manager = createDataManagerWithLine("test_line", 50, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{100.0f, 100.0f},
                         Point2D<float>{120.0f, 120.0f},
                         Point2D<float>{140.0f, 140.0f}});
    line_data->addAtTime(ClockTicks{kTargetFrame}, initial_line, NotifyObservers::No);

    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId const line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{kTargetFrame}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.show();
        app->processEvents();

        auto * line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        simulateLineClick(line_widget, 120.0, 120.0, Qt::AltModifier);
        app->processEvents();

        auto line_ref = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref.has_value());
        REQUIRE(line_ref.value().get().size() == 2);

        auto const & line = line_ref.value().get();
        REQUIRE(line[0].x == Catch::Approx(100.0f));
        REQUIRE(line[0].y == Catch::Approx(100.0f));
        REQUIRE(line[1].x == Catch::Approx(140.0f));
        REQUIRE(line[1].y == Catch::Approx(140.0f));
    }
}

TEST_CASE("Pen tool new-line target creates line on empty frame and auto-switches",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 25;

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{kTargetFrame}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.show();
        app->processEvents();

        auto * line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        setPenNewLineTarget(state.get(), "test_line");

        simulateLineClick(line_widget, 150.0, 160.0, Qt::NoModifier);
        app->processEvents();

        auto ids_at_frame = line_data->getEntityIdsAtTime(ClockTicks{kTargetFrame});
        REQUIRE_FALSE(ids_at_frame.empty());
        EntityId const new_entity_id = ids_at_frame[0];

        auto selected_entities = media_window->getSelectedEntities();
        REQUIRE(selected_entities.count(new_entity_id) > 0);
        REQUIRE(state->linePrefs().pen_target_mode == PenLineTargetMode::SelectedLine);
        REQUIRE(state->linePrefs().pen_new_line_key.empty());

        auto line_ref = line_data->getDataByEntityId(new_entity_id);
        REQUIRE(line_ref.has_value());
        REQUIRE(line_ref.value().get().size() == 1);
        REQUIRE(line_ref.value().get().front().x == Catch::Approx(150.0f));
        REQUIRE(line_ref.value().get().front().y == Catch::Approx(160.0f));

        simulateLineClick(line_widget, 170.0, 180.0, kPenAppendModifier);
        app->processEvents();

        auto line_ref_after = line_data->getDataByEntityId(new_entity_id);
        REQUIRE(line_ref_after.has_value());
        REQUIRE(line_ref_after.value().get().size() == 2);
    }
}

TEST_CASE("Pen tool new-line target can create a second line on the same frame",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    constexpr int kTargetFrame = 30;

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{kTargetFrame}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.show();
        app->processEvents();

        auto * line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        setPenNewLineTarget(state.get(), "test_line");
        simulateLineClick(line_widget, 10.0, 10.0, Qt::NoModifier);
        app->processEvents();

        EntityId const first_line_id = selectedLineEntityId(media_window.get());
        REQUIRE(first_line_id != EntityId(0));

        setPenNewLineTarget(state.get(), "test_line");
        simulateLineClick(line_widget, 20.0, 20.0, Qt::NoModifier);
        app->processEvents();

        EntityId const second_line_id = selectedLineEntityId(media_window.get());
        REQUIRE(second_line_id != EntityId(0));
        REQUIRE(first_line_id != second_line_id);
    }
}

TEST_CASE("Pen append is blocked when selected line is not on current frame",
          "[MediaWidget][MediaLine_Widget][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    qRegisterMetaType<qreal>("qreal");
    qRegisterMetaType<Qt::KeyboardModifiers>("Qt::KeyboardModifiers");

    auto data_manager = createDataManagerWithLine("test_line", 100, {640, 480});
    auto time_frame = data_manager->getTime(TimeKey("time"));
    REQUIRE(time_frame != nullptr);

    auto line_data = data_manager->getData<LineData>("test_line");
    REQUIRE(line_data != nullptr);

    Line2D initial_line({Point2D<float>{50.0f, 50.0f}, Point2D<float>{60.0f, 60.0f}});
    line_data->addAtTime(ClockTicks{10}, initial_line, NotifyObservers::No);
    auto entity_ids = line_data->getEntityIdsAtTime(ClockTicks{10});
    REQUIRE_FALSE(entity_ids.empty());
    EntityId const line_entity_id = entity_ids[0];

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{20}, time_frame);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.show();
        app->processEvents();

        auto * line_widget = selectLineFeature(props_widget, "test_line", app);
        REQUIRE(line_widget != nullptr);

        enablePenTool(state.get());
        media_window->selectEntity(line_entity_id, "test_line", "line");
        app->processEvents();

        simulateLineClick(line_widget, 70.0, 70.0, Qt::NoModifier);
        app->processEvents();

        auto line_ref = line_data->getDataByEntityId(line_entity_id);
        REQUIRE(line_ref.has_value());
        REQUIRE(line_ref.value().get().size() == 2);
    }
}

TEST_CASE("MediaLine_Widget routes move and copy across clocks preserving EntityId and group membership",
          "[MediaWidget][MediaLine_Widget][Commands][Integration]") {
    auto * app = ensureQApplication();
    REQUIRE(app != nullptr);

    auto data_manager = std::make_shared<DataManager>();

    // Two distinct clocks: master has ticks 0,1,2,...,99; coarse has ticks 0,2,4,...,98
    std::vector<int> master_times(100);
    std::ranges::iota(master_times, 0);
    auto master_tf = std::make_shared<TimeFrame>(master_times);
    data_manager->setTime(TimeKey("master"), master_tf, true);

    std::vector<int> coarse_times;
    coarse_times.reserve(50);
    for (int i = 0; i < 100; i += 2) {
        coarse_times.push_back(i);
    }
    auto coarse_tf = std::make_shared<TimeFrame>(coarse_times);
    data_manager->setTime(TimeKey("coarse"), coarse_tf, true);

    auto src_lines_builder = LineData::builder();
    src_lines_builder.append(
            TimeFrameIndex{20},
            Line2D({Point2D<float>{10.0f, 15.0f}, Point2D<float>{30.0f, 35.0f}}));
    src_lines_builder.append(
            TimeFrameIndex{40},
            Line2D({Point2D<float>{50.0f, 55.0f}, Point2D<float>{70.0f, 75.0f}}));
    auto src_lines = std::move(src_lines_builder).build();
    src_lines->setImageSize({.width = 640, .height = 480});
    data_manager->setData<LineData>("src_lines", src_lines, TimeKey("master"));

    auto dst_lines = std::make_shared<LineData>();
    dst_lines->setImageSize({.width = 640, .height = 480});
    data_manager->setData<LineData>("dst_lines", dst_lines, TimeKey("coarse"));

    EntityId const moved_id = src_lines->getEntityIdsAtTime(ClockTicks{20})[0];
    EntityId const copied_id = src_lines->getEntityIdsAtTime(ClockTicks{40})[0];
    REQUIRE(moved_id != EntityId(0));
    REQUIRE(copied_id != EntityId(0));

    auto * egm = data_manager->getEntityGroupManager();
    REQUIRE(egm != nullptr);
    GroupId const gid = egm->createGroup("WhiskerGroup");
    REQUIRE(egm->addEntityToGroup(gid, moved_id));

    commands::CommandDispatcher dispatcher(data_manager);
    commands::CommandRecorder recorder;
    dispatcher.addObserver(&recorder);

    auto state = std::make_shared<MediaWidgetState>();
    auto media_window = std::make_unique<Media_Window>(data_manager);
    state->current_position = TimePosition(TimeFrameIndex{20}, master_tf);

    {
        MediaPropertiesWidget props_widget(state, data_manager, media_window.get());
        props_widget.setCommandDispatcher(&dispatcher);
        props_widget.show();
        QCoreApplication::processEvents();

        auto * line_widget = selectLineFeature(props_widget, "src_lines", app);
        REQUIRE(line_widget != nullptr);

        // 1. Copy line at master frame 40 -> coarse frame 20
        media_window->selectEntity(copied_id, "src_lines", "line");
        QCoreApplication::processEvents();
        bool const copied_ok = QMetaObject::invokeMethod(
                line_widget,
                "_copyLineToTarget",
                Qt::DirectConnection,
                Q_ARG(std::string, std::string("dst_lines")));
        REQUIRE(copied_ok);
        REQUIRE(src_lines->getAtTime(ClockTicks{40}, ClockLookupMode::Exact).size() == 1);
        REQUIRE(dst_lines->getAtTime(ClockTicks{40}, ClockLookupMode::Exact).size() == 1);
        REQUIRE(dst_lines->getEntityIdsAtTime(ClockTicks{40}, ClockLookupMode::Exact)[0] != copied_id);
        REQUIRE(recorder.size() == 1);
        REQUIRE(recorder.trace()[0].command_name == "CopyByEntityIds");

        // 2. Move line at master frame 20 -> coarse frame 10, preserving EntityId & GroupId
        media_window->clearAllSelections();
        media_window->selectEntity(moved_id, "src_lines", "line");
        QCoreApplication::processEvents();
        bool const moved_ok = QMetaObject::invokeMethod(
                line_widget,
                "_moveLineToTarget",
                Qt::DirectConnection,
                Q_ARG(std::string, std::string("dst_lines")));
        REQUIRE(moved_ok);
        REQUIRE(src_lines->getAtTime(ClockTicks{20}, ClockLookupMode::Exact).empty());
        REQUIRE(dst_lines->getAtTime(ClockTicks{20}, ClockLookupMode::Exact).size() == 1);
        REQUIRE(dst_lines->getEntityIdsAtTime(ClockTicks{20}, ClockLookupMode::Exact)[0] == moved_id);
        REQUIRE(egm->isEntityInGroup(gid, moved_id));
        REQUIRE(media_window->getSelectedEntities().empty());
        REQUIRE(recorder.size() == 2);
        REQUIRE(recorder.trace()[1].command_name == "MoveByEntityIds");

        props_widget.setCommandDispatcher(nullptr);
    }

    dispatcher.removeObserver(&recorder);
}
