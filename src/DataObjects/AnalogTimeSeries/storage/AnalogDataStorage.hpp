#ifndef ANALOG_DATA_STORAGE_HPP
#define ANALOG_DATA_STORAGE_HPP

#include "AnalogDataStorageBase.hpp"
#include "AnalogDataStorageCache.hpp"
#include "VectorAnalogDataStorage.hpp"
#include "ViewAnalogDataStorage.hpp"

#include <cassert>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

/**
 * @brief Type-erased wrapper for analog data storage.
 *
 * Provides a uniform interface to different storage backends (vector, mmap, view, etc.)
 * while enabling compile-time optimizations through template instantiation.
 *
 * Uses shared_ptr internally to enable zero-copy view creation via aliasing constructor.
 * When creating a view from a contiguous backend, the view shares ownership of the
 * backing storage without copying.
 *
 * @note AnalogDataStorageWrapper is currently read-only after construction (AnalogTimeSeries
 *       exposes no public data mutators). If any future in-place mutator is added to this
 *       wrapper, it MUST detach `_impl` via Copy-on-Write whenever `_impl.use_count() > 1`
 *       so live ViewAnalogDataStorage snapshots cannot be mutated or invalidated.
 */
class AnalogDataStorageWrapper {
public:
    template<typename DataStorageImpl>
    explicit AnalogDataStorageWrapper(DataStorageImpl storage)
        : _impl(std::make_shared<StorageModel<DataStorageImpl>>(std::move(storage))) {}

    // Default constructor creates empty vector storage
    AnalogDataStorageWrapper()
        : _impl(std::make_shared<StorageModel<VectorAnalogDataStorage>>(
                  VectorAnalogDataStorage{std::vector<float>{}})) {}

    // Copy and move semantics - shared_ptr allows sharing
    AnalogDataStorageWrapper(AnalogDataStorageWrapper &&) noexcept = default;
    AnalogDataStorageWrapper & operator=(AnalogDataStorageWrapper &&) noexcept = default;
    AnalogDataStorageWrapper(AnalogDataStorageWrapper const &) = default;
    AnalogDataStorageWrapper & operator=(AnalogDataStorageWrapper const &) = default;

    [[nodiscard]] std::size_t size() const { return _impl->size(); }

    [[nodiscard]] float getValueAt(std::size_t index) const {
        return _impl->getValueAt(index);
    }

    [[nodiscard]] std::span<float const> getSpan() const {
        return _impl->getSpan();
    }

    [[nodiscard]] std::span<float const> getSpanRange(std::size_t start, std::size_t end) const {
        return _impl->getSpanRange(start, end);
    }

    [[nodiscard]] bool isContiguous() const {
        return _impl->isContiguous();
    }

    [[nodiscard]] AnalogStorageType getStorageType() const {
        return _impl->getStorageType();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == AnalogStorageType::View;
    }

    [[nodiscard]] bool isLazy() const {
        return getStorageType() == AnalogStorageType::LazyView;
    }

    /**
     * @brief Try to get a cache for fast-path contiguous access.
     */
    [[nodiscard]] AnalogDataStorageCache tryGetCache() const {
        return _impl->tryGetCache();
    }

