/**
 * @file RaggedStorage.hpp
 * @brief Copy-on-Write type-erased storage wrapper for RaggedTimeSeries backends.
 */

#ifndef RAGGED_STORAGE_HPP
#define RAGGED_STORAGE_HPP

#include "RaggedTimeSeries/storage/OwningRaggedStorage.hpp"
#include "RaggedTimeSeries/storage/RaggedStorageBase.hpp"
#include "RaggedTimeSeries/storage/RaggedStorageCache.hpp"
#include "RaggedTimeSeries/storage/ViewRaggedStorage.hpp"

#include <cassert>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>

/**
 * @brief Copy-on-Write type-erased storage wrapper for `RaggedTimeSeries<TData>`
 *
 * Wraps `OwningRaggedStorage<TData>`, `ViewRaggedStorage<TData>`, or
 * `LazyRaggedStorage<TData, ViewType>` behind a shared polymorphic `StorageConcept`
 * handle (`std::shared_ptr<StorageConcept>`). Mutations detach shared owning storage
 * on write (`_detachOwningIfShared()`) while guarding no-op calls against unnecessary clones.
 *
 * @tparam TData The data type stored (e.g., `Mask2D`, `Line2D`, `Point2D<float>`)
 */
template<typename TData>
class RaggedStorageWrapper {
public:
    template<typename StorageImpl>
    explicit RaggedStorageWrapper(StorageImpl storage)
        : _impl(std::make_shared<StorageModel<StorageImpl>>(std::move(storage))) {}

    RaggedStorageWrapper()
        : _impl(std::make_shared<StorageModel<OwningRaggedStorage<TData>>>(
                  OwningRaggedStorage<TData>{})) {}

    RaggedStorageWrapper(RaggedStorageWrapper &&) noexcept = default;
    RaggedStorageWrapper & operator=(RaggedStorageWrapper &&) noexcept = default;
    RaggedStorageWrapper(RaggedStorageWrapper const &) = default;
    RaggedStorageWrapper & operator=(RaggedStorageWrapper const &) = default;

    // ========== Unified Interface (Virtual Dispatch) ==========

    [[nodiscard]] size_t size() const {
        return _impl->size();
    }

    [[nodiscard]] bool empty() const {
        return _impl->size() == 0;
    }

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const {
        return _impl->getTime(idx);
    }

