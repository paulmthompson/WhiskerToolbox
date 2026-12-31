#ifndef ROW_DESCRIPTOR_HPP
#define ROW_DESCRIPTOR_HPP

/**
 * @file RowDescriptor.hpp
 * @brief Describes the temporal meaning of a tensor's row axis
 *
 * A tensor's row axis (axis 0) can represent time-indexed samples
 * (via TimeIndexStorage), time intervals (e.g., trials), or plain ordinal
 * indices with no time semantics. RowDescriptor captures this as a
 * discriminated variant with factory constructors and type-specific accessors.
 *
 * @note Owns row-axis coordinate metadata (`Ordinal`, `TimeFrameIndex`, `Interval`, `EntityId`)
 *       and an optional `TimeFrame` pointer; numeric tensor element buffers belong to `TensorData`.
 */

#include "Entity/EntityId.hpp"           // EntityId
#include "TimeFrame/TimeFrameIndex.hpp"  // TimeFrameIndex
#include "TimeFrame/TimeIndexStorage.hpp"// TimeIndexStorage
#include "TimeFrame/interval_data.hpp"   // TimeFrameInterval

#include <array>      // std::array
#include <cstddef>    // size_t
#include <memory>     // std::shared_ptr
#include <optional>   // std::optional
#include <span>       // std::span
#include <string_view>// std::string_view
#include <variant>    // std::variant
#include <vector>     // std::vector

class TimeFrame;

/**
 * @brief Describes what the "row axis" (typically axis 0) of a tensor represents
 *
 * A tensor's rows can represent:
 * - **TimeFrameIndex**: Each row corresponds to a single time point (indexed via TimeIndexStorage)
 * - **Interval**: Each row corresponds to a time interval (e.g., a trial)
 * - **Ordinal**: Rows have no temporal meaning — plain 0..N-1 indexing
 * - **EntityId**: Each row holds a non-owning foreign-key EntityId (discrete element or ContainerEntity)
 */
enum class RowType {
    TimeFrameIndex,///< Each row is a single TimeFrameIndex
    Interval,      ///< Each row is a TimeFrameInterval
    Ordinal,       ///< Rows have no temporal meaning (plain 0..N-1)
    EntityId       ///< Each row references a non-owning foreign-key EntityId
};

/// Canonical list of all RowType values (for exhaustive iteration and string parsing).
inline constexpr std::array<RowType, 4> kAllRowTypes = {
        RowType::TimeFrameIndex,
        RowType::Interval,
        RowType::Ordinal,
        RowType::EntityId};

/**
 * @brief Canonical string name of a RowType (single -Werror=switch source of truth)
 */
[[nodiscard]] constexpr std::string_view rowTypeToString(RowType type) noexcept {
    switch (type) {
        case RowType::TimeFrameIndex:
            return "TimeFrameIndex";
        case RowType::Interval:
            return "Interval";
        case RowType::Ordinal:
            return "Ordinal";
        case RowType::EntityId:
            return "EntityId";
    }
    return "Unknown";
}

/**
 * @brief Parse a canonical RowType name back into RowType
 */
[[nodiscard]] constexpr std::optional<RowType> rowTypeFromString(std::string_view text) noexcept {
    for (RowType const type: kAllRowTypes) {
        if (rowTypeToString(type) == text) {
            return type;
        }
    }
    return std::nullopt;
}

/**
 * @brief Describes the row structure of a tensor
 *
 * This is a value-type that captures what the "rows" of a tensor mean.
 * It holds either ordinal row count, time index storage, or interval data.
 *
 * Consumers query `type()` and then access the appropriate data:
 * @code
 * switch (rows.type()) {
 *     case RowType::TimeFrameIndex:
 *         // Use rows.timeStorage() and rows.timeFrame()
 *         break;
 *     case RowType::Interval:
 *         // Use rows.intervals() and rows.timeFrame()
 *         break;
 *     case RowType::Ordinal:
 *         // Just use rows.count() for 0..N-1
 *         break;
 * }
 * @endcode
 */
class RowDescriptor {
public:
    /// Label type for a single row — used for display / export
    using RowLabel = std::variant<std::monostate, std::size_t, TimeFrameIndex, TimeFrameInterval, EntityId>;

    // ========== Factory methods ==========