    /**
     * @brief Try to create a zero-copy view over a contiguous slice [start_index, end_index).
     *
     * Supports any contiguous storage backend (VectorAnalogDataStorage,
     * TensorColumnAnalogStorage, contiguous MemoryMappedAnalogDataStorage, or an
     * existing ViewAnalogDataStorage). When slicing an existing ViewAnalogDataStorage,
     * the new view flattens directly to the root backing owner with the cumulative
     * pointer offset, avoiding view-chain nesting and preserving exact element offsets.
     *
     * @param start_index Starting element index relative to this storage (inclusive).
     * @param end_index Ending element index relative to this storage (exclusive).
     * @return ViewAnalogDataStorage if this storage is contiguous, std::nullopt otherwise.
     */
    [[nodiscard]] std::optional<ViewAnalogDataStorage> tryCreateContiguousView(
            std::size_t start_index,
            std::size_t end_index) const {
        if (!isContiguous()) {
            return std::nullopt;
        }
        auto const span = getSpan();
        assert(span.size() == size() &&
               "AnalogDataStorageWrapper: contiguous storage must return a full-length span");
        if (span.size() != size()) {
            return std::nullopt;
        }
        if (start_index > end_index || end_index > span.size()) {
            throw std::out_of_range("AnalogDataStorageWrapper::tryCreateContiguousView: invalid range");
        }
        if (start_index == end_index) {
            return ViewAnalogDataStorage{std::shared_ptr<void const>{}, nullptr, 0};
        }
        std::shared_ptr<void const> owner;
        if (auto const * view_model = dynamic_cast<StorageModel<ViewAnalogDataStorage> const *>(_impl.get())) {
            owner = view_model->_storage.owner();
        } else {
            owner = _impl;
        }
        return ViewAnalogDataStorage{std::move(owner), span.data() + start_index, end_index - start_index};
    }

    /**
     * @brief Get shared pointer to vector storage for creating views.
     *
     * If this wrapper contains vector storage, uses aliasing constructor to share
     * ownership. If this wrapper contains a view backed by vector storage, returns
     * the view's existing vector source. Returns nullptr for other storage types
     * (mmap, lazy, tensor column).
     *
     * @return shared_ptr to VectorAnalogDataStorage, or nullptr if not available.
     */
    [[nodiscard]] std::shared_ptr<VectorAnalogDataStorage const> getSharedVectorStorage() const {
        // Check if we have view storage - return its existing vector source (if any)
        if (auto const * view_model = dynamic_cast<StorageModel<ViewAnalogDataStorage> const *>(_impl.get())) {
            return view_model->_storage.source();
        }

        // Check if we have vector storage - use aliasing constructor for zero-copy sharing
        if (auto vector_model = std::dynamic_pointer_cast<StorageModel<VectorAnalogDataStorage> const>(_impl)) {
            // Aliasing constructor: shares ownership with _impl but points to the inner storage
            return std::shared_ptr<VectorAnalogDataStorage const>(vector_model, &vector_model->_storage);
        }

        // Other storage types (mmap, lazy, custom) - no shared vector storage available
        return nullptr;
    }

private:
    struct StorageConcept {
        virtual ~StorageConcept() = default;
        virtual std::size_t size() const = 0;
        virtual float getValueAt(std::size_t index) const = 0;
        virtual std::span<float const> getSpan() const = 0;
        virtual std::span<float const> getSpanRange(std::size_t start, std::size_t end) const = 0;
        virtual bool isContiguous() const = 0;
        virtual AnalogStorageType getStorageType() const = 0;
        virtual AnalogDataStorageCache tryGetCache() const = 0;
    };

    template<typename DataStorageImpl>
    struct StorageModel : StorageConcept {
        DataStorageImpl _storage;

        explicit StorageModel(DataStorageImpl storage)
            : _storage(std::move(storage)) {}

        std::size_t size() const override {
            return _storage.size();
        }

        float getValueAt(std::size_t index) const override {
            return _storage.getValueAt(index);
        }

        std::span<float const> getSpan() const override {
            return _storage.getSpan();
        }

        std::span<float const> getSpanRange(std::size_t start, std::size_t end) const override {
            return _storage.getSpanRange(start, end);
        }

        bool isContiguous() const override {
            return _storage.isContiguous();
        }

        AnalogStorageType getStorageType() const override {
            return _storage.getStorageTypeImpl();
        }

        AnalogDataStorageCache tryGetCache() const override {
            if constexpr (requires { _storage.tryGetCacheImpl(); }) {
                return _storage.tryGetCacheImpl();
            } else {
                return AnalogDataStorageCache{};
            }
        }
    };

    std::shared_ptr<StorageConcept> _impl;
};

#endif// ANALOG_DATA_STORAGE_HPP
