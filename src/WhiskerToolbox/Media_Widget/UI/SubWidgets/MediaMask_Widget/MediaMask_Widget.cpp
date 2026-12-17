#include "MediaMask_Widget.hpp"
#include "ui_MediaMask_Widget.h"

#include "MaskDilationWidget/MaskDilationWidget.hpp"
#include "Media_Widget/Core/MediaWidgetState.hpp"
#include "Media_Widget/Rendering/Media_Window/Media_Window.hpp"
#include "Media_Widget/UI/Tools/MediaToolId.hpp"
#include "SelectionWidgets/MaskBrushSelectionWidget.hpp"
#include "SelectionWidgets/MaskNoneSelectionWidget.hpp"

#include "ColorAlphaControls.hpp"
#include "Common/Collapsible_Widget/Section.hpp"
#include "CoreGeometry/masks.hpp"
#include "DataManager/DataManager.hpp"
#include "ImageProcessing/OpenCVUtility.hpp"
#include "Masks/Mask_Data.hpp"

#include <QLabel>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include <cmath>
#include <set>

MediaMask_Widget::MediaMask_Widget(std::shared_ptr<DataManager> data_manager, Media_Window * scene, MediaWidgetState * state, QWidget * parent)
    : QWidget(parent),
      ui(new Ui::MediaMask_Widget),
      _data_manager{std::move(data_manager)},
      _scene{scene},
      _state{state} {
    ui->setupUi(this);

    // Set size policy for proper resizing
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    // Setup selection modes
    _selection_modes["(None)"] = Selection_Mode::None;
    _selection_modes["Brush"] = Selection_Mode::Brush;

    ui->selection_mode_combo->addItems(QStringList(_selection_modes.keys()));

    connect(ui->selection_mode_combo, &QComboBox::currentTextChanged, this, &MediaMask_Widget::_toggleSelectionMode);

    connect(ui->color_picker, &ColorAlphaControls::alphaChanged,
            this, &MediaMask_Widget::_setMaskAlpha);
    connect(ui->color_picker, &ColorAlphaControls::colorChanged,
            this, &MediaMask_Widget::_setMaskColor);

    // Connect bounding box control
    connect(ui->show_bounding_box_checkbox, &QCheckBox::toggled,
            this, &MediaMask_Widget::_toggleShowBoundingBox);

    // Connect outline control
    connect(ui->show_outline_checkbox, &QCheckBox::toggled,
            this, &MediaMask_Widget::_toggleShowOutline);

    // Connect transparency control
    connect(ui->use_as_transparency_checkbox, &QCheckBox::toggled,
            this, &MediaMask_Widget::_toggleUseAsTransparency);

    // Setup the selection mode widgets
    _setupSelectionModePages();

    // Setup the dilation widget
    _setupDilationWidget();
}

MediaMask_Widget::~MediaMask_Widget() {
    delete ui;
}

void MediaMask_Widget::showEvent(QShowEvent * event) {

    static_cast<void>(event);

    spdlog::debug("MediaMask_Widget: showEvent");
    connect(_scene, &Media_Window::leftClickCanvas, this, &MediaMask_Widget::_clickedInVideo);
    connect(_scene, &Media_Window::mouseMoveCanvas, this, &MediaMask_Widget::_mouseMoveInVideo);
    connect(_scene, &Media_Window::leftRelease, this, &MediaMask_Widget::_mouseReleased);
    connect(_scene, &Media_Window::rightRelease, this, &MediaMask_Widget::_mouseReleased);
}

void MediaMask_Widget::hideEvent(QHideEvent * event) {

    static_cast<void>(event);

    spdlog::debug("MediaMask_Widget: hideEvent");

    // Guard against _scene being destroyed before hideEvent is called
    if (!_scene) {
        return;
    }

    disconnect(_scene, &Media_Window::leftClickCanvas, this, &MediaMask_Widget::_clickedInVideo);
    disconnect(_scene, &Media_Window::mouseMoveCanvas, this, &MediaMask_Widget::_mouseMoveInVideo);
    disconnect(_scene, &Media_Window::leftRelease, this, &MediaMask_Widget::_mouseReleased);
    disconnect(_scene, &Media_Window::rightRelease, this, &MediaMask_Widget::_mouseReleased);

    // Clean up hover circle when switching away from mask widget
    _scene->setShowHoverCircle(false);
}

