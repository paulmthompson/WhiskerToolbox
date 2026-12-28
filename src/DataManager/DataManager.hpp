/**
 * @file DataManager.hpp
 * @brief `EntityId`-primary materialized payload and `TimeFrame` clock store (`IPayloadProvider`)
 *        with explicit three-mode container writes coordinated against `EntityRegistry`
 *
 * Hosts materialized `DataObject` containers and `TimeFrame` clocks indexed directly by session
 * `EntityId`, delegating logical key aliasing, element ownership, and `OpNode` provenance graphs
 * to `EntityRegistry` and entity grouping to `EntityGroupManager`.
 *
 * @note Owns live in-memory payload residency and table/observer coordination; identity minting,
 *       provenance DAG storage, and group partitions reside in `EntityRegistry` and `EntityGroupManager`.
 */
#ifndef DATAMANAGER_HPP
#define DATAMANAGER_HPP

#include "DataManagerTypes.hpp"
#include "IPayloadProvider.hpp"

#include "Commands/MutationGuard.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

class EntityRegistry;
class EntityGroupManager;
class TableRegistry;
struct TableEvent;
class TimeFrame;

namespace Neuralyzer {
class DerivedPropertyCache;
}// namespace Neuralyzer

/**
 * @brief Inclusive internal storage `TimeFrameIndex` bounds of a hosted container paired with its bound `TimeFrame`.
 */
struct StorageTimeBounds {
    TimeFrameInterval index_bounds;         ///< Inclusive `[min, max]` internal storage `TimeFrameIndex` offsets
    std::shared_ptr<TimeFrame> time_frame{};///< Bound `TimeFrame` (`nullptr` if unbound; `0` frames if unpopulated stub)
};

/**
 * @brief Explicit container write modes for `DataManager` (Decision 4).
 */
enum class ContainerWriteMode : std::uint8_t {
    NewContainer = 0,       ///< Mode 1: Require unbound/new key; mint fresh ContainerEntity(v=1)
    InPlaceRevision = 1,    ///< Mode 2: Preserve existing ContainerEntity(v -> v+1) & carry forward surviving element EntityIds
    WholesaleReplacement = 2///< Mode 3: Tombstone any prior ContainerEntity/elements at key; mint fresh ContainerEntity(v=1)
};

/**
 * @brief Options controlling `DataManager::writeData()` and `DataManager::reviseDataInPlace()`.
 *
 * @see ContainerOrigin
 * @see DataManager::writeData
 * @see DataManager::reviseDataInPlace
 */
struct ContainerWriteOptions {
    ContainerWriteMode mode{ContainerWriteMode::WholesaleReplacement};
    ContainerOrigin origin{ContainerOrigin::ManualInMemory};
    /// Optional strictly-increasing surviving source element indices (`[0, N_old)`) for filtered in-place revisions.
    std::span<std::size_t const> surviving_source_indices{};
    /// When false, `InPlaceRevision` refuses to overwrite a `ContainerOrigin::ManualInMemory` container that has no upstream recipe.
    bool allow_destructive_manual_overwrite{false};
};

/**
 * @brief Status code returned by `DataManager::writeData()` and `DataManager::reviseDataInPlace()`.
 */
enum class ContainerWriteStatus : std::uint8_t {
    Success = 0,
    InvalidInput = 1,
    ClockNotFound = 2,
    DuplicateObjectPointer = 3,
    KeyAlreadyExists = 4,    ///< `NewContainer` requested on an already-populated key
    TargetNotFound = 5,      ///< `InPlaceRevision` requested on a missing key / container_id
    DataTypeMismatch = 6,    ///< `InPlaceRevision` requested with incompatible DM_DataType
    ProtectedManualOrigin = 7///< `InPlaceRevision` refused to overwrite unbacked `ContainerOrigin::ManualInMemory`
};

/**
 * @brief Result returned by `DataManager::writeData()` and `DataManager::reviseDataInPlace()`.
 */
