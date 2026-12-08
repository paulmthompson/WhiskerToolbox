/**
 * @file HDF5DatasetPreviewModel.cpp
 * @brief Implementation of the lazy-loading HDF5 hyperslab preview model.
 */

#include "HDF5DatasetPreviewModel.hpp"

#include <H5Cpp.h>

#include <algorithm>
#include <cstdint>
#include <utility>

namespace ImportPreview {

namespace {

template<typename NativeT, typename VariantT = NativeT>
std::vector<std::vector<QVariant>> readNumericHyperslab(
        H5::DataSet const & dataset,
        H5::PredType const & pred_type,
        H5::DataSpace const & mem_space,
        H5::DataSpace const & file_space,
        hsize_t total_read,
        qint64 num_rows,
        int num_cols) {
    std::vector<NativeT> buffer(static_cast<size_t>(total_read));
    dataset.read(buffer.data(), pred_type, mem_space, file_space);

    std::vector<std::vector<QVariant>> result;
    result.reserve(static_cast<size_t>(num_rows));
    size_t idx = 0;
    for (qint64 r = 0; r < num_rows && idx < buffer.size(); ++r) {
        std::vector<QVariant> row;
        row.reserve(static_cast<size_t>(num_cols));
        for (int c = 0; c < num_cols && idx < buffer.size(); ++c) {
            row.emplace_back(static_cast<VariantT>(buffer[idx++]));
        }
        result.push_back(std::move(row));
    }
    return result;
}

}// namespace

HDF5DatasetPreviewModel::HDF5DatasetPreviewModel(QObject * parent)
    : QAbstractTableModel(parent),
      _chunk_cache(20) {}

HDF5DatasetPreviewModel::~HDF5DatasetPreviewModel() = default;

bool HDF5DatasetPreviewModel::loadDataset(QString const & file_path,
                                          QString const & dataset_path) {
    beginResetModel();
    _file_path.clear();
    _dataset_path.clear();
    _has_dataset = false;
    _num_rows = 0;
    _num_cols = 0;
    _total_elements = 0;
    _dimensions.clear();
    _type_class = -1;
    _type_size = 0;
    _is_signed = true;
    _chunk_cache.clear();

    try {
        H5::Exception::dontPrint();
        H5::H5File file(file_path.toStdString(), H5F_ACC_RDONLY);
        H5::DataSet const dataset = file.openDataSet(dataset_path.toStdString());

        H5::DataSpace const space = dataset.getSpace();
        int const ndims = space.getSimpleExtentNdims();

        if (ndims == 0) {
            _dimensions = {1};
            _num_rows = 1;
            _num_cols = 1;
            _total_elements = 1;
        } else {
            std::vector<hsize_t> hdims(static_cast<size_t>(ndims));
            space.getSimpleExtentDims(hdims.data());
            _dimensions.assign(hdims.begin(), hdims.end());

            _total_elements = 1;
            for (auto const dim: _dimensions) {
                _total_elements *= static_cast<qint64>(dim);
            }

            if (ndims == 1) {
                _num_rows = static_cast<qint64>(_dimensions[0]);
                _num_cols = 1;
            } else if (ndims == 2) {
                _num_rows = static_cast<qint64>(_dimensions[0]);
                _num_cols = static_cast<int>(_dimensions[1]);
            } else {
                _num_rows = static_cast<qint64>(_dimensions[0]);
                _num_cols = 1;
                for (size_t i = 1; i < _dimensions.size(); ++i) {
                    _num_cols *= static_cast<int>(_dimensions[i]);
                }
            }
        }

        H5::DataType const dtype = dataset.getDataType();
        _type_class = dtype.getClass();
        _type_size = dtype.getSize();
        if (_type_class == H5T_INTEGER) {
            H5::IntType const int_type(dtype.getId());
            _is_signed = (int_type.getSign() != H5T_SGN_NONE);
        }

        _file_path = file_path;
        _dataset_path = dataset_path;
        _has_dataset = true;
        file.close();
    } catch (H5::Exception const & e) {
        QString const msg = tr("Failed to load dataset: %1")
                                    .arg(QString::fromStdString(e.getDetailMsg()));
        emit loadError(msg);
        endResetModel();
        return false;
    }

    endResetModel();
    emit datasetLoaded(_num_rows, _num_cols);
    return true;
}

void HDF5DatasetPreviewModel::clear() {
    bool const had_data = _has_dataset || _num_rows > 0 || _num_cols > 0;
    if (had_data) {
        beginResetModel();
    }
    _file_path.clear();
    _dataset_path.clear();
    _has_dataset = false;
    _num_rows = 0;
    _num_cols = 0;
    _total_elements = 0;
    _dimensions.clear();
    _type_class = -1;
    _type_size = 0;
    _is_signed = true;
    _chunk_cache.clear();
    if (had_data) {
        endResetModel();
    }
}

void HDF5DatasetPreviewModel::setChunkSize(int size) {
    _chunk_size = std::max(10, size);
    _chunk_cache.clear();
}

int HDF5DatasetPreviewModel::rowCount(QModelIndex const & parent) const {
    if (parent.isValid()) {
        return 0;
    }
    constexpr qint64 kMaxDisplayRows = 1000000;
    return static_cast<int>(std::min(_num_rows, kMaxDisplayRows));
}

int HDF5DatasetPreviewModel::columnCount(QModelIndex const & parent) const {
    if (parent.isValid()) {
        return 0;
    }
    constexpr int kMaxDisplayCols = 100;
    return std::min(_num_cols, kMaxDisplayCols);
}

QVariant HDF5DatasetPreviewModel::data(QModelIndex const & index, int role) const {
    if (!index.isValid() || !_has_dataset) {
        return {};
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }

    qint64 const row = index.row();
    int const col = index.column();
    if (row < 0 || row >= _num_rows || col < 0 || col >= _num_cols) {
        return {};
    }

    qint64 const chunk_idx = chunkIndexForRow(row);
    HDF5PreviewDataChunk * chunk = _chunk_cache.object(chunk_idx);
    if (!chunk) {
        chunk = loadChunk(chunk_idx * _chunk_size);
        if (!chunk) {
            return QStringLiteral("Error");
        }
        if (!_chunk_cache.insert(chunk_idx, chunk)) {
            return QStringLiteral("Error");
        }
    }

    qint64 const row_in_chunk = row - chunk->start_row;
    if (row_in_chunk < 0 || std::cmp_greater_equal(row_in_chunk, chunk->rows.size())) {
        return QStringLiteral("?");
    }

    auto const & row_data = chunk->rows[static_cast<size_t>(row_in_chunk)];
    if (std::cmp_greater_equal(col, row_data.size())) {
        return QStringLiteral("?");
    }
    return row_data[static_cast<size_t>(col)];
}

QVariant HDF5DatasetPreviewModel::headerData(int section, Qt::Orientation orientation,
                                             int role) const {
    if (role != Qt::DisplayRole) {
        return {};
    }
    if (orientation == Qt::Horizontal) {
        return (_num_cols == 1) ? tr("Value") : QStringLiteral("[%1]").arg(section);
    }
    return QString::number(section);
}

qint64 HDF5DatasetPreviewModel::chunkIndexForRow(qint64 row) const {
    return row / _chunk_size;
}

HDF5PreviewDataChunk * HDF5DatasetPreviewModel::loadChunk(qint64 start_row) const {
    qint64 const rows_to_load = std::min(static_cast<qint64>(_chunk_size), _num_rows - start_row);
    if (rows_to_load <= 0) {
        return nullptr;
    }

    auto data = readHDF5Data(start_row, rows_to_load);
    if (data.empty()) {
        return nullptr;
    }

    auto * chunk = new HDF5PreviewDataChunk();
    chunk->start_row = start_row;
    chunk->rows = std::move(data);
    return chunk;
}

std::vector<std::vector<QVariant>> HDF5DatasetPreviewModel::readHDF5Data(
        qint64 start_row, qint64 num_rows) const {
    std::vector<std::vector<QVariant>> result;
    if (!_has_dataset || num_rows <= 0) {
        return result;
    }

    try {
        H5::Exception::dontPrint();
        H5::H5File file(_file_path.toStdString(), H5F_ACC_RDONLY);
        H5::DataSet const dataset = file.openDataSet(_dataset_path.toStdString());
        H5::DataSpace const file_space = dataset.getSpace();
        H5::DataType const dtype = dataset.getDataType();

        bool const is_scalar = (file_space.getSimpleExtentType() == H5S_SCALAR);
        int const ndims = is_scalar ? 1 : static_cast<int>(_dimensions.size());

        std::vector<hsize_t> count;
        if (is_scalar) {
            count = {1};
        } else {
            std::vector<hsize_t> offset(static_cast<size_t>(ndims), 0);
            count.assign(_dimensions.begin(), _dimensions.end());
            offset[0] = static_cast<hsize_t>(start_row);
            count[0] = static_cast<hsize_t>(num_rows);
            file_space.selectHyperslab(H5S_SELECT_SET, count.data(), offset.data());
        }

        H5::DataSpace const mem_space =
                is_scalar ? H5::DataSpace(H5S_SCALAR) : H5::DataSpace(ndims, count.data());

        hsize_t total_read = 1;
        for (auto const c: count) {
            total_read *= c;
        }

        if (_type_class == H5T_FLOAT) {
            if (_type_size == 4) {
                result = readNumericHyperslab<float, double>(
                        dataset, H5::PredType::NATIVE_FLOAT, mem_space, file_space,
                        total_read, num_rows, _num_cols);
            } else {
                result = readNumericHyperslab<double>(
                        dataset, H5::PredType::NATIVE_DOUBLE, mem_space, file_space,
                        total_read, num_rows, _num_cols);
            }
        } else if (_type_class == H5T_INTEGER) {
            if (_is_signed) {
                if (_type_size <= 4) {
                    result = readNumericHyperslab<int32_t>(
                            dataset, H5::PredType::NATIVE_INT32, mem_space, file_space,
                            total_read, num_rows, _num_cols);
                } else {
                    result = readNumericHyperslab<int64_t, qlonglong>(
                            dataset, H5::PredType::NATIVE_INT64, mem_space, file_space,
                            total_read, num_rows, _num_cols);
                }
            } else {
                if (_type_size <= 4) {
                    result = readNumericHyperslab<uint32_t>(
                            dataset, H5::PredType::NATIVE_UINT32, mem_space, file_space,
                            total_read, num_rows, _num_cols);
                } else {
                    result = readNumericHyperslab<uint64_t, qulonglong>(
                            dataset, H5::PredType::NATIVE_UINT64, mem_space, file_space,
                            total_read, num_rows, _num_cols);
                }
            }
        } else if (_type_class == H5T_STRING) {
            result.reserve(static_cast<size_t>(num_rows));
            if (dtype.isVariableStr()) {
                std::vector<char *> buffer(static_cast<size_t>(total_read), nullptr);
                H5::StrType const str_type(H5::PredType::C_S1, H5T_VARIABLE);
                dataset.read(static_cast<void *>(buffer.data()), str_type, mem_space, file_space);

                size_t idx = 0;
                for (qint64 r = 0; r < num_rows && idx < buffer.size(); ++r) {
                    std::vector<QVariant> row;
                    row.reserve(static_cast<size_t>(_num_cols));
                    for (int c = 0; c < _num_cols && idx < buffer.size(); ++c) {
                        row.emplace_back(buffer[idx] ? QString::fromUtf8(buffer[idx]) : QString{});
                        ++idx;
                    }
                    result.push_back(std::move(row));
                }
                H5::DataSet::vlenReclaim(static_cast<void *>(buffer.data()), str_type, mem_space);
            } else {
                size_t const str_size = dtype.getSize();
                std::vector<char> buffer(static_cast<size_t>(total_read) * str_size);
                dataset.read(buffer.data(), dtype, mem_space, file_space);

                size_t idx = 0;
                for (qint64 r = 0; r < num_rows && idx < static_cast<size_t>(total_read); ++r) {
                    std::vector<QVariant> row;
                    row.reserve(static_cast<size_t>(_num_cols));
                    for (int c = 0; c < _num_cols && idx < static_cast<size_t>(total_read); ++c) {
                        row.emplace_back(
                                QString::fromUtf8(buffer.data() + idx * str_size,
                                                  static_cast<int>(str_size))
                                        .trimmed());
                        ++idx;
                    }
                    result.push_back(std::move(row));
                }
            }
        } else {
            result.reserve(static_cast<size_t>(num_rows));
            for (qint64 r = 0; r < num_rows; ++r) {
                std::vector<QVariant> row(static_cast<size_t>(_num_cols),
                                          QVariant(tr("<unsupported>")));
                result.push_back(std::move(row));
            }
        }

        file.close();
    } catch (H5::Exception const &) {
        result.clear();
    }

    return result;
}

}// namespace ImportPreview