void MediaMask_Widget::_setupSelectionModePages() {
    // Create the "None" mode page using our widget
    _noneSelectionWidget = new mask_widget::MaskNoneSelectionWidget();
    ui->mode_stacked_widget->addWidget(_noneSelectionWidget);

    // Create the "Brush" mode page using our new widget
    _brushSelectionWidget = new mask_widget::MaskBrushSelectionWidget();
    ui->mode_stacked_widget->addWidget(_brushSelectionWidget);

    // Connect signals from the brush selection widget
    connect(_brushSelectionWidget, &mask_widget::MaskBrushSelectionWidget::brushSizeChanged,
            this, &MediaMask_Widget::_setBrushSize);
    connect(_brushSelectionWidget, &mask_widget::MaskBrushSelectionWidget::hoverCircleVisibilityChanged,
            this, &MediaMask_Widget::_toggleShowHoverCircle);
    connect(_brushSelectionWidget, &mask_widget::MaskBrushSelectionWidget::allowEmptyMaskChanged,
            this, &MediaMask_Widget::_onAllowEmptyMaskChanged);

    // Set initial page
    ui->mode_stacked_widget->setCurrentIndex(0);
}

void MediaMask_Widget::setActiveKey(std::string const & key) {
    _active_key = key;
    ui->name_label->setText(QString::fromStdString(key));

    // Set the color picker to the current mask color if available
    if (!key.empty() && _state) {
        auto const * config = _state->displayOptions().get<MaskDisplayOptions>(QString::fromStdString(key));

        if (config) {
            ui->color_picker->setColor(QString::fromStdString(config->hex_color()));
            ui->color_picker->setAlpha(config->alpha());

            // Set bounding box checkbox
            ui->show_bounding_box_checkbox->blockSignals(true);
            ui->show_bounding_box_checkbox->setChecked(config->show_bounding_box);
            ui->show_bounding_box_checkbox->blockSignals(false);

            // Set outline checkbox
            ui->show_outline_checkbox->blockSignals(true);
            ui->show_outline_checkbox->setChecked(config->show_outline);
            ui->show_outline_checkbox->blockSignals(false);

            // Set transparency checkbox
            ui->use_as_transparency_checkbox->blockSignals(true);
            ui->use_as_transparency_checkbox->setChecked(config->use_as_transparency);
            ui->use_as_transparency_checkbox->blockSignals(false);
        }
    }
}

void MediaMask_Widget::_setMaskAlpha(float alpha) {

    if (!_active_key.empty() && _state) {
        auto const key = QString::fromStdString(_active_key);
        auto * mask_opts = _state->displayOptions().getMutable<MaskDisplayOptions>(key);
        if (mask_opts) {
            mask_opts->alpha() = alpha;
            _state->displayOptions().notifyChanged<MaskDisplayOptions>(key);
        }
        _scene->UpdateCanvas();
    }
}

void MediaMask_Widget::_setMaskColor(QString const & hex_color) {
    if (!_active_key.empty() && _state) {
        auto const key = QString::fromStdString(_active_key);
        auto * mask_opts = _state->displayOptions().getMutable<MaskDisplayOptions>(key);
        if (mask_opts) {
            mask_opts->hex_color() = hex_color.toStdString();
            _state->displayOptions().notifyChanged<MaskDisplayOptions>(key);
        }
        _scene->UpdateCanvas();
    }
}

