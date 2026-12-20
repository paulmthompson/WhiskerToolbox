#ifndef DIGITAL_EVENT_STORAGE_HPP
#define DIGITAL_EVENT_STORAGE_HPP

#include "DigitalEventStorageBase.hpp"
#include "DigitalEventStorageCache.hpp"
#include "LazyDigitalEventStorage.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <memory>
#include <optional>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

class OwningDigitalEventStorage;
class RelativeOwningDigitalEventStorage;
class ViewDigitalEventStorage;

// =============================================================================
// Type-Erased Storage Wrapper (Virtual Dispatch)
// =============================================================================

/**
 * @brief Type-erased storage wrapper for digital event storage.
 *
 * Provides a uniform interface for any storage backend while hiding the
 * concrete storage type. Supports lazy transforms with unbounded ViewType.
 */
class DigitalEventStorageWrapper {
public:
    /**
     * @brief Construct wrapper from any storage implementation.
     */
    template<typename StorageImpl>
    explicit DigitalEventStorageWrapper(StorageImpl storage)
        : _impl(std::make_shared<StorageModel<StorageImpl>>(std::move(storage))) {}

    DigitalEventStorageWrapper();

    DigitalEventStorageWrapper(DigitalEventStorageWrapper &&) noexcept = default;
    DigitalEventStorageWrapper & operator=(DigitalEventStorageWrapper &&) noexcept = default;
    DigitalEventStorageWrapper(DigitalEventStorageWrapper const &) = default;
    DigitalEventStorageWrapper & operator=(DigitalEventStorageWrapper const &) = default;

    // ========== Unified Interface ==========

    [[nodiscard]] size_t size() const { return _impl->size(); }
    [[nodiscard]] bool empty() const { return _impl->size() == 0; }

    [[nodiscard]] TimeFrameIndex getEvent(size_t idx) const {
        return _impl->getEvent(idx);
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return _impl->getEntityId(idx);
    }

