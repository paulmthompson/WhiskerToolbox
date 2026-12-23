/**
 * @file RaggedStorage.hpp
 * @brief Copy-on-Write type-erased storage wrapper for RaggedTimeSeries backends.
 *
 * Wraps `OwningRaggedStorage<TData, WithEntityIds>`, `ViewRaggedStorage<TData, WithEntityIds>`,
 * or `LazyRaggedStorage<TData, ViewType, WithEntityIds>` behind a shared polymorphic handle
 * (`std::shared_ptr<StorageConcept>`). Mutations detach shared owning storage on write
 * (`_detachOwningIfShared()`) while guarding no-op calls against unnecessary clones for both
 * entity-bearing and non-entity-bearing policies.
 *
 * @note Owns backend type-erasure and Copy-on-Write buffer detachment; container identity,
 *       observer notifications, and `TimeFrame` conversion belong to `RaggedTimeSeries`.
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
 * @brief Copy-on-Write type-erased storage wrapper for ragged time series backends.
 *
 * @tparam TData The payload type stored per entry
 * @tparam WithEntityIds Whether per-entry `EntityId` operations are enabled
 */
template<typename TData, bool WithEntityIds = true>
class RaggedStorageWrapper {
public:
    static constexpr bool has_entity_ids = WithEntityIds;

    template<typename StorageImpl>
    explicit RaggedStorageWrapper(StorageImpl storage)
        : _impl(std::make_shared<StorageModel<StorageImpl>>(std::move(storage))) {}

    RaggedStorageWrapper()
        : _impl(std::make_shared<StorageModel<OwningRaggedStorage<TData, WithEntityIds>>>(
                  OwningRaggedStorage<TData, WithEntityIds>{})) {}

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

    [[nodiscard]] EntityId getEntityId(size_t idx) const
        requires(WithEntityIds)
    {
        return _impl->getEntityId(idx);
    }

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const
        requires(WithEntityIds)
    {
        return _impl->findByEntityId(id);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return _impl->getTimeRange(time);
    }

    [[nodiscard]] bool hasDataAtTime(TimeFrameIndex time) const {
        auto const [start, end] = getTimeRange(time);
        return start < end;
    }