void MediaMask_Widget::_toggleSelectionMode(QString const & text) {
    _selection_mode = _selection_modes[text];

    // Switch to the appropriate page in the stacked widget
    int const pageIndex = static_cast<int>(_selection_mode);
    ui->mode_stacked_widget->setCurrentIndex(pageIndex);

    // Update hover circle visibility based on the mode
    if (_selection_mode == Selection_Mode::Brush && !_isEraserInteractionActive()) {
        _scene->setShowHoverCircle(_brushSelectionWidget->isHoverCircleVisible());
        _scene->setHoverCircleRadius(_effectiveBrushRadiusCanvas());
    } else if (!_isEraserInteractionActive()) {
        _scene->setShowHoverCircle(false);
    }

    spdlog::debug("MediaMask_Widget: selection mode changed to {}", text.toStdString());
}

bool MediaMask_Widget::_isEraserInteractionActive() const {
    return _state != nullptr && !_active_key.empty() && _state->activeMediaTool() == MediaToolId::Eraser;
}

int MediaMask_Widget::_effectiveBrushRadiusCanvas() const {
    if (_isEraserInteractionActive()) {
        return _state->eraserPrefs().radius_px;
    }

    return _brushSelectionWidget->getBrushSize();
}

void MediaMask_Widget::_clickedInVideo(CanvasCoordinates const & canvas_coords) {
    if (_active_key.empty()) {
        spdlog::debug("MediaMask_Widget: no active mask key");
        return;
    }

    if (_isEraserInteractionActive()) {
        spdlog::debug("MediaMask_Widget: Eraser tool click - removing mask pixels");
        _is_dragging = true;
        _is_adding_mode = false;
        _removeFromMask(canvas_coords);
        return;
    }

    if (_state && _scene && _scene->isUnifiedSelectionEnabled() &&
        _state->activeMediaTool() == MediaToolId::Select &&
        _selection_mode != Selection_Mode::Brush) {
        return;
    }

    spdlog::debug("MediaMask_Widget: left click at canvas ({}, {}) selection mode {}", canvas_coords.x, canvas_coords.y,
                  static_cast<int>(_selection_mode));

    // Process the click based on selection mode
    switch (_selection_mode) {
        case Selection_Mode::None:
            // Do nothing in None mode
            break;
        case Selection_Mode::Brush:
            _is_dragging = true;
            _is_adding_mode = true;
            _addToMask(canvas_coords);
            break;
    }
}

void MediaMask_Widget::_setBrushSize(int size) {
    if (_selection_mode == Selection_Mode::Brush && !_isEraserInteractionActive()) {
        _scene->setHoverCircleRadius(size);
    }
    spdlog::debug("MediaMask_Widget: brush size set to {}", size);
}

void MediaMask_Widget::_toggleShowHoverCircle(bool checked) {
    if (_selection_mode == Selection_Mode::Brush && !_isEraserInteractionActive()) {
        _scene->setShowHoverCircle(checked);
    }
    spdlog::debug("MediaMask_Widget: show hover circle {}", checked ? "enabled" : "disabled");
}

void MediaMask_Widget::_toggleShowBoundingBox(bool checked) {
    if (!_active_key.empty() && _state) {
        auto const key = QString::fromStdString(_active_key);
        auto * mask_opts = _state->displayOptions().getMutable<MaskDisplayOptions>(key);
        if (mask_opts) {
            mask_opts->show_bounding_box = checked;
            _state->displayOptions().notifyChanged<MaskDisplayOptions>(key);
        }
        _scene->UpdateCanvas();
    }
    spdlog::debug("MediaMask_Widget: show bounding box {}", checked ? "enabled" : "disabled");
}

void MediaMask_Widget::_toggleShowOutline(bool checked) {
    if (!_active_key.empty() && _state) {
        auto const key = QString::fromStdString(_active_key);
        auto * mask_opts = _state->displayOptions().getMutable<MaskDisplayOptions>(key);
        if (mask_opts) {
            mask_opts->show_outline = checked;
            _state->displayOptions().notifyChanged<MaskDisplayOptions>(key);
        }
        _scene->UpdateCanvas();
    }
    spdlog::debug("MediaMask_Widget: show outline {}", checked ? "enabled" : "disabled");
}