    [[nodiscard]] std::optional<size_t> findByTime(TimeFrameIndex time) const {
        return _impl->findByTime(time);
    }

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return _impl->findByEntityId(id);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex start, TimeFrameIndex end) const {
        return _impl->getTimeRange(start, end);
    }

    [[nodiscard]] bool hasEventAtTime(TimeFrameIndex time) const {
        return findByTime(time).has_value();
    }

    [[nodiscard]] DigitalEventStorageType getStorageType() const {
        return _impl->getStorageType();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == DigitalEventStorageType::View;
    }

    [[nodiscard]] bool isLazy() const {
        return getStorageType() == DigitalEventStorageType::Lazy;
    }

    [[nodiscard]] bool isRelative() const {
        return getStorageType() == DigitalEventStorageType::RelativeOwning;
    }

    [[nodiscard]] DigitalEventTimeDomain getTimeDomain() const {
        return _impl->getTimeDomain();
    }

    [[nodiscard]] ClockTicks getRelativeEvent(size_t idx) const {
        return _impl->getRelativeEvent(idx);
    }

    [[nodiscard]] std::optional<size_t> findByRelativeTime(ClockTicks time) const {
        return _impl->findByRelativeTime(time);
    }

    [[nodiscard]] std::pair<size_t, size_t> getRelativeTimeRange(ClockTicks start, ClockTicks end) const {
        return _impl->getRelativeTimeRange(start, end);
    }

    // ========== Cache Optimization ==========

    [[nodiscard]] DigitalEventStorageCache tryGetCache() const {
        return _impl->tryGetCache();
    }

    // ========== Mutation Operations (Copy-on-Write Safe) ==========

    bool addEvent(TimeFrameIndex time, EntityId entity_id);

    bool removeEvent(TimeFrameIndex time);

    bool removeByEntityId(EntityId id);

    size_t removeByEntityIds(std::unordered_set<EntityId> const & ids);

    void reserve(size_t capacity);

    void clear();

    void setEntityIds(std::vector<EntityId> ids);

    // ========== Type Access ==========

    template<typename StorageType>
    [[nodiscard]] StorageType * tryGet() {
        if constexpr (std::is_same_v<StorageType, OwningDigitalEventStorage>) {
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

    /**
     * @brief Get mutable pointer to owning storage, detaching via CoW if shared with views/copies.
     *
     * @post If non-null is returned, this wrapper holds exclusive ownership of its owning storage.
     */
    [[nodiscard]] OwningDigitalEventStorage * tryGetMutableOwning();

    [[nodiscard]] OwningDigitalEventStorage const * tryGetOwning() const;

    /**
     * @brief Check whether the underlying storage is shared with any view or wrapper copy.
     */
    [[nodiscard]] bool isStorageShared() const noexcept {
        return _impl.use_count() > 1;
    }

    /**
     * @brief Get shared pointer to owning storage for creating views.
     *
     * If this wrapper contains owning storage, uses the aliasing constructor
     * to create a shared_ptr that shares ownership with the wrapper but points
     * to the inner storage. This enables zero-copy view creation while keeping
     * the source data alive.
     *
     * If this wrapper contains a view, returns the view's existing source
     * (which is already a shared_ptr).
     *
     * Returns nullptr for lazy storage.
     *
     * @return shared_ptr to owning storage, or nullptr if not available.
     */
    [[nodiscard]] std::shared_ptr<OwningDigitalEventStorage const> getSharedOwningStorage() const;

private:
    void _detachOwningIfShared();

    struct StorageConcept {
        virtual ~StorageConcept() = default;

        [[nodiscard]] virtual size_t size() const = 0;
        [[nodiscard]] virtual TimeFrameIndex getEvent(size_t idx) const = 0;
        [[nodiscard]] virtual EntityId getEntityId(size_t idx) const = 0;
        [[nodiscard]] virtual std::optional<size_t> findByTime(TimeFrameIndex time) const = 0;
        [[nodiscard]] virtual std::optional<size_t> findByEntityId(EntityId id) const = 0;
        [[nodiscard]] virtual std::pair<size_t, size_t> getTimeRange(TimeFrameIndex start, TimeFrameIndex end) const = 0;
        [[nodiscard]] virtual DigitalEventTimeDomain getTimeDomain() const = 0;
        [[nodiscard]] virtual ClockTicks getRelativeEvent(size_t idx) const = 0;
        [[nodiscard]] virtual std::optional<size_t> findByRelativeTime(ClockTicks time) const = 0;
        [[nodiscard]] virtual std::pair<size_t, size_t> getRelativeTimeRange(ClockTicks start, ClockTicks end) const = 0;
        [[nodiscard]] virtual DigitalEventStorageType getStorageType() const = 0;
        [[nodiscard]] virtual DigitalEventStorageCache tryGetCache() const = 0;

        // Mutation
        virtual bool addEvent(TimeFrameIndex time, EntityId entity_id) = 0;
        virtual bool removeEvent(TimeFrameIndex time) = 0;
        virtual bool removeByEntityId(EntityId id) = 0;
        virtual size_t removeByEntityIds(std::unordered_set<EntityId> const & ids) = 0;
        virtual void reserve(size_t capacity) = 0;
        virtual void clear() = 0;
        virtual void setEntityIds(std::vector<EntityId> ids) = 0;
    };

    template<typename StorageImpl>
    struct StorageModel : StorageConcept {
        StorageImpl _storage;

        explicit StorageModel(StorageImpl storage)
            : _storage(std::move(storage)) {}

        [[nodiscard]] size_t size() const override { return _storage.size(); }

        [[nodiscard]] TimeFrameIndex getEvent(size_t idx) const override {
            return _storage.getEvent(idx);
        }

        [[nodiscard]] EntityId getEntityId(size_t idx) const override {
            return _storage.getEntityId(idx);
        }

        [[nodiscard]] std::optional<size_t> findByTime(TimeFrameIndex time) const override {
            return _storage.findByTime(time);
        }

        [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const override {
            return _storage.findByEntityId(id);
        }

        [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex start, TimeFrameIndex end) const override {
            return _storage.getTimeRange(start, end);
        }

        [[nodiscard]] DigitalEventTimeDomain getTimeDomain() const override {
            return _storage.getTimeDomain();
        }

        [[nodiscard]] ClockTicks getRelativeEvent(size_t idx) const override {
            return _storage.getRelativeEvent(idx);
        }

        [[nodiscard]] std::optional<size_t> findByRelativeTime(ClockTicks time) const override {
            return _storage.findByRelativeTime(time);
        }

        [[nodiscard]] std::pair<size_t, size_t> getRelativeTimeRange(ClockTicks start, ClockTicks end) const override {
            return _storage.getRelativeTimeRange(start, end);
        }

        [[nodiscard]] DigitalEventStorageType getStorageType() const override {
            return _storage.getStorageType();
        }

        [[nodiscard]] DigitalEventStorageCache tryGetCache() const override {
            if constexpr (requires { _storage.tryGetCache(); }) {
                return _storage.tryGetCache();
            } else {
                return DigitalEventStorageCache{};
            }
        }

        bool addEvent(TimeFrameIndex time, EntityId entity_id) override {
            if constexpr (requires { _storage.addEvent(time, entity_id); }) {
                return _storage.addEvent(time, entity_id);
            }
            throw std::runtime_error("addEvent() not supported for view/lazy storage");
        }

        bool removeEvent(TimeFrameIndex time) override {
            if constexpr (requires { _storage.removeEvent(time); }) {
                return _storage.removeEvent(time);
            }
            throw std::runtime_error("removeEvent() not supported for view/lazy storage");
        }

        bool removeByEntityId(EntityId id) override {
            if constexpr (requires { _storage.removeByEntityId(id); }) {
                return _storage.removeByEntityId(id);
            }
            throw std::runtime_error("removeByEntityId() not supported for view/lazy storage");
        }

        size_t removeByEntityIds(std::unordered_set<EntityId> const & ids) override {
            if constexpr (requires { _storage.removeByEntityIds(ids); }) {
                return _storage.removeByEntityIds(ids);
            }
            throw std::runtime_error("removeByEntityIds() not supported for view/lazy storage");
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

        void setEntityIds(std::vector<EntityId> ids) override {
            if constexpr (requires { _storage.setEntityIds(std::declval<std::vector<EntityId>>()); }) {
                _storage.setEntityIds(std::move(ids));
            } else {
                throw std::runtime_error("setEntityIds() not supported for view/lazy storage");
            }
        }
    };

    std::shared_ptr<StorageConcept> _impl;
};

#endif// DIGITAL_EVENT_STORAGE_HPP
