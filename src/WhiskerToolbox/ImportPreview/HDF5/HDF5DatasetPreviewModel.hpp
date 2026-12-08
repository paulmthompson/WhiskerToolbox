#ifndef IMPORT_PREVIEW_HDF5_DATASET_PREVIEW_MODEL_HPP
#define IMPORT_PREVIEW_HDF5_DATASET_PREVIEW_MODEL_HPP

/**
 * @file HDF5DatasetPreviewModel.hpp
 * @brief Lazy-loading hyperslab table model for scrolling individual HDF5 datasets.
 *
 * Uses HDF5 hyperslab selection and QCache chunking so large 1D/2D/ND datasets
 * inside an HDF5 container can be scrolled without loading the full dataset into RAM.
 */

#include <QAbstractTableModel>
#include <QCache>
#include <QString>
#include <QVariant>

#include <cstdint>
#include <vector>

namespace ImportPreview {

struct HDF5PreviewDataChunk {
    qint64 start_row{0};
    std::vector<std::vector<QVariant>> rows;
};

/**
 * @brief Lazy-loading chunk-cached QAbstractTableModel for HDF5 dataset inspection.
 */
class HDF5DatasetPreviewModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit HDF5DatasetPreviewModel(QObject * parent = nullptr);
    ~HDF5DatasetPreviewModel() override;

    bool loadDataset(QString const & file_path, QString const & dataset_path);
    void clear();

    [[nodiscard]] bool hasDataset() const { return _has_dataset; }
    [[nodiscard]] qint64 totalElements() const { return _total_elements; }
    [[nodiscard]] int chunkSize() const { return _chunk_size; }
    void setChunkSize(int size);

    // QAbstractTableModel interface
    [[nodiscard]] int rowCount(QModelIndex const & parent = QModelIndex()) const override;
    [[nodiscard]] int columnCount(QModelIndex const & parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(QModelIndex const & index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

signals:
    void loadError(QString const & message);
    void datasetLoaded(qint64 num_rows, int num_cols);

private:
    HDF5PreviewDataChunk * loadChunk(qint64 start_row) const;
    [[nodiscard]] qint64 chunkIndexForRow(qint64 row) const;
    [[nodiscard]] std::vector<std::vector<QVariant>> readHDF5Data(qint64 start_row, qint64 num_rows) const;

    QString _file_path;
    QString _dataset_path;
    bool _has_dataset{false};

    qint64 _num_rows{0};
    int _num_cols{0};
    qint64 _total_elements{0};
    std::vector<std::uint64_t> _dimensions;

    int _type_class{-1};
    std::size_t _type_size{0};
    bool _is_signed{true};

    int _chunk_size{100};
    mutable QCache<qint64, HDF5PreviewDataChunk> _chunk_cache;
};

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_HDF5_DATASET_PREVIEW_MODEL_HPP