    /**
     * @brief Create an ordinal row descriptor (no temporal meaning)
     * @param count Number of rows
     *
     * @note No preconditions — all `std::size_t` values are valid, including zero.
     *       Zero is used as a sentinel/empty-state (e.g., before data is loaded).
     *       Contrast with `setOrdinalCount()`, which rejects zero.
     */
    static RowDescriptor ordinal(std::size_t count);

    /**
     * @brief Create a time-indexed row descriptor
     * @param storage TimeIndexStorage mapping array positions to TimeFrameIndex values
     * @param time_frame The TimeFrame providing absolute time reference (may be nullptr;
     *        DataManager will assign the correct TimeFrame when the tensor is registered)
     *
     * @pre storage != nullptr (enforcement: exception)
     *
     * @throws std::invalid_argument if storage is null
     */
    static RowDescriptor fromTimeIndices(
            std::shared_ptr<TimeIndexStorage> storage,
            std::shared_ptr<TimeFrame> time_frame);

    /**
     * @brief Create an interval-based row descriptor
     * @param intervals Vector of TimeFrameInterval, one per row
     * @param time_frame The TimeFrame providing absolute time reference (may be nullptr;
     *        DataManager will assign the correct TimeFrame when the tensor is registered)
     */
    static RowDescriptor fromIntervals(
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame);

    /**
     * @brief Create an EntityId-based row descriptor sharing an immutable foreign-key vector
     *
     * Each row holds a non-owning foreign-key `EntityId` (e.g., discrete element entities
     * such as `LineEntity`/`EventEntity`/`MaskEntity` or `ContainerEntity` cohort members).
     * Deleting or overwriting a tensor with `RowType::EntityId` never tombstones or alters
     * the referenced entities.
     *
     * @param entity_ids Shared immutable vector of EntityIds, one per row
     * @param time_frame Optional TimeFrame metadata (may be nullptr, e.g., for ContainerEntity tables)
     *
     * @pre entity_ids != nullptr (enforcement: exception)
     * @throws std::invalid_argument if entity_ids is null
     */
    static RowDescriptor fromEntityIds(
            std::shared_ptr<std::vector<EntityId> const> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr);

    /**
     * @brief Create an EntityId-based row descriptor from an owned vector of foreign-key EntityIds
     * @param entity_ids Vector of EntityIds, one per row (moved into immutable shared storage)
     * @param time_frame Optional TimeFrame metadata (may be nullptr)
     */
    static RowDescriptor fromEntityIds(
            std::vector<EntityId> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr);

    // ========== Queries ==========

    /**
     * @brief Get the row type
     */
    [[nodiscard]] RowType type() const noexcept { return _type; }

    /**
     * @brief Number of rows
     */
    [[nodiscard]] std::size_t count() const noexcept;

    // ========== Type-specific access ==========

    /**
     * @brief Access the TimeIndexStorage (only valid for TimeFrameIndex rows)
     * @throws std::logic_error if type() != RowType::TimeFrameIndex
     */
    [[nodiscard]] TimeIndexStorage const & timeStorage() const;

    /**
     * @brief Access the shared TimeIndexStorage pointer
     * @throws std::logic_error if type() != RowType::TimeFrameIndex
     */
    [[nodiscard]] std::shared_ptr<TimeIndexStorage> timeStoragePtr() const;

    /**
     * @brief Access the intervals (only valid for Interval rows)
     * @throws std::logic_error if type() != RowType::Interval
     */
    [[nodiscard]] std::span<TimeFrameInterval const> intervals() const;

    /**
     * @brief Access the foreign-key EntityIds (only valid for EntityId rows)
     * @throws std::logic_error if type() != RowType::EntityId
     */
    [[nodiscard]] std::span<EntityId const> entityIds() const;

    /**
     * @brief Access the shared immutable EntityId vector (only valid for EntityId rows)
     *
     * Allows O(1) zero-copy propagation across row-preserving transforms (PCA, t-SNE, etc.).
     * @throws std::logic_error if type() != RowType::EntityId
     */
    [[nodiscard]] std::shared_ptr<std::vector<EntityId> const> const & entityIdsPtr() const;

    /**
     * @brief Access the TimeFrame (may be nullptr for Ordinal or untimed EntityId rows)
     */
    [[nodiscard]] std::shared_ptr<TimeFrame> timeFrame() const noexcept;

