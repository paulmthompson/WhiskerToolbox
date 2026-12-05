#include "PointInspector.hpp"
#include "ui_PointInspector.h"

#include "PointTableView.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/IO/SaveData.hpp"
#include "Commands/IO/SavePathResolver.hpp"
#include "DataExport_Widget/Points/CSV/CSVPointSaver_Widget.hpp"
#include "DataManager.hpp"
#include "Entity/EntityTypes.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"
#include "Inspectors/GroupFilterHelper.hpp"
#include "Media/Media_Data.hpp"
#include "MediaExport/MediaExport_Widget.hpp"
#include "MediaExport/media_export.hpp"
#include "Points/Point_Data.hpp"

#include "CoreGeometry/ImageSize.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>

#include <filesystem>
#include <iostream>
#include <unordered_set>

#include <rfl/json.hpp>

PointInspector::PointInspector(
        std::shared_ptr<DataManager> data_manager,
        GroupManager * group_manager,
        QWidget * parent)
    : BaseInspector(std::move(data_manager), group_manager, parent),
      ui(new Ui::PointInspector) {
    ui->setupUi(this);

    connect(ui->export_type_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PointInspector::_onExportTypeChanged);

    connect(ui->csv_point_saver_widget, &CSVPointSaver_Widget::saveCSVRequested,
            this, [this](CSVPointSaverOptions options) {
                if (_active_key.empty() || !dataManager()->getData<PointData>(_active_key)) {
                    QMessageBox::warning(this, "No Data", "No active point data to save.");
                    return;
                }

                auto filename = options.filename;
                auto const resolution = commands::resolveDefaultSavePath(
                        *dataManager(), _active_key, "csv", filename);
                if (!resolution.m_using_file_origin && dataManager()->getOutputPath().empty()) {
                    QMessageBox::warning(this, "Warning",
                                         "Please set an output directory in the Data Manager settings");
                    return;
                }

                options.parent_dir = resolution.m_parent_dir;
                options.filename = resolution.m_filename;

                auto const opts_json = rfl::json::write(options);
                auto format_opts = rfl::json::read<rfl::Generic>(opts_json);

                commands::SaveDataParams params{
                        .data_key = _active_key,
                        .format = "csv",
                        .path = resolution.m_path,
                        .backup_existing = resolution.m_using_file_origin,
                };
                if (format_opts) {
                    params.format_options = format_opts.value();
                }

                commands::CommandContext ctx;
                ctx.data_manager = dataManager();
                ctx.recorder = commandRecorder();

                auto const params_json = rfl::json::write(params);
                auto result = commands::executeSingleCommand("SaveData", params_json, ctx);

                if (!result.success) {
                    QMessageBox::critical(this, "Save Error",
                                          QString("Failed to save: %1").arg(QString::fromStdString(result.error_message)));
                    return;
                }

                QMessageBox::information(this, "Save Successful",
                                         QString::fromStdString("Points data saved to " + resolution.m_path));

                if (ui->export_media_frames_checkbox->isChecked()) {
                    auto point_data_ptr = dataManager()->getData<PointData>(_active_key);
                    if (point_data_ptr) {
                        auto times_with_data = point_data_ptr->getTimesWithData();
                        std::vector<size_t> frame_ids_to_export;
                        frame_ids_to_export.reserve(times_with_data.size());
                        for (auto frame_id: times_with_data) {
                            frame_ids_to_export.push_back(static_cast<size_t>(frame_id.getValue()));
                        }

                        if (!frame_ids_to_export.empty()) {
                            auto media_ptr = dataManager()->getData<MediaData>("media");
                            if (!media_ptr) {
                                QMessageBox::warning(this, "Media Not Available",
                                                     "Could not access media for exporting frames.");
                            } else {
                                MediaExportOptions media_opts = ui->media_export_options_widget->getOptions();
                                media_opts.image_save_dir = resolution.m_parent_dir;

                                try {
                                    std::filesystem::create_directories(media_opts.image_save_dir);
                                } catch (std::exception const & e) {
                                    QMessageBox::critical(this, "Export Error",
                                                          QString("Failed to create output directory: %1\n%2")
                                                                  .arg(QString::fromStdString(media_opts.image_save_dir))
                                                                  .arg(QString::fromStdString(e.what())));
                                    return;
                                }

                                int frames_exported = 0;
                                for (size_t const frame_id: frame_ids_to_export) {
                                    save_image(media_ptr.get(), static_cast<int>(frame_id), media_opts);
                                    frames_exported++;
                                }

                                QMessageBox::information(this, "Media Export",
                                                         QString("Exported %1 media frames to: %2/%3")
                                                                 .arg(frames_exported)
                                                                 .arg(QString::fromStdString(media_opts.image_save_dir))
                                                                 .arg(QString::fromStdString(media_opts.image_folder)));
                            }
                        } else {
                            QMessageBox::information(this, "No Frames",
                                                     "No points found in data, so no media frames to export.");
                        }
                    }
                }
            });

    connect(ui->export_media_frames_checkbox, &QCheckBox::toggled,
            this, &PointInspector::_onExportMediaFramesCheckboxToggled);
    connect(ui->apply_image_size_button, &QPushButton::clicked,
            this, &PointInspector::_onApplyImageSizeClicked);
    connect(ui->copy_image_size_button, &QPushButton::clicked,
            this, &PointInspector::_onCopyImageSizeClicked);
    connect(ui->groupFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PointInspector::_onGroupFilterChanged);

    // Setup collapsible export section
    ui->export_section->autoSetContentLayout();
    ui->export_section->setTitle("Export Options");
    ui->export_section->toggle(false);// Start collapsed

    _onExportTypeChanged(ui->export_type_combo->currentIndex());
    ui->media_export_options_widget->setVisible(ui->export_media_frames_checkbox->isChecked());

    // Populate media combo box
    _populateMediaComboBox();

    // Set up callback to refresh media combo box when data changes
    if (dataManager()) {
        _dm_observer_id = dataManager()->addObserver([this]() {
            _populateMediaComboBox();
        },
                                                     "PointInspector");
    }

    // Initialize group filter combo box (always populate, even without group manager)
    _populateGroupFilterCombo();

    // Set up group manager signals if group manager exists
    if (groupManager()) {
        connectGroupManagerSignals(groupManager(), this, &PointInspector::_onGroupChanged);
    }
}