    [[nodiscard]] std::span<TData const> getSpanAtTime(TimeFrameIndex time) const {
        return _impl->getSpanAtTime(time);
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

    [[nodiscard]] bool isLazy() const {
        return getStorageType() == RaggedStorageType::Lazy;
    }

    // ========== Cache Optimization ==========

    [[nodiscard]] RaggedStorageCache<TData, WithEntityIds> tryGetCache() const {
        return _impl->tryGetCache();
    }

    // ========== Mutation Operations (Copy-on-Write Safe) ==========

    void append(TimeFrameIndex time, TData && data, EntityId entity_id)
        requires(WithEntityIds)
    {
        _detachOwningIfShared();
        _impl->append(time, std::move(data), entity_id);
    }

    void append(TimeFrameIndex time, TData const & data, EntityId entity_id)
        requires(WithEntityIds)
    {
        _detachOwningIfShared();
        _impl->append(time, data, entity_id);
    }

    void append(TimeFrameIndex time, TData && data)
        requires(!WithEntityIds)
    {
        _detachOwningIfShared();
        _impl->append(time, std::move(data));
    }

    void append(TimeFrameIndex time, TData const & data)
        requires(!WithEntityIds)
    {
        _detachOwningIfShared();
        _impl->append(time, data);
    }

    void appendBatch(TimeFrameIndex time, std::span<TData const> values)
        requires(!WithEntityIds)
    {
        if (values.empty()) {
            return;
        }
        _detachOwningIfShared();
        _impl->appendBatch(time, values);
    }

    void setAtTime(TimeFrameIndex time, std::span<TData const> values)
        requires(!WithEntityIds)
    {
        if (auto const * owning = tryGetOwning()) {
            if (values.empty() && !owning->hasDataAtTime(time)) {
                return;
            }
            _detachOwningIfShared();
        }
        _impl->setAtTime(time, values);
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
                _impl = std::make_shared<StorageModel<OwningRaggedStorage<TData, WithEntityIds>>>(
                        OwningRaggedStorage<TData, WithEntityIds>{});
                assert(_impl.use_count() == 1 &&
                       "RaggedStorageWrapper: O(1) CoW clear must yield exclusive ownership");
                return;
            }
        }
        _impl->clear();
    }

    bool removeByEntityId(EntityId entity_id)
        requires(WithEntityIds)
    {
        if (auto const * owning = tryGetOwning()) {
            if (!owning->findByEntityId(entity_id).has_value()) {
                return false;
            }
            _detachOwningIfShared();
        }
        return _impl->removeByEntityId(entity_id);
    }

    size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids)
        requires(WithEntityIds)
    {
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
        if constexpr (std::is_same_v<StorageType, OwningRaggedStorage<TData, WithEntityIds>>) {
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

    [[nodiscard]] OwningRaggedStorage<TData, WithEntityIds> const * tryGetOwning() const {
        return tryGet<OwningRaggedStorage<TData, WithEntityIds>>();
    }

    [[nodiscard]] OwningRaggedStorage<TData, WithEntityIds> * tryGetMutableOwning() {
        return tryGet<OwningRaggedStorage<TData, WithEntityIds>>();
    }

    [[nodiscard]] bool isStorageShared() const noexcept {
        return _impl.use_count() > 1;
    }

    [[nodiscard]] std::shared_ptr<OwningRaggedStorage<TData, WithEntityIds> const>
    getSharedOwningStorage() const {
        if (auto const * view_model =
                    dynamic_cast<StorageModel<ViewRaggedStorage<TData, WithEntityIds>> const *>(
                            _impl.get())) {
            return view_model->_storage.source();
        }
        if (auto owning_model = std::dynamic_pointer_cast<
                    StorageModel<OwningRaggedStorage<TData, WithEntityIds>> const>(_impl)) {
            return std::shared_ptr<OwningRaggedStorage<TData, WithEntityIds> const>(
                    owning_model, &owning_model->_storage);
        }
        return nullptr;
    }

private:
    void _detachOwningIfShared() {
        if (_impl.use_count() <= 1) {
            return;
        }
        if constexpr (std::is_copy_constructible_v<TData>) {
            if (auto const * model =
                        dynamic_cast<StorageModel<OwningRaggedStorage<TData, WithEntityIds>> const *>(
                                _impl.get())) {
                _impl = std::make_shared<StorageModel<OwningRaggedStorage<TData, WithEntityIds>>>(
                        model->_storage);
                assert(_impl.use_count() == 1 &&
                       "RaggedStorageWrapper: CoW detach failed to yield exclusive ownership");
            }
        }
    }

    struct StorageConceptBase {
        virtual ~StorageConceptBase() = default;

        [[nodiscard]] virtual size_t size() const = 0;
        [[nodiscard]] virtual TimeFrameIndex getTime(size_t idx) const = 0;
        [[nodiscard]] virtual TData const & getData(size_t idx) const = 0;
        [[nodiscard]] virtual std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const = 0;
        [[nodiscard]] virtual std::span<TData const> getSpanAtTime(TimeFrameIndex time) const = 0;
        [[nodiscard]] virtual size_t getTimeCount() const = 0;
        [[nodiscard]] virtual RaggedStorageType getStorageType() const = 0;
        [[nodiscard]] virtual RaggedStorageCache<TData, WithEntityIds> tryGetCache() const = 0;

        virtual void reserve(size_t capacity) = 0;
        virtual void clear() = 0;
        virtual size_t removeAtTime(TimeFrameIndex time) = 0;
        [[nodiscard]] virtual TData & getMutableData(size_t idx) = 0;
        [[nodiscard]] virtual std::span<RaggedTimeRangeEntry const> timeRanges() const = 0;
    };

    template<bool EntityPolicy, typename Tag = void>
    struct StorageConceptFor;

    template<typename Tag>
    struct StorageConceptFor<true, Tag> : StorageConceptBase {
        [[nodiscard]] virtual EntityId getEntityId(size_t idx) const = 0;
        [[nodiscard]] virtual std::optional<size_t> findByEntityId(EntityId id) const = 0;
        virtual void append(TimeFrameIndex time, TData && data, EntityId entity_id) = 0;
        virtual void append(TimeFrameIndex time, TData const & data, EntityId entity_id) = 0;
        virtual bool removeByEntityId(EntityId entity_id) = 0;
        virtual size_t removeByEntityIds(std::unordered_set<EntityId> const & entity_ids) = 0;
    };

    template<typename Tag>
    struct StorageConceptFor<false, Tag> : StorageConceptBase {
        virtual void append(TimeFrameIndex time, TData && data) = 0;
        virtual void append(TimeFrameIndex time, TData const & data) = 0;
        virtual void appendBatch(TimeFrameIndex time, std::span<TData const> values) = 0;
        virtual void setAtTime(TimeFrameIndex time, std::span<TData const> values) = 0;
    };

    using StorageConcept = StorageConceptFor<WithEntityIds>;

    template<typename StorageImpl, bool EntityPolicy = WithEntityIds>
    struct StorageModelBase : StorageConcept {
        StorageImpl _storage;

        explicit StorageModelBase(StorageImpl storage)
            : _storage(std::move(storage)) {}

        [[nodiscard]] size_t size() const override { return _storage.size(); }
        [[nodiscard]] TimeFrameIndex getTime(size_t idx) const override { return _storage.getTime(idx); }
        [[nodiscard]] TData const & getData(size_t idx) const override { return _storage.getData(idx); }
        [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const override {
            return _storage.getTimeRange(time);
        }
        [[nodiscard]] std::span<TData const> getSpanAtTime(TimeFrameIndex time) const override {
            return _storage.getSpanAtTime(time);
        }
        [[nodiscard]] size_t getTimeCount() const override { return _storage.getTimeCount(); }
        [[nodiscard]] RaggedStorageType getStorageType() const override {
            return _storage.getStorageType();
        }

        [[nodiscard]] RaggedStorageCache<TData, WithEntityIds> tryGetCache() const override {
            if constexpr (requires { _storage.tryGetCache(); }) {
                return _storage.tryGetCache();
            } else {
                return RaggedStorageCache<TData, WithEntityIds>{};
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

    template<typename StorageImpl, bool EntityPolicy = WithEntityIds>
    struct StorageModel;

    template<typename StorageImpl>
    struct StorageModel<StorageImpl, true> final : StorageModelBase<StorageImpl, true> {
        using StorageModelBase<StorageImpl, true>::StorageModelBase;
        using StorageModelBase<StorageImpl, true>::_storage;

        [[nodiscard]] EntityId getEntityId(size_t idx) const override {
            return _storage.getEntityId(idx);
        }

        [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const override {
            return _storage.findByEntityId(id);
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
    };

    template<typename StorageImpl>
    struct StorageModel<StorageImpl, false> final : StorageModelBase<StorageImpl, false> {
        using StorageModelBase<StorageImpl, false>::StorageModelBase;
        using StorageModelBase<StorageImpl, false>::_storage;

        void append(TimeFrameIndex time, TData && data) override {
            if constexpr (requires { _storage.append(time, std::move(data)); }) {
                _storage.append(time, std::move(data));
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void append(TimeFrameIndex time, TData const & data) override {
            if constexpr (requires { _storage.append(time, data); }) {
                _storage.append(time, data);
            } else {
                throw std::runtime_error("append() not supported for view/lazy storage");
            }
        }

        void appendBatch(TimeFrameIndex time, std::span<TData const> values) override {
            if constexpr (requires { _storage.appendBatch(time, values); }) {
                _storage.appendBatch(time, values);
            } else {
                throw std::runtime_error("appendBatch() not supported for view/lazy storage");
            }
        }

        void setAtTime(TimeFrameIndex time, std::span<TData const> values) override {
            if constexpr (requires { _storage.setAtTime(time, values); }) {
                _storage.setAtTime(time, values);
            } else {
                throw std::runtime_error("setAtTime() not supported for view/lazy storage");
            }
        }
    };

    std::shared_ptr<StorageConcept> _impl;
};

#endif// RAGGED_STORAGE_HPP
