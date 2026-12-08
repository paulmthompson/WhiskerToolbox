#include "ImageDataView.hpp"

#include "ImageTableModel.hpp"

#include "DataInspector_Widget/Inspectors/DataViewUtils.hpp"
#include "DataManager/DataManager.hpp"
#include "Media/Image_Data.hpp"
#include "Media/Media_Data.hpp"

#include <QHeaderView>
#include <QTableView>
#include <QVBoxLayout>

#include <iostream>

ImageDataView::ImageDataView(
        std::shared_ptr<DataManager> data_manager,
        QWidget * parent)
    : BaseDataView(std::move(data_manager), parent),
      _table_model(new ImageTableModel(this)) {
    _setupUi();
    _connectSignals();
}

ImageDataView::~ImageDataView() {
    ImageDataView::removeCallbacks();
}

void ImageDataView::setActiveKey(std::string const & key) {
    if (!_is_detached && _active_key == key && dataManager() &&
        dataManager()->getData<MediaData>(key)) {
        return;
    }

    removeCallbacks();
    _is_detached = false;
    _detached_data.reset();
    _active_key = key;
    _display_label = key;

    auto media_data = _resolveData();
    if (media_data) {
        auto * image_data = dynamic_cast<ImageData *>(media_data.get());
        _table_model->setImages(image_data);
        _callback_id = media_data->addObserver([this]() { _onDataChanged(); });
    } else {
        _table_model->setImages(nullptr);
    }
}

void ImageDataView::setDataObjectImpl(DataViewObjectVariant const & data,
                                      std::string const & label) {
    removeCallbacks();
    _active_key.clear();
    _is_detached = true;
    _display_label = label;
    if (auto const * img_ptr = std::get_if<std::shared_ptr<ImageData>>(&data)) {
        _detached_data = *img_ptr;
    } else if (auto const * media_ptr = std::get_if<std::shared_ptr<MediaData>>(&data)) {
        _detached_data = *media_ptr;
    } else {
        _detached_data.reset();
    }
    if (_table_model) {
        auto * image_data = _detached_data ? dynamic_cast<ImageData *>(_detached_data.get()) : nullptr;
        _table_model->setImages(image_data);
    }
}

void ImageDataView::removeCallbacks() {
    DataViews::removeCallback(dataManager().get(), _active_key, _callback_id);
}

std::shared_ptr<MediaData> ImageDataView::_resolveData() const {
    if (_is_detached) {
        return _detached_data;
    }
    if (!dataManager() || _active_key.empty()) {
        return nullptr;
    }
    return dataManager()->getData<MediaData>(_active_key);
}

void ImageDataView::updateView() {
    if (_table_model) {
        auto media_data = _resolveData();
        auto * image_data = media_data ? dynamic_cast<ImageData *>(media_data.get()) : nullptr;
        _table_model->setImages(image_data);
    }
}

std::vector<int> ImageDataView::getSelectedFrames() const {
    std::vector<int> frames;

    if (!_table_view || !_table_model) {
        return frames;
    }

    auto const selection = _table_view->selectionModel()->selectedRows();
    frames.reserve(static_cast<size_t>(selection.size()));

    for (auto const & index: selection) {
        int const frame = _table_model->getFrameForRow(index.row());
        if (frame >= 0) {
            frames.push_back(frame);
        }
    }

    return frames;
}

void ImageDataView::_setupUi() {
    _layout = new QVBoxLayout(this);
    _layout->setContentsMargins(0, 0, 0, 0);
    _layout->setSpacing(0);

    _table_view = new QTableView(this);
    _table_view->setModel(_table_model);
    _table_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    _table_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _table_view->setAlternatingRowColors(true);
    _table_view->setSortingEnabled(true);
    _table_view->horizontalHeader()->setStretchLastSection(true);

    _layout->addWidget(_table_view);
}

void ImageDataView::_connectSignals() {
    connect(_table_view, &QTableView::doubleClicked,
            this, &ImageDataView::_handleTableViewDoubleClicked);
}

void ImageDataView::_handleTableViewDoubleClicked(QModelIndex const & index) {
    if (index.isValid() && _table_model) {
        auto media_data = _resolveData();
        if (!media_data) {
            return;
        }
        auto tf = media_data->getTimeFrame();
        if (!tf) {
            std::cout << "ImageDataView::_handleTableViewDoubleClicked: TimeFrame not found"
                      << _display_label << std::endl;
            return;
        }

        int const frame = _table_model->getFrameForRow(index.row());
        if (frame >= 0) {
            emit frameSelected(TimePosition(frame, tf));
        }
    }
}

void ImageDataView::_onDataChanged() {
    updateView();
}
