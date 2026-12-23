#include "OpenGLWidget.hpp"

#include "Core/DataViewerStateData.hpp"
#include "Core/LayoutRequestBuilder.hpp"
#include "Core/TimeSeriesDataStore.hpp"
#include "DataViewerViewWindow.hpp"
#include "Interaction/DataViewerCoordinates.hpp"
#include "Interaction/DataViewerSelectionManager.hpp"
#include "Interaction/DataViewerTooltipController.hpp"
#include "Ordering/SpikeToAnalogPairingLoader.hpp"
#include "Ordering/SwindaleSpikeSorterLoader.hpp"
#include "Plots/Common/MultiLaneVerticalAxisWidget/Core/MultiLaneVerticalAxisState.hpp"
#include "Plots/Common/MultiLaneVerticalAxisWidget/Core/MultiLaneVerticalAxisStateData.hpp"
#include "SceneBuildingHelpers.hpp"
#include "TransformComposers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "Commands/Identity/DeleteByEntityIds.hpp"
#include "Commands/register_core_commands.hpp"
#include "CorePlotting/CoordinateTransform/SeriesCoordinateQuery.hpp"
#include "CorePlotting/CoordinateTransform/SeriesMatrices.hpp"
#include "CorePlotting/CoordinateTransform/ViewStateData.hpp"
#include "CorePlotting/Interaction/SceneHitTester.hpp"
#include "CorePlotting/Layout/LayoutEngine.hpp"
#include "CorePlotting/SceneGraph/SceneBuilder.hpp"
#include "CoreUtilities/color.hpp"
#include "DataManager/DataManager.hpp"
#include "DataViewer/AnalogTimeSeries/AnalogSeriesHelpers.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "PlottingOpenGL/SceneRenderer.hpp"
#include "PlottingOpenGL/ShaderManager/ShaderManager.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>

#include <QEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLShader>
#include <QPainter>
#include <QPointer>
#include <QToolTip>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <ranges>
#include <unordered_map>

