/**
 * @file HDF5ImportPreviewPanel.cpp
 * @brief Implementation of the HDF5 container tree explorer and lazy hyperslab preview panel.
 */

#include "HDF5ImportPreviewPanel.hpp"

#include "HDF5DatasetPreviewModel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"

#include <H5Cpp.h>

#include <QAction>
#include <QApplication>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSplitter>
#include <QStringList>
#include <QStyle>
#include <QTableView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace ImportPreview {

namespace {

constexpr int kRoleFullPath = Qt::UserRole;
constexpr int kRoleIsGroup = Qt::UserRole + 1;
constexpr int kRoleDataType = Qt::UserRole + 2;
constexpr int kRoleDimensions = Qt::UserRole + 3;
constexpr int kRoleNumAttributes = Qt::UserRole + 4;

[[nodiscard]] QString normalizeH5Path(QString path) {
    path = path.trimmed();
    while (path.startsWith(QLatin1Char('/'))) {
        path.remove(0, 1);
    }
    return path;
}

[[nodiscard]] bool isDatasetKeyField(ParameterFieldDescriptor const & field) {
    if (field.type_name != "std::string") {
        return false;
    }
    constexpr std::string_view kSuffix = "_key";
    return field.name.size() > kSuffix.size() && field.name.ends_with(kSuffix);
}

[[nodiscard]] QString getH5DataTypeString(H5::DataType const & dtype) {
    switch (dtype.getClass()) {
        case H5T_INTEGER: {
            H5::IntType const int_type(dtype.getId());
            size_t const bits = int_type.getSize() * 8;
            QString const sign_str = (int_type.getSign() == H5T_SGN_NONE)
                                             ? QStringLiteral("uint")
                                             : QStringLiteral("int");
            return QStringLiteral("%1%2").arg(sign_str).arg(bits);
        }
        case H5T_FLOAT:
            return QStringLiteral("float%1").arg(dtype.getSize() * 8);
        case H5T_STRING:
            return QStringLiteral("string");
        case H5T_COMPOUND:
            return QStringLiteral("compound");
        case H5T_ARRAY:
            return QStringLiteral("array");
        case H5T_VLEN:
            return QStringLiteral("vlen");
        case H5T_ENUM:
            return QStringLiteral("enum");
        case H5T_REFERENCE:
            return QStringLiteral("reference");
        case H5T_OPAQUE:
            return QStringLiteral("opaque");
        default:
            return QStringLiteral("unknown");
    }
}

[[nodiscard]] QStringList getH5Dimensions(H5::DataSpace const & space) {
    QStringList dims;
    if (space.getSimpleExtentType() == H5S_SCALAR) {
        dims.append(QStringLiteral("scalar"));
        return dims;
    }

    int const ndims = space.getSimpleExtentNdims();
    if (ndims <= 0) {
        return dims;
    }
    std::vector<hsize_t> dim_sizes(static_cast<size_t>(ndims));
    space.getSimpleExtentDims(dim_sizes.data());
    for (auto const d: dim_sizes) {
        dims.append(QString::number(d));
    }
    return dims;
}

void populateTreeFromGroup(H5::Group const & group,
                           QTreeWidgetItem * parent_item,
                           QString const & parent_path) {
    hsize_t const num_objs = group.getNumObjs();
    for (hsize_t i = 0; i < num_objs; ++i) {
        std::string const obj_name = group.getObjnameByIdx(i);
        QString const q_name = QString::fromStdString(obj_name);
        QString const full_path =
                parent_path.isEmpty() ? QStringLiteral("/") + q_name
                                      : parent_path + QStringLiteral("/") + q_name;

        H5G_obj_t const obj_type = group.getObjTypeByIdx(i);
        auto * item = new QTreeWidgetItem(parent_item);
        item->setText(0, q_name);
        item->setData(0, kRoleFullPath, full_path);

        if (obj_type == H5G_GROUP) {
            item->setText(1, QStringLiteral("Group"));
            item->setData(0, kRoleIsGroup, true);
            item->setIcon(0, QIcon::fromTheme(
                                     QStringLiteral("folder"),
                                     QApplication::style()->standardIcon(QStyle::SP_DirIcon)));

            H5::Group sub = group.openGroup(obj_name);
            item->setData(0, kRoleNumAttributes, static_cast<int>(sub.getNumAttrs()));
            populateTreeFromGroup(sub, item, full_path);
            sub.close();
        } else if (obj_type == H5G_DATASET) {
            H5::DataSet ds = group.openDataSet(obj_name);
            QString const type_str = getH5DataTypeString(ds.getDataType());
            QStringList const dims = getH5Dimensions(ds.getSpace());

            item->setText(1, type_str);
            item->setText(2, dims.join(QStringLiteral(" \u00d7 ")));
            item->setData(0, kRoleIsGroup, false);
            item->setData(0, kRoleDataType, type_str);
            item->setData(0, kRoleDimensions, dims);
            item->setData(0, kRoleNumAttributes, static_cast<int>(ds.getNumAttrs()));
            item->setIcon(0, QIcon::fromTheme(
                                     QStringLiteral("text-x-generic"),
                                     QApplication::style()->standardIcon(QStyle::SP_FileIcon)));
            ds.close();
        }
    }
}

QTreeWidgetItem * findItemByNormalizedPath(QTreeWidgetItem * item, QString const & norm_target) {
    if (!item) {
        return nullptr;
    }
    if (!item->data(0, kRoleIsGroup).toBool() &&
        normalizeH5Path(item->data(0, kRoleFullPath).toString()) == norm_target) {
        return item;
    }
    for (int i = 0; i < item->childCount(); ++i) {
        if (auto * found = findItemByNormalizedPath(item->child(i), norm_target)) {
            return found;
        }
    }
    return nullptr;
}

}// namespace