    [[nodiscard]] TData const & getData(size_t idx) const {
        return _impl->getData(idx);
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return _impl->getEntityId(idx);
    }

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return _impl->findByEntityId(id);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return _impl->getTimeRange(time);
    }

    [[nodiscard]] size_t getTimeCount() const {
        return _impl->getTimeCount();
    }

    [[nodiscard]] RaggedStorageType getStorageType() const {
        return _impl->getStorageType();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    // ========== Cache Optimization ==========

    [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const {
        return _impl->tryGetCache();
    }

    // ========== Mutation Operations (Copy-on-Write Safe) ==========

    void append(TimeFrameIndex time, TData && data, EntityId entity_id) {
        _detachOwningIfShared();
        _impl->append(time, std::move(data), entity_id);
    }

    void append(TimeFrameIndex time, TData const & data, EntityId entity_id) {
        _detachOwningIfShared();
        _impl->append(time, data, entity_id);
    }

    void reserve(size_t capacity) {
        if (auto const * owning = tryGetOwning()) {
            if (owning->times().capacity() >= capacity) {
                return;
            }
            _detachOwningIfShared();
        }
        _impl->reserve(capacity);
    }

    void clear() {
        if (auto const * owning = tryGetOwning()) {
            if (owning->empty()) {
                return;
            }
            if (_impl.use_count() > 1) {
                _impl = std::make_shared<StorageModel<OwningRaggedStorage<TData>>>(
                        OwningRaggedStorage<TData>{});
                assert(_impl.use_count() == 1 &&
                       "RaggedStorageWrapper: O(1) CoW clear must yield exclusive ownership");
                return;
            }
        }
        _impl->clear();
    }

    bool removeByEntityId(EntityId entity_id) {
        if (auto const * owning = tryGetOwning()) {
            if (!owning->findByEntityId(entity_id).has_value()) {
                return false;
            }
            _detachOwningIfShared();
        }
        return _impl->removeByEntityId(entity_id);
    }

    size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) {
        if (auto const * owning = tryGetOwning()) {
            if (entity_ids.empty() || owning->empty()) {
                return 0;
            }
            bool any_match = false;
            for (EntityId const eid: owning->entityIdsSpan()) {
                if (entity_ids.contains(eid)) {
                    any_match = true;
                    break;
                }
            }
            if (!any_match) {
                return 0;
            }
            _detachOwningIfShared();
        }
        return _impl->removeByEntityIds(entity_ids);
    }

    size_t removeAtTime(TimeFrameIndex time) {
        if (auto const * owning = tryGetOwning()) {
            auto const [start, end] = owning->getTimeRange(time);
            if (start >= end) {
                return 0;
            }
            _detachOwningIfShared();
        }
        return _impl->removeAtTime(time);
    }

    [[nodiscard]] TData & getMutableData(size_t idx) {
        _detachOwningIfShared();
        return _impl->getMutableData(idx);
    }

    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        return _impl->timeRanges();
    }

    // ========== Type Access & Copy-on-Write Introspection ==========

    template<typename StorageType>
    [[nodiscard]] StorageType * tryGet() {
        if constexpr (std::is_same_v<StorageType, OwningRaggedStorage<TData>>) {
            _detachOwningIfShared();
        }
        auto * model = dynamic_cast<StorageModel<StorageType> *>(_impl.get());
        return model ? &model->_storage : nullptr;
    }

    template<typename StorageType>
    [[nodiscard]] StorageType const * tryGet() const {
        auto const * model = dynamic_cast<StorageModel<StorageType> const *>(_impl.get());
        return model ? &model->_storage : nullptr;
    }

    [[nodiscard]] OwningRaggedStorage<TData> const * tryGetOwning() const {
        return tryGet<OwningRaggedStorage<TData>>();
    }

    [[nodiscard]] OwningRaggedStorage<TData> * tryGetMutableOwning() {
        return tryGet<OwningRaggedStorage<TData>>();
    }

    [[nodiscard]] bool isStorageShared() const noexcept {
        return _impl.use_count() > 1;
    }

    [[nodiscard]] std::shared_ptr<OwningRaggedStorage<TData> const> getSharedOwningStorage() const {
        if (auto const * view_model = dynamic_cast<StorageModel<ViewRaggedStorage<TData>> const *>(_impl.get())) {
            return view_model->_storage.source();
        }
        if (auto owning_model = std::dynamic_pointer_cast<StorageModel<OwningRaggedStorage<TData>> const>(_impl)) {
            return std::shared_ptr<OwningRaggedStorage<TData> const>(owning_model, &owning_model->_storage);
        }
        return nullptr;
    }