OpenGLWidget::OpenGLWidget(QWidget * parent)
    : QOpenGLWidget(parent),
      _state(std::make_shared<DataViewerState>()) {
    setMouseTracking(true);// Enable mouse tracking for hover events

    connectStateSignals();

    // Initialize data store and connect to state's series options registry
    _data_store = std::make_unique<DataViewer::TimeSeriesDataStore>(this);
    _data_store->setSeriesOptionsRegistry(&_state->seriesOptions());
    connect(_data_store.get(), &DataViewer::TimeSeriesDataStore::layoutDirty, this, [this]() {
        markLayoutDirty();
        _cache_state.series_in_scene.clear();
        updateCanvas(_time);
    });

    // Initialize selection manager
    _selection_manager = std::make_unique<DataViewer::DataViewerSelectionManager>(this);
    connect(_selection_manager.get(), &DataViewer::DataViewerSelectionManager::selectionChanged, this, [this](EntityId id, bool selected) {
        emit entitySelectionChanged(id, selected);
    });
    connect(_selection_manager.get(), &DataViewer::DataViewerSelectionManager::selectionModified, this, [this]() {
        _cache_state.scene_dirty = true;
        updateCanvas(_time);
    });

    // Initialize tooltip controller
    _tooltip_controller = std::make_unique<DataViewer::DataViewerTooltipController>(this);
    _tooltip_controller->setSeriesInfoProvider([this](float canvas_x, float canvas_y) -> std::optional<DataViewer::SeriesInfo> {
        auto result = findSeriesAtPosition(canvas_x, canvas_y);
        if (!result.has_value()) {
            return std::nullopt;
        }
        DataViewer::SeriesInfo info;
        info.type = result->first;
        info.key = result->second;

        // Get analog value if applicable
        if (info.type == "Analog") {
            info.value = canvasYToAnalogValue(canvas_y, info.key);
            info.has_value = true;
        }
        return info;
    });

    // Initialize input handler
    _input_handler = std::make_unique<DataViewer::DataViewerInputHandler>(this);

    // Connect input handler signals
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::panDelta, this, [this](float normalized_dy) {
        // Apply pan delta directly to the state's vertical pan offset
        float const current_pan = _state->verticalPanOffset();
        _state->setVerticalPanOffset(current_pan + normalized_dy);
        update();
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::clicked, this, &OpenGLWidget::mouseClick);
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::hoverCoordinates, this, &OpenGLWidget::mouseHover);
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::entityClicked, this, [this](EntityId id, bool ctrl_pressed) {
        // Delegate to selection manager
        _selection_manager->handleEntityClick(id, ctrl_pressed);
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::intervalEdgeDragRequested, this, [this](CorePlotting::HitTestResult const & hit_result) {
        // Get series color for preview from state
        auto const * opts = _state->seriesOptions().get<DigitalIntervalSeriesOptionsData>(QString::fromStdString(hit_result.series_key));
        if (opts) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            hexToRGB(opts->hex_color(), r, g, b);
            glm::vec4 const fill_color(r, g, b, 0.5f);
            glm::vec4 const stroke_color(r, g, b, 1.0f);
            _interaction_manager->startEdgeDrag(hit_result, fill_color, stroke_color);
        }
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::intervalCreationRequested, this, [this](QString const &, QPoint const & start_pos) {
        // Find first visible digital interval series from state
        for (auto const & [series_key, data]: _data_store->intervalSeries()) {
            auto const * opts = _state->seriesOptions().get<DigitalIntervalSeriesOptionsData>(QString::fromStdString(series_key));
            if (opts && opts->get_is_visible()) {
                float r = 0.0f;
                float g = 0.0f;
                float b = 0.0f;
                hexToRGB(opts->hex_color(), r, g, b);
                glm::vec4 const fill_color(r, g, b, 0.5f);
                glm::vec4 const stroke_color(r, g, b, 1.0f);
                _interaction_manager->startIntervalCreation(
                        series_key,
                        static_cast<float>(start_pos.x()),
                        static_cast<float>(start_pos.y()),
                        fill_color, stroke_color);
                _input_handler->setInteractionActive(true);
                return;
            }
        }
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::cursorChangeRequested, this, [this](Qt::CursorShape cursor) {
        setCursor(cursor);
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::tooltipRequested, this, [this](QPoint const & pos) {
        _tooltip_controller->scheduleTooltip(pos);
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::tooltipCancelled, this, [this]() {
        _tooltip_controller->cancel();
    });
    connect(_input_handler.get(), &DataViewer::DataViewerInputHandler::repaintRequested, this, [this]() {
        update();
    });

    // Set up series info callback for input handler
    _input_handler->setSeriesInfoCallback([this](float canvas_x, float canvas_y) {
        return findSeriesAtPosition(canvas_x, canvas_y);
    });
    _input_handler->setAnalogValueCallback([this](float canvas_y, std::string const & key) {
        return canvasYToAnalogValue(canvas_y, key);
    });

    // Initialize interaction manager
    _interaction_manager = std::make_unique<DataViewer::DataViewerInteractionManager>(this);

    // Connect interaction manager signals
    connect(_interaction_manager.get(), &DataViewer::DataViewerInteractionManager::modeChanged, this, [this](DataViewer::InteractionMode mode) {
        emit interactionModeChanged(mode);
    });
    connect(_interaction_manager.get(), &DataViewer::DataViewerInteractionManager::interactionCompleted, this, [this](CorePlotting::Interaction::DataCoordinates const & coords) {
        handleInteractionCompleted(coords);
        _input_handler->setInteractionActive(false);
    });
    connect(_interaction_manager.get(), &DataViewer::DataViewerInteractionManager::previewUpdated, this, [this]() {
        updateCanvas(_time);
    });
    connect(_interaction_manager.get(), &DataViewer::DataViewerInteractionManager::cursorChangeRequested, this, [this](Qt::CursorShape cursor) {
        setCursor(cursor);
    });

    markLayoutDirty();
}

OpenGLWidget::~OpenGLWidget() {
    // Disconnect the context destruction signal BEFORE cleanup to prevent lambda from accessing destroyed object
    if (_gl_state.ctx_about_to_be_destroyed_conn) {
        disconnect(_gl_state.ctx_about_to_be_destroyed_conn);
        _gl_state.ctx_about_to_be_destroyed_conn = QMetaObject::Connection();
    }
    cleanup();
}

void OpenGLWidget::connectStateSignals() {
    if (!_state) {
        return;
    }

    _cached_view_state = _state->viewState();
    _previous_time_start = _state->timeStart();
    _previous_time_end = _state->timeEnd();
    _cached_global_y_scale = _state->globalYScale();

    // Time window changes are X-only: require scene rebuild, NOT Y-layout recompute.
    // Only update cached X bounds here so viewStateChanged() can still detect simultaneous Y-bound edits.
    connect(_state.get(), &DataViewerState::timeWindowChanged, this, [this]() {
        _cache_state.scene_dirty = true;
        _cache_state.series_in_scene.clear();
        auto const & view = _state->viewState();
        _cached_view_state.x_min = view.x_min;
        _cached_view_state.x_max = view.x_max;
        _previous_time_start = _state->timeStart();
        _previous_time_end = _state->timeEnd();
        updateMatrices();
        update();
    });

    // View state changes (Y bounds, pan, zoom, global Y scale)
    connect(_state.get(), &DataViewerState::viewStateChanged, this, [this]() {
        auto const & new_view = _state->viewState();
        constexpr double y_eps = 1e-6;
        bool const y_bounds_changed =
                std::abs(new_view.y_min - _cached_view_state.y_min) > y_eps ||
                std::abs(new_view.y_max - _cached_view_state.y_max) > y_eps;
        _cached_view_state = new_view;
        updateMatrices();

        // global_y_scale is baked into per-series vertices, so changes require scene rebuild
        auto const current_scale = _state->globalYScale();
        if (std::abs(current_scale - _cached_global_y_scale) > 1e-6f) {
            _cached_global_y_scale = current_scale;
            _cache_state.scene_dirty = true;
            _cache_state.series_in_scene.clear();
        }

        if (y_bounds_changed) {
            markLayoutDirty();
            _cache_state.scene_dirty = true;
            _cache_state.series_in_scene.clear();
        }
        update();
    });

    connect(_state.get(), &DataViewerState::themeChanged, this, [this]() {
        update();
    });
    connect(_state.get(), &DataViewerState::gridChanged, this, [this]() {
        update();
    });

    auto const mark_layout_and_scene_dirty = [this]() {
        markLayoutDirty();
        _cache_state.scene_dirty = true;
        _cache_state.series_in_scene.clear();
        update();
    };

    connect(_state.get(), &DataViewerState::layoutConfigChanged, this, mark_layout_and_scene_dirty);
    connect(_state.get(), &DataViewerState::orderingConstraintsChanged, this, mark_layout_and_scene_dirty);
    connect(_state.get(), &DataViewerState::seriesLaneOverrideChanged, this, [mark_layout_and_scene_dirty](QString const &) {
        mark_layout_and_scene_dirty();
    });
    connect(_state.get(), &DataViewerState::laneOverrideChanged, this, [mark_layout_and_scene_dirty](QString const &) {
        mark_layout_and_scene_dirty();
    });
    connect(_state.get(), &DataViewerState::seriesOptionsChanged, this, [mark_layout_and_scene_dirty](QString const &, QString const &) {
        mark_layout_and_scene_dirty();
    });
    connect(_state.get(), &DataViewerState::seriesOptionsRemoved, this, [mark_layout_and_scene_dirty](QString const &, QString const &) {
        mark_layout_and_scene_dirty();
    });
    connect(_state.get(), &DataViewerState::seriesVisibilityChanged, this, [mark_layout_and_scene_dirty](QString const &, QString const &, bool) {
        mark_layout_and_scene_dirty();
    });
    connect(_state.get(), &DataViewerState::groupScalingChanged, this, [this](QString const &) {
        _cache_state.scene_dirty = true;
        _cache_state.series_in_scene.clear();
        update();
    });
}

void OpenGLWidget::markLayoutDirty() {
    _cache_state.layout_response_dirty = true;
    if (!_layout_flush_scheduled) {
        _layout_flush_scheduled = true;
        QPointer<OpenGLWidget> const self(this);
        // Use a queued meta-call rather than QTimer::singleShot(0): under
        // QEventDispatcherGlib (X11/xcb), a 0ms timer is not guaranteed to
        // fire on a single processEvents() turn when higher-priority or posted
        // events are present, whereas a posted QMetaCallEvent is always drained.
        QMetaObject::invokeMethod(
                this,
                [self]() {
                    if (!self) {
                        return;
                    }
                    self->_layout_flush_scheduled = false;
                    self->computeAndApplyLayout();
                },
                Qt::QueuedConnection);
    }
}

void OpenGLWidget::ensureLayoutCurrent() const {
    if (_cache_state.layout_response_dirty) {
        const_cast<OpenGLWidget *>(this)->computeAndApplyLayout();
    }
    assert(!_cache_state.layout_response_dirty &&
           "OpenGLWidget::ensureLayoutCurrent() failed to clear layout_response_dirty");
}

void OpenGLWidget::updateCanvas() {
    markLayoutDirty();
    _cache_state.series_in_scene.clear();
    updateCanvas(_time);
}

void OpenGLWidget::updateCanvas(TimeFrameIndex time) {
    _time = time;

    // Update view state immediately so labels are correct before paintGL runs
    // Preserve current width, center on the new time position
    int64_t const width = _state->timeWidth();
    int64_t const half_width = width / 2;
    int64_t const new_start = _time.getValue() - half_width;
    int64_t const new_end = new_start + width - 1;

    auto view = _state->viewState();
    view.x_min = static_cast<double>(new_start);
    view.x_max = static_cast<double>(new_end);
    _state->setViewState(view);

    // Mark scene as dirty for the new time range (Y-layout does not depend on X time)
    _cache_state.scene_dirty = true;

    update();
    //repaint(); // Use this for debugging because it forces a repaint.
}

// Mouse event handlers - delegate to input handler and interaction manager
void OpenGLWidget::mousePressEvent(QMouseEvent * event) {
    ensureLayoutCurrent();

    // Update input handler context before processing
    DataViewer::InputContext ctx;
    ctx.view_state = &_state->viewState();
    ctx.layout_response = &_cache_state.layout_response;
    ctx.scene = &_cache_state.scene;
    ctx.selected_entities = &_selection_manager->selectedEntities();
    ctx.rectangle_batch_key_map = &_cache_state.rectangle_batch_key_map;
    ctx.master_time_frame = _master_time_frame.get();
    ctx.widget_width = width();
    ctx.widget_height = height();
    _input_handler->setContext(ctx);

    if (_input_handler->handleMousePress(event)) {
        return;
    }
    QOpenGLWidget::mousePressEvent(event);
}

void OpenGLWidget::mouseMoveEvent(QMouseEvent * event) {
    _last_mouse_pos = event->pos();

    // Check if interaction manager is handling this
    if (_interaction_manager->isActive()) {
        float const canvas_x = static_cast<float>(event->pos().x());
        float const canvas_y = static_cast<float>(event->pos().y());
        _interaction_manager->update(canvas_x, canvas_y);
        _tooltip_controller->cancel();
        return;
    }

    // Update input handler context
    ensureLayoutCurrent();
    DataViewer::InputContext ctx;
    ctx.view_state = &_state->viewState();
    ctx.layout_response = &_cache_state.layout_response;
    ctx.scene = &_cache_state.scene;
    ctx.selected_entities = &_selection_manager->selectedEntities();
    ctx.rectangle_batch_key_map = &_cache_state.rectangle_batch_key_map;
    ctx.master_time_frame = _master_time_frame.get();
    ctx.widget_width = width();
    ctx.widget_height = height();
    _input_handler->setContext(ctx);

    _input_handler->handleMouseMove(event);
    QOpenGLWidget::mouseMoveEvent(event);

    // Request repaint so the crosshair overlay tracks the cursor
    if (_state && _state->developerMode() && _overlay_toggles.crosshair) {
        update();
    }
}

void OpenGLWidget::mouseReleaseEvent(QMouseEvent * event) {
    if (event->button() == Qt::LeftButton) {
        // Check if interaction manager is handling this
        if (_interaction_manager->isActive()) {
            _interaction_manager->complete();
            return;
        }

        _input_handler->handleMouseRelease(event);
    }
    QOpenGLWidget::mouseReleaseEvent(event);
}

void OpenGLWidget::leaveEvent(QEvent * event) {
    _last_mouse_pos = QPoint();
    _input_handler->handleLeave();
    QOpenGLWidget::leaveEvent(event);

    if (_state && _state->developerMode() && _overlay_toggles.crosshair) {
        update();
    }
}

void OpenGLWidget::setState(std::shared_ptr<DataViewerState> state) {
    if (!state) {
        return;
    }

    if (_state) {
        // Disconnect old state signals
        disconnect(_state.get(), nullptr, this, nullptr);
    }

    _state = std::move(state);

    connectStateSignals();

    // Update data store's reference to series options registry
    if (_data_store) {
        _data_store->setSeriesOptionsRegistry(&_state->seriesOptions());
    }

    updateCanvas();
}

void OpenGLWidget::setDataManager(std::shared_ptr<DataManager> data_manager) {
    _data_manager = std::move(data_manager);
    if (_data_store) {
        _data_store->setPropertyCache(_data_manager ? &_data_manager->propertyCache() : nullptr);
    }
}

float OpenGLWidget::computeGroupMaxStdDev(std::vector<std::string> const & keys) const {
    return _data_store ? _data_store->computeGroupMaxStdDev(keys) : 0.0f;
}

void OpenGLWidget::applyGroupStdDev(std::vector<std::string> const & keys, float group_std_dev) {
    if (_data_store) {
        _data_store->applyGroupStdDev(keys, group_std_dev);
    }
}

void OpenGLWidget::revertToIndividualScaling(std::vector<std::string> const & keys) {
    if (_data_store) {
        _data_store->revertToIndividualScaling(keys);
    }
}

void OpenGLWidget::refreshAnalogIntrinsicProperties(std::string const & key) {
    if (_data_store) {
        _data_store->refreshAnalogIntrinsicProperties(key);
    }
}

CorePlotting::ViewStateData const & OpenGLWidget::getViewState() const {
    return _state->viewState();
}

std::string OpenGLWidget::getBackgroundColor() const {
    return _state->backgroundColor().toStdString();
}

void OpenGLWidget::cleanup() {
    // Avoid re-entrancy or cleanup without a valid context
    if (!_gl_state.initialized) {
        return;
    }

    // Guard: QOpenGLContext may already be gone during teardown
    if (QOpenGLContext::currentContext() == nullptr && context() == nullptr) {
        _gl_state.initialized = false;
        return;
    }

    // Safe to release our GL resources
    makeCurrent();

    // Cleanup PlottingOpenGL SceneRenderer
    if (_scene_renderer) {
        _scene_renderer->cleanup();
        _scene_renderer.reset();
    }

    // Cleanup AxisRenderer
    if (_axis_renderer) {
        _axis_renderer->cleanup();
        _axis_renderer.reset();
    }

    doneCurrent();

    _gl_state.initialized = false;
}

void OpenGLWidget::initializeGL() {
    // Ensure QOpenGLFunctions is initialized
    initializeOpenGLFunctions();

    // Track GL init and connect context destruction
    _gl_state.initialized = true;
    if (context()) {
        // Disconnect any previous connection to avoid duplicates
        if (_gl_state.ctx_about_to_be_destroyed_conn) {
            disconnect(_gl_state.ctx_about_to_be_destroyed_conn);
        }
        // Use QPointer for safer object lifetime tracking
        QPointer<OpenGLWidget> const self(this);
        _gl_state.ctx_about_to_be_destroyed_conn = connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [self]() {
            // Only call cleanup if the widget still exists
            if (self) {
                self->cleanup();
            }
        });
    }

    auto fmt = format();
    std::cout << "OpenGL major version: " << fmt.majorVersion() << std::endl;
    std::cout << "OpenGL minor version: " << fmt.minorVersion() << std::endl;
    int r, g, b;
    hexToRGB(_state->themeState().background_color, r, g, b);
    glClearColor(
            static_cast<float>(r) / 255.0f,
            static_cast<float>(g) / 255.0f,
            static_cast<float>(b) / 255.0f,
            1.0f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // Load axes shader (used by AxisRenderer)
    ShaderManager::instance().loadProgram(
            "axes",
            _gl_state.shader_source_type == ShaderSourceType::Resource ? ":/shaders/colored_vertex.vert" : "src/WhiskerToolbox/shaders/colored_vertex.vert",
            _gl_state.shader_source_type == ShaderSourceType::Resource ? ":/shaders/colored_vertex.frag" : "src/WhiskerToolbox/shaders/colored_vertex.frag",
            "",
            _gl_state.shader_source_type);
    // Load dashed line shader (used by AxisRenderer for grid)
    ShaderManager::instance().loadProgram(
            "dashed_line",
            _gl_state.shader_source_type == ShaderSourceType::Resource ? ":/shaders/dashed_line.vert" : "src/WhiskerToolbox/shaders/dashed_line.vert",
            _gl_state.shader_source_type == ShaderSourceType::Resource ? ":/shaders/dashed_line.frag" : "src/WhiskerToolbox/shaders/dashed_line.frag",
            "",
            _gl_state.shader_source_type);

    // Connect reload signal to redraw
    connect(&ShaderManager::instance(), &ShaderManager::shaderReloaded, this, [this](std::string const &) { update(); });

    // Initialize PlottingOpenGL SceneRenderer
    _scene_renderer = std::make_unique<PlottingOpenGL::SceneRenderer>();
    if (!_scene_renderer->initialize()) {
        std::cerr << "Warning: Failed to initialize SceneRenderer" << std::endl;
        _scene_renderer.reset();
    }

    // Initialize AxisRenderer
    _axis_renderer = std::make_unique<PlottingOpenGL::AxisRenderer>();
    if (!_axis_renderer->initialize()) {
        std::cerr << "Warning: Failed to initialize AxisRenderer" << std::endl;
        _axis_renderer.reset();
    }
}

///////////////////////////////////////////////////////////////////////////////
// All series rendering now uses SceneRenderer path via renderWithSceneRenderer()
// See SceneBuildingHelpers for batch construction and PlottingOpenGL for rendering
///////////////////////////////////////////////////////////////////////////////

void OpenGLWidget::paintGL() {
    int r, g, b;
    hexToRGB(_state->themeState().background_color, r, g, b);

    auto const paint_gl_start_time = std::chrono::high_resolution_clock::now();
    glClearColor(
            static_cast<float>(r) / 255.0f,
            static_cast<float>(g) / 255.0f,
            static_cast<float>(b) / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    auto const t_clear_end = std::chrono::high_resolution_clock::now();
    double const gl_clear_ms = std::chrono::duration<double, std::milli>(t_clear_end - paint_gl_start_time).count();

    // View state is already updated in updateCanvas() - just use it here
    auto const t_scene_start = std::chrono::high_resolution_clock::now();
    if (_scene_renderer && _scene_renderer->isInitialized()) {
        renderWithSceneRenderer();
    }
    auto const t_scene_end = std::chrono::high_resolution_clock::now();
    double const render_with_scene_renderer_ms = std::chrono::duration<double, std::milli>(t_scene_end - t_scene_start).count();

    auto const t_axis_start = std::chrono::high_resolution_clock::now();
    drawAxis();
    auto const t_axis_end = std::chrono::high_resolution_clock::now();
    double const draw_axis_ms = std::chrono::duration<double, std::milli>(t_axis_end - t_axis_start).count();

    auto const t_grid_start = std::chrono::high_resolution_clock::now();
    drawGridLines();
    auto const t_grid_end = std::chrono::high_resolution_clock::now();
    double const draw_grid_lines_ms = std::chrono::duration<double, std::milli>(t_grid_end - t_grid_start).count();

    //unified controller preview overlay
    auto const t_preview_start = std::chrono::high_resolution_clock::now();
    drawInteractionPreview();
    auto const t_preview_end = std::chrono::high_resolution_clock::now();
    double const draw_interaction_preview_ms = std::chrono::duration<double, std::milli>(t_preview_end - t_preview_start).count();

    // Lane drag overlay (always drawn when active, independent of developer mode)
    auto const t_drag_start = std::chrono::high_resolution_clock::now();
    drawLaneDragOverlay();
    auto const t_drag_end = std::chrono::high_resolution_clock::now();
    double const draw_lane_drag_overlay_ms = std::chrono::duration<double, std::milli>(t_drag_end - t_drag_start).count();

    // Developer overlay (QPainter on top of GL)
    auto const t_dev_start = std::chrono::high_resolution_clock::now();
    if (_state && _state->developerMode()) {
        drawDeveloperOverlays();
    }
    auto const t_dev_end = std::chrono::high_resolution_clock::now();
    double const draw_developer_overlays_ms = std::chrono::duration<double, std::milli>(t_dev_end - t_dev_start).count();

    auto const paint_gl_end_time = std::chrono::high_resolution_clock::now();
    double const total_duration_ms = std::chrono::duration<double, std::milli>(paint_gl_end_time - paint_gl_start_time).count();

    if (_last_paint_time.time_since_epoch().count() > 0) {
        double const frame_delta_ms = std::chrono::duration<double, std::milli>(paint_gl_end_time - _last_paint_time).count();
        if (frame_delta_ms > 0.0) {
            double const instant_fps = 1000.0 / frame_delta_ms;
            double const alpha = 0.1;
            _perf_metrics.fps = (_perf_metrics.fps <= 0.0) ? instant_fps : (alpha * instant_fps + (1.0 - alpha) * _perf_metrics.fps);
        }
    }
    _last_paint_time = paint_gl_end_time;
    _perf_metrics.total_paint_ms = total_duration_ms;
    _perf_metrics.overlay_ms = draw_axis_ms + draw_grid_lines_ms + draw_interaction_preview_ms + draw_lane_drag_overlay_ms + draw_developer_overlays_ms;

    spdlog::debug("[OpenGLWidget] paintGL took {:.2f} ms (clear: {:.2f} ms | scene_render: {:.2f} ms | rebuild: {:.2f} ms | upload: {:.2f} ms | draw: {:.2f} ms | overlays: {:.2f} ms)",
                  total_duration_ms, gl_clear_ms, render_with_scene_renderer_ms, _perf_metrics.scene_rebuild_ms, _perf_metrics.scene_upload_ms, _perf_metrics.gl_draw_ms, _perf_metrics.overlay_ms);

    if (_state && _state->developerMode()) {
        emit frameRendered();
    }
}

void OpenGLWidget::resizeGL(int w, int h) {

    // Set the viewport to match the widget dimensions
    // This is crucial for proper scaling - it tells OpenGL the actual pixel dimensions
    glViewport(0, 0, w, h);

    // Store the new dimensions
    // Note: width() and height() will return the new values after this call

    // For 2D plotting, we should use orthographic projection
    _gl_state.proj.setToIdentity();
    _gl_state.proj.ortho(-1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f);// Use orthographic projection for 2D plotting

    _gl_state.view.setToIdentity();
    _gl_state.view.translate(0, 0, -1);// Move slightly back for orthographic view

    // Trigger a repaint with the new dimensions
    update();
}

void OpenGLWidget::drawAxis() {
    if (!_axis_renderer || !_axis_renderer->isInitialized()) {
        return;
    }

    // Parse axis color from hex string
    auto const & view = _state->viewState();
    float r, g, b;
    hexToRGB(_state->themeState().axis_color, r, g, b);

    // Configure axis using AxisRenderer
    PlottingOpenGL::AxisConfig axis_config;
    axis_config.x_position = 0.0f;
    axis_config.y_min = static_cast<float>(view.y_min);
    axis_config.y_max = static_cast<float>(view.y_max);
    axis_config.color = glm::vec3(r, g, b);
    axis_config.alpha = 1.0f;

    // Convert QMatrix4x4 to glm::mat4
    glm::mat4 view_mat, proj_mat;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            view_mat[col][row] = _gl_state.view(row, col);
            proj_mat[col][row] = _gl_state.proj(row, col);
        }
    }

    _axis_renderer->renderAxis(axis_config, view_mat, proj_mat);
}

void OpenGLWidget::addAnalogTimeSeries(
        std::string const & key,
        std::shared_ptr<AnalogTimeSeries> series,
        std::string const & color) {
    // Add series data to data store (computes data_cache and layout_transform)
    _data_store->addAnalogSeries(key, std::move(series), color);

    // Create default display options in state if not already present
    QString const qkey = QString::fromStdString(key);
    if (!_state->seriesOptions().has<AnalogSeriesOptionsData>(qkey)) {
        AnalogSeriesOptionsData opts;
        opts.hex_color() = color.empty()
                                   ? DataViewer::DefaultColors::getColorForIndex(_data_store->analogSeries().size() - 1)
                                   : color;
        opts.is_visible() = true;

        // Configure gap detection based on data density (from the added series)
        auto const & analog_entry = _data_store->analogSeries().at(key);
        auto const & added_series = analog_entry.series;
        auto const total_frames = added_series->getTimeFrame()->getTotalFrameCount();
        if (total_frames > 0 && static_cast<std::size_t>(total_frames / 5) > added_series->getNumSamples()) {
            opts.gap_handling = AnalogGapHandlingMode::AlwaysConnect;
        } else {
            opts.gap_handling = AnalogGapHandlingMode::DetectGaps;
            opts.enable_gap_detection = true;
            // Set gap threshold to 0.1% of total frames, with a minimum floor of 2
            float const calculated_threshold = static_cast<float>(added_series->getTimeFrame()->getTotalFrameCount()) / 1000.0f;
            opts.gap_threshold = std::max(2.0f, calculated_threshold);
        }

        _state->seriesOptions().set(qkey, opts);
    }
}

void OpenGLWidget::removeAnalogTimeSeries(std::string const & key) {
    _data_store->removeAnalogSeries(key);
    // Also remove options from state
    _state->seriesOptions().remove<AnalogSeriesOptionsData>(QString::fromStdString(key));
}

void OpenGLWidget::addDigitalEventSeries(
        std::string const & key,
        std::shared_ptr<DigitalEventSeries> series,
        std::string const & color) {
    // Add series data to data store
    _data_store->addEventSeries(key, std::move(series), color);

    // Create default display options in state if not already present
    QString const qkey = QString::fromStdString(key);
    if (!_state->seriesOptions().has<DigitalEventSeriesOptionsData>(qkey)) {
        DigitalEventSeriesOptionsData opts;
        opts.hex_color() = color.empty()
                                   ? DataViewer::DefaultColors::getColorForIndex(_data_store->eventSeries().size() - 1)
                                   : color;
        opts.is_visible() = true;
        _state->seriesOptions().set(qkey, opts);
    }
}

void OpenGLWidget::removeDigitalEventSeries(std::string const & key) {
    _data_store->removeEventSeries(key);
    // Also remove options from state
    _state->seriesOptions().remove<DigitalEventSeriesOptionsData>(QString::fromStdString(key));
}

void OpenGLWidget::addDigitalIntervalSeries(
        std::string const & key,
        std::shared_ptr<DigitalIntervalSeries> series,
        std::string const & color) {
    // Add series data to data store
    _data_store->addIntervalSeries(key, std::move(series), color);

    // Create default display options in state if not already present
    QString const qkey = QString::fromStdString(key);
    if (!_state->seriesOptions().has<DigitalIntervalSeriesOptionsData>(qkey)) {
        DigitalIntervalSeriesOptionsData opts;
        opts.hex_color() = color.empty()
                                   ? DataViewer::DefaultColors::getColorForIndex(_data_store->intervalSeries().size() - 1)
                                   : color;
        opts.is_visible() = true;
        _state->seriesOptions().set(qkey, opts);
    }
}

void OpenGLWidget::removeDigitalIntervalSeries(std::string const & key) {
    _data_store->removeIntervalSeries(key);
    // Also remove options from state
    _state->seriesOptions().remove<DigitalIntervalSeriesOptionsData>(QString::fromStdString(key));
}

void OpenGLWidget::clearSeries() {
    // Collect keys before clearing
    std::vector<std::string> analog_keys;
    std::vector<std::string> event_keys;
    std::vector<std::string> interval_keys;

    for (auto const & [key, _]: _data_store->analogSeries()) {
        analog_keys.push_back(key);
    }
    for (auto const & [key, _]: _data_store->eventSeries()) {
        event_keys.push_back(key);
    }
    for (auto const & [key, _]: _data_store->intervalSeries()) {
        interval_keys.push_back(key);
    }

    // Clear data store
    _data_store->clearAll();

    // Remove all options from state
    for (auto const & key: analog_keys) {
        _state->seriesOptions().remove<AnalogSeriesOptionsData>(QString::fromStdString(key));
    }
    for (auto const & key: event_keys) {
        _state->seriesOptions().remove<DigitalEventSeriesOptionsData>(QString::fromStdString(key));
    }
    for (auto const & key: interval_keys) {
        _state->seriesOptions().remove<DigitalIntervalSeriesOptionsData>(QString::fromStdString(key));
    }
}

void OpenGLWidget::drawGridLines() {
    auto const & grid = _state->gridState();
    if (!grid.enabled || !_axis_renderer || !_axis_renderer->isInitialized()) {
        return;// Grid lines are disabled or renderer not ready
    }

    // Configure grid in view-local world X (matches projection [0, span_ticks])
    auto const & view = _state->viewState();
    PlottingOpenGL::GridConfig grid_config;
    if (_master_time_frame) {
        auto const start_time = TimeFrameIndex(static_cast<int64_t>(view.x_min));
        auto const end_time = TimeFrameIndex(static_cast<int64_t>(view.x_max));
        ClockTicks const span = DataViewer::viewSpanMasterAbsolute(_master_time_frame, start_time, end_time);
        grid_config.time_start = 0;
        grid_config.time_end = span.getValue();
    } else {
        grid_config.time_start = static_cast<int64_t>(view.x_min);
        grid_config.time_end = static_cast<int64_t>(view.x_max);
    }
    grid_config.spacing = grid.spacing;
    grid_config.y_min = static_cast<float>(view.y_min);
    grid_config.y_max = static_cast<float>(view.y_max);
    grid_config.color = glm::vec3(0.5f, 0.5f, 0.5f);// Gray grid lines
    grid_config.alpha = 0.5f;
    grid_config.dash_length = 3.0f;
    grid_config.gap_length = 3.0f;

    // Convert QMatrix4x4 to glm::mat4
    glm::mat4 view_mat, proj_mat;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            view_mat[col][row] = _gl_state.view(row, col);
            proj_mat[col][row] = _gl_state.proj(row, col);
        }
    }

    _axis_renderer->renderGrid(grid_config, view_mat, proj_mat, width(), height());
}

