#ifndef IMAGE_DATA_VIEW_HPP
#define IMAGE_DATA_VIEW_HPP

/**
 * @file ImageDataView.hpp
 * @brief Table view widget for `MediaData` frames (images, video, HDF5, or in-memory).
 *
 * `ImageDataView` displays frame indices and identifiers from a `MediaData` container
 * (either hosted in a `DataManager` or detached for import preview) inside a `QTableView`
 * backed by `ImageTableModel`.
 *
 * @note Owns only the table view, selection handling, and observer subscription; does not
 *       decode pixels or manage `MediaData` storage backends.
 *
 * @see BaseDataView for the base class
 * @see ImageTableModel for the underlying data model
 */

#include "DataInspector_Widget/Inspectors/BaseDataView.hpp"

#include <memory>

class ImageTableModel;

class QTableView;
class QVBoxLayout;

/**
 * @brief Table view widget for `MediaData` frames.
 */
class ImageDataView : public BaseDataView {
    Q_OBJECT

public:
    explicit ImageDataView(
            std::shared_ptr<DataManager> data_manager = nullptr,
            QWidget * parent = nullptr);

    ~ImageDataView() override;

    // IDataView Interface
    void setActiveKey(std::string const & key) override;
    void removeCallbacks() override;
    void updateView() override;

    [[nodiscard]] DM_DataType getDataType() const override { return DM_DataType::Media; }
    [[nodiscard]] QString getTypeName() const override { return QStringLiteral("Image Table"); }

    [[nodiscard]] std::vector<int> getSelectedFrames() const;
    [[nodiscard]] QTableView * tableView() const { return _table_view; }

protected:
    void setDataObjectImpl(DataViewObjectVariant const & data,
                           std::string const & label) override;

private slots:
    void _handleTableViewDoubleClicked(QModelIndex const & index);
    void _onDataChanged();

private:
    void _setupUi();
    void _connectSignals();
    [[nodiscard]] std::shared_ptr<MediaData> _resolveData() const;

    QVBoxLayout * _layout{nullptr};
    QTableView * _table_view{nullptr};
    ImageTableModel * _table_model{nullptr};
    std::shared_ptr<MediaData> _detached_data;
    int _callback_id{-1};
};

#endif// IMAGE_DATA_VIEW_HPP
