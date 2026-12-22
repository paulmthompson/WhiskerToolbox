#include "MediaPropertiesWidget.hpp"
#include "ui_MediaPropertiesWidget.h"

#include "CanvasCoord_Widget.hpp"
#include "MediaDebugPanel.hpp"
#include "Media_Widget/Core/MediaWidgetState.hpp"
#include "Media_Widget/UI/SubWidgets/MediaInterval_Widget/MediaInterval_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaMask_Widget/MediaMask_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaPoint_Widget/MediaPoint_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaProcessing_Widget/MediaProcessing_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaTensor_Widget/MediaTensor_Widget.hpp"
#include "Media_Widget/UI/SubWidgets/MediaText_Widget/MediaText_Widget.hpp"
#include "Rendering/Media_Window/Media_Window.hpp"
#include "Rulers/MediaRuler_Widget.hpp"

#include "Common/Collapsible_Widget/Section.hpp"
#include "DataManager/DataManager.hpp"

#include <QCheckBox>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <iostream>

MediaPropertiesWidget::MediaPropertiesWidget(std::shared_ptr<MediaWidgetState> state,
                                             std::shared_ptr<DataManager> data_manager,
                                             Media_Window * media_window,
                                             QWidget * parent)
    : QWidget(parent),
      ui(new Ui::MediaPropertiesWidget),
      _state(std::move(state)),
      _data_manager(std::move(data_manager)),
      _media_window(media_window) {
    ui->setupUi(this);

    if (_media_window && _state) {
        _media_window->setMediaWidgetState(_state.get());
    }

    ui->scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    _setupTextOverlays();
    _setupCanvasCoordSection();
    _setupRulerSection();
    _setupFeatureTable();
    _createStackedWidgets();
    _setupDebugPanel();
    _connectTextWidgetToScene();
    _connectStateSignals();
}

MediaPropertiesWidget::~MediaPropertiesWidget() {
    // Proactively hide stacked pages while _media_window is still valid
    if (ui && ui->stackedWidget) {
        for (int i = 0; i < ui->stackedWidget->count(); ++i) {
            QWidget * w = ui->stackedWidget->widget(i);
            if (w && w->isVisible()) {
                w->hide();
            }
        }
    }

    delete ui;
}

void MediaPropertiesWidget::resizeEvent(QResizeEvent * event) {
    QWidget::resizeEvent(event);
    _updateChildWidths();
}

void MediaPropertiesWidget::_updateChildWidths() {
    int const w = ui->scrollArea->viewport()->width();
    if (w <= 0) {
        return;
    }
    ui->feature_table_widget->setFixedWidth(w);
    ui->stackedWidget->setFixedWidth(w);
}

void MediaPropertiesWidget::setMediaWindow(Media_Window * media_window) {
    _media_window = media_window;

    // Connect text widget to the new media window
    _connectTextWidgetToScene();

    // Update existing stacked widgets with the new Media_Window reference
    // The widgets need the media window for drawing operations
    if (_media_window && ui->stackedWidget) {
        // Recreate stacked widgets with new media window
        // Clear existing widgets
        while (ui->stackedWidget->count() > 1) {
            QWidget * w = ui->stackedWidget->widget(ui->stackedWidget->count() - 1);
            ui->stackedWidget->removeWidget(w);
            delete w;
        }

        _createStackedWidgets();
    }

    if (_debug_panel != nullptr) {
        _debug_panel->setMediaWindow(_media_window);
    }
}

void MediaPropertiesWidget::setCommandDispatcher(commands::CommandDispatcher * dispatcher) {
    _command_dispatcher = dispatcher;
    if (ui && ui->stackedWidget) {
        for (int i = 0; i < ui->stackedWidget->count(); ++i) {
            if (auto * line_widget = dynamic_cast<MediaLine_Widget *>(ui->stackedWidget->widget(i))) {
                line_widget->setCommandDispatcher(_command_dispatcher);
            }
        }
    }
}

void MediaPropertiesWidget::_setupTextOverlays() {
    // Create text overlay section (collapsible)
    _text_section = new Section(this, "Text Overlays");
    _text_widget = new MediaText_Widget(this);
    _text_section->setContentLayout(*new QVBoxLayout());
    _text_section->layout()->addWidget(_text_widget);
    _text_section->autoSetContentLayout();

    // Insert text section at the beginning of the content layout
    // (before the feature table widget)
    ui->contentLayout->insertWidget(0, _text_section);
}