///////////////////////////////////////////////////////////////////////////////
// TimeRange / ViewState Methods
///////////////////////////////////////////////////////////////////////////////

void OpenGLWidget::setMasterTimeFrame(std::shared_ptr<TimeFrame> const & master_time_frame) {
    _master_time_frame = master_time_frame;

    // Initialize time window based on TimeFrame
    if (master_time_frame) {
        int64_t const total_frames = master_time_frame->getTotalFrameCount();

        // Set a reasonable initial visible range (not the entire TimeFrame!)
        // Default to 10,000 samples or the full range if smaller
        constexpr int64_t DEFAULT_INITIAL_RANGE = 10000;
        int64_t const initial_range = std::min(DEFAULT_INITIAL_RANGE, total_frames);

        // Center at the beginning of the data
        int64_t const initial_center = initial_range / 2;
        int64_t const half_range = initial_range / 2;
        _state->setTimeWindow(initial_center - half_range, initial_center + half_range - 1);
    } else {
        // Reset to default time window
        _state->setViewState(CorePlotting::ViewStateData());
    }
}

///////////////////////////////////////////////////////////////////////////////

float OpenGLWidget::canvasXToTime(float canvas_x) const {
    // Use DataViewerCoordinates for coordinate transform
    DataViewer::DataViewerCoordinates const coords(_state->viewState(), width(), height(), _master_time_frame.get());
    return coords.canvasXToTime(canvas_x);
}

