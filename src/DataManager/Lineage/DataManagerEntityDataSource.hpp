/**
 * @file DataManagerEntityDataSource.hpp
 * @brief DataManager-backed IEntityDataSource with O(log N) temporal point/range entity lookups
 * @ingroup DataManager
 */
#ifndef NEURALYZER_DATAMANAGER_ENTITY_DATA_SOURCE_HPP
#define NEURALYZER_DATAMANAGER_ENTITY_DATA_SOURCE_HPP

#include "Entity/Lineage/LineageResolver.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

class DataManager;

namespace Neuralyzer::Lineage {

/**
 * @brief Implements IEntityDataSource using DataManager for data access
 *
 * This adapter bridges the abstract Entity lineage system to the
 * concrete DataManager storage. It contains all the type-specific
 * dispatch logic needed to extract EntityIds from various data types
 * (LineData, MaskData, PointData, DigitalEventSeries, DigitalIntervalSeries)
 * using O(log N) binary search over sorted time series and O(log N + k)
 * prefix-max-end narrowing for overlapping interval series.
 *
 * @note This class does not own the DataManager pointer. The caller
 *       must ensure the DataManager outlives this object.
 */
class DataManagerEntityDataSource
    : public Neuralyzer::Entity::Lineage::IEntityDataSource {
public:
    /**
     * @brief Construct a data source adapter for a DataManager
     *
     * @param dm Pointer to the DataManager (caller owns, must outlive this object; nullptr yields empty results)
     * @note Non-const because DataManager::getData() is not const-qualified
     */
    explicit DataManagerEntityDataSource(DataManager * dm);

    /**
     * @brief Default destructor
     */
    ~DataManagerEntityDataSource() override = default;

    // Non-copyable, non-movable (due to raw pointer and internal mutex)
    DataManagerEntityDataSource(DataManagerEntityDataSource const &) = delete;
    DataManagerEntityDataSource & operator=(DataManagerEntityDataSource const &) = delete;
    DataManagerEntityDataSource(DataManagerEntityDataSource &&) = delete;
    DataManagerEntityDataSource & operator=(DataManagerEntityDataSource &&) = delete;

    /**
     * @brief Get EntityIds from a container at a specific time and local index
     *
     * @param data_key Container identifier
     * @param time Time frame index in @p data_key's coordinate space
     * @param local_index 0-based ordinal index within @p time
     * @return Single-element vector containing the matching EntityId, or empty if out of range / not found
     */
    [[nodiscard]] std::vector<EntityId> getEntityIds(
            std::string const & data_key,
            TimeFrameIndex time,
            std::size_t local_index) const override;

    /**
     * @brief Get ALL EntityIds from a container at a specific time
     *
     * @param data_key Container identifier
     * @param time Time frame index in @p data_key's coordinate space
     * @return All EntityIds at (or covering, for intervals) @p time in storage order
     */
    [[nodiscard]] std::vector<EntityId> getAllEntityIdsAtTime(
            std::string const & data_key,
            TimeFrameIndex time) const override;

    /**
     * @brief Get all EntityIds in a container across all times
     *
     * @param data_key Container identifier
     * @return Set of all EntityIds in the container
     */
    [[nodiscard]] std::unordered_set<EntityId> getAllEntityIds(
            std::string const & data_key) const override;

    /**
     * @brief Get the count of elements at (or covering) a specific time
     *
     * @param data_key Container identifier
     * @param time Time frame index in @p data_key's coordinate space
     * @return Number of elements at @p time
     */
    [[nodiscard]] std::size_t getElementCount(
            std::string const & data_key,
            TimeFrameIndex time) const override;

private:
    DataManager * _dm;
};

}// namespace Neuralyzer::Lineage

#endif// NEURALYZER_DATAMANAGER_ENTITY_DATA_SOURCE_HPP