void MediaPropertiesWidget::_setupCanvasCoordSection() {
    _canvas_coord_section = new Section(this, "Canvas Coordinates");
    _canvas_coord_widget = new CanvasCoord_Widget(this);
    _canvas_coord_section->setContentLayout(*new QVBoxLayout());
    _canvas_coord_section->layout()->addWidget(_canvas_coord_widget);
    _canvas_coord_section->autoSetContentLayout();

    if (_state) {
        _canvas_coord_widget->setState(_state.get());
    }

    // Insert after text overlays section (index 1)
    ui->contentLayout->insertWidget(1, _canvas_coord_section);
}

void MediaPropertiesWidget::_setupRulerSection() {
    _ruler_section = new Section(this, "Rulers");
    _ruler_widget = new MediaRuler_Widget(this);
    _ruler_section->setContentLayout(*new QVBoxLayout());
    _ruler_section->layout()->addWidget(_ruler_widget);
    _ruler_section->autoSetContentLayout();

    if (_state) {
        _ruler_widget->setState(_state.get());
    }

    ui->contentLayout->insertWidget(2, _ruler_section);
}

void MediaPropertiesWidget::_setupDebugPanel() {
    auto * scroll_layout = qobject_cast<QVBoxLayout *>(ui->scrollAreaWidgetContents->layout());
    if (scroll_layout == nullptr) {
        return;
    }

    int const spacer_index = scroll_layout->count() - 1;

    _developer_mode_cb = new QCheckBox(QStringLiteral("Developer Mode"), ui->scrollAreaWidgetContents);
    scroll_layout->insertWidget(spacer_index, _developer_mode_cb);

    _debug_panel = new MediaDebugPanel(_state, _media_window, ui->scrollAreaWidgetContents);
    _debug_panel->setVisible(false);
    scroll_layout->insertWidget(spacer_index + 1, _debug_panel);

    if (_state) {
        _developer_mode_cb->setChecked(_state->developerMode());
        _debug_panel->setVisible(_state->developerMode());
    }

    connect(_developer_mode_cb, &QCheckBox::toggled, this, [this](bool checked) {
        if (_updating_from_state) {
            return;
        }
        if (_state) {
            _state->setDeveloperMode(checked);
        }
        if (_debug_panel != nullptr) {
            _debug_panel->setVisible(checked);
        }
    });

    if (_state) {
        connect(_state.get(), &MediaWidgetState::developerModeChanged, this, [this](bool enabled) {
            if (_updating_from_state) {
                return;
            }
            _updating_from_state = true;
            _developer_mode_cb->setChecked(enabled);
            _debug_panel->setVisible(enabled);
            _updating_from_state = false;
        });
    }
}

void MediaPropertiesWidget::_connectTextWidgetToScene() {
    if (_media_window && _text_widget) {
        _media_window->setTextWidget(_text_widget);

        // Connect text widget signals to update canvas when overlays change
        connect(_text_widget, &MediaText_Widget::textOverlayAdded,
                _media_window, &Media_Window::UpdateCanvas);
        connect(_text_widget, &MediaText_Widget::textOverlayRemoved,
                _media_window, &Media_Window::UpdateCanvas);
        connect(_text_widget, &MediaText_Widget::textOverlayUpdated,
                _media_window, &Media_Window::UpdateCanvas);
        connect(_text_widget, &MediaText_Widget::textOverlaysCleared,
                _media_window, &Media_Window::UpdateCanvas);
    }
}

void MediaPropertiesWidget::_setupFeatureTable() {
    if (!_data_manager) {
        return;
    }

    ui->feature_table_widget->setColumns({"Feature", "Enabled", "Type"});
    ui->feature_table_widget->setTypeFilter({DM_DataType::Line,
                                             DM_DataType::Mask,
                                             DM_DataType::Points,
                                             DM_DataType::DigitalInterval,
                                             DM_DataType::Tensor,
                                             DM_DataType::Video,
                                             DM_DataType::Images});
    ui->feature_table_widget->setDataManager(_data_manager);
    ui->feature_table_widget->populateTable();

    // Connect feature table signals
    connect(ui->feature_table_widget, &Feature_Table_Widget::featureSelected,
            this, &MediaPropertiesWidget::_featureSelected);

    connect(ui->feature_table_widget, &Feature_Table_Widget::addFeature,
            this, [this](QString const & feature) {
                _addFeatureToDisplay(feature, true);
            });

    connect(ui->feature_table_widget, &Feature_Table_Widget::removeFeature,
            this, [this](QString const & feature) {
                _addFeatureToDisplay(feature, false);
            });
}