void registerHDF5PreviewPanel() {
    ImportPreviewRegistry::instance().registerPanel(
            "hdf5",
            {"hdf5"},
            [](QWidget * parent) -> IImportPreviewPanel * {
                return new HDF5ImportPreviewPanel(parent);
            });
}

HDF5ImportPreviewPanel::HDF5ImportPreviewPanel(QWidget * parent)
    : IImportPreviewPanel(parent),
      _model(new HDF5DatasetPreviewModel(this)) {
    _buildUi();
}

void HDF5ImportPreviewPanel::_buildUi() {
    auto * root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(4, 4, 4, 4);
    root_layout->setSpacing(4);

    _file_status_label = new QLabel(tr("No HDF5 file selected"), this);
    _file_status_label->setObjectName(QStringLiteral("hdf5FileStatusLabel"));
    _file_status_label->setWordWrap(true);
    root_layout->addWidget(_file_status_label);

    _splitter = new QSplitter(Qt::Horizontal, this);

    // --- Left pane: HDF5 hierarchy tree + quick-assign bar ---
    auto * left_pane = new QWidget(_splitter);
    auto * left_layout = new QVBoxLayout(left_pane);
    left_layout->setContentsMargins(0, 0, 0, 0);
    left_layout->setSpacing(4);

    _tree = new QTreeWidget(left_pane);
    _tree->setObjectName(QStringLiteral("hdf5TreeWidget"));
    _tree->setHeaderLabels({tr("Path / Name"), tr("Type"), tr("Dimensions"), tr("Assigned")});
    _tree->setContextMenuPolicy(Qt::CustomContextMenu);
    _tree->setAlternatingRowColors(true);
    _tree->header()->setSectionResizeMode(QHeaderView::Interactive);
    _tree->setColumnWidth(0, 170);
    _tree->setColumnWidth(1, 70);
    _tree->setColumnWidth(2, 100);
    _tree->header()->setStretchLastSection(true);
    left_layout->addWidget(_tree, /*stretch=*/1);

    _assign_bar = new QWidget(left_pane);
    _assign_layout = new QHBoxLayout(_assign_bar);
    _assign_layout->setContentsMargins(0, 0, 0, 0);
    _assign_layout->setSpacing(4);
    _assign_bar->setVisible(false);
    left_layout->addWidget(_assign_bar);

    _splitter->addWidget(left_pane);

    // --- Right pane: selected dataset info + lazy hyperslab QTableView ---
    auto * right_pane = new QWidget(_splitter);
    auto * right_layout = new QVBoxLayout(right_pane);
    right_layout->setContentsMargins(0, 0, 0, 0);
    right_layout->setSpacing(4);

    _dataset_info_label = new QLabel(
            tr("Select a dataset in the HDF5 tree to scroll its raw values."),
            right_pane);
    _dataset_info_label->setObjectName(QStringLiteral("hdf5DatasetInfoLabel"));
    _dataset_info_label->setWordWrap(true);
    right_layout->addWidget(_dataset_info_label);

    _table_view = new QTableView(right_pane);
    _table_view->setObjectName(QStringLiteral("hdf5PreviewTableView"));
    _table_view->setModel(_model);
    _table_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _table_view->setAlternatingRowColors(true);
    _table_view->horizontalHeader()->setStretchLastSection(true);
    _table_view->verticalHeader()->setDefaultSectionSize(22);
    right_layout->addWidget(_table_view, /*stretch=*/1);

    _splitter->addWidget(right_pane);
    _splitter->setStretchFactor(0, 1);
    _splitter->setStretchFactor(1, 1);

    root_layout->addWidget(_splitter, /*stretch=*/1);

    connect(_tree, &QTreeWidget::itemSelectionChanged,
            this, &HDF5ImportPreviewPanel::_onTreeSelectionChanged);
    connect(_tree, &QTreeWidget::customContextMenuRequested,
            this, &HDF5ImportPreviewPanel::_onTreeContextMenuRequested);
    connect(_model, &HDF5DatasetPreviewModel::loadError,
            this, [this](QString const & err) {
                _dataset_info_label->setText(QStringLiteral("\u2717 ") + err);
            });
}