void MediaMask_Widget::_toggleUseAsTransparency(bool checked) {
    spdlog::debug("MediaMask_Widget: use-as-transparency checkbox {}", checked ? "enabled" : "disabled");

    if (!_active_key.empty() && _state) {
        auto const key = QString::fromStdString(_active_key);
        auto * mask_opts = _state->displayOptions().getMutable<MaskDisplayOptions>(key);
        if (mask_opts) {
            mask_opts->use_as_transparency = checked;
            _state->displayOptions().notifyChanged<MaskDisplayOptions>(key);
            spdlog::debug("MediaMask_Widget: updated mask display options for key {}", _active_key);
        } else {
            spdlog::debug("MediaMask_Widget: no mask display options for key {}", _active_key);
        }
        _scene->UpdateCanvas();
    } else {
        spdlog::debug("MediaMask_Widget: use-as-transparency toggle skipped (no active key or state)");
    }
    spdlog::debug("MediaMask_Widget: use as transparency {}", checked ? "enabled" : "disabled");
}

void MediaMask_Widget::_setupDilationWidget() {
    // Create the dilation widget and section
    _dilation_widget = new MaskDilationWidget(this);
    _dilation_section = new Section(this, "Mask Dilation");
    _dilation_section->setContentLayout(*new QVBoxLayout());
    _dilation_section->layout()->addWidget(_dilation_widget);
    _dilation_section->autoSetContentLayout();

    // Connect dilation widget signals
    connect(_dilation_widget, &MaskDilationWidget::optionsChanged,
            this, &MediaMask_Widget::_onDilationOptionsChanged);
    connect(_dilation_widget, &MaskDilationWidget::applyRequested,
            this, &MediaMask_Widget::_onDilationApplyRequested);

    // Replace the placeholder widget with the dilation section
    auto * layout = qobject_cast<QVBoxLayout *>(ui->verticalLayout);
    if (layout) {
        // Find the placeholder widget
        for (int i = 0; i < layout->count(); ++i) {
            QLayoutItem * item = layout->itemAt(i);
            if (item && item->widget() && item->widget() == ui->dilation_section_placeholder) {
                // Replace the placeholder with the dilation section
                layout->removeWidget(ui->dilation_section_placeholder);
                ui->dilation_section_placeholder->hide();
                layout->insertWidget(i, _dilation_section);
                break;
            }
        }
    }
}

void MediaMask_Widget::_onDilationOptionsChanged(MaskDilationOptions const & options) {
    if (options.active && options.preview) {
        _applyMaskDilation(options);
    } else {
        _restoreOriginalMaskData();
    }
}

void MediaMask_Widget::_onDilationApplyRequested() {
    _applyDilationPermanently();
}

void MediaMask_Widget::_applyMaskDilation(MaskDilationOptions const & options) {
    if (_active_key.empty()) {
        return;
    }

    auto mask_data = _data_manager->getData<MaskData>(_active_key);
    if (!mask_data) {
        return;
    }

    // Store original data if not already stored
    _storeOriginalMaskData();

    auto const & original_masks = _original_mask_data[_active_key];

    // Apply dilation to each mask at current time
    std::vector<Mask2D> dilated_masks;
    auto image_size = mask_data->getImageSize();

    for (auto const & single_mask: original_masks) {
        if (!single_mask.empty()) {
            auto dilated_mask = ImageProcessing::dilate_mask(single_mask.points(), image_size, options);
            dilated_masks.emplace_back(std::move(dilated_mask));
        }
    }

    // Set preview data in the Media_Window
    _scene->setPreviewMaskData(_active_key, dilated_masks, true);
    _preview_active = true;

    // Update the display by updating the canvas
    _scene->UpdateCanvas();
}