struct ContainerWriteResult {
    ContainerWriteStatus status{ContainerWriteStatus::InvalidInput};
    EntityId container_id{0};
    std::uint32_t version{0};

    [[nodiscard]] constexpr bool ok() const noexcept {
        return status == ContainerWriteStatus::Success;
    }
};

/**
 * @brief Materialized `DataObject` payload and `TimeFrame` clock store implementing `IPayloadProvider`.
 *
 * `EntityRegistry` is the single source of truth for container/clock identity, naming, `ContainerOrigin`,
 * and key history; `DataManager` owns live resident `std::shared_ptr` payloads (`_data_by_id`) and
 * clocks (`_times_by_id`), binds `TimeFrame` pointers onto hosted containers, coordinates container
 * writes, and notifies workspace observers.
 */
class DataManager : public IPayloadProvider {
public:
    DataManager();
    ~DataManager() override;

    void reset();

    // ======= TimeFrame Clock Residency & Binding =======

    bool setTime(TimeKey const & key,
                 std::shared_ptr<TimeFrame> timeframe,
                 bool overwrite = false,
                 ContainerOrigin origin = ContainerOrigin::ManualInMemory);

    [[nodiscard]] std::shared_ptr<TimeFrame> getTime() const;
    [[nodiscard]] std::shared_ptr<TimeFrame> getTime(TimeKey const & key) const;
    [[nodiscard]] std::shared_ptr<TimeFrame> getTime(EntityId clock_id) const;

    [[nodiscard]] bool hasTime(EntityId clock_id) const noexcept;
    [[nodiscard]] bool hasTime(TimeKey const & key) const;
    [[nodiscard]] EntityId resolveTimeKey(TimeKey const & key) const;

    bool removeTime(EntityId clock_id);
    bool removeTime(TimeKey const & key);

    bool setTimeKey(EntityId container_id, EntityId clock_id);
    bool setTimeKey(std::string const & data_key, TimeKey const & time_key);

    [[nodiscard]] EntityId getClockId(EntityId container_id) const;
    [[nodiscard]] TimeKey getTimeKey(EntityId container_id) const;
    [[nodiscard]] TimeKey getTimeKey(std::string const & data_key) const;

    [[nodiscard]] std::vector<EntityId> getTimeFrameIds() const;
    [[nodiscard]] std::vector<TimeKey> getTimeFrameKeys();

    // ======= Materialized DataObject Residency & IPayloadProvider =======

    [[nodiscard]] bool hasData(EntityId container_id) const noexcept;
    [[nodiscard]] bool hasData(std::string_view key) const;
    [[nodiscard]] EntityId resolveDataKey(std::string_view key) const;

    [[nodiscard]] std::vector<EntityId> getAllContainerIds() const;
    [[nodiscard]] std::vector<std::string> getAllKeys() const;

    template<typename T>
    [[nodiscard]] std::vector<EntityId> getContainerIds() const {
        std::vector<EntityId> ids;
        for (EntityId const cid: getAllContainerIds()) {
            if (auto const it = _data_by_id.find(cid);
                it != _data_by_id.end() &&
                std::holds_alternative<std::shared_ptr<T>>(it->second)) {
                ids.push_back(cid);
            }
        }
        return ids;
    }

    template<typename T>
    [[nodiscard]] std::vector<std::string> getKeys() const {
        std::vector<std::string> keys;
        for (EntityId const cid: getContainerIds<T>()) {
            std::string name = _containerKeyName(cid);
            if (!name.empty()) {
                keys.push_back(std::move(name));
            }
        }
        return keys;
    }

    [[nodiscard]] std::optional<DataTypeVariant> getDataVariant(EntityId container_id) const;
    [[nodiscard]] std::optional<DataTypeVariant> getDataVariant(std::string const & key) const;