QString HDF5ImportPreviewPanel::selectedDatasetPath() const {
    auto const selected = _tree->selectedItems();
    if (selected.isEmpty() || selected.first()->data(0, kRoleIsGroup).toBool()) {
        return {};
    }
    return selected.first()->data(0, kRoleFullPath).toString();
}

QString HDF5ImportPreviewPanel::statusText() const {
    return _file_status_label ? _file_status_label->text() : QString{};
}

void HDF5ImportPreviewPanel::updatePreview(std::string const & filepath,
                                           DM_DataType /*data_type*/,
                                           std::string const & /*format*/,
                                           ParameterSchema const & schema,
                                           nlohmann::json const & format_options) {
    if (filepath.empty()) {
        clearPreview();
        return;
    }

    // Collect schema-declared *_key fields for two-way dataset picking
    std::vector<DatasetKeyField> new_fields;
    for (auto const & field: schema.fields) {
        if (isDatasetKeyField(field)) {
            QString const label = field.display_name.empty()
                                          ? QString::fromStdString(field.name)
                                          : QString::fromStdString(field.display_name);
            new_fields.push_back(DatasetKeyField{.field_name = field.name, .display_label = label});
        }
    }

    bool fields_changed = (new_fields.size() != _key_fields.size());
    if (!fields_changed) {
        for (size_t i = 0; i < new_fields.size(); ++i) {
            if (new_fields[i].field_name != _key_fields[i].field_name) {
                fields_changed = true;
                break;
            }
        }
    }
    if (fields_changed) {
        _key_fields = std::move(new_fields);
        _rebuildAssignButtons();
    }

    if (filepath != _loaded_filepath) {
        _loadFileTree(QString::fromStdString(filepath));
    }

    _updateAssignedBadges(format_options);
}

void HDF5ImportPreviewPanel::clearPreview() {
    _loaded_filepath.clear();
    _key_fields.clear();
    _rebuildAssignButtons();
    _tree->clear();
    _model->clear();
    _file_status_label->setText(tr("No HDF5 file selected"));
    _dataset_info_label->setText(
            tr("Select a dataset in the HDF5 tree to scroll its raw values."));
}

bool HDF5ImportPreviewPanel::selectDatasetByPath(QString const & dataset_path) {
    QString const norm = normalizeH5Path(dataset_path);
    for (int i = 0; i < _tree->topLevelItemCount(); ++i) {
        if (auto * found = findItemByNormalizedPath(_tree->topLevelItem(i), norm)) {
            _tree->setCurrentItem(found);
            return _model->hasDataset();
        }
    }
    return false;
}

void HDF5ImportPreviewPanel::assignDatasetField(std::string const & field_name,
                                                std::string const & dataset_path) {
    emit suggestedParametersChanged(nlohmann::json{{field_name, dataset_path}});
}

void HDF5ImportPreviewPanel::_loadFileTree(QString const & filepath) {
    _tree->clear();
    _model->clear();
    _loaded_filepath.clear();

    QFileInfo const info(filepath);
    if (!info.exists()) {
        _file_status_label->setText(tr("\u2717 File not found: %1").arg(filepath));
        return;
    }

    try {
        H5::Exception::dontPrint();
        H5::H5File file(filepath.toStdString(), H5F_ACC_RDONLY);

        auto * root_item = new QTreeWidgetItem(_tree);
        root_item->setText(0, info.fileName());
        root_item->setText(1, QStringLiteral("File"));
        root_item->setData(0, kRoleFullPath, QStringLiteral("/"));
        root_item->setData(0, kRoleIsGroup, true);
        root_item->setIcon(0, QIcon::fromTheme(
                                      QStringLiteral("folder"),
                                      QApplication::style()->standardIcon(QStyle::SP_DriveHDIcon)));

        H5::Group root_group = file.openGroup("/");
        populateTreeFromGroup(root_group, root_item, QString{});
        root_group.close();
        file.close();

        _tree->expandAll();
        _loaded_filepath = filepath.toStdString();
        _file_status_label->setText(
                tr("HDF5 file: %1  (right-click a dataset or use buttons below to assign keys)")
                        .arg(info.fileName()));
        _dataset_info_label->setText(
                tr("Select a dataset in the HDF5 tree to scroll its raw values."));
    } catch (H5::Exception const & e) {
        _file_status_label->setText(
                tr("\u2717 Failed to open HDF5 file: %1")
                        .arg(QString::fromStdString(e.getDetailMsg())));
    }
}

