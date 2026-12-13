/**
 * @file ViewDigitalEventStorage.hpp
 * @brief View-based digital event storage backend.
 */

#ifndef VIEW_DIGITAL_EVENT_STORAGE_HPP
#define VIEW_DIGITAL_EVENT_STORAGE_HPP

#include "DigitalEventStorageBase.hpp"
#include "DigitalEventStorageCache.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class OwningDigitalEventStorage;

// =============================================================================
// View Storage (References Source via Contiguous Range or Sparse Indices)
// =============================================================================

/**
 * @brief View-based digital event storage that references another storage.
 *
 * Holds a shared_ptr to a source OwningDigitalEventStorage. For contiguous
 * slices (e.g. filterByTimeRange(), setAllIndices(), setContiguousRange()),
 * stores only `[start, end)` bounds into the source with O(1) memory and zero
 * index-vector or entity-map allocations. For arbitrary subsets (e.g.
 * filterByEntityIds(), setIndices()), stores an explicit index vector.
 */
class ViewDigitalEventStorage : public DigitalEventStorageBase<ViewDigitalEventStorage> {
public:
    /**
     * @brief Construct a view referencing source storage.
     *
     * @param source Shared pointer to source storage.
     */
    explicit ViewDigitalEventStorage(std::shared_ptr<OwningDigitalEventStorage const> source);

    /**
     * @brief Set the indices this view includes (sparse mode).
     */
    void setIndices(std::vector<size_t> indices);

    /**
     * @brief Set a half-open contiguous range [start_index, end_index) into source (O(1) memory).
     *
     * @pre start_index <= end_index && end_index <= source()->size()
     */
    void setContiguousRange(size_t start_index, size_t end_index);

    /**
     * @brief Create view of all events (O(1) contiguous range).
     */
    void setAllIndices();

    /**
     * @brief Filter by time range [start, end] inclusive (O(log n) time, O(1) memory).
     */
    void filterByTimeRange(TimeFrameIndex start, TimeFrameIndex end);

    /**
     * @brief Filter by EntityId set.
     */
    void filterByEntityIds(std::unordered_set<EntityId> const & ids);

    /**
     * @brief Get the source storage.
     */
    [[nodiscard]] std::shared_ptr<OwningDigitalEventStorage const> source() const;

    /**
     * @brief Whether this view uses O(1) contiguous range bounds instead of an explicit index vector.
     */
    [[nodiscard]] bool isContiguousRange() const noexcept { return _is_contiguous_range; }

    /**
     * @brief Start index in source (meaningful when isContiguousRange() is true).
     */
    [[nodiscard]] size_t rangeStart() const noexcept { return _range_start; }

    /**
     * @brief Exclusive end index in source (meaningful when isContiguousRange() is true).
     */
    [[nodiscard]] size_t rangeEnd() const noexcept { return _range_end; }

    /**
     * @brief Get the indices vector (lazily materialized if in contiguous range mode).
     */
    [[nodiscard]] std::vector<size_t> const & indices() const;

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const {
        return _is_contiguous_range ? (_range_end - _range_start) : _indices.size();
    }

    [[nodiscard]] TimeFrameIndex getEventImpl(size_t idx) const;

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const;

    [[nodiscard]] std::optional<size_t> findByTimeImpl(TimeFrameIndex time) const;

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const;

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex start, TimeFrameIndex end) const;

    [[nodiscard]] DigitalEventTimeDomain getTimeDomainImpl() const {
        return DigitalEventTimeDomain::TimeFrameIndex;
    }

    [[nodiscard]] DigitalEventStorageType getStorageTypeImpl() const {
        return DigitalEventStorageType::View;
    }

    /**
     * @brief Return cache if view is contiguous.
     */
    [[nodiscard]] DigitalEventStorageCache tryGetCacheImpl() const;

private:
    void _ensureLocalIndices() const;

    std::shared_ptr<OwningDigitalEventStorage const> _source;
    mutable std::vector<size_t> _indices;
    mutable bool _indices_materialized{true};///< False while in contiguous mode until indices() is called
    mutable std::unordered_map<EntityId, size_t> _local_entity_id_to_index;
    mutable bool _local_indices_dirty{true};///< Lazy hash map construction (sparse mode only)
    bool _is_contiguous_range{false};       ///< True when represented by [_range_start, _range_end)
    size_t _range_start{0};
    size_t _range_end{0};
};

#endif// VIEW_DIGITAL_EVENT_STORAGE_HPP