    [[nodiscard]] std::optional<DataTypeVariant> getPayload(VersionedEntityId id) const override;
    [[nodiscard]] std::shared_ptr<TimeFrame> getClock(EntityId clock_id) const override;
    [[nodiscard]] EntityRegistry const * entityRegistry() const noexcept override {
        return _entity_registry.get();
    }
    [[nodiscard]] EntityRegistry * mutableEntityRegistry() const noexcept override {
        return _entity_registry.get();
    }
    using IPayloadProvider::getClock;

    template<typename T>
    [[nodiscard]] std::shared_ptr<T> getData(EntityId container_id) const {
        if (auto const it = _data_by_id.find(container_id);
            it != _data_by_id.end() &&
            std::holds_alternative<std::shared_ptr<T>>(it->second)) {
            return std::get<std::shared_ptr<T>>(it->second);
        }
        return nullptr;
    }

    template<typename T>
    std::shared_ptr<T> getData(std::string const & key) {
        return getData<T>(resolveDataKey(key));
    }

    [[nodiscard]] DM_DataType getType(EntityId container_id) const;
    [[nodiscard]] DM_DataType getType(std::string const & key) const;

    /**
     * @brief Query the inclusive storage `TimeFrameIndex` bounds and bound `TimeFrame` of a hosted container.
     *
     * @return `StorageTimeBounds` when @p container_id (or @p key) resolves to a non-empty,
     *         frame-indexed container; `std::nullopt` when missing, empty, backed by trial-relative
     *         event storage, or using `RowType::Ordinal` / `RowType::EntityId` tensor rows.
     */
    [[nodiscard]] std::optional<StorageTimeBounds> getStorageTimeBounds(EntityId container_id) const;
    [[nodiscard]] std::optional<StorageTimeBounds> getStorageTimeBounds(std::string_view key) const;

    // ======= Container Writes (Modes 1–3) & Deletion =======

    ContainerWriteResult writeData(
            std::string const & key,
            DataTypeVariant data,
            TimeKey const & time_key,
            ContainerWriteOptions const & options);

    ContainerWriteResult reviseDataInPlace(
            EntityId container_id,
            DataTypeVariant revised_data,
            ContainerWriteOptions const & options = ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision});

    template<typename T>
    void setData(std::string const & key, TimeKey const & time_key) {
        setData(key, std::make_shared<T>(), time_key);
    }

    void setData(std::string const & key, DataTypeVariant data, TimeKey const & time_key);

    template<typename T>
    void setData(std::string const & key, std::shared_ptr<T> data, TimeKey const & time_key) {
        setData(key, DataTypeVariant{std::move(data)}, time_key);
    }

    bool deleteData(EntityId container_id);
    bool deleteData(std::string const & key);

    // ======= Observers =======

    using ObserverCallback = std::function<void()>;

    [[nodiscard]] int addCallbackToData(EntityId container_id, ObserverCallback callback);
    [[nodiscard]] int addCallbackToData(std::string const & key, ObserverCallback callback);

    bool removeCallbackFromData(EntityId container_id, int callback_id);
    bool removeCallbackFromData(std::string const & key, int callback_id);

    int addObserver(ObserverCallback callback, std::string name = "Anonymous");
    void removeObserver(int callback_id);

    // ======= Session Sub-Registries & Legacy Bridges =======

    [[nodiscard]] EntityRegistry * getEntityRegistry() const { return _entity_registry.get(); }
    [[nodiscard]] std::shared_ptr<EntityRegistry> const & getEntityRegistryShared() const noexcept {
        return _entity_registry;
    }

    [[nodiscard]] EntityGroupManager * getEntityGroupManager() const {
        return _entity_group_manager.get();
    }

    TableRegistry * getTableRegistry();
    TableRegistry const * getTableRegistry() const;

    /**
     * @brief Access the session-scoped derived-property cache owned by this `DataManager`.
     *
     * Entries are invalidated lazily on container/clock `edit_version` mismatch and eagerly
     * evicted when containers or clocks are deleted, replaced, or rebound.
     */
    [[nodiscard]] Neuralyzer::DerivedPropertyCache & propertyCache() noexcept;
    [[nodiscard]] Neuralyzer::DerivedPropertyCache const & propertyCache() const noexcept;

    using TableObserver = std::function<void(TableEvent const &)>;
    [[nodiscard]] int addTableObserver(TableObserver callback);
    bool removeTableObserver(int callback_id);
    void notifyTableObservers(TableEvent const & ev);

    void setOutputPath(std::string const & output_path) { _output_path = output_path; }
    [[nodiscard]] std::string const & getOutputPath() const { return _output_path; }