void MediaMask_Widget::_applyDilationPermanently() {
    if (!_preview_active || _active_key.empty()) {
        return;
    }

    auto mask_data = _data_manager->getData<MaskData>(_active_key);
    if (!mask_data) {
        return;
    }

    auto preview_masks = _scene->getPreviewMaskData(_active_key);

    auto time_position = _state->current_position;
    auto current_index_and_frame = TimeIndexAndFrame(time_position.index,
                                                     time_position.time_frame.get());

    // Clear existing masks at this time
    mask_data->clearAtTime(current_index_and_frame,
                           NotifyObservers::No);

    // Add the dilated masks
    for (auto const & dilated_mask: preview_masks) {
        if (!dilated_mask.empty()) {
            mask_data->addAtTime(current_index_and_frame, dilated_mask, NotifyObservers::No);
        }
    }

    // Notify observers
    mask_data->notifyObservers();

    // Clear preview data
    _scene->setPreviewMaskData(_active_key, {}, false);
    _preview_active = false;
    _original_mask_data.clear();

    // Reset the dilation widget
    MaskDilationOptions const default_options;
    _dilation_widget->setOptions(default_options);

    spdlog::debug("MediaMask_Widget: mask dilation applied permanently");
}

void MediaMask_Widget::_storeOriginalMaskData() {
    if (_active_key.empty() || _original_mask_data.count(_active_key) > 0) {
        return;// Already stored or no active key
    }

    auto mask_data = _data_manager->getData<MaskData>(_active_key);
    if (!mask_data) {
        return;
    }

    // Get current time and store the original mask data
    auto const current_position = _state->current_position;

    auto current_mask_index = current_position.convertTo(mask_data->getTimeFrame().get());
    auto const & masks_at_time = mask_data->getAtTime(current_mask_index);

    _original_mask_data[_active_key] = std::vector<Mask2D>(masks_at_time.begin(), masks_at_time.end());
}

void MediaMask_Widget::_restoreOriginalMaskData() {
    if (!_preview_active) {
        return;
    }

    // Clear preview data from Media_Window
    _scene->setPreviewMaskData(_active_key, {}, false);
    _preview_active = false;

    // Update the display
    _scene->UpdateCanvas();
}

void MediaMask_Widget::_addToMask(CanvasCoordinates const & canvas_coords) {
    auto mask_data = _data_manager->getData<MaskData>(_active_key);
    if (!mask_data) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: could not retrieve mask data for key {}", _active_key);
        }
        return;
    }

    // Get mask image size for coordinate transformation
    auto mask_image_size = mask_data->getImageSize();
    if (mask_image_size.width <= 0 || mask_image_size.height <= 0) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: invalid mask image size");
        }
        return;
    }

    // Get canvas size for transformation
    auto [canvas_width, canvas_height] = _scene->getCanvasSize();
    if (canvas_width <= 0 || canvas_height <= 0) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: invalid canvas size");
        }
        return;
    }

    // Transform canvas coordinates directly to mask coordinates
    // This maintains separation of concerns - no need to access media data
    float const x_mask_raw = (canvas_coords.x / static_cast<float>(canvas_width)) * static_cast<float>(mask_image_size.width);
    float const y_mask_raw = (canvas_coords.y / static_cast<float>(canvas_height)) * static_cast<float>(mask_image_size.height);

    // Get brush size and scale it separately for each dimension to preserve circle shape
    int const brush_radius_canvas = _effectiveBrushRadiusCanvas();
    float const scale_x = static_cast<float>(mask_image_size.width) / static_cast<float>(canvas_width);
    float const scale_y = static_cast<float>(mask_image_size.height) / static_cast<float>(canvas_height);

    // Calculate scaled brush radius for each dimension
    float const brush_radius_x = static_cast<float>(brush_radius_canvas) * scale_x;
    float const brush_radius_y = static_cast<float>(brush_radius_canvas) * scale_y;

    // Use the transformed coordinates directly - hover circle is now centered on cursor
    float const x_mask = x_mask_raw;
    float const y_mask = y_mask_raw;

    // Generate ellipse pixels using the new general-purpose function
    auto brush_pixels = generate_ellipse_pixels(x_mask, y_mask, brush_radius_x, brush_radius_y);

    auto time_position = _state->current_position;
    auto current_index_and_frame = TimeIndexAndFrame(time_position.index,
                                                     time_position.time_frame.get());
    auto const & existing_masks = mask_data->getAtTime(current_index_and_frame);

    // Get or create the primary mask (index 0)
    std::vector<Point2D<uint32_t>> primary_mask;
    if (!existing_masks.empty()) {
        primary_mask = existing_masks[0].points();// Copy the existing mask at index 0
    }
    // If no masks exist, primary_mask starts empty

    // Create a set of existing pixels in the primary mask for fast lookup
    std::set<std::pair<int, int>> existing_pixel_set;
    for (auto const & point: primary_mask) {
        existing_pixel_set.insert({static_cast<int>(point.x),
                                   static_cast<int>(point.y)});
    }

    // Add new pixels that don't already exist in the primary mask
    int added_count = 0;
    for (auto const & pixel: brush_pixels) {
        std::pair<int, int> const pixel_key = {static_cast<int>(pixel.x),
                                               static_cast<int>(pixel.y)};
        if (existing_pixel_set.find(pixel_key) == existing_pixel_set.end()) {
            primary_mask.push_back(pixel);
            existing_pixel_set.insert(pixel_key);// Update set to avoid adding duplicates within this operation
            added_count++;
        }
    }

    auto const primary_mask_size = primary_mask.size();

    // Only update the mask data if we added new pixels
    if (added_count > 0) {
        // Clear all masks at this time
        mask_data->clearAtTime(current_index_and_frame,
                               NotifyObservers::No);
        mask_data->addAtTime(current_index_and_frame, Mask2D(std::move(primary_mask)), NotifyObservers::No);

        // Notify observers
        mask_data->notifyObservers();
    }

    if (_debug_performance) {
        spdlog::debug(
                "MediaMask_Widget: brush add - {} new pixels ({} generated brush pixels), primary mask size {}",
                added_count, brush_pixels.size(), primary_mask_size);
    }
}