PointInspector::~PointInspector() {
    PointInspector::removeCallbacks();
    // Remove DataManager-level observer
    if (dataManager() && _dm_observer_id != -1) {
        dataManager()->removeObserver(_dm_observer_id);
    }
    delete ui;
}

void PointInspector::setActiveKey(std::string const & key) {
    if (_active_key == key && dataManager()->getData<PointData>(key)) {
        return;
    }
    removeCallbacks();
    _active_key = key;
    auto point_data = dataManager()->getData<PointData>(_active_key);
    if (point_data) {
        _updateImageSizeDisplay();
    }
}

void PointInspector::removeCallbacks() {
    // No data-level callbacks needed here since table is in PointTableView
}

void PointInspector::updateView() {
    // Update image size display when data changes
    if (!_active_key.empty()) {
        _updateImageSizeDisplay();
    }
}

void PointInspector::setTableView(PointTableView * table_view) {
    // Disconnect from old view if any
    if (_table_view) {
        disconnect(_table_view, &PointTableView::movePointsRequested, this, nullptr);
        disconnect(_table_view, &PointTableView::copyPointsRequested, this, nullptr);
        disconnect(_table_view, &PointTableView::movePointsToGroupRequested, this, nullptr);
        disconnect(_table_view, &PointTableView::removePointsFromGroupRequested, this, nullptr);
        disconnect(_table_view, &PointTableView::deletePointsRequested, this, nullptr);
    }

    _table_view = table_view;
    if (_table_view) {
        if (groupManager()) {
            _table_view->setGroupManager(groupManager());
        }

        // Connect to view signals for move/copy operations
        connect(_table_view, &PointTableView::movePointsRequested,
                this, &PointInspector::_onMovePointsRequested);
        connect(_table_view, &PointTableView::copyPointsRequested,
                this, &PointInspector::_onCopyPointsRequested);

        // Connect to view signals for group management operations
        connect(_table_view, &PointTableView::movePointsToGroupRequested,
                this, &PointInspector::_onMovePointsToGroupRequested);
        connect(_table_view, &PointTableView::removePointsFromGroupRequested,
                this, &PointInspector::_onRemovePointsFromGroupRequested);

        // Connect to view signal for delete operation
        connect(_table_view, &PointTableView::deletePointsRequested,
                this, &PointInspector::_onDeletePointsRequested);
    }
}

