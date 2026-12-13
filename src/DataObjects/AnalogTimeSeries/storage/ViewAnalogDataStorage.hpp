/**
 * @file ViewAnalogDataStorage.hpp
 * @brief Zero-copy view-based analog data storage over any contiguous float backend.
 */

#ifndef VIEW_ANALOG_DATA_STORAGE_HPP
#define VIEW_ANALOG_DATA_STORAGE_HPP

#include "AnalogDataStorageBase.hpp"
#include "VectorAnalogDataStorage.hpp"

#include <cassert>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>

/**
 * @brief View-based analog data storage that references another contiguous storage.
 *
 * Holds a type-erased shared_ptr owner keeping the backing storage alive (e.g.,
 * VectorAnalogDataStorage, TensorColumnAnalogStorage, or contiguous
 * MemoryMappedAnalogDataStorage) along with a direct pointer and length into
 * that contiguous float buffer. Enables O(1) zero-copy views and flat depth-1
 * view-of-a-view slicing without copying samples.
 */
class ViewAnalogDataStorage : public AnalogDataStorageBase<ViewAnalogDataStorage> {
public:
    /**
     * @brief Construct a view referencing a VectorAnalogDataStorage.
     *
     * @param source Shared pointer to source vector storage.
     * @param start_index Starting index (inclusive).
     * @param end_index Ending index (exclusive).
     */
    ViewAnalogDataStorage(
            std::shared_ptr<VectorAnalogDataStorage const> source,
            std::size_t start_index,
            std::size_t end_index)
        : _owner(source),
          _vector_source(std::move(source)),
          _data_ptr(nullptr),
          _start_index(start_index),
          _end_index(end_index) {
        if (_start_index > _end_index) {
            throw std::invalid_argument("ViewAnalogDataStorage: start_index > end_index");
        }
        if (_end_index > _vector_source->size()) {
            throw std::out_of_range("ViewAnalogDataStorage: end_index exceeds source size");
        }
        if (_end_index > _start_index) {
            _data_ptr = _vector_source->data() + _start_index;
        }
    }

    /**
     * @brief Construct a zero-copy view over any contiguous float buffer.
     *
     * @param owner Type-erased shared_ptr keeping the backing storage alive
     *              (may be null when size == 0).
     * @param data_ptr Pointer to the start of the viewed slice (may be nullptr iff size == 0).
     * @param size Number of float elements in the viewed slice.
     *
     * @pre size == 0 || data_ptr != nullptr
     */
    ViewAnalogDataStorage(
            std::shared_ptr<void const> owner,
            float const * data_ptr,
            std::size_t size)
        : _owner(size > 0 ? std::move(owner) : std::shared_ptr<void const>{}),
          _data_ptr(size > 0 ? data_ptr : nullptr),
          _start_index(0),
          _end_index(size) {
        assert((size == 0 || data_ptr != nullptr) &&
               "ViewAnalogDataStorage: non-empty view requires non-null data_ptr");
    }

    // CRTP implementation methods

    [[nodiscard]] float getValueAtImpl(std::size_t index) const {
        return _data_ptr[index];
    }

    [[nodiscard]] std::size_t sizeImpl() const {
        return _end_index - _start_index;
    }

    /**
     * @brief Get span over the view's data range.
     *
     * Since source is contiguous, we can provide efficient span access.
     */
    [[nodiscard]] std::span<float const> getSpanImpl() const {
        return std::span<float const>(_data_ptr, _end_index - _start_index);
    }

    [[nodiscard]] std::span<float const> getSpanRangeImpl(std::size_t start, std::size_t end) const {
        if (start > end || end > sizeImpl()) {
            throw std::out_of_range("ViewAnalogDataStorage: invalid range");
        }
        if (start == end) {
            return {};
        }
        return std::span<float const>(_data_ptr + start, end - start);
    }

    [[nodiscard]] bool isContiguousImpl() const {
        return true;
    }

    [[nodiscard]] AnalogStorageType getStorageTypeImpl() const {
        return AnalogStorageType::View;
    }

    [[nodiscard]] AnalogDataStorageCache tryGetCacheImpl() const {
        std::size_t const len = _end_index - _start_index;
        return AnalogDataStorageCache{
                .data_ptr = _data_ptr,
                .cache_size = len,
                .is_contiguous = len > 0};
    }

    /**
     * @brief Get the type-erased owner keeping the backing buffer alive.
     */
    [[nodiscard]] std::shared_ptr<void const> const & owner() const noexcept {
        return _owner;
    }

    /**
     * @brief Get the vector source storage (non-null only when constructed from VectorAnalogDataStorage).
     */
    [[nodiscard]] std::shared_ptr<VectorAnalogDataStorage const> const & source() const noexcept {
        return _vector_source;
    }

    /**
     * @brief Get raw pointer to contiguous data.
     */
    [[nodiscard]] float const * data() const noexcept {
        return _data_ptr;
    }

    /**
     * @brief Get the start index in source storage.
     */
    [[nodiscard]] std::size_t startIndex() const noexcept { return _start_index; }

    /**
     * @brief Get the end index in source storage.
     */
    [[nodiscard]] std::size_t endIndex() const noexcept { return _end_index; }

private:
    std::shared_ptr<void const> _owner;
    std::shared_ptr<VectorAnalogDataStorage const> _vector_source;
    float const * _data_ptr{nullptr};
    std::size_t _start_index{0};
    std::size_t _end_index{0};
};

#endif// VIEW_ANALOG_DATA_STORAGE_HPP