void MediaMask_Widget::_removeFromMask(CanvasCoordinates const & canvas_coords) {
    auto mask_data = _data_manager->getData<MaskData>(_active_key);
    if (!mask_data) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: could not retrieve mask data for key {}", _active_key);
        }
        return;
    }

    // Get mask image size for coordinate transformation
    auto mask_image_size = mask_data->getImageSize();
    if (mask_image_size.width <= 0 || mask_image_size.height <= 0) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: invalid mask image size");
        }
        return;
    }

    // Get canvas size for transformation
    auto [canvas_width, canvas_height] = _scene->getCanvasSize();
    if (canvas_width <= 0 || canvas_height <= 0) {
        if (_debug_performance) {
            spdlog::warn("MediaMask_Widget: invalid canvas size");
        }
        return;
    }

    // Transform canvas coordinates directly to mask coordinates
    // This maintains separation of concerns - no need to access media data
    float const x_mask_raw = (canvas_coords.x / static_cast<float>(canvas_width)) * static_cast<float>(mask_image_size.width);
    float const y_mask_raw = (canvas_coords.y / static_cast<float>(canvas_height)) * static_cast<float>(mask_image_size.height);

    // Get brush size and scale it separately for each dimension to preserve circle shape
    int const brush_radius_canvas = _effectiveBrushRadiusCanvas();
    float const scale_x = static_cast<float>(mask_image_size.width) / static_cast<float>(canvas_width);
    float const scale_y = static_cast<float>(mask_image_size.height) / static_cast<float>(canvas_height);

    // Calculate scaled brush radius for each dimension
    float const brush_radius_x = static_cast<float>(brush_radius_canvas) * scale_x;
    float const brush_radius_y = static_cast<float>(brush_radius_canvas) * scale_y;

    // Use the transformed coordinates directly - hover circle is now centered on cursor
    float const x_mask = x_mask_raw;
    float const y_mask = y_mask_raw;

    // Get current time and existing masks
    auto time_position = _state->current_position;
    auto current_index_and_frame = TimeIndexAndFrame(time_position.index,
                                                     time_position.time_frame.get());
    auto const & existing_masks = mask_data->getAtTime(current_index_and_frame);

    // Check if there's a primary mask (index 0) to remove from
    if (existing_masks.empty()) {
        if (_debug_performance) {
            spdlog::debug("MediaMask_Widget: brush remove - no mask at current time");
        }
        return;
    }

    // Work with the primary mask (index 0)
    auto const & primary_mask = existing_masks[0];
    std::vector<Point2D<uint32_t>> filtered_mask;
    int removed_count = 0;

    // Filter out pixels within brush radius from the primary mask
    for (auto const & point: primary_mask) {
        // Calculate elliptical distance from brush center
        float const dx = static_cast<float>(point.x) - x_mask;
        float const dy = static_cast<float>(point.y) - y_mask;
        float const normalized_dx = dx / brush_radius_x;
        float const normalized_dy = dy / brush_radius_y;
        float const ellipse_distance = normalized_dx * normalized_dx + normalized_dy * normalized_dy;

        // Keep pixels outside brush ellipse
        if (ellipse_distance > 1.0f) {
            filtered_mask.push_back(point);
        } else {
            removed_count++;
        }
    }

    auto const remaining_mask_size = filtered_mask.size();

    // Only update if we actually removed pixels
    if (removed_count > 0) {

        mask_data->clearAtTime(current_index_and_frame,
                               NotifyObservers::No);

        // Add the filtered mask back if it still has points OR if empty masks are allowed
        if (!filtered_mask.empty() || _allow_empty_mask) {
            mask_data->addAtTime(current_index_and_frame, Mask2D(std::move(filtered_mask)), NotifyObservers::No);
        }

        // Notify observers
        mask_data->notifyObservers();
    }

    if (_debug_performance) {
        spdlog::debug("MediaMask_Widget: brush remove - removed {} pixels, remaining {}", removed_count,
                      remaining_mask_size);
    }
}