private:
    void _detachOwningIfShared() {
        if (_impl.use_count() <= 1) {
            return;
        }
        if constexpr (std::is_copy_constructible_v<TData>) {
            if (auto const * model = dynamic_cast<StorageModel<OwningRaggedStorage<TData>> const *>(_impl.get())) {
                _impl = std::make_shared<StorageModel<OwningRaggedStorage<TData>>>(model->_storage);
                assert(_impl.use_count() == 1 &&
                       "RaggedStorageWrapper: CoW detach failed to yield exclusive ownership");
            }
        }
    }

    struct StorageConcept {
        virtual ~StorageConcept() = default;

        [[nodiscard]] virtual size_t size() const = 0;
        [[nodiscard]] virtual TimeFrameIndex getTime(size_t idx) const = 0;
        [[nodiscard]] virtual TData const & getData(size_t idx) const = 0;
        [[nodiscard]] virtual EntityId getEntityId(size_t idx) const = 0;
        [[nodiscard]] virtual std::optional<size_t> findByEntityId(EntityId id) const = 0;
        [[nodiscard]] virtual std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const = 0;
        [[nodiscard]] virtual size_t getTimeCount() const = 0;
        [[nodiscard]] virtual RaggedStorageType getStorageType() const = 0;
        [[nodiscard]] virtual RaggedStorageCache<TData> tryGetCache() const = 0;

        virtual void append(TimeFrameIndex time, TData && data, EntityId entity_id) = 0;
        virtual void append(TimeFrameIndex time, TData const & data, EntityId entity_id) = 0;
        virtual void reserve(size_t capacity) = 0;
        virtual void clear() = 0;
        virtual bool removeByEntityId(EntityId entity_id) = 0;
        virtual size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) = 0;
        virtual size_t removeAtTime(TimeFrameIndex time) = 0;
        [[nodiscard]] virtual TData & getMutableData(size_t idx) = 0;
        [[nodiscard]] virtual std::span<RaggedTimeRangeEntry const> timeRanges() const = 0;
    };

    template<typename StorageImpl>
    struct StorageModel : StorageConcept {
        StorageImpl _storage;

        explicit StorageModel(StorageImpl storage)
            : _storage(std::move(storage)) {}

        [[nodiscard]] size_t size() const override { return _storage.size(); }
        [[nodiscard]] TimeFrameIndex getTime(size_t idx) const override { return _storage.getTime(idx); }
        [[nodiscard]] TData const & getData(size_t idx) const override { return _storage.getData(idx); }
        [[nodiscard]] EntityId getEntityId(size_t idx) const override { return _storage.getEntityId(idx); }
        [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const override { return _storage.findByEntityId(id); }
        [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const override { return _storage.getTimeRange(time); }
        [[nodiscard]] size_t getTimeCount() const override { return _storage.getTimeCount(); }
        [[nodiscard]] RaggedStorageType getStorageType() const override { return _storage.getStorageType(); }

        [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const override {
            if constexpr (requires { _storage.tryGetCache(); }) {
                return _storage.tryGetCache();
            } else {
                return RaggedStorageCache<TData>{};
            }
        }

        void append(TimeFrameIndex time, TData && data, EntityId entity_id) override {
            if constexpr (requires { _storage.append(time, std::move(data), entity_id); }) {
                _storage.append(time, std::move(data), entity_id);
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void append(TimeFrameIndex time, TData const & data, EntityId entity_id) override {
            if constexpr (requires { _storage.append(time, data, entity_id); }) {
                _storage.append(time, data, entity_id);
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void reserve(size_t capacity) override {
            if constexpr (requires { _storage.reserve(capacity); }) {
                _storage.reserve(capacity);
            }
        }

        void clear() override {
            if constexpr (requires { _storage.clear(); }) {
                _storage.clear();
            } else {
                throw std::runtime_error("clear() not supported for view/lazy storage");
            }
        }

        bool removeByEntityId(EntityId entity_id) override {
            if constexpr (requires { _storage.removeByEntityId(entity_id); }) {
                return _storage.removeByEntityId(entity_id);
            } else {
                throw std::runtime_error("removeByEntityId() not supported for view/lazy storage");
            }
        }

        size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) override {
            if constexpr (requires { _storage.removeByEntityIds(entity_ids); }) {
                return _storage.removeByEntityIds(entity_ids);
            } else {
                throw std::runtime_error("removeByEntityIds() not supported for view/lazy storage");
            }
        }

        size_t removeAtTime(TimeFrameIndex time) override {
            if constexpr (requires { _storage.removeAtTime(time); }) {
                return _storage.removeAtTime(time);
            } else {
                throw std::runtime_error("removeAtTime() not supported for view/lazy storage");
            }
        }

        [[nodiscard]] TData & getMutableData(size_t idx) override {
            if constexpr (requires { _storage.getMutableData(idx); }) {
                return _storage.getMutableData(idx);
            } else {
                throw std::runtime_error("getMutableData() not supported for view/lazy storage");
            }
        }

        [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const override {
            if constexpr (requires { _storage.timeRanges(); }) {
                return _storage.timeRanges();
            } else {
                return {};
            }
        }
    };

    std::shared_ptr<StorageConcept> _impl;
};

extern template class RaggedStorageWrapper<Point2D<float>>;
extern template class RaggedStorageWrapper<Line2D>;
extern template class RaggedStorageWrapper<Mask2D>;

#endif// RAGGED_STORAGE_HPP