    /**
     * @brief Return the inclusive `[min, max]` storage `TimeFrameIndex` bounds across rows,
     *        or `std::nullopt` when empty or when `type()` is `RowType::Ordinal` or `RowType::EntityId`.
     */
    [[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const;

    /**
     * @brief Construct a row-subset RowDescriptor keeping only @p valid_indices in order
     *
     * If @p valid_indices is the identity sequence `[0, 1, ..., count() - 1]`, returns
     * `*this` directly (sharing `_time_storage` and `_entity_ids` in O(1) zero-copy).
     *
     * @param valid_indices 0-based row indices to retain
     * @throws std::out_of_range if any index >= count()
     */
    [[nodiscard]] RowDescriptor filterRows(std::span<std::size_t const> valid_indices) const;

    // ========== Row-level labeling ==========

    /**
     * @brief Get a label for a specific row
     *
     * Returns:
     * - `std::size_t` for Ordinal rows (the row index)
     * - `TimeFrameIndex` for TimeFrameIndex rows
     * - `TimeFrameInterval` for Interval rows
     *
     * @param row Row index (0-based)
     * @throws std::out_of_range if row >= count()
     */
    [[nodiscard]] RowLabel labelAt(std::size_t row) const;

    // ========== Mutation ==========

    /**
     * @brief Set the ordinal row count
     *
     * Only valid for Ordinal rows.
     *
     * @param new_count The new row count (must be > 0)
     * @throws std::logic_error if type() != RowType::Ordinal
     * @throws std::invalid_argument if new_count == 0
     */
    void setOrdinalCount(std::size_t new_count);

    /**
     * @brief Append an interval to the end
     *
     * Only valid for Interval rows.
     *
     * @param interval The interval for the new row
     * @throws std::logic_error if type() != RowType::Interval
     */
    void appendInterval(TimeFrameInterval interval);

    /**
     * @brief Insert an interval at a specific position
     *
     * Only valid for Interval rows. Existing intervals at and after
     * the insertion point are shifted.
     *
     * @param index Position to insert before (0-based; count() inserts at end)
     * @param interval The interval for the new row
     * @throws std::logic_error if type() != RowType::Interval
     * @throws std::out_of_range if index > count()
     */
    void insertInterval(std::size_t index, TimeFrameInterval interval);

    /**
     * @brief Append a foreign-key EntityId to the end (Copy-on-Write)
     *
     * Only valid for EntityId rows. Clones into a fresh immutable shared vector so
     * any existing TensorData sharing `entityIdsPtr()` remains an untouched snapshot.
     *
     * @param entity_id Foreign-key EntityId for the new row
     * @throws std::logic_error if type() != RowType::EntityId
     */
    void appendEntityId(EntityId entity_id);

    /**
     * @brief Insert a foreign-key EntityId at a specific position (Copy-on-Write)
     *
     * Only valid for EntityId rows. Clones into a fresh immutable shared vector so
     * any existing TensorData sharing `entityIdsPtr()` remains an untouched snapshot.
     *
     * @param index Position to insert before (0-based; count() inserts at end)
     * @param entity_id Foreign-key EntityId for the new row
     * @throws std::logic_error if type() != RowType::EntityId
     * @throws std::out_of_range if index > count()
     */
    void insertEntityId(std::size_t index, EntityId entity_id);

    /**
     * @brief Update the row-axis TimeFrame reference for non-ordinal descriptors
     *
     * Replaces the stored `TimeFrame` pointer without altering row indices, intervals,
     * or entity IDs. Has no effect when `type() == RowType::Ordinal`.
     *
     * @param time_frame Replacement TimeFrame reference (may be nullptr)
     */
    void setTimeFrame(std::shared_ptr<TimeFrame> time_frame) noexcept;

    // ========== Comparison ==========

    bool operator==(RowDescriptor const & other) const;
    bool operator!=(RowDescriptor const & other) const { return !(*this == other); }

private:
    RowDescriptor() = default;

    RowType _type{RowType::Ordinal};
    std::size_t _ordinal_count{0};                           ///< For Ordinal rows
    std::shared_ptr<TimeIndexStorage> _time_storage;         ///< For TimeFrameIndex rows
    std::vector<TimeFrameInterval> _intervals;               ///< For Interval rows
    std::shared_ptr<std::vector<EntityId> const> _entity_ids;///< For EntityId rows (non-owning foreign keys)
    std::shared_ptr<TimeFrame> _time_frame;                  ///< Shared time reference
};

#endif// ROW_DESCRIPTOR_HPP