private:
    // Declared FIRST so _entity_registry outlives _times_by_id and _data_by_id during destruction.
    std::shared_ptr<EntityRegistry> _entity_registry;
    int _entity_catalog_observer_id{-1};

    std::unordered_map<EntityId, std::shared_ptr<TimeFrame>> _times_by_id;
    ObserverData _manager_observers = ObserverData("DataManager");
    std::unordered_map<EntityId, DataTypeVariant> _data_by_id;

    std::string _output_path;

    void _notifyObservers();
    void _createDefaultSessionEntities();
    void _retireContainerInRegistry(DataTypeVariant const & variant);
    [[nodiscard]] std::string _containerKeyName(EntityId container_id) const;
    [[nodiscard]] ContainerWriteResult _reviseHostedContainerInPlace(
            EntityId container_id,
            DataTypeVariant revised_data,
            EntityId override_clock_id,
            ContainerWriteOptions const & options);

    std::unique_ptr<TableRegistry> _table_registry;
    std::unordered_map<int, TableObserver> _table_observers;
    int _next_table_observer_id{1};

    std::unique_ptr<EntityGroupManager> _entity_group_manager;
    std::unique_ptr<Neuralyzer::DerivedPropertyCache> _property_cache;
};

extern template std::shared_ptr<AnalogTimeSeries> DataManager::getData<AnalogTimeSeries>(std::string const & key);
extern template void DataManager::setData<AnalogTimeSeries>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<AnalogTimeSeries>(std::string const & key, std::shared_ptr<AnalogTimeSeries> data, TimeKey const & time_key);

extern template std::shared_ptr<DigitalEventSeries> DataManager::getData<DigitalEventSeries>(std::string const & key);
extern template void DataManager::setData<DigitalEventSeries>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<DigitalEventSeries>(std::string const & key, std::shared_ptr<DigitalEventSeries> data, TimeKey const & time_key);

extern template std::shared_ptr<DigitalIntervalSeries> DataManager::getData<DigitalIntervalSeries>(std::string const & key);
extern template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, std::shared_ptr<DigitalIntervalSeries> data, TimeKey const & time_key);

extern template std::shared_ptr<LineData> DataManager::getData<LineData>(std::string const & key);
extern template void DataManager::setData<LineData>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<LineData>(std::string const & key, std::shared_ptr<LineData> data, TimeKey const & time_key);

extern template std::shared_ptr<MaskData> DataManager::getData<MaskData>(std::string const & key);
extern template void DataManager::setData<MaskData>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<MaskData>(std::string const & key, std::shared_ptr<MaskData> data, TimeKey const & time_key);

extern template std::shared_ptr<MediaData> DataManager::getData<MediaData>(std::string const & key);

extern template std::shared_ptr<PointData> DataManager::getData<PointData>(std::string const & key);
extern template void DataManager::setData<PointData>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<PointData>(std::string const & key, std::shared_ptr<PointData> data, TimeKey const & time_key);

extern template std::shared_ptr<TensorData> DataManager::getData<TensorData>(std::string const & key);
extern template void DataManager::setData<TensorData>(std::string const & key, TimeKey const & time_key);
extern template void DataManager::setData<TensorData>(std::string const & key, std::shared_ptr<TensorData> data, TimeKey const & time_key);

#endif// DATAMANAGER_HPP
