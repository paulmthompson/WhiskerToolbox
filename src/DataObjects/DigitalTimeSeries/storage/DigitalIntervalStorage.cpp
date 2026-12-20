/**
 * @file DigitalIntervalStorage.cpp
 * @brief Implementation helpers for digital interval storage wrapper and backends.
 */

#include "DigitalIntervalStorage.hpp"

#include "OwningDigitalIntervalStorage.hpp"
#include "ViewDigitalIntervalStorage.hpp"

#include <cassert>

DigitalIntervalStorageWrapper::DigitalIntervalStorageWrapper()
    : _impl(std::make_shared<StorageModel<OwningDigitalIntervalStorage>>(
              OwningDigitalIntervalStorage{})) {}

void DigitalIntervalStorageWrapper::_detachOwningIfShared() {
    if (_impl.use_count() <= 1) {
        return;
    }
    if (auto const * model = dynamic_cast<StorageModel<OwningDigitalIntervalStorage> const *>(_impl.get())) {
        _impl = std::make_shared<StorageModel<OwningDigitalIntervalStorage>>(model->_storage);
        assert(_impl.use_count() == 1 &&
               "DigitalIntervalStorageWrapper: CoW detach failed to yield exclusive ownership");
    }
}

bool DigitalIntervalStorageWrapper::addInterval(TimeFrameInterval const & interval, EntityId entity_id) {
    if (auto const * owning = tryGetOwning()) {
        if (owning->findByInterval(interval).has_value()) {
            return false;// Exact duplicate is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->addInterval(interval, entity_id);
}

bool DigitalIntervalStorageWrapper::removeInterval(TimeFrameInterval const & interval) {
    if (auto const * owning = tryGetOwning()) {
        if (!owning->findByInterval(interval).has_value()) {
            return false;// Missing interval is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->removeInterval(interval);
}

bool DigitalIntervalStorageWrapper::removeByEntityId(EntityId id) {
    if (auto const * owning = tryGetOwning()) {
        if (!owning->findByEntityId(id).has_value()) {
            return false;// Missing EntityId is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->removeByEntityId(id);
}

size_t DigitalIntervalStorageWrapper::removeByEntityIds(std::unordered_set<EntityId> const & ids) {
    if (auto const * owning = tryGetOwning()) {
        if (ids.empty() || owning->empty()) {
            return 0;
        }
        bool any_match = false;
        for (EntityId const eid: owning->entityIdsSpan()) {
            if (eid.isValid() && ids.contains(eid)) {
                any_match = true;
                break;
            }
        }
        if (!any_match) {
            return 0;// Zero matches is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->removeByEntityIds(ids);
}

void DigitalIntervalStorageWrapper::reserve(size_t capacity) {
    if (auto const * owning = tryGetOwning()) {
        if (owning->intervals().capacity() >= capacity) {
            return;// Already has sufficient capacity; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    _impl->reserve(capacity);
}

void DigitalIntervalStorageWrapper::clear() {
    if (auto const * owning = tryGetOwning()) {
        if (owning->empty()) {
            return;// Already empty; avoid spurious CoW clone
        }
        if (_impl.use_count() > 1) {
            // O(1) CoW clear: replace shared storage with fresh empty owning storage (0 clones!)
            OwningDigitalIntervalStorage fresh;
            fresh.setAssumeDisjointIntervals(owning->assumeDisjointIntervals());
            _impl = std::make_shared<StorageModel<OwningDigitalIntervalStorage>>(std::move(fresh));
            assert(_impl.use_count() == 1 &&
                   "DigitalIntervalStorageWrapper: O(1) CoW clear must yield exclusive ownership");
            return;
        }
    }
    _impl->clear();
}

void DigitalIntervalStorageWrapper::setEntityIds(std::vector<EntityId> ids) {
    _detachOwningIfShared();
    _impl->setEntityIds(std::move(ids));
}

OwningDigitalIntervalStorage * DigitalIntervalStorageWrapper::tryGetMutableOwning() {
    _detachOwningIfShared();
    auto * model = dynamic_cast<StorageModel<OwningDigitalIntervalStorage> *>(_impl.get());
    return model ? &model->_storage : nullptr;
}

OwningDigitalIntervalStorage const * DigitalIntervalStorageWrapper::tryGetOwning() const {
    return tryGet<OwningDigitalIntervalStorage>();
}

std::shared_ptr<OwningDigitalIntervalStorage const> DigitalIntervalStorageWrapper::getSharedOwningStorage() const {
    // Check if we have view storage - return its existing source
    if (auto const * view_model = dynamic_cast<StorageModel<ViewDigitalIntervalStorage> const *>(_impl.get())) {
        return view_model->_storage.source();
    }

    // Check if we have owning storage - use aliasing constructor for zero-copy sharing
    if (auto owning_model = std::dynamic_pointer_cast<StorageModel<OwningDigitalIntervalStorage> const>(_impl)) {
        // Aliasing constructor: shares ownership with _impl but points to the inner storage
        return std::shared_ptr<OwningDigitalIntervalStorage const>(owning_model, &owning_model->_storage);
    }

    // Lazy storage - no shared owning storage available
    return nullptr;
}