float OpenGLWidget::canvasYToAnalogValue(float canvas_y, std::string const & series_key) const {
    ensureLayoutCurrent();
    assert(!_cache_state.layout_response_dirty &&
           "OpenGLWidget::canvasYToAnalogValue() called while layout_response_dirty is true");
    // Find the series using data store
    auto const & analog_series = _data_store->analogSeries();
    auto const analog_it = analog_series.find(series_key);
    if (analog_it == analog_series.end()) {
        return 0.0f;// Series not found
    }

    // Get display options from state
    auto const * opts = _state->seriesOptions().get<AnalogSeriesOptionsData>(QString::fromStdString(series_key));
    if (!opts) {
        return 0.0f;
    }

    auto const & entry = analog_it->second;
    auto const & view = _state->viewState();

    // Step 1: Create DataViewerCoordinates for coordinate conversion
    DataViewer::DataViewerCoordinates const coords(view, width(), height(), _master_time_frame.get());

    // Step 2: Get layout from cached response
    auto const * series_layout = _cache_state.layout_response.findLayout(series_key);
    if (!series_layout) {
        return 0.0f;
    }

    // Step 3: Compose the same Y transform used for rendering
    // Data cache is stored in the entry, user scaling options in state
    CorePlotting::LayoutTransform const y_transform = DataViewer::composeAnalogYTransform(
            *series_layout,
            entry.data_cache.cached_mean,
            entry.data_cache.cached_std_dev,
            entry.data_cache.intrinsic_scale,
            opts->user_scale_factor,
            opts->y_offset,
            _state->globalYScale(),
            _state->marginFactor());

    // Step 4: Use DataViewerCoordinates to convert canvas Y to analog value
    return coords.canvasYToAnalogValue(canvas_y, y_transform);
}

// ========================================================================
// EntityId-based Selection API (delegates to SelectionManager)
// ========================================================================

void OpenGLWidget::selectEntity(EntityId id) {
    _selection_manager->select(id);
}

void OpenGLWidget::deselectEntity(EntityId id) {
    _selection_manager->deselect(id);
}

void OpenGLWidget::toggleEntitySelection(EntityId id) {
    _selection_manager->toggle(id);
}

void OpenGLWidget::clearEntitySelection() {
    _selection_manager->clear();
}

bool OpenGLWidget::isEntitySelected(EntityId id) const {
    return _selection_manager->isSelected(id);
}

std::unordered_set<EntityId> const & OpenGLWidget::getSelectedEntities() const {
    return _selection_manager->selectedEntities();
}


void OpenGLWidget::mouseDoubleClickEvent(QMouseEvent * event) {
    if (_input_handler->handleDoubleClick(event)) {
        return;
    }
    QOpenGLWidget::mouseDoubleClickEvent(event);
}

///////////////////////////////////////////////////////////////////////////////
// Interaction Mode API - delegates to DataViewerInteractionManager
///////////////////////////////////////////////////////////////////////////////

void OpenGLWidget::setInteractionMode(InteractionMode mode) {
    _interaction_manager->setMode(mode);
    _input_handler->setInteractionActive(_interaction_manager->isActive());
}

InteractionMode OpenGLWidget::interactionMode() const {
    return _interaction_manager->mode();
}

bool OpenGLWidget::isInteractionActive() const {
    return _interaction_manager->isActive();
}

void OpenGLWidget::cancelActiveInteraction() {
    _interaction_manager->cancel();
    _input_handler->setInteractionActive(false);
    updateCanvas(_time);
}

void OpenGLWidget::drawInteractionPreview() {
    auto preview = _interaction_manager->getPreview();
    if (!preview.has_value()) {
        return;
    }

    if (!_scene_renderer || !_scene_renderer->isInitialized()) {
        return;
    }

    _scene_renderer->previewRenderer().render(preview.value(), width(), height());
}

void OpenGLWidget::handleInteractionCompleted(CorePlotting::Interaction::DataCoordinates const & coords) {
    if (!coords.isInterval()) {
        // For now, only handle interval types
        return;
    }

    auto const & interval_coords = coords.asInterval();

    // Get the series data (access via data store)
    auto const & interval_series = _data_store->intervalSeries();
    auto it = interval_series.find(coords.series_key);
    if (it == interval_series.end()) {
        std::cout << "Series not found: " << coords.series_key << std::endl;
        return;
    }

    auto const & series = it->second.series;

    try {
        // The interval_coords are in master time frame (from view state)
        // Convert to series time frame if needed
        int64_t start_series, end_series;

        if (series->getTimeFrame().get() == _master_time_frame.get()) {
            // Same time frame - use coordinates directly
            start_series = interval_coords.start;
            end_series = interval_coords.end;
        } else {
            // Convert master time coordinates to series time frame indices
            start_series = series->getTimeFrame()->getIndexAtTime(ClockTicks(interval_coords.start)).getValue();
            end_series = series->getTimeFrame()->getIndexAtTime(ClockTicks(interval_coords.end)).getValue();
        }

        // Ensure proper ordering
        if (start_series > end_series) {
            std::swap(start_series, end_series);
        }

        // Validate converted coordinates
        if (start_series >= end_series || start_series < 0 || end_series < 0) {
            std::cout << "Invalid interval bounds after conversion" << std::endl;
            return;
        }

        bool const is_mod = coords.is_modification && coords.entity_id.has_value();
        bool const has_original =
                is_mod && series->getIntervalByEntityId(*coords.entity_id).has_value();

        if (_data_manager != nullptr && _data_manager->hasData(coords.series_key)) {
            commands::register_core_commands();

            commands::AddIntervalParams add_params{
                    .interval_key = coords.series_key,
                    .start_frame = start_series,
                    .end_frame = end_series,
                    .create_if_missing = false};

            if (has_original) {
                commands::DeleteByEntityIdsParams del_params;
                del_params.data_key = coords.series_key;
                del_params.entity_ids = std::vector<std::uint64_t>{coords.entity_id->id};

                auto del_generic = rfl::json::read<rfl::Generic>(rfl::json::write(del_params));
                auto add_generic = rfl::json::read<rfl::Generic>(rfl::json::write(add_params));
                if (del_generic && add_generic) {
                    commands::CommandSequenceDescriptor seq;
                    seq.name = "ModifyInterval";
                    seq.commands.push_back(commands::CommandDescriptor{
                            .command_name = "DeleteByEntityIds",
                            .parameters = std::move(*del_generic)});
                    seq.commands.push_back(commands::CommandDescriptor{
                            .command_name = "AddInterval",
                            .parameters = std::move(*add_generic)});

                    if (_command_dispatcher != nullptr) {
                        auto const seq_res = _command_dispatcher->dispatchSequence(seq);
                        if (!seq_res.result.success) {
                            std::cerr << "OpenGLWidget: ModifyInterval failed: "
                                      << seq_res.result.error_message << std::endl;
                            return;
                        }
                    } else {
                        commands::CommandContext ctx;
                        ctx.data_manager = _data_manager;
                        auto const seq_res = commands::executeSequence(seq, ctx);
                        if (!seq_res.result.success) {
                            std::cerr << "OpenGLWidget: ModifyInterval failed: "
                                      << seq_res.result.error_message << std::endl;
                            return;
                        }
                    }
                }
            } else {
                auto const params_json = rfl::json::write(add_params);
                commands::CommandResult res;
                if (_command_dispatcher != nullptr) {
                    res = _command_dispatcher->dispatchSingle("AddInterval", params_json);
                } else {
                    commands::CommandContext ctx;
                    ctx.data_manager = _data_manager;
                    res = commands::executeSingleCommand("AddInterval", params_json, ctx);
                }
                if (!res.success) {
                    std::cerr << "OpenGLWidget: AddInterval failed: "
                              << res.error_message << std::endl;
                    return;
                }
            }
        } else {
            // Standalone OpenGLWidget fallback (no attached DataManager)
            if (has_original) {
                static_cast<void>(series->deleteByEntityIds(
                        std::unordered_set<EntityId>{*coords.entity_id}, NotifyObservers::No));
            }
            series->addEvent(TimeFrameIndex(start_series), TimeFrameIndex(end_series));
        }

        // Find and select the newly created/modified interval by its EntityId
        auto intervals = series->viewInRange(TimeFrameIndex(start_series),
                                             TimeFrameIndex(end_series),
                                             *series->getTimeFrame());

        auto const expected_start = series->getTimeFrame()->getTimeAtIndex(TimeFrameIndex(start_series));
        auto const expected_end = series->getTimeFrame()->getTimeAtIndex(TimeFrameIndex(end_series));
        for (auto const & interval_with_id: intervals) {
            if (interval_with_id.interval.start == expected_start &&
                interval_with_id.interval.end == expected_end) {
                clearEntitySelection();
                selectEntity(interval_with_id.entity_id);
                emit entitySelectionChanged(interval_with_id.entity_id, true);
                break;
            }
        }

        if (!coords.is_modification) {
            std::cout << "Created new interval [" << start_series
                      << ", " << end_series << "] for series "
                      << coords.series_key << std::endl;
        }

    } catch (std::exception const & e) {
        std::cout << "Error during interval operation: " << e.what() << std::endl;
    }

    // Trigger redraw
    updateCanvas(_time);
}

///////////////////////////////////////////////////////////////////////////////
// Series lookup for tooltips and input handling
///////////////////////////////////////////////////////////////////////////////

std::optional<std::pair<std::string, std::string>> OpenGLWidget::findSeriesAtPosition(float canvas_x, float canvas_y) const {
    // Use CorePlotting SceneHitTester for comprehensive hit testing
    // This queries both spatial index (for discrete elements) and layout (for series regions)

    // Ensure layout is current before querying regions
    ensureLayoutCurrent();

    if (_cache_state.layout_response.layouts.empty()) {
        return std::nullopt;
    }

    // Convert canvas coordinates to world coordinates via DataViewerCoordinates
    // (accounts for zoom and pan through effective viewport)
    DataViewer::DataViewerCoordinates const coords(_state->viewState(), width(), height(), _master_time_frame.get());
    float const world_y = coords.canvasYToWorldY(canvas_y);
    float const world_x = coords.canvasXToWorldX(canvas_x);
    ClockTicks const origin_abs = DataViewer::viewOriginMasterAbsolute(_master_time_frame, _state->viewState());
    float const local_world_x = world_x - static_cast<float>(origin_abs.getValue());

    // First try full hit test if we have a cached scene with spatial index
    // This can identify specific discrete elements (events, points)
    if (_cache_state.scene.spatial_index) {
        CorePlotting::HitTestResult const result = _hit_tester.hitTest(
                local_world_x, world_y, _cache_state.scene, _cache_state.layout_response);

        if (result.hasHit()) {
            std::string series_type;
            std::string series_key = result.series_key;

            // For discrete hits, look up series key from batch maps if needed
            if (series_key.empty() && result.hit_type == CorePlotting::HitType::DigitalEvent) {
                // Try to find series key from glyph batch maps
                // The QuadTree stores EntityId but not series key, so region query is fallback
                auto region_result = _hit_tester.querySeriesRegion(
                        local_world_x, world_y, _cache_state.layout_response, origin_abs);
                if (region_result.hasHit()) {
                    series_key = region_result.series_key;
                }
            }

            // Determine series type using data store
            auto series_type_enum = _data_store->findSeriesTypeByKey(series_key);
            switch (series_type_enum) {
                case DataViewer::SeriesType::Analog:
                    series_type = "Analog";
                    break;
                case DataViewer::SeriesType::DigitalEvent:
                    series_type = "Event";
                    break;
                case DataViewer::SeriesType::DigitalInterval:
                    series_type = "Interval";
                    break;
                default:
                    series_type = "Unknown";
                    break;
            }

            return std::make_pair(series_type, series_key);
        }
    }

    // Fall back to series region query (always works, uses layout)
    CorePlotting::HitTestResult const result = _hit_tester.querySeriesRegion(
            local_world_x, world_y, _cache_state.layout_response, origin_abs);

    if (result.hasHit()) {
        // Determine series type using data store
        std::string series_type;
        auto series_type_enum = _data_store->findSeriesTypeByKey(result.series_key);
        switch (series_type_enum) {
            case DataViewer::SeriesType::Analog:
                series_type = "Analog";
                break;
            case DataViewer::SeriesType::DigitalEvent:
                series_type = "Event";
                break;
            case DataViewer::SeriesType::DigitalInterval:
                series_type = "Interval";
                break;
            default:
                series_type = "Unknown";
                break;
        }

        return std::make_pair(series_type, result.series_key);
    }

    return std::nullopt;
}

///////////////////////////////////////////////////////////////////////////////
// New SceneRenderer-based rendering methods
///////////////////////////////////////////////////////////////////////////////

