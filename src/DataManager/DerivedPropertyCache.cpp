/**
 * @file DerivedPropertyCache.cpp
 * @brief Non-template lifecycle and eviction methods for `DerivedPropertyCache`.
 */
#include "DerivedPropertyCache.hpp"

namespace Neuralyzer {

DerivedPropertyCache::DerivedPropertyCache(std::size_t max_entries_per_bucket) noexcept
    : _max_entries_per_bucket(max_entries_per_bucket) {}

DerivedPropertyCache::~DerivedPropertyCache() = default;

void DerivedPropertyCache::evictContainer(EntityId container_id) {
    if (!container_id.isValid()) {
        return;
    }
    std::unique_lock const write_lock(_mutex);
    for (auto & [_, bucket]: _buckets) {
        if (bucket) {
            bucket->evictContainer(container_id);
        }
    }
}

void DerivedPropertyCache::clear() {
    std::unique_lock const write_lock(_mutex);
    for (auto & [_, bucket]: _buckets) {
        if (bucket) {
            bucket->clear();
        }
    }
}

std::size_t DerivedPropertyCache::entryCount() const {
    std::shared_lock const read_lock(_mutex);
    std::size_t total = 0U;
    for (auto const & [_, bucket]: _buckets) {
        if (bucket) {
            total += bucket->size();
        }
    }
    return total;
}

}// namespace Neuralyzer