void MediaPropertiesWidget::_createStackedWidgets() {
    if (!_data_manager || !_state) {
        return;
    }

    // Only create data-type editing widgets if we have a valid media window
    // These widgets require Media_Window for drawing operations
    if (!_media_window) {
        return;
    }

    // Create data-type specific editing widgets
    // Index 0 is the empty placeholder page from the UI file
    ui->stackedWidget->addWidget(new MediaPoint_Widget(_data_manager, _media_window, _state.get()));
    auto * line_widget = new MediaLine_Widget(_data_manager, _media_window, _state.get());
    line_widget->setCommandDispatcher(_command_dispatcher);
    ui->stackedWidget->addWidget(line_widget);
    ui->stackedWidget->addWidget(new MediaMask_Widget(_data_manager, _media_window, _state.get()));
    ui->stackedWidget->addWidget(new MediaInterval_Widget(_data_manager, _media_window, _state.get()));
    ui->stackedWidget->addWidget(new MediaTensor_Widget(_data_manager, _media_window, _state.get()));

    // Create and store reference to MediaProcessing_Widget
    _processing_widget = new MediaProcessing_Widget(_data_manager, _media_window, _state.get());
    ui->stackedWidget->addWidget(_processing_widget);

    // Set Expanding size policy on all sub-widgets so they fill the stacked widget.
    // Widths will be set by _updateChildWidths() via resizeEvent.
    for (int i = 0; i < ui->stackedWidget->count(); ++i) {
        QWidget * widget = ui->stackedWidget->widget(i);
        if (widget) {
            widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        }
    }
    _updateChildWidths();
}

void MediaPropertiesWidget::_applyFeatureSelection(QString const & feature) {
    if (!_data_manager) {
        ui->stackedWidget->setCurrentIndex(0);
        return;
    }

    auto const type = _data_manager->getType(feature.toStdString());
    auto key = feature.toStdString();

    if (type == DM_DataType::Points) {
        int const stacked_widget_index = 1;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto point_widget = dynamic_cast<MediaPoint_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (point_widget) {
            point_widget->setActiveKey(key);
        }

    } else if (type == DM_DataType::Line) {
        int const stacked_widget_index = 2;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto line_widget = dynamic_cast<MediaLine_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (line_widget) {
            line_widget->setActiveKey(key);
        }

    } else if (type == DM_DataType::Mask) {
        int const stacked_widget_index = 3;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto mask_widget = dynamic_cast<MediaMask_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (mask_widget) {
            mask_widget->setActiveKey(key);
        }

    } else if (type == DM_DataType::DigitalInterval) {
        int const stacked_widget_index = 4;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto interval_widget = dynamic_cast<MediaInterval_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (interval_widget) {
            interval_widget->setActiveKey(key);
        }

    } else if (type == DM_DataType::Tensor) {
        int const stacked_widget_index = 5;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto tensor_widget = dynamic_cast<MediaTensor_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (tensor_widget) {
            tensor_widget->setActiveKey(key);
        }

    } else if (type == DM_DataType::Video || type == DM_DataType::Images) {
        int const stacked_widget_index = 6;
        ui->stackedWidget->setCurrentIndex(stacked_widget_index);
        auto processing_widget = dynamic_cast<MediaProcessing_Widget *>(ui->stackedWidget->widget(stacked_widget_index));
        if (processing_widget) {
            processing_widget->setActiveKey(key);
        }

    } else {
        ui->stackedWidget->setCurrentIndex(0);
        std::cout << "Unsupported feature type" << std::endl;
    }
}

void MediaPropertiesWidget::_syncToDisplayedKey(QString const & key) {
    if (_syncing_from_table) {
        return;
    }

    if (key.isEmpty()) {
        return;
    }

    ui->feature_table_widget->selectFeature(key);
    _applyFeatureSelection(key);
}

void MediaPropertiesWidget::_featureSelected(QString const & feature) {
    _syncing_from_table = true;
    _applyFeatureSelection(feature);

    if (_state) {
        _state->setDisplayedDataKey(feature);
    }

    emit featureSelected(feature);
    _syncing_from_table = false;
}

void MediaPropertiesWidget::_addFeatureToDisplay(QString const & feature, bool enabled) {
    emit featureEnabledChanged(feature, enabled);
}

void MediaPropertiesWidget::_connectStateSignals() {
    if (!_state) {
        return;
    }

    // Listen for external state changes (e.g., from workspace restore)
    // and update UI accordingly

    connect(_state.get(), &MediaWidgetState::displayedDataKeyChanged,
            this, &MediaPropertiesWidget::_syncToDisplayedKey);
}