void OpenGLWidget::renderWithSceneRenderer() {
    if (!_scene_renderer || !_master_time_frame) {
        return;
    }

    // Compute layout if dirty - this updates _cache_state.layout_response
    // and all entry.layout_transform fields in TimeSeriesDataStore
    computeAndApplyLayout();

    // Check if panning has revealed series not yet in the scene.
    // If so, trigger an additive rebuild to include them.
    if (!_cache_state.scene_dirty && hasNewVisibleSeries()) {
        _cache_state.scene_dirty = true;
    }

    // Only rebuild scene geometry when data range changed (scene_dirty)
    if (_cache_state.scene_dirty) {
        rebuildScene();
    }

    // Always render with current matrices (handles Y-axis pan/zoom without rebuild)
    auto const t_render_start = std::chrono::high_resolution_clock::now();

    _scene_renderer->render(_cached_view_matrix, _cached_projection_matrix);

    auto const t_render_end = std::chrono::high_resolution_clock::now();
    double const ms_render = std::chrono::duration<double, std::milli>(t_render_end - t_render_start).count();
    _perf_metrics.gl_draw_ms = ms_render;
}

void OpenGLWidget::updateMatrices() {
    if (!_master_time_frame) {
        return;
    }

    auto const & view_state = _state->viewState();
    auto const start_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_min));
    auto const end_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_max));
    ClockTicks const span = DataViewer::viewSpanMasterAbsolute(_master_time_frame, start_time, end_time);

    // Fold both y_zoom and y_pan into the projection matrix via effective viewport
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);

    _cached_projection_matrix = CorePlotting::getAnalogProjectionMatrix(
            0.0f, static_cast<float>(span.getValue()), eff.y_min, eff.y_max);

    // View matrix is identity — pan and zoom are fully handled by the projection
    _cached_view_matrix = glm::mat4(1.0f);
}

void OpenGLWidget::rebuildScene() {
    if (!_master_time_frame) {
        return;
    }

    auto const & view_state = _state->viewState();
    auto const start_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_min));
    auto const end_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_max));
    ClockTicks const span = DataViewer::viewSpanMasterAbsolute(_master_time_frame, start_time, end_time);

    // Fold y_zoom and y_pan into projection via effective viewport
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);

    // Shared projection matrix (time range + zoomed/panned Y to NDC)
    glm::mat4 const projection = CorePlotting::getAnalogProjectionMatrix(
            0.0f, static_cast<float>(span.getValue()), eff.y_min, eff.y_max);

    // View matrix is identity — pan and zoom fully handled by projection
    glm::mat4 const view = glm::mat4(1.0f);

    // Create SceneBuilder and set bounds for spatial indexing
    // Bounds are view-local world coordinates: X = [0, visible duration], Y = [y_min, y_max]
    BoundingBox const scene_bounds(
            0.0f,                                // min_x
            static_cast<float>(view_state.y_min),// min_y
            static_cast<float>(span.getValue()), // max_x (master-clock span)
            static_cast<float>(view_state.y_max) // max_y
    );

    CorePlotting::SceneBuilder builder;
    builder.setBounds(scene_bounds);
    builder.setMatrices(view, projection);
    builder.setSelectedEntities(_selection_manager->selectedEntities());

    // Add all series batches to the scene builder
    auto const t_start = std::chrono::high_resolution_clock::now();

    addAnalogBatchesToBuilder(builder);
    addEventBatchesToBuilder(builder);
    addIntervalBatchesToBuilder(builder);

    auto const t_batches = std::chrono::high_resolution_clock::now();

    // Build the scene (this also builds spatial index for discrete elements)
    _cache_state.scene = builder.build();
    _cache_state.scene.time_axis_origin_master_absolute =
            DataViewer::viewOriginMasterAbsolute(_master_time_frame, view_state);
    _cache_state.scene_dirty = false;

    auto const t_build = std::chrono::high_resolution_clock::now();

    // Store batch key maps for hit testing
    _cache_state.rectangle_batch_key_map = builder.getRectangleBatchKeyMap();
    _cache_state.glyph_batch_key_map = builder.getGlyphBatchKeyMap();

    // Upload scene to renderer
    _scene_renderer->uploadScene(_cache_state.scene);

    // Reclaim vertex buffer capacity back into channel entries to eliminate per-frame allocations
    size_t batch_idx = 0;
    for (auto & [key, analog_data]: _data_store->analogSeries()) {
        if (batch_idx < _cache_state.scene.poly_line_batches.size()) {
            analog_data.scratch_vertices = std::move(_cache_state.scene.poly_line_batches[batch_idx].vertices);
            ++batch_idx;
        }
    }

    auto const t_upload = std::chrono::high_resolution_clock::now();

    // Calculate durations in floating point milliseconds
    double const ms_batches = std::chrono::duration<double, std::milli>(t_batches - t_start).count();
    double const ms_build = std::chrono::duration<double, std::milli>(t_build - t_batches).count();
    double const ms_upload = std::chrono::duration<double, std::milli>(t_upload - t_build).count();

    _perf_metrics.scene_rebuild_ms = ms_batches + ms_build;
    _perf_metrics.scene_upload_ms = ms_upload;

    size_t const total_bytes = _scene_renderer->polyLineRenderer().getLastUploadedBytes();
    _perf_metrics.total_vertex_bytes = total_bytes;
    bool const is_incremental = _scene_renderer->polyLineRenderer().wasLastUploadIncremental();

    spdlog::debug("[OpenGLWidget] rebuildScene took {:.2f} ms (batches: {:.2f} ms | build: {:.2f} ms | upload: {:.2f} ms | {}vbo: {:.2f} KB)",
                  ms_batches + ms_build + ms_upload, ms_batches, ms_build, ms_upload,
                  is_incremental ? "STREAMED " : "",
                  static_cast<double>(total_bytes) / 1024.0);

    // Update cached matrices
    _cached_projection_matrix = projection;
    _cached_view_matrix = view;

    ++_scene_rebuild_count;
    emit sceneRebuilt();
}

bool OpenGLWidget::hasNewVisibleSeries() const {
    auto const & view_state = _state->viewState();
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);
    auto const effective_y_min = eff.y_min;
    auto const effective_y_max = eff.y_max;

    for (auto const & [key, analog_data]: _data_store->analogSeries()) {
        auto const * opts = _state->seriesOptions().get<AnalogSeriesOptionsData>(QString::fromStdString(key));
        if (!opts || !opts->get_is_visible()) continue;
        if (_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            return true;
        }
    }

    for (auto const & [key, event_data]: _data_store->eventSeries()) {
        auto const * opts = _state->seriesOptions().get<DigitalEventSeriesOptionsData>(QString::fromStdString(key));
        if (!opts || !opts->get_is_visible()) continue;
        bool const is_stacked = (opts->plotting_mode == EventPlottingModeData::Stacked);
        if (!is_stacked) continue;// Full-canvas events always span the viewport
        if (_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            return true;
        }
    }

    for (auto const & [key, interval_data]: _data_store->intervalSeries()) {
        auto const * opts = _state->seriesOptions().get<DigitalIntervalSeriesOptionsData>(QString::fromStdString(key));
        if (!opts || !opts->get_is_visible()) continue;
        if (opts->extend_full_canvas) {
            continue;
        }
        if (_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            return true;
        }
    }

    return false;
}

void OpenGLWidget::addAnalogBatchesToBuilder(CorePlotting::SceneBuilder & builder) {
    assert(!_cache_state.layout_response_dirty &&
           "addAnalogBatchesToBuilder() called while layout_response_dirty is true");
    if (!_master_time_frame) {
        return;
    }

    auto const & view_state = _state->viewState();
    auto const start_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_min));
    auto const end_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_max));
    ClockTicks const x_origin_master_abs = DataViewer::viewOriginMasterAbsolute(_master_time_frame, view_state);

    // Effective viewport Y range (accounting for pan and zoom) for visibility culling
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);
    auto const effective_y_min = eff.y_min;
    auto const effective_y_max = eff.y_max;

    // Layout has already been computed by computeAndApplyLayout() in renderWithSceneRenderer()
    // Each series' layout is available in _cached_layout_response

    // Access series through data store
    for (auto const & [key, analog_data]: _data_store->analogSeries()) {
        auto const & series = analog_data.series;

        // Get display options from state (serializable)
        auto const * opts = _state->seriesOptions().get<AnalogSeriesOptionsData>(QString::fromStdString(key));
        if (!opts || !opts->get_is_visible()) continue;

        // Additive viewport culling: build if in viewport OR previously in scene.
        // This ensures panning never removes already-rendered series.
        if (!_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            continue;
        }
        _cache_state.series_in_scene.insert(key);

        // Look up layout from cached response
        auto const * series_layout = _cache_state.layout_response.findLayout(key);
        if (!series_layout) {
            // Fallback to entry's layout_transform if not found (shouldn't happen)
            CorePlotting::SeriesLayout const fallback_layout{
                    key,
                    analog_data.layout_transform,
                    0};
            series_layout = &fallback_layout;
        }

        // Compose the full Y transform using data cache from entry and user settings from state
        CorePlotting::LayoutTransform const y_transform = DataViewer::composeAnalogYTransform(
                *series_layout,
                analog_data.data_cache.cached_mean,
                analog_data.data_cache.cached_std_dev,
                analog_data.data_cache.intrinsic_scale,
                opts->user_scale_factor,
                opts->y_offset,
                _state->globalYScale(),
                _state->marginFactor());

        // Create model matrix directly from the composed transform
        glm::mat4 const model_matrix = CorePlotting::createModelMatrix(y_transform);

        // Parse color from state options
        int r, g, b;
        hexToRGB(opts->hex_color(), r, g, b);

        // Build batch parameters from state options
        DataViewerHelpers::AnalogBatchParams batch_params;
        batch_params.start_time = start_time;
        batch_params.end_time = end_time;
        batch_params.x_origin_master_absolute_time = x_origin_master_abs;
        batch_params.gap_threshold = opts->gap_threshold;
        batch_params.detect_gaps = (opts->gap_handling == AnalogGapHandlingMode::DetectGaps);
        batch_params.color = glm::vec4(
                static_cast<float>(r) / 255.0f,
                static_cast<float>(g) / 255.0f,
                static_cast<float>(b) / 255.0f,
                opts->get_alpha());
        batch_params.thickness = opts->get_line_thickness();

        batch_params.min_max_decimation_bucket_count = 0;
        if (opts->enable_min_max_line_decimation) {
            int const w = std::max(1, width());
            batch_params.min_max_decimation_bucket_count = std::clamp(w * 2, 512, 8192);
        }

        // Choose render mode based on gap handling setting from state
        if (opts->gap_handling == AnalogGapHandlingMode::ShowMarkers) {
            batch_params.render_mode = DataViewerHelpers::AnalogRenderMode::Markers;
        } else {
            batch_params.render_mode = DataViewerHelpers::AnalogRenderMode::Line;
        }

        // Build and add batch to builder using simplified API (no intermediate param structs)
        if (batch_params.render_mode == DataViewerHelpers::AnalogRenderMode::Markers) {
            auto batch = DataViewerHelpers::buildAnalogSeriesMarkerBatchSimplified(
                    *series, _master_time_frame, batch_params, model_matrix);
            if (!batch.positions.empty()) {
                builder.addGlyphBatch(std::move(batch));
            }
        } else {
            // Use cached batch builder for efficient scrolling
            // The vertex_cache is mutable, allowing updates even with const iteration
            auto batch = DataViewerHelpers::buildAnalogSeriesBatchCached(
                    *series, _master_time_frame, batch_params, model_matrix,
                    analog_data.vertex_cache,
                    &analog_data.scratch_vertices);
            if (!batch.vertices.empty()) {
                builder.addPolyLineBatch(std::move(batch));
            }
        }
    }
}

