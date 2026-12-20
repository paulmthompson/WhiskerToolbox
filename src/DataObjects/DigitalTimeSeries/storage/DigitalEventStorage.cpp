/**
 * @file DigitalEventStorage.cpp
 * @brief Implementation helpers for digital event storage wrapper and backends.
 */

#include "DigitalEventStorage.hpp"

#include "OwningDigitalEventStorage.hpp"
#include "ViewDigitalEventStorage.hpp"

#include <cassert>

DigitalEventStorageWrapper::DigitalEventStorageWrapper()
    : _impl(std::make_shared<StorageModel<OwningDigitalEventStorage>>(OwningDigitalEventStorage{})) {}

void DigitalEventStorageWrapper::_detachOwningIfShared() {
    if (_impl.use_count() <= 1) {
        return;
    }
    if (auto const * model = dynamic_cast<StorageModel<OwningDigitalEventStorage> const *>(_impl.get())) {
        _impl = std::make_shared<StorageModel<OwningDigitalEventStorage>>(model->_storage);
        assert(_impl.use_count() == 1 &&
               "DigitalEventStorageWrapper: CoW detach failed to yield exclusive ownership");
    }
}

bool DigitalEventStorageWrapper::addEvent(TimeFrameIndex time, EntityId entity_id) {
    if (auto const * owning = tryGetOwning()) {
        if (owning->findByTime(time).has_value()) {
            return false;// Duplicate is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->addEvent(time, entity_id);
}

bool DigitalEventStorageWrapper::removeEvent(TimeFrameIndex time) {
    if (auto const * owning = tryGetOwning()) {
        if (!owning->findByTime(time).has_value()) {
            return false;// Missing event is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->removeEvent(time);
}

bool DigitalEventStorageWrapper::removeByEntityId(EntityId id) {
    if (auto const * owning = tryGetOwning()) {
        if (!owning->findByEntityId(id).has_value()) {
            return false;// Missing EntityId is a no-op; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    return _impl->removeByEntityId(id);
}

size_t DigitalEventStorageWrapper::removeByEntityIds(std::unordered_set<EntityId> const & ids) {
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

void DigitalEventStorageWrapper::reserve(size_t capacity) {
    if (auto const * owning = tryGetOwning()) {
        if (owning->events().capacity() >= capacity) {
            return;// Already has sufficient capacity; avoid spurious CoW clone
        }
        _detachOwningIfShared();
    }
    _impl->reserve(capacity);
}

void DigitalEventStorageWrapper::clear() {
    if (auto const * owning = tryGetOwning()) {
        if (owning->empty()) {
            return;// Already empty; avoid spurious CoW clone
        }
        if (_impl.use_count() > 1) {
            // O(1) CoW clear: replace shared storage with fresh empty owning storage (0 clones!)
            _impl = std::make_shared<StorageModel<OwningDigitalEventStorage>>(OwningDigitalEventStorage{});
            assert(_impl.use_count() == 1 &&
                   "DigitalEventStorageWrapper: O(1) CoW clear must yield exclusive ownership");
            return;
        }
    }
    _impl->clear();
}

void DigitalEventStorageWrapper::setEntityIds(std::vector<EntityId> ids) {
    _detachOwningIfShared();
    _impl->setEntityIds(std::move(ids));
}

OwningDigitalEventStorage * DigitalEventStorageWrapper::tryGetMutableOwning() {
    _detachOwningIfShared();
    auto * model = dynamic_cast<StorageModel<OwningDigitalEventStorage> *>(_impl.get());
    return model ? &model->_storage : nullptr;
}

OwningDigitalEventStorage const * DigitalEventStorageWrapper::tryGetOwning() const {
    return tryGet<OwningDigitalEventStorage>();
}

std::shared_ptr<OwningDigitalEventStorage const> DigitalEventStorageWrapper::getSharedOwningStorage() const {
    if (auto const * view_model = dynamic_cast<StorageModel<ViewDigitalEventStorage> const *>(_impl.get())) {
        return view_model->_storage.source();
    }

    if (auto owning_model = std::dynamic_pointer_cast<StorageModel<OwningDigitalEventStorage> const>(_impl)) {
        return std::shared_ptr<OwningDigitalEventStorage const>(owning_model, &owning_model->_storage);
    }

    return nullptr;
}