void HDF5ImportPreviewPanel::_rebuildAssignButtons() {
    while (_assign_layout->count() > 0) {
        auto * item = _assign_layout->takeAt(0);
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }

    if (_key_fields.empty()) {
        _assign_bar->setVisible(false);
        return;
    }

    for (auto const & field: _key_fields) {
        auto * btn = new QPushButton(tr("Set %1").arg(field.display_label), _assign_bar);
        btn->setEnabled(false);
        std::string const field_name = field.field_name;
        connect(btn, &QPushButton::clicked, this, [this, field_name]() {
            QString const ds = selectedDatasetPath();
            if (!ds.isEmpty()) {
                assignDatasetField(field_name, ds.toStdString());
            }
        });
        _assign_layout->addWidget(btn);
    }
    _assign_layout->addStretch(1);
    _assign_bar->setVisible(true);
}

void HDF5ImportPreviewPanel::_updateAssignedBadges(nlohmann::json const & format_options) {
    for (int i = 0; i < _tree->topLevelItemCount(); ++i) {
        _updateAssignedBadgesRecursive(_tree->topLevelItem(i), format_options);
    }
}

void HDF5ImportPreviewPanel::_updateAssignedBadgesRecursive(
        QTreeWidgetItem * item,
        nlohmann::json const & format_options) {
    if (!item) {
        return;
    }

    if (!item->data(0, kRoleIsGroup).toBool()) {
        QString const norm_item_path = normalizeH5Path(item->data(0, kRoleFullPath).toString());
        QStringList matched_roles;
        for (auto const & field: _key_fields) {
            auto const it = format_options.find(field.field_name);
            if (it != format_options.end() && it->is_string()) {
                QString const val = QString::fromStdString(it->get<std::string>());
                if (!val.isEmpty() && normalizeH5Path(val) == norm_item_path) {
                    matched_roles.append(field.display_label);
                }
            }
        }
        item->setText(3, matched_roles.join(QStringLiteral(", ")));
        QFont font = item->font(0);
        font.setBold(!matched_roles.isEmpty());
        item->setFont(0, font);
    }

    for (int i = 0; i < item->childCount(); ++i) {
        _updateAssignedBadgesRecursive(item->child(i), format_options);
    }
}

void HDF5ImportPreviewPanel::_onTreeSelectionChanged() {
    QString const ds_path = selectedDatasetPath();
    bool const is_dataset = !ds_path.isEmpty();

    for (int i = 0; i < _assign_layout->count(); ++i) {
        if (auto * btn = qobject_cast<QPushButton *>(_assign_layout->itemAt(i)->widget())) {
            btn->setEnabled(is_dataset);
        }
    }

    if (!is_dataset || _loaded_filepath.empty()) {
        _model->clear();
        _dataset_info_label->setText(
                tr("Select a dataset in the HDF5 tree to scroll its raw values."));
        return;
    }

    auto const * item = _tree->selectedItems().first();
    QString const dtype = item->data(0, kRoleDataType).toString();
    QString const dims = item->data(0, kRoleDimensions).toStringList().join(QStringLiteral(" \u00d7 "));
    int const attrs = item->data(0, kRoleNumAttributes).toInt();

    if (_model->loadDataset(QString::fromStdString(_loaded_filepath), ds_path)) {
        _dataset_info_label->setText(
                tr("<b>%1</b>  |  %2  |  shape (%3)  |  %4 attrs  |  %5 \u00d7 %6 (lazy)")
                        .arg(ds_path, dtype, dims)
                        .arg(attrs)
                        .arg(_model->rowCount())
                        .arg(_model->columnCount()));
    }
}

void HDF5ImportPreviewPanel::_onTreeContextMenuRequested(QPoint const & pos) {
    auto * item = _tree->itemAt(pos);
    if (!item || item->data(0, kRoleIsGroup).toBool() || _key_fields.empty()) {
        return;
    }

    QString const ds_path = item->data(0, kRoleFullPath).toString();
    QMenu menu(this);
    for (auto const & field: _key_fields) {
        QAction const * action = menu.addAction(
                tr("Set as %1 (%2)").arg(field.display_label, QString::fromStdString(field.field_name)));
        std::string const field_name = field.field_name;
        std::string const path_str = ds_path.toStdString();
        connect(action, &QAction::triggered, this, [this, field_name, path_str]() {
            assignDatasetField(field_name, path_str);
        });
    }
    menu.exec(_tree->viewport()->mapToGlobal(pos));
}

}// namespace ImportPreview