void OpenGLWidget::addEventBatchesToBuilder(CorePlotting::SceneBuilder & builder) {
    assert(!_cache_state.layout_response_dirty &&
           "addEventBatchesToBuilder() called while layout_response_dirty is true");
    if (!_master_time_frame) {
        return;
    }

    auto const & view_state = _state->viewState();
    auto const start_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_min));
    auto const end_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_max));
    ClockTicks const x_origin_master_abs = DataViewer::viewOriginMasterAbsolute(_master_time_frame, view_state);

    // Effective viewport Y range (accounting for pan and zoom) for visibility culling
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);
    auto const effective_y_min = eff.y_min;
    auto const effective_y_max = eff.y_max;

    // Layout has already been computed by computeAndApplyLayout() in renderWithSceneRenderer()
    // Each series' layout is available in _cache_state.layout_response

    // Access series through data store
    for (auto const & [key, event_data]: _data_store->eventSeries()) {
        auto const & series = event_data.series;

        // Get display options from state (serializable)
        auto const * opts = _state->seriesOptions().get<DigitalEventSeriesOptionsData>(QString::fromStdString(key));
        if (!opts || !opts->get_is_visible()) continue;

        // Determine plotting mode from state options
        bool const is_stacked = (opts->plotting_mode == EventPlottingModeData::Stacked);

        // Additive viewport culling for stacked events: build if in viewport OR previously in scene.
        // Full-canvas events always span the viewport, so no culling needed.
        if (is_stacked && !_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            continue;
        }
        if (is_stacked) {
            _cache_state.series_in_scene.insert(key);
        }

        // Compose the Y transform based on plotting mode
        CorePlotting::LayoutTransform y_transform;
        float lane_half_height = 0.0f;
        if (!is_stacked) {
            // Full canvas mode - events extend full viewport height
            y_transform = DataViewer::composeEventFullCanvasYTransform(
                    static_cast<float>(view_state.y_min), static_cast<float>(view_state.y_max), opts->margin_factor);
            lane_half_height = static_cast<float>((view_state.y_max - view_state.y_min) * 0.5);
        } else {
            // Stacked mode - look up layout from cached response
            auto const * series_layout = _cache_state.layout_response.findLayout(key);
            if (series_layout) {
                lane_half_height = series_layout->y_transform.gain;
                y_transform = DataViewer::composeEventYTransform(
                        *series_layout, opts->margin_factor, _state->globalYScale());
            } else {
                // Fallback if layout not found
                CorePlotting::SeriesLayout const fallback{
                        key,
                        event_data.layout_transform,
                        0};
                lane_half_height = fallback.y_transform.gain;
                y_transform = DataViewer::composeEventYTransform(
                        fallback, opts->margin_factor, _state->globalYScale());
            }
        }

        // Parse color from state options
        int r, g, b;
        hexToRGB(opts->hex_color(), r, g, b);
        glm::vec4 const event_color{
                static_cast<float>(r) / 255.0f,
                static_cast<float>(g) / 255.0f,
                static_cast<float>(b) / 255.0f,
                opts->get_alpha()};

        DataViewerHelpers::EventBatchParams batch_params;
        batch_params.start_time = start_time;
        batch_params.end_time = end_time;
        batch_params.x_origin_master_absolute_time = x_origin_master_abs;
        batch_params.color = event_color;

        if (opts->glyph_shape == EventGlyphShapeData::Box) {
            glm::mat4 const model_matrix = CorePlotting::createModelMatrix(y_transform);
            auto rect_batch = DataViewerHelpers::buildEventSeriesBoxBatchSimplified(
                    *series,
                    _master_time_frame,
                    batch_params,
                    model_matrix,
                    static_cast<float>(opts->box_width_ticks));
            if (!rect_batch.bounds.empty()) {
                builder.addRectangleBatch(std::move(rect_batch));
            }
            continue;
        }

        CorePlotting::LayoutTransform glyph_y_transform = y_transform;
        if (opts->glyph_shape == EventGlyphShapeData::TopLine) {
            glyph_y_transform.offset += glyph_y_transform.gain;
        }
        glm::mat4 const glyph_model_matrix = CorePlotting::createModelMatrix(glyph_y_transform);

        batch_params.glyph_size = DataViewer::computeEventGlyphSize(
                y_transform,
                lane_half_height,
                opts->event_height,
                opts->margin_factor,
                opts->get_line_thickness());
        batch_params.glyph_type = (opts->glyph_shape == EventGlyphShapeData::TopLine)
                                          ? CorePlotting::RenderableGlyphBatch::GlyphType::TopLine
                                          : CorePlotting::RenderableGlyphBatch::GlyphType::Tick;

        auto batch = DataViewerHelpers::buildEventSeriesBatchSimplified(
                *series, _master_time_frame, batch_params, glyph_model_matrix);

        if (!batch.positions.empty()) {
            builder.addGlyphBatch(std::move(batch));
        }
    }
}

void OpenGLWidget::addIntervalBatchesToBuilder(CorePlotting::SceneBuilder & builder) {
    assert(!_cache_state.layout_response_dirty &&
           "addIntervalBatchesToBuilder() called while layout_response_dirty is true");
    if (!_master_time_frame) {
        return;
    }

    auto const & view_state = _state->viewState();
    auto const start_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_min));
    auto const end_time = TimeFrameIndex(static_cast<int64_t>(view_state.x_max));
    ClockTicks const x_origin_master_abs = DataViewer::viewOriginMasterAbsolute(_master_time_frame, view_state);

    // Effective viewport Y range (accounting for pan and zoom) for visibility culling
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);
    auto const effective_y_min = eff.y_min;
    auto const effective_y_max = eff.y_max;

    // Layout has already been computed by computeAndApplyLayout() in renderWithSceneRenderer()
    // Each series' layout is available in _cache_state.layout_response

    // Access series through data store
    for (auto const & [key, interval_data]: _data_store->intervalSeries()) {
        auto const & series = interval_data.series;

        // Get display options from state
        auto const * opts = _state->seriesOptions().get<DigitalIntervalSeriesOptionsData>(QString::fromStdString(key));
        if (!opts) continue;

        if (!opts->get_is_visible()) continue;

        // Additive viewport culling for stacked lane intervals; full-viewport overlays span the camera.
        bool const lane_stacked = !opts->extend_full_canvas;
        if (lane_stacked && !_cache_state.layout_response.isSeriesVisible(key, effective_y_min, effective_y_max) && !_cache_state.series_in_scene.contains(key)) {
            continue;
        }
        _cache_state.series_in_scene.insert(key);

        // Look up layout from cached response
        auto const * series_layout = _cache_state.layout_response.findLayout(key);
        CorePlotting::LayoutTransform y_transform;
        if (series_layout) {
            y_transform = DataViewer::composeIntervalYTransform(
                    *series_layout, opts->margin_factor,
                    _state->globalYScale());
        } else {
            // Fallback if layout not found - use entry's layout_transform
            CorePlotting::SeriesLayout const fallback{
                    key,
                    interval_data.layout_transform,
                    0};
            y_transform = DataViewer::composeIntervalYTransform(
                    fallback, opts->margin_factor,
                    _state->globalYScale());
        }

        // Create model matrix from composed transform
        glm::mat4 const model_matrix = CorePlotting::createModelMatrix(y_transform);

        // Parse color
        int r, g, b;
        hexToRGB(opts->hex_color(), r, g, b);

        // Build batch parameters
        DataViewerHelpers::IntervalBatchParams batch_params;
        batch_params.start_time = start_time;
        batch_params.end_time = end_time;
        batch_params.x_origin_master_absolute_time = x_origin_master_abs;
        batch_params.color = glm::vec4(
                static_cast<float>(r) / 255.0f,
                static_cast<float>(g) / 255.0f,
                static_cast<float>(b) / 255.0f,
                opts->get_alpha());

        // Build and add batch using simplified API
        auto batch = DataViewerHelpers::buildIntervalSeriesBatchSimplified(
                *series, _master_time_frame, batch_params, model_matrix);

        if (!batch.bounds.empty()) {
            builder.addRectangleBatch(std::move(batch));
        }
    }
}

// =============================================================================
// Layout System with LayoutEngine)
// =============================================================================

CorePlotting::LayoutRequest OpenGLWidget::buildLayoutRequest() const {
    auto const & view_state = _state->viewState();
    return DataViewer::buildLayoutRequest({
            .state = *_state,
            .data_store = *_data_store,
            .viewport_y_min = static_cast<float>(view_state.y_min),
            .viewport_y_max = static_cast<float>(view_state.y_max),
    });
}

void OpenGLWidget::computeAndApplyLayout() {
    if (!_cache_state.layout_response_dirty) {
        return;
    }
    assert(_state != nullptr && _data_store != nullptr &&
           "OpenGLWidget::computeAndApplyLayout() requires non-null state and data store");

    auto t_start = std::chrono::steady_clock::now();

    CorePlotting::LayoutRequest const request = buildLayoutRequest();
    _cache_state.layout_response = _layout_engine.compute(request);
    _data_store->applyLayoutResponse(_cache_state.layout_response);

    _cache_state.layout_response_dirty = false;

    auto t_end = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_start).count();
    if (ms > 2) {
        spdlog::debug("Performance Warning [Layout]: computeAndApplyLayout took {}ms", ms);
    }
    assert(!_cache_state.layout_response_dirty);
    emit layoutUpdated();
}

void OpenGLWidget::loadSpikeSorterConfiguration(std::string const & group_name,
                                                std::vector<ChannelPosition> const & positions,
                                                bool key_one_based,
                                                std::vector<std::string> group_keys) {
    std::vector<std::string> resolved_group_keys = std::move(group_keys);
    if (resolved_group_keys.empty()) {
        for (auto const & [key, _]: _data_store->analogSeries()) {
            auto const identity = parseSeriesIdentity(key);
            if (identity.group == group_name) {
                resolved_group_keys.push_back(key);
            }
        }
    }

    if (resolved_group_keys.empty()) {
        spdlog::warn(
                "loadSpikeSorterConfiguration: no analog series found for group '{}'",
                group_name);
        return;
    }

    // Build a transient ChannelPositionMap for rank derivation only
    ChannelPositionMap config_map;
    config_map[group_name] = positions;

    // Convert electrode Y positions to integer ranks
    SortableRankMap const ranks = buildSwindaleSpikeSorterRanks(
            resolved_group_keys, config_map, key_one_based);

    std::vector<std::pair<std::string, SeriesLaneOverrideData>> batch_updates;
    batch_updates.reserve(ranks.size());
    for (auto const & [key, rank]: ranks) {
        SeriesLaneOverrideData override_data;
        override_data.lane_id = key;// unique per channel; required for lane_order to persist
        override_data.lane_order = rank;
        batch_updates.emplace_back(key, override_data);
    }

    _state->setSeriesLaneOverridesBatch(batch_updates);
}

void OpenGLWidget::clearSpikeSorterConfiguration(std::string const & group_name) {
    std::vector<std::string> keys_to_clear;
    keys_to_clear.reserve(_state->allSeriesLaneOverrides().size());
    for (auto const & [key, _]: _state->allSeriesLaneOverrides()) {
        auto const identity = parseSeriesIdentity(key);
        if (identity.group == group_name) {
            keys_to_clear.push_back(key);
        }
    }

    for (auto const & key: keys_to_clear) {
        _state->clearSeriesLaneOverride(key);
    }
}