void PointInspector::setGroupManager(GroupManager * group_manager) {
    BaseInspector::setGroupManager(group_manager);
    if (_table_view) {
        _table_view->setGroupManager(group_manager);
    }
    // Disconnect old connections if any
    if (groupManager()) {
        disconnect(groupManager(), nullptr, this, nullptr);
    }
    if (group_manager) {
        connectGroupManagerSignals(group_manager, this, &PointInspector::_onGroupChanged);
        _populateGroupFilterCombo();
    }
}

void PointInspector::_onExportTypeChanged(int index) {
    QString const current_text = ui->export_type_combo->itemText(index);
    if (current_text == "CSV") {
        ui->stacked_saver_options->setCurrentWidget(ui->csv_point_saver_widget);
    }
}

void PointInspector::_onExportMediaFramesCheckboxToggled(bool checked) {
    ui->media_export_options_widget->setVisible(checked);
}

void PointInspector::_onApplyImageSizeClicked() {
    if (_active_key.empty()) {
        QMessageBox::warning(this, "No Data Selected", "Please select a PointData item to modify image size.");
        return;
    }

    auto point_data = dataManager()->getData<PointData>(_active_key);
    if (!point_data) {
        QMessageBox::critical(this, "Error", "Could not retrieve PointData for image size modification. Key: " + QString::fromStdString(_active_key));
        return;
    }

    // Get current values from the line edits
    QString const width_text = ui->image_width_edit->text().trimmed();
    QString const height_text = ui->image_height_edit->text().trimmed();

    if (width_text.isEmpty() || height_text.isEmpty()) {
        QMessageBox::warning(this, "Invalid Input", "Please enter both width and height values.");
        return;
    }

    bool width_ok, height_ok;
    int const new_width = width_text.toInt(&width_ok);
    int const new_height = height_text.toInt(&height_ok);

    if (!width_ok || !height_ok) {
        QMessageBox::warning(this, "Invalid Input", "Please enter valid integer values for width and height.");
        return;
    }

    if (new_width <= 0 || new_height <= 0) {
        QMessageBox::warning(this, "Invalid Input", "Width and height must be positive values.");
        return;
    }

    // Get current image size
    ImageSize const current_size = point_data->getImageSize();

    // If no current size is set, just set the new size without scaling
    if (current_size.width == -1 || current_size.height == -1) {
        point_data->setImageSize({new_width, new_height});
        _updateImageSizeDisplay();
        QMessageBox::information(this, "Image Size Set",
                                 QString("Image size set to %1 × %2 (no scaling applied as no previous size was set).")
                                         .arg(new_width)
                                         .arg(new_height));
        return;
    }

    // Ask user if they want to scale existing data
    int const ret = QMessageBox::question(this, "Scale Existing Data",
                                          QString("Current image size is %1 × %2. Do you want to scale all existing point data to the new size %3 × %4?\n\n"
                                                  "Click 'Yes' to scale all point data proportionally.\n"
                                                  "Click 'No' to just change the image size without scaling.\n"
                                                  "Click 'Cancel' to abort the operation.")
                                                  .arg(current_size.width)
                                                  .arg(current_size.height)
                                                  .arg(new_width)
                                                  .arg(new_height),
                                          QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);

    if (ret == QMessageBox::Cancel) {
        return;
    }

    if (ret == QMessageBox::Yes) {
        // Scale the data
        point_data->changeImageSize({new_width, new_height});
        QMessageBox::information(this, "Image Size Changed",
                                 QString("Image size changed to %1 × %2 and all point data has been scaled proportionally.")
                                         .arg(new_width)
                                         .arg(new_height));
    } else {
        // Just set the new size without scaling
        point_data->setImageSize({new_width, new_height});
        QMessageBox::information(this, "Image Size Set",
                                 QString("Image size set to %1 × %2 (existing point data was not scaled).")
                                         .arg(new_width)
                                         .arg(new_height));
    }

    _updateImageSizeDisplay();
}

