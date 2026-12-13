/**
 * @file TensorColumnAnalogStorage.hpp
 * @brief Zero-copy analog storage backend referencing a TensorData column.
 *
 * Phase 3 of the multi-channel storage roadmap. Provides a lightweight
 * AnalogTimeSeries view into a column of a TensorData object. When the
 * tensor uses Armadillo storage (column-major), span access is contiguous
 * and zero-copy. For other backends, element access falls back to
 * TensorData::at().
 */

#ifndef TENSOR_COLUMN_ANALOG_STORAGE_HPP
#define TENSOR_COLUMN_ANALOG_STORAGE_HPP

#include "AnalogDataStorageBase.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/ArmadilloTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"

#include <cassert>
#include <cstddef>
#include <memory>
#include <span>

/**
 * @brief Zero-copy analog storage backed by a TensorData column snapshot.
 *
 * Captures shared ownership of the source TensorData's underlying storage
 * (`TensorStorageWrapper`) and its row count at construction time. When the
 * tensor uses Armadillo storage (column-major layout), each column is contiguous
 * in memory, enabling zero-copy span access via `arma::fmat::colptr()`. For
 * non-Armadillo backends (e.g., DenseTensorStorage), element access goes through
 * the captured storage snapshot (`_storage.getValueAt()`).
 *
 * Because `_storage` shares ownership of the backing `TensorStorageWrapper::_impl`,
 * subsequent mutations on the source `TensorData` (`appendRow`, `insertRow`, `setRow`,
 * `upsertRows`, `setData` — including through shallow copies from `toArmadillo()`)
 * detach via Copy-on-Write or replace `_storage`, leaving this column view an
 * immutable, race-free snapshot of the column at construction time.
 *
 * @pre The source tensor must be 2D.
 * @pre column_index must be in [0, tensor->numColumns()).
 */
class TensorColumnAnalogStorage : public AnalogDataStorageBase<TensorColumnAnalogStorage> {
public:
    /**
     * @brief Construct storage referencing a snapshot of a specific column of a TensorData.
     *
     * @param tensor Shared pointer to the source tensor (const; view is read-only).
     * @param column_index The column index to view.
     *
     * @pre tensor != nullptr
     * @pre tensor->ndim() == 2
     * @pre column_index < tensor->numColumns()
     * @post The view observes an immutable snapshot of column @p column_index with
     *       fixed row count `tensor->numRows()` at construction time.
     * @perf_role TensorData::zero_copy_view
     * @perf_time (1)
     * @perf_alloc max_bytes=4096
     */
    TensorColumnAnalogStorage(
            std::shared_ptr<TensorData const> tensor,
            std::size_t column_index)
        : _tensor(std::move(tensor)),
          _storage(_tensor ? _tensor->storage() : TensorStorageWrapper{}),
          _column_index(column_index),
          _num_rows(_tensor ? _tensor->numRows() : 0) {
        assert(_tensor != nullptr && "TensorColumnAnalogStorage: tensor must not be null");
        assert(_tensor->ndim() == 2 && "TensorColumnAnalogStorage: tensor must be 2D");
        assert(_column_index < _tensor->numColumns() &&
               "TensorColumnAnalogStorage: column_index out of range");

        _cacheColumnPointer();
    }

    // CRTP implementation methods

    [[nodiscard]] float getValueAtImpl(std::size_t index) const {
        assert(index < _num_rows && "TensorColumnAnalogStorage: index out of range");
        if (_col_ptr) {
            return _col_ptr[index];
        }
        std::size_t const indices[2] = {index, _column_index};
        return _storage.getValueAt(std::span<std::size_t const>{indices, 2});
    }

    [[nodiscard]] std::size_t sizeImpl() const {
        return _num_rows;
    }

    [[nodiscard]] std::span<float const> getSpanImpl() const {
        if (_col_ptr) {
            return {_col_ptr, _num_rows};
        }
        return {};
    }

    [[nodiscard]] std::span<float const> getSpanRangeImpl(std::size_t start, std::size_t end) const {
        if (start >= end || end > _num_rows) {
            return {};
        }
        if (_col_ptr) {
            return {_col_ptr + start, end - start};
        }
        return {};
    }

    [[nodiscard]] bool isContiguousImpl() const {
        return _col_ptr != nullptr;
    }

    [[nodiscard]] AnalogStorageType getStorageTypeImpl() const {
        return AnalogStorageType::Custom;
    }

    [[nodiscard]] AnalogDataStorageCache tryGetCacheImpl() const {
        if (_col_ptr) {
            return AnalogDataStorageCache{
                    .data_ptr = _col_ptr,
                    .cache_size = _num_rows,
                    .is_contiguous = true};
        }
        return AnalogDataStorageCache{};
    }

    // ========== Accessors ==========

    /**
     * @brief Get the source tensor.
     */
    [[nodiscard]] std::shared_ptr<TensorData const> const & tensor() const noexcept {
        return _tensor;
    }

    /**
     * @brief Get the column index this storage references.
     */
    [[nodiscard]] std::size_t columnIndex() const noexcept {
        return _column_index;
    }

    /**
     * @brief Get raw pointer to contiguous column data (nullptr if not Armadillo-backed).
     */
    [[nodiscard]] float const * data() const noexcept {
        return _col_ptr;
    }

private:
    std::shared_ptr<TensorData const> _tensor;
    TensorStorageWrapper _storage;
    std::size_t _column_index;
    std::size_t _num_rows;
    float const * _col_ptr = nullptr;

    /**
     * @brief Cache the raw column pointer for fast contiguous access.
     *
     * Armadillo (column-major): colptr(c) gives a contiguous block directly.
     * For non-Armadillo backends, _col_ptr stays nullptr and element access
     * falls through to the captured `_storage.getValueAt()`. Callers that need
     * fast column access from non-Armadillo tensors should convert to Armadillo
     * (via TensorData::toArmadillo()) before constructing column views.
     */
    void _cacheColumnPointer() {
        auto const * arma_storage = _storage.getAsChecked<ArmadilloTensorStorage>(
                TensorStorageType::Armadillo);
        if (arma_storage && arma_storage->ndim() == 2) {
            _col_ptr = arma_storage->matrix().colptr(_column_index);
        }
    }
};

#endif// TENSOR_COLUMN_ANALOG_STORAGE_HPP