void OpenGLWidget::loadSpikeToAnalogPairing(std::string const & digital_group,
                                            std::string const & analog_group,
                                            std::vector<SpikeToAnalogPairing> const & pairings,
                                            SpikeToAnalogPlacementMode mode,
                                            SpikeToAnalogParseConfig const & config,
                                            bool const overlay_render_digital_events_as_boxes) {
    if (pairings.empty()) {
        return;
    }

    // Normalize: strip trailing underscore so "spikes_" and "spikes" both work.
    auto const strip_trailing_underscore = [](std::string const & s) -> std::string {
        if (!s.empty() && s.back() == '_') {
            return s.substr(0, s.size() - 1);
        }
        return s;
    };
    std::string const dig_group_norm = strip_trailing_underscore(digital_group);
    std::string const ana_group_norm = strip_trailing_underscore(analog_group);

    // Extract a 0-based channel index from a series key.
    // The key must start with group_norm + '_' followed by an integer suffix.
    // If key_one_based is true, the suffix is 1-based: suffix "1" → channel 0.
    // If key_one_based is false, the suffix is 0-based: suffix "0" → channel 0.
    auto const extract_channel_from_key = [](std::string const & key,
                                             std::string const & group_norm,
                                             bool key_one_based) -> std::optional<int> {
        if (key.size() <= group_norm.size() + 1) {
            return std::nullopt;
        }
        if (key.substr(0, group_norm.size()) != group_norm) {
            return std::nullopt;
        }
        if (key[group_norm.size()] != '_') {
            return std::nullopt;
        }
        std::string const suffix = key.substr(group_norm.size() + 1);
        int ch = 0;
        auto const * begin = suffix.data();
        auto const * end = suffix.data() + suffix.size();
        auto const res = std::from_chars(begin, end, ch);
        if (res.ec != std::errc{} || res.ptr != end) {
            return std::nullopt;
        }
        if (key_one_based) {
            if (ch <= 0) {
                return std::nullopt;
            }
            return ch - 1;
        }
        if (ch < 0) {
            return std::nullopt;
        }
        return ch;
    };

    // Build lookup maps: channel_index (0-based) → series key
    // for both analog (from analogSeries) and digital (from eventSeries).
    std::unordered_map<int, std::string> analog_ch_to_key;
    for (auto const & [key, _]: _data_store->analogSeries()) {
        auto const ch = extract_channel_from_key(key, ana_group_norm, config.analog_key_one_based);
        if (ch.has_value()) {
            analog_ch_to_key[*ch] = key;
        }
    }

    std::unordered_map<int, std::string> digital_ch_to_key;
    for (auto const & [key, _]: _data_store->eventSeries()) {
        auto const ch = extract_channel_from_key(key, dig_group_norm, config.digital_key_one_based);
        if (ch.has_value()) {
            digital_ch_to_key[*ch] = key;
        }
    }

    if (mode == SpikeToAnalogPlacementMode::Overlay) {
        // For Overlay: digital series shares the analog series' lane_id.
        // The analog series' effective lane_id is taken from its existing override,
        // falling back to the auto-lane convention if no override is set.
        std::string const auto_prefix = "__auto_lane__";

        for (auto const & pairing: pairings) {
            auto const dig_it = digital_ch_to_key.find(pairing.digital_channel);
            auto const ana_it = analog_ch_to_key.find(pairing.analog_channel);
            if (dig_it == digital_ch_to_key.end()) {
                spdlog::debug("SpikeToAnalog [Overlay]: digital ch {} not found in group '{}'",
                              pairing.digital_channel, dig_group_norm);
                continue;
            }
            if (ana_it == analog_ch_to_key.end()) {
                spdlog::debug("SpikeToAnalog [Overlay]: analog ch {} not found in group '{}'",
                              pairing.analog_channel, ana_group_norm);
                continue;
            }

            std::string const & dig_key = dig_it->second;
            std::string const & ana_key = ana_it->second;

            spdlog::debug("SpikeToAnalog [Overlay]: {} \u2192 {}", dig_key, ana_key);

            // Resolve or create a shared explicit lane_id for this pairing.
            // If analog already has an explicit lane_id, reuse it; otherwise mint one.
            std::string shared_lane_id;
            if (auto const * od = _state->getSeriesLaneOverride(ana_key);
                od != nullptr && !od->lane_id.empty()) {
                shared_lane_id = od->lane_id;
            } else {
                shared_lane_id = auto_prefix + ana_key;
            }

            // Ensure analog has an explicit override pointing at shared_lane_id.
            // Copy any existing analog override so we don't destroy lane_order etc.
            SeriesLaneOverrideData ana_override;
            if (auto const * od = _state->getSeriesLaneOverride(ana_key); od != nullptr) {
                ana_override = *od;
            }
            ana_override.lane_id = shared_lane_id;
            _state->setSeriesLaneOverride(ana_key, ana_override);

            // Assign the digital series to the same lane with overlay mode
            SeriesLaneOverrideData dig_override;
            dig_override.lane_id = shared_lane_id;
            dig_override.overlay_mode = LaneOverlayMode::Overlay;
            _state->setSeriesLaneOverride(dig_key, dig_override);

            if (overlay_render_digital_events_as_boxes) {
                QString const qdig = QString::fromStdString(dig_key);
                DigitalEventSeriesOptionsData ev_opts;
                if (auto const * existing = _state->seriesOptions().get<DigitalEventSeriesOptionsData>(qdig)) {
                    ev_opts = *existing;
                }
                ev_opts.glyph_shape = EventGlyphShapeData::Box;
                _state->seriesOptions().set(qdig, ev_opts);
            }
        }
        return;
    }

    // Adjacent Below / Adjacent Above: digital series gets its own lane inserted
    // next to the analog series in the visual order.

    // Ensure layout is current before querying lanes
    computeAndApplyLayout();

    // Read current visual order from axis state (top-to-bottom = reverse of lanes vector).
    auto * axis_state = _state->multiLaneAxisState();
    if (axis_state == nullptr) {
        return;
    }

    auto const & lanes = axis_state->lanes();
    int const total_lanes = static_cast<int>(lanes.size());

    // Build visual_order: visual_order[i] = lane_id at visual position i (0 = top)
    std::vector<std::string> visual_order;
    visual_order.reserve(static_cast<size_t>(total_lanes));
    for (int i = total_lanes - 1; i >= 0; --i) {
        visual_order.push_back(lanes[static_cast<size_t>(i)].lane_id);
    }

    // Helper: resolve effective lane_id for any series key
    std::string const auto_prefix = "__auto_lane__";
    auto const resolve_lane_id = [&](std::string const & key) -> std::string {
        if (auto const * od = _state->getSeriesLaneOverride(key);
            od != nullptr && !od->lane_id.empty()) {
            return od->lane_id;
        }
        return auto_prefix + key;
    };

    if (visual_order.empty()) {
        for (auto const & [key, _]: _data_store->eventSeries()) {
            visual_order.push_back(resolve_lane_id(key));
        }
        for (auto const & [key, _]: _data_store->analogSeries()) {
            visual_order.push_back(resolve_lane_id(key));
        }
    }

    // For each pairing, insert the digital auto-lane adjacent to the analog lane.
    // Process in reverse analog-slot order to avoid index shifts when inserting.
    struct PairingToInsert {
        int analog_visual_slot;
        std::string digital_key;
    };
    std::vector<PairingToInsert> insertions;

    for (auto const & pairing: pairings) {
        auto const dig_it = digital_ch_to_key.find(pairing.digital_channel);
        auto const ana_it = analog_ch_to_key.find(pairing.analog_channel);
        if (dig_it == digital_ch_to_key.end()) {
            spdlog::debug("SpikeToAnalog [Adjacent]: digital ch {} not found in group '{}'",
                          pairing.digital_channel, dig_group_norm);
            continue;
        }
        if (ana_it == analog_ch_to_key.end()) {
            spdlog::debug("SpikeToAnalog [Adjacent]: analog ch {} not found in group '{}'",
                          pairing.analog_channel, ana_group_norm);
            continue;
        }

        std::string const & dig_key = dig_it->second;
        std::string const & ana_key = ana_it->second;

        spdlog::debug("SpikeToAnalog [{}]: {} \u2192 {}",
                      mode == SpikeToAnalogPlacementMode::AdjacentBelow ? "AdjacentBelow"
                                                                        : "AdjacentAbove",
                      dig_key,
                      ana_key);

        std::string const ana_lid = resolve_lane_id(ana_key);

        auto const ana_it2 = std::find(visual_order.begin(), visual_order.end(), ana_lid);
        if (ana_it2 == visual_order.end()) {
            continue;// analog not currently visible
        }
        int const ana_slot = static_cast<int>(ana_it2 - visual_order.begin());
        insertions.push_back({ana_slot, dig_key});
    }

    if (insertions.empty()) {
        return;
    }

    // Sort by analog_visual_slot in reverse order to avoid shifting index on insertions
    std::sort(insertions.begin(), insertions.end(), [](PairingToInsert const & a, PairingToInsert const & b) {
        return a.analog_visual_slot > b.analog_visual_slot;
    });

    // Remove any digital lanes that are already in visual_order to prevent duplicates.
    // Then insert them at the new position.
    for (auto const & ins: insertions) {
        std::string const dig_lid = resolve_lane_id(ins.digital_key);

        // Remove digital lane from its current position (if present)
        auto const dig_it2 = std::find(visual_order.begin(), visual_order.end(), dig_lid);
        if (dig_it2 != visual_order.end()) {
            visual_order.erase(dig_it2);
        }

        // Re-find analog slot after potential removal
        std::string const ana_lid = [&]() -> std::string {
            // Find the analog key corresponding to this digital key
            for (auto const & pairing: pairings) {
                auto const dig_ch_it = digital_ch_to_key.find(pairing.digital_channel);
                auto const ana_ch_it = analog_ch_to_key.find(pairing.analog_channel);
                if (dig_ch_it != digital_ch_to_key.end() &&
                    ana_ch_it != analog_ch_to_key.end() &&
                    dig_ch_it->second == ins.digital_key) {
                    return resolve_lane_id(ana_ch_it->second);
                }
            }
            return {};
        }();

        if (ana_lid.empty()) {
            continue;
        }

        auto const ana_pos = std::find(visual_order.begin(), visual_order.end(), ana_lid);
        if (ana_pos == visual_order.end()) {
            continue;
        }

        int const insert_offset = (mode == SpikeToAnalogPlacementMode::AdjacentBelow) ? 1 : 0;
        int const insert_slot = static_cast<int>(ana_pos - visual_order.begin()) + insert_offset;
        int const clamped = std::clamp(insert_slot, 0, static_cast<int>(visual_order.size()));
        visual_order.insert(visual_order.begin() + clamped, dig_lid);
    }

    // Assign new lane_order values: visual slot 0 (top) = highest lane_order.
    constexpr int kLaneOrderStep = 10;
    int const n = static_cast<int>(visual_order.size());

    auto const overrides_snapshot = _state->allSeriesLaneOverrides();

    struct LaneUpdate {
        std::string series_key;
        SeriesLaneOverrideData updated;
    };
    std::vector<LaneUpdate> updates;

    for (int visual_idx = 0; visual_idx < n; ++visual_idx) {
        std::string const & lid = visual_order[static_cast<size_t>(visual_idx)];
        int const new_order = (n - visual_idx) * kLaneOrderStep;

        if (lid.rfind(auto_prefix, 0) == 0) {
            // Auto-lane: series key is the suffix after the prefix
            std::string const series_key = lid.substr(auto_prefix.size());
            SeriesLaneOverrideData new_override;
            new_override.lane_id = lid;
            new_override.lane_order = new_order;
            updates.push_back({series_key, new_override});
        } else {
            // Explicit lane: update all series whose lane_id matches
            for (auto const & [key, od]: overrides_snapshot) {
                if (od.lane_id == lid) {
                    SeriesLaneOverrideData updated = od;
                    updated.lane_order = new_order;
                    updates.push_back({key, updated});
                }
            }
        }
    }

    for (auto & upd: updates) {
        _state->setSeriesLaneOverride(upd.series_key, upd.updated);
    }

    computeAndApplyLayout();
}