void MediaMask_Widget::_mouseMoveInVideo(CanvasCoordinates const & canvas_coords) {
    if (_active_key.empty() || !_is_dragging) {
        return;
    }

    if (!_isEraserInteractionActive() && _selection_mode != Selection_Mode::Brush) {
        return;
    }

    bool const perf_logging = _scene != nullptr && _scene->hoverCirclePerfLogging();
    QElapsedTimer timer;
    if (perf_logging) {
        timer.start();
    }

    if (_is_adding_mode) {
        _addToMask(canvas_coords);
    } else {
        _removeFromMask(canvas_coords);
    }

    if (perf_logging) {
        static int drag_move_count = 0;
        ++drag_move_count;
        qint64 const us = timer.nsecsElapsed() / 1000;
        if (drag_move_count % 50 == 0 || us > 5000) {
            spdlog::debug("[HoverCirclePerf] MediaMask_Widget mask_drag move#={} us={} mode={}",
                          drag_move_count,
                          us,
                          _is_adding_mode ? "add" : "remove");
        }
    }
}

void MediaMask_Widget::_mouseReleased() {
    // Stop dragging when mouse is released
    bool const was_dragging = _is_dragging;
    _is_dragging = false;

    // Update canvas once when brush or eraser drag operation is completed
    if (was_dragging && (_isEraserInteractionActive() || _selection_mode == Selection_Mode::Brush)) {
        _scene->UpdateCanvas();
        if (_debug_performance) {
            spdlog::debug("MediaMask_Widget: brush/eraser drag finished, canvas updated");
        }
    }
}

void MediaMask_Widget::_onAllowEmptyMaskChanged(bool allow) {
    _allow_empty_mask = allow;
    if (_debug_performance) {
        spdlog::debug("MediaMask_Widget: allow empty mask {}", allow ? "enabled" : "disabled");
    }
}

void MediaMask_Widget::resizeEvent(QResizeEvent * event) {
    QWidget::resizeEvent(event);

    // Ensure the stacked widget components resize properly
    int const availableWidth = width() - 20;// Account for margins

    // Update stacked widget width
    ui->mode_stacked_widget->setFixedWidth(availableWidth);

    // Update all widgets in the stacked widget
    for (int i = 0; i < ui->mode_stacked_widget->count(); ++i) {
        QWidget * widget = ui->mode_stacked_widget->widget(i);
        if (widget) {
            widget->setFixedWidth(availableWidth);
        }
    }
}