void PointInspector::_updateImageSizeDisplay() {
    if (_active_key.empty()) {
        ui->image_width_edit->setText("");
        ui->image_height_edit->setText("");
        ui->image_size_status_label->setText("No Data Selected");
        ui->image_size_status_label->setStyleSheet("color: #666666; font-style: italic;");
        std::cout << "PointInspector::_updateImageSizeDisplay: No active key" << std::endl;
        return;
    }

    auto point_data = dataManager()->getData<PointData>(_active_key);
    if (!point_data) {
        ui->image_width_edit->setText("");
        ui->image_height_edit->setText("");
        ui->image_size_status_label->setText("Data Not Found");
        ui->image_size_status_label->setStyleSheet("color: #cc0000; font-style: italic;");
        std::cout << "PointInspector::_updateImageSizeDisplay: No point data found for key: " << _active_key << std::endl;
        return;
    }

    ImageSize const current_size = point_data->getImageSize();
    std::cout << "PointInspector::_updateImageSizeDisplay: Current size: " << current_size.width << " x " << current_size.height << std::endl;

    if (current_size.width == -1 || current_size.height == -1) {
        ui->image_width_edit->setText("");
        ui->image_height_edit->setText("");
        ui->image_size_status_label->setText("Not Set");
        ui->image_size_status_label->setStyleSheet("color: #666666; font-style: italic;");
        std::cout << "PointInspector::_updateImageSizeDisplay: No size set, clearing fields" << std::endl;
    } else {
        ui->image_width_edit->setText(QString::number(current_size.width));
        ui->image_height_edit->setText(QString::number(current_size.height));
        ui->image_size_status_label->setText(QString("%1 × %2").arg(current_size.width).arg(current_size.height));
        ui->image_size_status_label->setStyleSheet("color: #000000; font-weight: bold;");
        std::cout << "PointInspector::_updateImageSizeDisplay: Set fields to " << current_size.width << " x " << current_size.height << std::endl;
    }
}

void PointInspector::_onCopyImageSizeClicked() {
    if (_active_key.empty()) {
        QMessageBox::warning(this, "No Data Selected", "Please select a PointData item to modify image size.");
        return;
    }

    QString const selected_media_key = ui->copy_from_media_combo->currentText();
    if (selected_media_key.isEmpty()) {
        QMessageBox::warning(this, "No Media Selected", "Please select a media source to copy image size from.");
        return;
    }

    auto media_data = dataManager()->getData<MediaData>(selected_media_key.toStdString());
    if (!media_data) {
        QMessageBox::critical(this, "Error", "Could not retrieve MediaData for key: " + selected_media_key);
        return;
    }

    ImageSize const media_size = media_data->getImageSize();
    if (media_size.width == -1 || media_size.height == -1) {
        QMessageBox::warning(this, "No Image Size",
                             QString("The selected media '%1' does not have an image size set.").arg(selected_media_key));
        return;
    }

    auto point_data = dataManager()->getData<PointData>(_active_key);
    if (!point_data) {
        QMessageBox::critical(this, "Error", "Could not retrieve PointData for image size modification. Key: " + QString::fromStdString(_active_key));
        return;
    }

    // Get current image size
    ImageSize const current_size = point_data->getImageSize();

    // If no current size is set, just set the new size without scaling
    if (current_size.width == -1 || current_size.height == -1) {
        point_data->setImageSize(media_size);
        _updateImageSizeDisplay();
        QMessageBox::information(this, "Image Size Set",
                                 QString("Image size set to %1 × %2 (copied from '%3').")
                                         .arg(media_size.width)
                                         .arg(media_size.height)
                                         .arg(selected_media_key));
        return;
    }

    // Ask user if they want to scale existing data
    int const ret = QMessageBox::question(this, "Scale Existing Data",
                                          QString("Current image size is %1 × %2. Do you want to scale all existing point data to the new size %3 × %4 (from '%5')?\n\n"
                                                  "Click 'Yes' to scale all point data proportionally.\n"
                                                  "Click 'No' to just change the image size without scaling.\n"
                                                  "Click 'Cancel' to abort the operation.")
                                                  .arg(current_size.width)
                                                  .arg(current_size.height)
                                                  .arg(media_size.width)
                                                  .arg(media_size.height)
                                                  .arg(selected_media_key),
                                          QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);

    if (ret == QMessageBox::Cancel) {
        return;
    }

    if (ret == QMessageBox::Yes) {
        // Scale the data
        point_data->changeImageSize(media_size);
        QMessageBox::information(this, "Image Size Changed",
                                 QString("Image size changed to %1 × %2 (copied from '%3') and all point data has been scaled proportionally.")
                                         .arg(media_size.width)
                                         .arg(media_size.height)
                                         .arg(selected_media_key));
    } else {
        // Just set the new size without scaling
        point_data->setImageSize(media_size);
        QMessageBox::information(this, "Image Size Set",
                                 QString("Image size set to %1 × %2 (copied from '%3', existing point data was not scaled).")
                                         .arg(media_size.width)
                                         .arg(media_size.height)
                                         .arg(selected_media_key));
    }

    _updateImageSizeDisplay();
}