DataViewerDiagnostics OpenGLWidget::getDiagnostics() const {
    ensureLayoutCurrent();
    assert(!_cache_state.layout_response_dirty &&
           "OpenGLWidget::getDiagnostics() called while layout_response_dirty is true");
    DataViewerDiagnostics diag;

    auto const & view_state = _state->viewState();
    auto const eff = CorePlotting::computeEffectiveYViewport(view_state);
    float const effective_y_min = eff.y_min;
    float const effective_y_max = eff.y_max;

    // Helper: populate a LaneDiagnostic from a layout entry
    auto makeLane = [&](CorePlotting::SeriesLayout const & layout,
                        std::string const & type_str) -> LaneDiagnostic {
        LaneDiagnostic lane;
        lane.series_key = layout.series_id;
        lane.series_type = type_str;
        lane.lane_index = layout.series_index;
        lane.transform_offset = layout.y_transform.offset;
        lane.transform_gain = layout.y_transform.gain;
        lane.center_y_ndc = layout.y_transform.offset;
        lane.height_ndc = std::abs(layout.y_transform.gain) * 2.0f;

        float const top = lane.center_y_ndc + lane.height_ndc / 2.0f;
        float const bot = lane.center_y_ndc - lane.height_ndc / 2.0f;
        lane.is_on_screen = (top >= effective_y_min) && (bot <= effective_y_max);
        return lane;
    };

    // Analog series
    for (auto const & [key, entry]: _data_store->analogSeries()) {
        auto const * layout = _cache_state.layout_response.findLayout(key);
        if (!layout) continue;

        LaneDiagnostic lane = makeLane(*layout, "Analog");

        // Visibility and per-series options from state
        auto const * opts = _state->seriesOptions().get<AnalogSeriesOptionsData>(QString::fromStdString(key));
        lane.is_visible = opts ? opts->get_is_visible() : true;
        lane.user_scale_factor = opts ? opts->user_scale_factor : 1.0f;

        // Cached statistics
        lane.data_mean = entry.data_cache.cached_mean;
        lane.data_std_dev = entry.data_cache.cached_std_dev;

        // Vertex count from cache
        lane.vertex_count = static_cast<int>(entry.vertex_cache.size());

        diag.lanes.push_back(std::move(lane));
    }

    // Digital event series
    for (auto const & [key, entry]: _data_store->eventSeries()) {
        auto const * layout = _cache_state.layout_response.findLayout(key);
        if (!layout) continue;

        LaneDiagnostic lane = makeLane(*layout, "DigitalEvent");

        auto const * opts = _state->seriesOptions().get<DigitalEventSeriesOptionsData>(QString::fromStdString(key));
        lane.is_visible = opts ? opts->get_is_visible() : true;

        diag.lanes.push_back(std::move(lane));
    }

    // Digital interval series
    for (auto const & [key, entry]: _data_store->intervalSeries()) {
        auto const * layout = _cache_state.layout_response.findLayout(key);
        if (!layout) continue;

        LaneDiagnostic lane = makeLane(*layout, "DigitalInterval");

        auto const * opts = _state->seriesOptions().get<DigitalIntervalSeriesOptionsData>(QString::fromStdString(key));
        lane.is_visible = opts ? opts->get_is_visible() : true;

        diag.lanes.push_back(std::move(lane));
    }

    // Sort lanes by index for consistent display
    std::sort(diag.lanes.begin(), diag.lanes.end(),
              [](auto const & a, auto const & b) { return a.lane_index < b.lane_index; });

    // Rendering stats
    auto const & scene = _cache_state.scene;
    diag.rendering.polyline_batch_count = static_cast<int>(scene.poly_line_batches.size());
    diag.rendering.glyph_batch_count = static_cast<int>(scene.glyph_batches.size());
    diag.rendering.rectangle_batch_count = static_cast<int>(scene.rectangle_batches.size());
    diag.rendering.total_entity_count = static_cast<int>(scene.entity_to_series_key.size());
    diag.rendering.scene_rebuild_count = _scene_rebuild_count;

    int total_verts = 0;
    for (auto const & batch: scene.poly_line_batches) {
        total_verts += static_cast<int>(batch.vertices.size()) / 2;
    }
    for (auto const & batch: scene.glyph_batches) {
        total_verts += static_cast<int>(batch.positions.size());
    }
    for (auto const & batch: scene.rectangle_batches) {
        total_verts += static_cast<int>(batch.bounds.size()) * 4;
    }
    diag.rendering.total_vertex_count = total_verts;
    diag.performance = _perf_metrics;

    return diag;
}

// ============================================================================
// Developer Overlay Controls
// ============================================================================

void OpenGLWidget::setOverlayLaneBoundaries(bool enabled) {
    _overlay_toggles.lane_boundaries = enabled;
    if (_state && _state->developerMode()) {
        update();
    }
}

void OpenGLWidget::setOverlayOriginMarkers(bool enabled) {
    _overlay_toggles.origin_markers = enabled;
    if (_state && _state->developerMode()) {
        update();
    }
}

void OpenGLWidget::setOverlayCrosshair(bool enabled) {
    _overlay_toggles.crosshair = enabled;
    if (_state && _state->developerMode()) {
        update();
    }
}

// ============================================================================
// Developer Overlay Drawing
// ============================================================================

namespace {

/// Convert world Y to canvas pixel Y via effective viewport (accounts for zoom and pan)
float worldYToPixel(float world_y, CorePlotting::EffectiveYViewport const & eff, int canvas_height) {
    float const y_range = eff.y_max - eff.y_min;
    if (y_range <= 0.0f || canvas_height <= 0) {
        return 0.0f;
    }
    // normalized_y: 0 = bottom (eff.y_min), 1 = top (eff.y_max)
    float const normalized_y = (world_y - eff.y_min) / y_range;
    // Canvas: 0 = top, height = bottom → invert
    return static_cast<float>(canvas_height) * (1.0f - normalized_y);
}

/// Color for overlay elements by series type
QColor overlayColorForType(std::string const & type) {
    if (type == "Analog") return {74, 144, 217, 160};         // blue
    if (type == "DigitalEvent") return {92, 184, 92, 160};    // green
    if (type == "DigitalInterval") return {240, 173, 78, 160};// orange
    return {200, 200, 200, 160};                              // fallback grey
}

}// namespace

void OpenGLWidget::setLaneDragOverlay(bool active,
                                      float lane_center,
                                      float lane_extent,
                                      float marker_ndc_y) {
    _drag_overlay = {active, lane_center, lane_extent, marker_ndc_y};
    update();
}

void OpenGLWidget::drawLaneDragOverlay() {
    if (!_drag_overlay.active || !_state) {
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    auto const eff = CorePlotting::computeEffectiveYViewport(_state->viewState());
    int const h = height();
    int const w = width();

    // Translucent highlight rectangle over the dragged lane
    float const top_world = _drag_overlay.lane_center + _drag_overlay.lane_extent / 2.0f;
    float const bot_world = _drag_overlay.lane_center - _drag_overlay.lane_extent / 2.0f;
    int const top_px = static_cast<int>(worldYToPixel(top_world, eff, h));
    int const bot_px = static_cast<int>(worldYToPixel(bot_world, eff, h));
    painter.fillRect(0, top_px, w, bot_px - top_px, QColor(100, 180, 255, 45));

    // Bright horizontal insertion-line marker at the drop target
    int const marker_px = static_cast<int>(worldYToPixel(_drag_overlay.marker_ndc_y, eff, h));
    painter.setPen(QPen(QColor(100, 180, 255), 2));
    painter.drawLine(0, marker_px, w, marker_px);

    painter.end();
}

void OpenGLWidget::drawDeveloperHUD(QPainter & painter) {
    painter.save();
    QFont font = painter.font();
    font.setPointSize(9);
    font.setBold(true);
    painter.setFont(font);

    QString const text = QStringLiteral("FPS: %1 | Paint: %2 ms (Rebuild: %3 ms | Upload: %4 ms | Draw: %5 ms) | Poly: %6 KB")
                                 .arg(_perf_metrics.fps, 0, 'f', 1)
                                 .arg(_perf_metrics.total_paint_ms, 0, 'f', 2)
                                 .arg(_perf_metrics.scene_rebuild_ms, 0, 'f', 2)
                                 .arg(_perf_metrics.scene_upload_ms, 0, 'f', 2)
                                 .arg(_perf_metrics.gl_draw_ms, 0, 'f', 2)
                                 .arg(static_cast<double>(_perf_metrics.total_vertex_bytes) / 1024.0, 0, 'f', 1);

    QFontMetrics const fm(font);
    int const text_width = fm.horizontalAdvance(text);
    int const text_height = fm.height();
    int const padding_x = 8;
    int const padding_y = 4;
    int const x = width() - text_width - padding_x * 2 - 12;
    int const y = 12;

    QRect const bg_rect(x, y, text_width + padding_x * 2, text_height + padding_y * 2);
    painter.fillRect(bg_rect, QColor(20, 24, 30, 200));
    painter.setPen(QPen(QColor(80, 120, 160), 1));
    painter.drawRect(bg_rect);

    painter.setPen(QColor(0, 255, 180));
    painter.drawText(x + padding_x, y + padding_y + fm.ascent(), text);
    painter.restore();
}

void OpenGLWidget::drawDeveloperOverlays() {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (_overlay_toggles.lane_boundaries) {
        drawLaneBoundaries(painter);
    }
    if (_overlay_toggles.origin_markers) {
        drawOriginMarkers(painter);
    }
    if (_overlay_toggles.crosshair) {
        drawCursorCrosshair(painter);
    }

    drawDeveloperHUD(painter);

    painter.end();
}

void OpenGLWidget::drawLaneBoundaries(QPainter & painter) {
    auto const & layouts = _cache_state.layout_response.layouts;
    int const h = height();
    int const w = width();
    auto const eff = CorePlotting::computeEffectiveYViewport(_state->viewState());

    QFont const font(QStringLiteral("monospace"), 8);
    painter.setFont(font);

    QPen pen;
    pen.setStyle(Qt::DashLine);
    pen.setWidth(1);

    for (auto const & layout: layouts) {
        float const center_world = layout.y_transform.offset;
        float const half_height = std::abs(layout.y_transform.gain);

        float const top_world = center_world + half_height;
        float const bot_world = center_world - half_height;

        float const top_px = worldYToPixel(top_world, eff, h);
        float const bot_px = worldYToPixel(bot_world, eff, h);

        QColor const color = overlayColorForType(
                _data_store->analogSeries().count(layout.series_id)  ? "Analog"
                : _data_store->eventSeries().count(layout.series_id) ? "DigitalEvent"
                : _data_store->intervalSeries().count(layout.series_id)
                        ? "DigitalInterval"
                        : "");

        pen.setColor(color);
        painter.setPen(pen);

        // Top boundary
        painter.drawLine(0, static_cast<int>(top_px), w, static_cast<int>(top_px));
        // Bottom boundary
        painter.drawLine(0, static_cast<int>(bot_px), w, static_cast<int>(bot_px));

        // Label at left margin
        painter.setPen(QColor(color.red(), color.green(), color.blue(), 220));
        QString const label = QStringLiteral("Lane %1: %2")
                                      .arg(layout.series_index)
                                      .arg(QString::fromStdString(layout.series_id));
        painter.drawText(4, static_cast<int>(top_px) + 12, label);
    }
}

void OpenGLWidget::drawOriginMarkers(QPainter & painter) {
    auto const & layouts = _cache_state.layout_response.layouts;
    int const h = height();

    QPen pen;
    pen.setWidth(2);

    auto const eff = CorePlotting::computeEffectiveYViewport(_state->viewState());

    for (auto const & layout: layouts) {
        float const center_world = layout.y_transform.offset;
        float const center_px = worldYToPixel(center_world, eff, h);

        QColor const color = overlayColorForType(
                _data_store->analogSeries().count(layout.series_id)  ? "Analog"
                : _data_store->eventSeries().count(layout.series_id) ? "DigitalEvent"
                : _data_store->intervalSeries().count(layout.series_id)
                        ? "DigitalInterval"
                        : "");

        pen.setColor(color);
        painter.setPen(pen);

        // Short horizontal tick at left edge marking the series origin
        painter.drawLine(0, static_cast<int>(center_px), 20, static_cast<int>(center_px));
    }
}

void OpenGLWidget::drawCursorCrosshair(QPainter & painter) {
    if (_last_mouse_pos.isNull()) {
        return;
    }

    int const w = width();
    int const h = height();
    int const mx = _last_mouse_pos.x();
    int const my = _last_mouse_pos.y();

    // Crosshair lines
    QPen pen(QColor(255, 255, 255, 80));
    pen.setWidth(1);
    painter.setPen(pen);
    painter.drawLine(mx, 0, mx, h);
    painter.drawLine(0, my, w, my);

    // Compact readout near cursor
    float const time = canvasXToTime(static_cast<float>(mx));
    float const ndc_y = -1.0f + 2.0f * (static_cast<float>(h) - static_cast<float>(my)) / static_cast<float>(h);

    auto const series_hit = findSeriesAtPosition(
            static_cast<float>(mx), static_cast<float>(my));
    QString series_label = QStringLiteral("none");
    if (series_hit) {
        series_label = QStringLiteral("%1: %2")
                               .arg(QString::fromStdString(series_hit->first),
                                    QString::fromStdString(series_hit->second));
    }

    QString const text = QStringLiteral("T=%1  Y=%2  (%3)")
                                 .arg(static_cast<double>(time), 0, 'f', 1)
                                 .arg(static_cast<double>(ndc_y), 0, 'f', 3)
                                 .arg(series_label);

    // Draw readout with a semi-transparent background for legibility
    QFont const font(QStringLiteral("monospace"), 8);
    painter.setFont(font);
    QFontMetrics const fm(font);
    QRect const text_rect = fm.boundingRect(text);

    int const text_x = mx + 12;
    int const text_y = my - 12;
    QRect const bg_rect(text_x - 2, text_y - text_rect.height(), text_rect.width() + 4, text_rect.height() + 4);
    painter.fillRect(bg_rect, QColor(0, 0, 0, 140));

    painter.setPen(QColor(255, 255, 255, 220));
    painter.drawText(text_x, text_y, text);
}