void PointInspector::_populateMediaComboBox() {
    ui->copy_from_media_combo->clear();

    if (!dataManager()) {
        return;
    }

    // Get all MediaData keys
    auto media_keys = dataManager()->getKeys<MediaData>();

    if (media_keys.empty()) {
        ui->copy_from_media_combo->addItem("No media data available");
        ui->copy_from_media_combo->setEnabled(false);
        return;
    }

    ui->copy_from_media_combo->setEnabled(true);

    for (auto const & key: media_keys) {
        ui->copy_from_media_combo->addItem(QString::fromStdString(key));
    }

    std::cout << "PointInspector::_populateMediaComboBox: Found " << media_keys.size() << " media keys" << std::endl;
}

void PointInspector::_onGroupFilterChanged(int index) {
    if (!groupManager() || !_table_view) {
        return;
    }

    if (index == 0) {
        // "All Groups" selected
        _table_view->clearGroupFilter();
    } else {
        // Specific group selected (index - 1 because index 0 is "All Groups")
        auto groups = groupManager()->getGroups();
        auto group_ids = groups.keys();
        if (index - 1 < group_ids.size()) {
            int const group_id = group_ids[index - 1];
            _table_view->setGroupFilter(group_id);
        }
    }
}

void PointInspector::_onGroupChanged() {
    // Store current selection and current text (in case index changes)
    int const current_index = ui->groupFilterCombo->currentIndex();
    QString current_text;
    if (current_index >= 0 && current_index < ui->groupFilterCombo->count()) {
        current_text = ui->groupFilterCombo->itemText(current_index);
    }

    // Update the group filter combo box when groups change
    _populateGroupFilterCombo();

    // Restore selection
    restoreGroupFilterSelection(ui->groupFilterCombo, current_index, current_text);

    // If selection was restored to "All Groups" or invalid, clear filter
    if (ui->groupFilterCombo->currentIndex() == 0 || ui->groupFilterCombo->currentIndex() < 0) {
        if (_table_view) {
            _table_view->clearGroupFilter();
        }
    }
}

void PointInspector::_populateGroupFilterCombo() {
    populateGroupFilterCombo(ui->groupFilterCombo, groupManager());
}

void PointInspector::_onMovePointsRequested(std::string const & target_key) {
    if (!_table_view || _active_key.empty()) {
        return;
    }

    auto selected_entity_ids = _table_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "PointInspector: No points selected to move." << std::endl;
        return;
    }

    std::cout << "PointInspector: Moving " << selected_entity_ids.size()
              << " selected points from '" << _active_key << "' to '" << target_key << "'..." << std::endl;

    std::size_t const total_moved = moveEntitiesByIds<PointData>(
            dataManager().get(), _active_key, target_key, selected_entity_ids);

    if (total_moved > 0) {
        // Update the view to reflect changes
        _table_view->updateView();
        std::cout << "PointInspector: Successfully moved " << total_moved
                  << " selected points." << std::endl;
    } else {
        std::cout << "PointInspector: No points found with the selected EntityIds to move." << std::endl;
    }
}

void PointInspector::_onCopyPointsRequested(std::string const & target_key) {
    if (!_table_view || _active_key.empty()) {
        return;
    }

    auto selected_entity_ids = _table_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "PointInspector: No points selected to copy." << std::endl;
        return;
    }

    std::cout << "PointInspector: Copying " << selected_entity_ids.size()
              << " selected points from '" << _active_key << "' to '" << target_key << "'..." << std::endl;

    std::size_t const total_copied = copyEntitiesByIds<PointData>(
            dataManager().get(), _active_key, target_key, selected_entity_ids);

    if (total_copied > 0) {
        std::cout << "PointInspector: Successfully copied " << total_copied
                  << " selected points." << std::endl;
    } else {
        std::cout << "PointInspector: No points found with the selected EntityIds to copy." << std::endl;
    }
}

void PointInspector::_onMovePointsToGroupRequested(int group_id) {
    if (!_table_view || !groupManager()) {
        return;
    }

    auto selected_entity_ids = _table_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "PointInspector: No points selected to move to group." << std::endl;
        return;
    }

    std::unordered_set<EntityId> const entity_ids_set(selected_entity_ids.begin(), selected_entity_ids.end());

    // First, remove entities from their current groups
    groupManager()->ungroupEntities(entity_ids_set);

    // Then, assign entities to the specified group
    groupManager()->assignEntitiesToGroup(group_id, entity_ids_set);

    // Refresh the view to show updated group information
    if (_table_view) {
        _table_view->updateView();
    }

    std::cout << "PointInspector: Moved " << selected_entity_ids.size()
              << " selected points to group " << group_id << std::endl;
}

void PointInspector::_onRemovePointsFromGroupRequested() {
    if (!_table_view || !groupManager()) {
        return;
    }

    auto selected_entity_ids = _table_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "PointInspector: No points selected to remove from group." << std::endl;
        return;
    }

    std::unordered_set<EntityId> const entity_ids_set(selected_entity_ids.begin(), selected_entity_ids.end());

    // Remove entities from all groups
    groupManager()->ungroupEntities(entity_ids_set);

    // Refresh the view to show updated group information
    if (_table_view) {
        _table_view->updateView();
    }

    std::cout << "PointInspector: Removed " << selected_entity_ids.size()
              << " selected points from their groups." << std::endl;
}

void PointInspector::_onDeletePointsRequested() {
    if (!_table_view || _active_key.empty()) {
        return;
    }

    auto selected_entity_ids = _table_view->getSelectedEntityIds();
    if (selected_entity_ids.empty()) {
        std::cout << "PointInspector: No points selected to delete." << std::endl;
        return;
    }

    auto point_data = dataManager()->getData<PointData>(_active_key);
    if (!point_data) {
        std::cerr << "PointInspector: PointData object ('" << _active_key << "') not found for deletion." << std::endl;
        return;
    }

    std::cout << "PointInspector: Deleting " << selected_entity_ids.size()
              << " selected points from '" << _active_key << "'..." << std::endl;

    // Remove entities from groups first
    if (groupManager()) {
        std::unordered_set<EntityId> const entity_ids_set(selected_entity_ids.begin(), selected_entity_ids.end());
        groupManager()->ungroupEntities(entity_ids_set);
    }

    // Build the set of valid entity IDs to delete (exclude EntityId(0))
    std::unordered_set<EntityId> entity_ids_to_delete;
    entity_ids_to_delete.reserve(selected_entity_ids.size());
    for (EntityId const entity_id: selected_entity_ids) {
        if (entity_id != EntityId(0)) {
            entity_ids_to_delete.insert(entity_id);
        }
    }

    // Bulk delete: single O(n + k) pass instead of O(n * k) individual deletions
    size_t const total_points_deleted = point_data->clearByEntityIds(entity_ids_to_delete, NotifyObservers::No);

    // Notify observers only once at the end
    if (total_points_deleted > 0) {
        point_data->notifyObservers();

        // Update the view to reflect changes
        _table_view->updateView();

        std::cout << "PointInspector: Successfully deleted " << total_points_deleted
                  << " selected points." << std::endl;
    } else {
        std::cout << "PointInspector: No points found to delete from the selected rows." << std::endl;
    }
}
