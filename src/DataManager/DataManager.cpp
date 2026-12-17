#include "DataManager.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/MediaDataFactory.hpp"
#include "Points/Point_Data.hpp"
//#include "Tensors/Tensor_Data.hpp"
#include "Tensors/TensorData.hpp"

// Media includes - now from separate MediaData library
#include "Media/Media_Data.hpp"

// Data type IO includes
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"// For load_multiple_PointData_from_dlc
// Tensor numpy loading now handled through the IO registry (DataManagerNumpy library)
#include "utils/JsonDataLoadExpansion.hpp"
#include "utils/TableView/TableRegistry.hpp"

#include "TimeFrame/TimeFrame.hpp"

#include "nlohmann/json.hpp"
#include <algorithm>
#include <numeric>
#include <rfl.hpp>

#include "CoreUtilities/string_manip.hpp"
#include "transforms/TransformPipeline.hpp"
#include "transforms/TransformRegistry.hpp"
#include "utils/DerivedTimeFrame.hpp"

#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"

#include "Entity/Lineage/LineageRegistry.hpp"
#include "Lineage/LineageRecorder.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <optional>
#include <regex>
#include <unordered_set>
#include <utility>

#include <spdlog/spdlog.h>

using namespace nlohmann;

namespace {

JsonPythonEnvironmentConfigurator & jsonPythonEnvironmentConfigurator() {
    static JsonPythonEnvironmentConfigurator configurator;
    return configurator;
}

void syncTimeFrameVersionCallback(ContainerIdentity const & identity) noexcept {
    if (LockedEntityRegistry const reg = acquireContainerRegistry(identity)) {
        reg->setEditVersion(identity.container_id, identity.edit_version);
    }
}

/**
 * @brief Record filesystem provenance for a successfully loaded data key.
 * @param dm DataManager owning the session lineage registry.
 * @param data_key Key that was loaded into the DataManager.
 * @param file_path Resolved load path.
 * @param item JSON load descriptor.
 * @pre dm must not be null.
 * @post The data key has source lineage with optional file-origin metadata.
 */
void recordLoadedFileSource(
        DataManager * dm,
        std::string const & data_key,
        std::string const & file_path,
        json const & item) {
    if (dm == nullptr || dm->getLineageRegistry() == nullptr) {
        return;
    }

    Neuralyzer::Entity::Lineage::FileOrigin origin{
            .m_path = file_path,
            .m_format = item.value("format", std::string{}),
            .m_data_type = item.value("data_type", std::string{}),
            .m_source_config_json = item.dump()};

    Neuralyzer::Entity::Lineage::LineageRecorder::recordFileSource(
            *dm->getLineageRegistry(), data_key, std::move(origin));
}

/**
 * @brief Check whether a JSON clock name is available for immediate registration.
 * @param dm DataManager owning registered TimeFrames.
 * @param clock_name Clock name from a data entry's `clock` field.
 * @param declared_clock_names Names from the top-level `clocks` array.
 * @return true when the clock is registered in @p dm (populated or forward-declared placeholder),
 *         or forward-declared in `clocks` but not yet registered.
 */
bool isDeclaredClockAvailable(
        DataManager * dm,
        std::string const & clock_name,
        std::unordered_set<std::string> const & declared_clock_names) {
    assert(dm != nullptr && "isDeclaredClockAvailable: dm must not be null");

    if (dm->getTime(TimeKey(clock_name)) != nullptr) {
        return true;
    }

    return declared_clock_names.contains(clock_name);
}

/**
 * @brief Resolve the TimeKey to use when registering a JSON data entry.
 * @param dm DataManager receiving the loaded data.
 * @param item JSON load descriptor for one data entry.
 * @param declared_clock_names Names from the top-level `clocks` array.
 * @return `item["clock"]` when declared and registered; otherwise `"time"`.
 */
TimeKey resolveRegistrationTimeKey(
        DataManager * dm,
        json const & item,
        std::unordered_set<std::string> const & declared_clock_names) {
    if (!item.contains("clock") || !item["clock"].is_string()) {
        return TimeKey("time");
    }

    std::string const clock_name = item["clock"].get<std::string>();
    if (!isDeclaredClockAvailable(dm, clock_name, declared_clock_names)) {
        return TimeKey("time");
    }

    return TimeKey(clock_name);
}

}// namespace

void setJsonPythonEnvironmentConfigurator(JsonPythonEnvironmentConfigurator configurator) {
    jsonPythonEnvironmentConfigurator() = std::move(configurator);
}

void clearJsonPythonEnvironmentConfigurator() {
    jsonPythonEnvironmentConfigurator() = nullptr;
}

/**
 * @brief Try loading data using new registry system first, fallback to legacy if needed
 */
bool tryRegistryThenLegacyLoad(
        DataManager * dm,
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & item,
        std::string const & name,
        TimeKey const & registration_time_key,
        std::vector<DataInfo> & data_info_list) {
    // Extract format if available
    if (item.contains("format")) {
        std::string const format = item["format"];

        // Try registry system first
        LoaderRegistry & registry = LoaderRegistry::getInstance();
        if (registry.isFormatSupported(format, data_type)) {
            std::cout << "Using registry loader for " << name << " (format: " << format << ")" << std::endl;

            LoadResult result = registry.tryLoad(format, data_type, file_path, item);
            if (result.success) {
                // Handle data setting and post-loading setup based on data type
                switch (data_type) {
                    case DM_DataType::Line: {
                        // Set the LineData in DataManager
                        if (std::holds_alternative<std::shared_ptr<LineData>>(result.data)) {
                            auto line_data = std::get<std::shared_ptr<LineData>>(result.data);

                            dm->setData<LineData>(name, line_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);

                            std::string const color = item.value("color", "0000FF");
                            data_info_list.push_back({name, "LineData", color});
                        }
                        break;
                    }
                    case DM_DataType::Mask: {
                        // Set the MaskData in DataManager
                        if (std::holds_alternative<std::shared_ptr<MaskData>>(result.data)) {
                            auto mask_data = std::get<std::shared_ptr<MaskData>>(result.data);

                            dm->setData<MaskData>(name, mask_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);

                            std::string const color = item.value("color", "0000FF");
                            data_info_list.push_back({name, "MaskData", color});
                        }
                        break;
                    }
                    case DM_DataType::Analog: {
                        // Set the AnalogTimeSeries in DataManager
                        // Note: Plugin returns single channel. For multi-channel binary files,
                        // the legacy loader handles all channels. Plugin is useful for single-channel
                        // CSV files or when only the first channel is needed.
                        if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(result.data)) {
                            auto analog_data = std::get<std::shared_ptr<AnalogTimeSeries>>(result.data);

                            // For single channel, use the base name
                            //std::string const channel_name = name + "_0";
                            std::string const & channel_name = name;
                            dm->setData<AnalogTimeSeries>(channel_name, analog_data, registration_time_key);
                            recordLoadedFileSource(dm, channel_name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::DigitalEvent: {
                        // Set the DigitalEventSeries in DataManager
                        // Note: Plugin returns single series. For multi-series CSV files,
                        // the legacy loader handles all series.
                        if (std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(result.data)) {
                            auto event_data = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);

                            //std::string const channel_name = name + "_0";
                            std::string const & channel_name = name;
                            dm->setData<DigitalEventSeries>(channel_name, event_data, registration_time_key);
                            recordLoadedFileSource(dm, channel_name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::DigitalInterval: {
                        // Set the DigitalIntervalSeries in DataManager
                        if (std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(result.data)) {
                            auto interval_data = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);

                            dm->setData<DigitalIntervalSeries>(name, interval_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::Points: {
                        // Set the PointData in DataManager
                        // Note: Plugin returns single PointData. For DLC files with multiple bodyparts,
                        // use the dedicated load_multiple_PointData_from_dlc() function.
                        if (std::holds_alternative<std::shared_ptr<PointData>>(result.data)) {
                            auto point_data = std::get<std::shared_ptr<PointData>>(result.data);

                            dm->setData<PointData>(name, point_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);

                            std::string const color = item.value("color", "#0000FF");
                            data_info_list.push_back({name, "PointData", color});
                        }
                        break;
                    }
                    case DM_DataType::Tensor: {
                        // Set the TensorData in DataManager
                        if (std::holds_alternative<std::shared_ptr<TensorData>>(result.data)) {
                            auto tensor_data = std::get<std::shared_ptr<TensorData>>(result.data);

                            dm->setData<TensorData>(name, tensor_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::Time: {
                        if (std::holds_alternative<std::shared_ptr<TimeFrame>>(result.data)) {
                            auto timeframe = std::get<std::shared_ptr<TimeFrame>>(result.data);
                            dm->setTime(TimeKey(name), timeframe, true);
                        }
                        break;
                    }
                    default:
                        std::cerr << "Registry loaded unsupported data type: " << static_cast<int>(data_type) << std::endl;
                        return false;
                }

                return true;
            } else {
                std::cout << "Registry loading failed for " << name << ": " << result.error_message
                          << ", falling back to legacy loader" << std::endl;
            }
        }
    }

    return false;// Indicates we should use legacy loading
}

/**
 * @brief Try batch loading using the registry system (for multi-channel/multi-series files)
 * 
 * This function handles file formats that can contain multiple data objects, such as:
 * - Multi-channel binary files (Analog, DigitalEvent)
 * - Multi-series CSV files (DigitalEvent)
 * - DLC files with multiple bodyparts (Points)
 * 
 * @param dm Pointer to the DataManager
 * @param file_path Path to the file to load
 * @param data_type Type of data being loaded
 * @param item JSON configuration for loading
 * @param name Base name for the loaded data objects
 * @return true if batch loading succeeded, false to fall back to legacy loading
 */
bool tryBatchLoadFromRegistry(
        DataManager * dm,
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & item,
        std::string const & name,
        TimeKey const & registration_time_key,
        std::vector<std::string> * loaded_keys = nullptr) {

    if (!item.contains("format")) {
        return false;
    }

    std::string const format = item["format"];
    LoaderRegistry & registry = LoaderRegistry::getInstance();
    auto const io_data_type = data_type;

    // Check if any loader supports batch loading for this format
    if (!registry.isBatchLoadingSupported(format, io_data_type)) {
        return false;
    }

    // For DigitalInterval with binary_state layout, only use batch loading when all_columns is true
    // Otherwise, single-column loading should use the regular single-object path
    if (data_type == DM_DataType::DigitalInterval) {
        bool const all_columns = item.value("all_columns", false);
        if (!all_columns) {
            return false;// Fall back to single-object loading
        }
    }

    // For DigitalEvent, only use batch loading when multi_file, csv_multi, or identifier column is specified
    if (data_type == DM_DataType::DigitalEvent) {
        bool const multi_file = item.value("multi_file", false) || format == "csv_multi";
        bool const has_identifier = item.contains("identifier_column") && item["identifier_column"].get<int>() >= 0;
        bool const has_label = item.contains("label_column") && item["label_column"].get<int>() >= 0;
        if (!multi_file && !has_identifier && !has_label) {
            return false;// Fall back to single-object loading
        }
    }

    std::cout << "Using batch loading for " << name << " (format: " << format << ")" << std::endl;

    BatchLoadResult batch_result = registry.tryLoadBatch(format, io_data_type, file_path, item);

    if (!batch_result.success) {
        std::cout << "Batch loading failed for " << name << ": " << batch_result.error_message
                  << ", falling back to legacy loader" << std::endl;
        return false;
    }

    // Process each result in the batch
    for (size_t i = 0; i < batch_result.results.size(); ++i) {
        auto const & result = batch_result.results[i];
        if (!result.success) {
            std::cerr << "Batch item " << i << " failed: " << result.error_message << std::endl;
            continue;
        }

        std::string channel_name;

        if (item.value("multi_file", false) || format == "csv_multi") {
            if (item.value("append_filename", false) && !result.name.empty()) {
                channel_name = name + "_" + result.name;
            } else {
                channel_name = name + "_" + std::to_string(i);
            }
        } else if (batch_result.results.size() == 1) {
            // Single result without a name - use base name
            channel_name = name;
        } else {
            // Generate channel name - use result.name if provided, otherwise index
            if (!result.name.empty()) {
                channel_name = name + "_" + result.name;
            } else {
                channel_name = name + "_" + std::to_string(i);
            }
        }

        // Handle based on data type
        switch (data_type) {
            case DM_DataType::Analog: {
                if (std::holds_alternative<std::shared_ptr<TensorData>>(result.data)) {
                    // Tensor-backed batch: register the TensorData under base name
                    auto tensor_data = std::get<std::shared_ptr<TensorData>>(result.data);
                    dm->setData<TensorData>(name, tensor_data, registration_time_key);
                    recordLoadedFileSource(dm, name, file_path, item);
                    if (loaded_keys) {
                        loaded_keys->push_back(name);
                    }
                } else if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(result.data)) {
                    auto analog_data = std::get<std::shared_ptr<AnalogTimeSeries>>(result.data);
                    dm->setData<AnalogTimeSeries>(channel_name, analog_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::DigitalEvent: {
                if (std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(result.data)) {
                    auto event_data = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
                    dm->setData<DigitalEventSeries>(channel_name, event_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::Points: {
                if (std::holds_alternative<std::shared_ptr<PointData>>(result.data)) {
                    auto point_data = std::get<std::shared_ptr<PointData>>(result.data);
                    dm->setData<PointData>(channel_name, point_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::DigitalInterval: {
                if (std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(result.data)) {
                    auto interval_data = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
                    dm->setData<DigitalIntervalSeries>(channel_name, interval_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            default:
                std::cerr << "Batch loading not supported for data type: "
                          << static_cast<int>(data_type) << std::endl;
                break;
        }
    }

    std::cout << "Batch loaded " << batch_result.results.size() << " objects for " << name << std::endl;
    return true;
}

DataManager::DataManager()
    : _entity_registry(std::make_shared<EntityRegistry>()) {

    _times[TimeKey("time")] = std::make_shared<TimeFrame>();
    _data["media"] = std::make_shared<EmptyMediaData>();

    setTimeKey("media", TimeKey("time"));
    _bindDefaultSessionEntities();
    _output_path = std::filesystem::current_path().string();

    // Initialize TableRegistry
    _table_registry = std::make_unique<TableRegistry>(*this);

    // Forward container/clock catalog changes to DataManager observers
    _entity_catalog_observer_id = _entity_registry->catalogObservers().addObserver(
            [this]() { _notifyObservers(); },
            "DataManagerEntityCatalogForwarder");

    // Initialize EntityGroupManager
    _entity_group_manager = std::make_unique<EntityGroupManager>();

    // Initialize LineageRegistry
    _lineage_registry = std::make_unique<Neuralyzer::Entity::Lineage::LineageRegistry>();

    // Register all available loaders
    static bool loaders_registered = false;
    if (!loaders_registered) {
        registerAllLoaders();
        loaders_registered = true;
    }
}

DataManager::~DataManager() {
    if (_entity_registry && _entity_catalog_observer_id != -1) {
        _entity_registry->catalogObservers().removeObserver(_entity_catalog_observer_id);
        _entity_catalog_observer_id = -1;
    }

    // Release DataManager's references to hosted DataObjects and TimeFrames before
    // _entity_registry drops; any external shared_ptr<DataObject> outliving DataManager
    // holds only a weak_ptr<EntityRegistry> and degrades cleanly.
    _data.clear();
    _times.clear();
}

void DataManager::_bindDefaultSessionEntities() {
    if (!_entity_registry) {
        return;
    }

    EntityId time_clock_id{0};
    if (auto const tf_it = _times.find(TimeKey("time"));
        tf_it != _times.end() && tf_it->second) {
        time_clock_id = _entity_registry->registerTimeFrame(
                "time",
                AnchorState::LiveInMemory,
                NotifyObservers::No,
                tf_it->second->version());
        std::uint32_t const synced_ver = _entity_registry->editVersion(time_clock_id);
        tf_it->second->bindContainerIdentity(
                _entity_registry,
                time_clock_id,
                synced_ver,
                &syncTimeFrameVersionCallback);
    }

    if (auto const media_it = _data.find("media");
        media_it != _data.end() &&
        std::holds_alternative<std::shared_ptr<MediaData>>(media_it->second)) {
        auto const & media_ptr = std::get<std::shared_ptr<MediaData>>(media_it->second);
        if (media_ptr) {
            EntityId const media_cid = _entity_registry->registerContainer(
                    "media",
                    media_ptr->dmDataType(),
                    time_clock_id,
                    AnchorState::LiveInMemory,
                    NotifyObservers::No,
                    media_ptr->version());
            media_ptr->bindContainerIdentity(_entity_registry, media_cid);
        }
    }
}

void DataManager::_retireContainerInRegistry(DataTypeVariant const & variant) {
    if (!_entity_registry) {
        return;
    }

    std::visit(
            [this](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                EntityId const cid = ptr->containerId();
                if (!cid.isValid()) {
                    return;
                }

                std::vector<EntityId> ids_to_retire;
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    if (ptr->isStorageContiguous() && !ptr->isLazy()) {
                        auto const & cache = ptr->getStorageCache();
                        if (cache.isValid()) {
                            ids_to_retire.reserve(cache.cache_size + 1U);
                            for (std::size_t i = 0; i < cache.cache_size; ++i) {
                                EntityId const eid = cache.getEntityId(i);
                                if (eid.isValid()) {
                                    ids_to_retire.push_back(eid);
                                }
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (!ptr->isView() && !ptr->isLazy() && !ptr->storesRelativeTimes()) {
                        ids_to_retire.reserve(ptr->size() + 1U);
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (eid.isValid()) {
                                ids_to_retire.push_back(eid);
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<DataT, DigitalIntervalSeries>) {
                    if (!ptr->isView() && !ptr->isLazy()) {
                        ids_to_retire.reserve(ptr->size() + 1U);
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            EntityId const eid = ptr->getStoredEntityId(i);
                            if (eid.isValid()) {
                                ids_to_retire.push_back(eid);
                            }
                        }
                    }
                }

                ids_to_retire.push_back(cid);
                _entity_registry->markDeletedBatch(ids_to_retire, NotifyObservers::No);
                ptr->bindContainerIdentity(nullptr, EntityId{0});
            },
            variant);
}

void DataManager::reset() {
    commands::warnIfOutsideCommand("reset");
    std::cout << "DataManager: Resetting to initial state..." << std::endl;

    // Unbind any live objects first so external shared_ptr handles kept across reset()
    // cannot mutate the newly cleared session registry.
    for (auto const & [_, variant]: _data) {
        std::visit(
                [](auto const & ptr) {
                    if (ptr) {
                        ptr->bindContainerIdentity(nullptr, EntityId{0});
                    }
                },
                variant);
    }
    for (auto const & [_, tf]: _times) {
        if (tf) {
            tf->bindContainerIdentity({}, EntityId{0});
        }
    }

    _data.clear();
    _times.clear();
    _time_frames.clear();

    // Reset session registries before recreating default 'time' and 'media'
    if (_entity_registry) {
        _entity_registry->clear();
    }
    if (_entity_group_manager) {
        _entity_group_manager->clear();
    }
    if (_lineage_registry) {
        _lineage_registry->clear();
    }

    // Recreate and bind the default "time" TimeFrame and "media" EmptyMediaData
    _times[TimeKey("time")] = std::make_shared<TimeFrame>();
    _data["media"] = std::make_shared<EmptyMediaData>();
    setTimeKey("media", TimeKey("time"));
    _bindDefaultSessionEntities();

    // Notify observers after default session entities are registered
    _notifyObservers();

    std::cout << "DataManager: Reset complete. Default 'time' frame and 'media' data restored." << std::endl;
}

bool DataManager::setTime(TimeKey const & key, std::shared_ptr<TimeFrame> timeframe, bool overwrite) {

    if (!timeframe) {
        std::cerr << "Error: Cannot register a nullptr TimeFrame for key: " << key << std::endl;
        return false;
    }

    auto const existing_it = _times.find(key);
    bool const existed = (existing_it != _times.end());
    if (existed && !overwrite) {
        std::cerr << "Error: Time key already exists in DataManager: " << key << std::endl;
        return false;
    }

    bool const same_ptr = existed && (existing_it->second == timeframe);
    if (existed && !same_ptr && existing_it->second) {
        existing_it->second->bindContainerIdentity({}, EntityId{0});
    }

    _times[key] = std::move(timeframe);

    EntityId clock_id{0};
    if (_entity_registry) {
        clock_id = _entity_registry->registerTimeFrame(
                key.str(),
                AnchorState::LiveInMemory,
                NotifyObservers::No,
                _times[key]->version());
        if (existed && !same_ptr) {
            _entity_registry->bumpVersion(clock_id);
        }
        std::uint32_t const synced_ver = _entity_registry->editVersion(clock_id);
        _times[key]->bindContainerIdentity(
                _entity_registry,
                clock_id,
                synced_ver,
                &syncTimeFrameVersionCallback);
    }

    // Move ptr to new time frame to all data that hold
    for (auto const & [data_key, data]: _data) {
        if (auto const tf_it = _time_frames.find(data_key);
            tf_it != _time_frames.end() && tf_it->second == key) {
            std::visit([this, &key, clock_id](auto & x) {
                x->setTimeFrame(_times[key]);
                if (_entity_registry && x->containerId().isValid() &&
                    !x->containerIdentity().owns_detached_preview_slot) {
                    _entity_registry->setContainerClock(x->containerId(), clock_id);
                }
            },
                       data);
        }
    }

    // Notify observers that time frame configuration has changed
    _notifyObservers();

    return true;
}

std::shared_ptr<TimeFrame> DataManager::getTime() {
    return _times[TimeKey("time")];
}

std::shared_ptr<TimeFrame> DataManager::getTime(TimeKey const & key) {
    if (_times.find(key) != _times.end()) {
        return _times[key];
    }
    return nullptr;
}

bool DataManager::removeTime(TimeKey const & key) {
    auto const it = _times.find(key);
    if (it == _times.end()) {
        std::cerr << "Error: could not find time key in DataManager: " << key << std::endl;
        return false;
    }

    if (it->second) {
        EntityId const clock_id = it->second->containerId();
        if (_entity_registry && clock_id.isValid()) {
            _entity_registry->markDeleted(clock_id, NotifyObservers::No);
        }
        it->second->bindContainerIdentity({}, EntityId{0});
    }
    _times.erase(it);
    return true;
}

bool DataManager::setTimeKey(std::string const & data_key, TimeKey const & time_key) {
    auto const data_it = _data.find(data_key);
    if (data_it == _data.end()) {
        std::cerr << "Error: Data key not found in DataManager: " << data_key << std::endl;
        return false;
    }

    auto const time_it = _times.find(time_key);
    if (time_it == _times.end()) {
        std::cerr << "Error: Time key not found in DataManager: " << time_key << std::endl;
        return false;
    }

    _time_frames[data_key] = time_key;

    EntityId const clock_id = time_it->second ? time_it->second->containerId() : EntityId{0};
    std::visit([this, &time_it, clock_id](auto & x) {
        x->setTimeFrame(time_it->second);
        if (_entity_registry && x->containerId().isValid() &&
            !x->containerIdentity().owns_detached_preview_slot) {
            _entity_registry->setContainerClock(x->containerId(), clock_id);
        }
    },
               data_it->second);
    return true;
}

TimeKey DataManager::getTimeKey(std::string const & data_key) {
    // check if data_key exists
    if (_data.find(data_key) == _data.end()) {
        std::cerr << "Error: Data key not found in DataManager: " << data_key << std::endl;
        return TimeKey("");
    }

    // check if data key has time frame
    if (_time_frames.find(data_key) == _time_frames.end()) {
        std::cerr << "Error: Data key "
                  << data_key
                  << " exists, but not assigned to a TimeFrame" << std::endl;
        return TimeKey("");
    }

    return _time_frames[data_key];
}

std::vector<TimeKey> DataManager::getTimeFrameKeys() {
    std::vector<TimeKey> keys;
    keys.reserve(_times.size());
    for (auto const & [key, value]: _times) {

        keys.push_back(key);
    }
    return keys;
}

int DataManager::addCallbackToData(std::string const & key, ObserverCallback callback) {

    int id = -1;

    if (_data.find(key) != _data.end()) {
        auto data = _data[key];

        id = std::visit([callback](auto & x) {
            return x.get()->addObserver(callback);
        },
                        data);
    }

    return id;
}

bool DataManager::removeCallbackFromData(std::string const & key, int callback_id) {
    if (_data.find(key) != _data.end()) {
        auto data = _data[key];

        std::visit([callback_id](auto & x) {
            x.get()->removeObserver(callback_id);
        },
                   data);

        return true;
    }

    return false;
}

int DataManager::addObserver(ObserverCallback callback, std::string name) {
    return _manager_observers.addObserver(std::move(callback), std::move(name));
}

void DataManager::removeObserver(int callback_id) {
    _manager_observers.removeObserver(callback_id);
}

void DataManager::_notifyObservers() {
    _manager_observers.notifyObservers();
}

void DataManager::_removeLineageForKey(std::string const & key) {
    if (_lineage_registry) {
        _lineage_registry->removeLineage(key);
    }
}

// ===== Table Registry accessors =====
TableRegistry * DataManager::getTableRegistry() {
    return _table_registry.get();
}

TableRegistry const * DataManager::getTableRegistry() const {
    return _table_registry.get();
}

// ===== Table observer channel =====
int DataManager::addTableObserver(TableObserver callback) {
    if (!callback) return -1;
    int const id = _next_table_observer_id++;
    _table_observers[id] = std::move(callback);
    return id;
}

bool DataManager::removeTableObserver(int callback_id) {
    return _table_observers.erase(callback_id) > 0;
}

void DataManager::notifyTableObservers(TableEvent const & ev) {
    for (auto const & [id, cb]: _table_observers) {
        (void) id;
        cb(ev);
    }
}

// Provide C-style bridge for TableRegistry to call
void DataManager_NotifyTableObservers(DataManager & dm, TableEvent const & ev) {
    dm.notifyTableObservers(ev);
}

std::vector<std::string> DataManager::getAllKeys() const {
    std::vector<std::string> keys;
    keys.reserve(_data.size());
    for (auto const & [key, value]: _data) {

        keys.push_back(key);
    }
    return keys;
}

std::optional<DataTypeVariant> DataManager::getDataVariant(std::string const & key) {
    if (_data.find(key) != _data.end()) {
        return _data[key];
    }
    return std::nullopt;
}

void DataManager::setData(std::string const & key, DataTypeVariant data, TimeKey const & time_key) {
    commands::warnIfOutsideCommand("setData");
    // Loop through all _data. If shared_ptr data is already in _data, return
    for (auto const & [existing_key, existing_variant]: _data) {
        // Safely compare only when the variant alternatives match; avoid std::bad_variant_access
        bool const found = std::visit([&data](auto const & existing_ptr) -> bool {
            using PtrT = std::decay_t<decltype(existing_ptr)>;
            if (auto const * incoming_ptr = std::get_if<PtrT>(&data)) {
                return existing_ptr == *incoming_ptr;// shared_ptr comparison (same pointee address)
            }
            return false;
        },
                                      existing_variant);

        if (found) {
            std::cerr << "Data with key '" << existing_key
                      << "' already exists; not setting duplicate under key '" << key << "'."
                      << std::endl;
            return;// Data already exists, do not set again
        }
    }

    // If the key already exists with a different data object, remove the old
    // entry first and notify observers.  This lets consumers (inspectors, plots,
    // etc.) see the key disappear before the new object appears, so they can
    // detach per-object callbacks and reset any raw pointers they hold.
    if (_times.find(time_key) == _times.end()) {
        std::cerr << "Error: Time key not found in DataManager: " << time_key << std::endl;
        return;
    }

    if (_data.contains(key)) {
        _retireContainerInRegistry(_data[key]);
        _time_frames.erase(key);
        _removeLineageForKey(key);
        _data.erase(key);
        _notifyObservers();
    }

    _data[key] = std::move(data);
    setTimeKey(key, time_key);

    EntityId const clock_id = _times[time_key] ? _times[time_key]->containerId() : EntityId{0};
    if (_entity_registry) {
        std::visit(
                [this, &key, clock_id](auto & ptr) {
                    if (!ptr) {
                        return;
                    }
                    using DataT = std::decay_t<decltype(*ptr)>;

                    // Promote a live unnamed detached preview slot in place if present,
                    // preserving its ContainerEntity ID and revision history.
                    if (ptr->containerIdentity().owns_detached_preview_slot &&
                        ptr->containerId().isValid() &&
                        _entity_registry->isAlive(ptr->containerId()) &&
                        _entity_registry->containerName(ptr->containerId()).empty()) {
                        EntityId const preview_cid = ptr->containerId();
                        if (_entity_registry->renameContainer(
                                    preview_cid, key, NotifyObservers::No)) {
                            _entity_registry->setContainerClock(preview_cid, clock_id);
                            ptr->bindContainerIdentity(_entity_registry, preview_cid);
                            if constexpr (std::is_same_v<DataT, PointData> ||
                                          std::is_same_v<DataT, LineData> ||
                                          std::is_same_v<DataT, MaskData> ||
                                          std::is_same_v<DataT, DigitalEventSeries> ||
                                          std::is_same_v<DataT, DigitalIntervalSeries>) {
                                ptr->rebuildAllEntityIds();
                            }
                            return;
                        }
                    }

                    if constexpr (std::is_same_v<DataT, PointData> ||
                                  std::is_same_v<DataT, LineData> ||
                                  std::is_same_v<DataT, MaskData> ||
                                  std::is_same_v<DataT, DigitalEventSeries> ||
                                  std::is_same_v<DataT, DigitalIntervalSeries>) {
                        static_cast<void>(
                                ptr->bindAndRebuildEntityIds(key, _entity_registry, clock_id));
                    } else if constexpr (std::is_same_v<DataT, MediaData>) {
                        EntityId const cid = _entity_registry->registerContainer(
                                key,
                                ptr->dmDataType(),
                                clock_id,
                                AnchorState::LiveInMemory,
                                NotifyObservers::No,
                                ptr->version());
                        ptr->bindContainerIdentity(_entity_registry, cid);
                    } else {
                        EntityId const cid = _entity_registry->registerContainer(
                                key,
                                DataT::DataTraits::dm_data_type,
                                clock_id,
                                AnchorState::LiveInMemory,
                                NotifyObservers::No,
                                ptr->version());
                        ptr->bindContainerIdentity(_entity_registry, cid);
                    }
                },
                _data[key]);
    }

    _notifyObservers();
}

bool DataManager::deleteData(std::string const & key) {
    commands::warnIfOutsideCommand("deleteData");
    // Check if the key exists
    auto const it = _data.find(key);
    if (it == _data.end()) {
        std::cerr << "Error: Data key not found in DataManager: " << key << std::endl;
        return false;
    }

    _retireContainerInRegistry(it->second);

    // Remove the time frame mapping if it exists
    _time_frames.erase(key);
    _removeLineageForKey(key);

    // Remove the data from storage
    _data.erase(it);

    // Notify all observers that data has changed
    _notifyObservers();

    std::cout << "DataManager: Successfully deleted data with key: " << key << std::endl;
    return true;
}

// ======= Time Entity helpers =======

EntityId DataManager::ensureTimeEntityId(TimeKey const & time_key, TimeFrameIndex index) {
    if (auto const it = _times.find(time_key);
        it != _times.end() && it->second && it->second->containerId().isValid()) {
        return _entity_registry->ensureId(
                it->second->containerId(), EntityKind::TimeEntity, index, /*local_index=*/0);
    }
    return _entity_registry->ensureId(
            time_key.str(), EntityKind::TimeEntity, index, /*local_index=*/0);
}

std::vector<EntityId> DataManager::ensureTimeEntityIds(
        TimeKey const & time_key, TimeFrameIndex start, TimeFrameIndex end) {
    std::vector<EntityId> ids;
    auto const count = end.getValue() - start.getValue() + 1;
    if (count <= 0) {
        return ids;
    }
    ids.resize(static_cast<std::size_t>(count));
    if (auto const it = _times.find(time_key);
        it != _times.end() && it->second && it->second->containerId().isValid()) {
        _entity_registry->ensureSequentialIds(
                it->second->containerId(), EntityKind::TimeEntity, start, ids);
        return ids;
    }
    _entity_registry->ensureSequentialIds(
            time_key.str(), EntityKind::TimeEntity, start, ids);
    return ids;
}

std::optional<std::pair<TimeKey, TimeFrameIndex>>
DataManager::resolveTimeEntity(EntityId id) const {
    if (!_entity_registry->isAlive(id)) {
        return std::nullopt;
    }
    auto desc = _entity_registry->get(id);
    if (!desc.has_value()) {
        return std::nullopt;
    }
    if (desc->kind != EntityKind::TimeEntity) {
        return std::nullopt;
    }
    return std::make_pair(TimeKey(desc->data_key), TimeFrameIndex(desc->time_value));
}

std::vector<TimeFrameIndex>
DataManager::getTimeIndicesInGroup(GroupId group_id, TimeKey const & time_key) const {
    std::vector<TimeFrameIndex> result;

    auto entities = _entity_group_manager->getEntitiesInGroup(group_id);
    result.reserve(entities.size());

    for (auto const & entity_id: entities) {
        if (!_entity_registry->isAlive(entity_id)) {
            continue;
        }
        auto desc = _entity_registry->get(entity_id);
        if (!desc.has_value() || desc->kind != EntityKind::TimeEntity) {
            continue;
        }
        if (TimeKey(desc->data_key) != time_key) {
            continue;
        }
        result.emplace_back(desc->time_value);
    }
    return result;
}

std::vector<TimeFrameIndex>
DataManager::getTimeIndicesInGroupConverted(GroupId group_id, TimeKey const & target_key) const {
    std::vector<TimeFrameIndex> result;

    // Look up the target TimeFrame (need non-const find since _times is mutable map)
    auto target_it = _times.find(target_key);
    if (target_it == _times.end() || !target_it->second) {
        return result;
    }
    auto const * target_tf = target_it->second.get();

    auto entities = _entity_group_manager->getEntitiesInGroup(group_id);
    result.reserve(entities.size());

    for (auto const & entity_id: entities) {
        if (!_entity_registry->isAlive(entity_id)) {
            continue;
        }
        auto desc = _entity_registry->get(entity_id);
        if (!desc.has_value() || desc->kind != EntityKind::TimeEntity) {
            continue;
        }

        TimeFrameIndex const source_idx(desc->time_value);
        TimeKey const source_key(desc->data_key);

        if (source_key == target_key) {
            // Same clock — no conversion needed
            result.push_back(source_idx);
            continue;
        }

        // Look up the source TimeFrame for cross-clock conversion
        auto source_it = _times.find(source_key);
        if (source_it == _times.end() || !source_it->second) {
            continue;// skip if source clock is not registered
        }

        result.push_back(
                convert_time_index(source_idx, source_it->second.get(), target_tf));
    }
    return result;
}

std::optional<std::string> processFilePath(
        std::string const & file_path,
        std::string const & base_path) {
    std::filesystem::path const base(base_path);
    std::filesystem::path full_path = file_path;

    // Check for wildcard character
    if (file_path.find('*') != std::string::npos) {
        // Convert wildcard pattern to regex
        std::string const pattern = std::regex_replace(full_path.string(), std::regex("\\*"), ".*");
        std::regex const regex_pattern(pattern);

        // Iterate through the directory to find matching files
        for (auto const & entry: std::filesystem::directory_iterator(base)) {
            std::cout << "Checking " << entry.path().string() << " with full path " << full_path << std::endl;
            if (std::regex_match(entry.path().string(), regex_pattern)) {
                std::cout << "Loading file " << entry.path().string() << std::endl;
                return entry.path().string();
            }
        }
        return std::nullopt;
    } else {
        // Check if the file path is relative
        if (!std::filesystem::path(file_path).is_absolute()) {
            full_path = base / file_path;
        }
        // Check for the presence of the file
        if (std::filesystem::exists(full_path)) {
            std::cout << "Loading file " << full_path.string() << std::endl;
            return full_path.string();
        } else {
            return std::nullopt;
        }
    }
}

bool checkRequiredFields(json const & item, std::vector<std::string> const & requiredFields) {
    for (auto const & field: requiredFields) {
        if (!item.contains(field)) {
            std::cerr << "Error: Missing required field \"" << field << "\" in JSON item." << std::endl;
            return false;
        }
    }
    return true;
}

void checkOptionalFields(json const & item, std::vector<std::string> const & optionalFields) {
    for (auto const & field: optionalFields) {
        if (!item.contains(field)) {
            std::cout << "Warning: Optional field \"" << field << "\" is missing in JSON item." << std::endl;
        }
    }
}

/// @brief Replace all \${variable_name} occurrences in \p json_str with their values.
///
/// Resolution order for each \${NAME}:
///   1. Inline \p variables dict (from the JSON "variables" section).
///   2. OS environment variables (std::getenv).
///   3. Left as-is when neither source provides a value.
///
/// This lets machine-specific paths (e.g. Windows vs WSL) be supplied via the
/// environment without requiring separate copies of the shared data.json file.
static std::string substituteVariablesInJsonString(
        std::string const & json_str,
        std::map<std::string, std::string> const & variables) {
    std::string result = json_str;
    std::string::size_type pos = 0;
    while ((pos = result.find("${", pos)) != std::string::npos) {
        auto const end = result.find('}', pos + 2);
        if (end == std::string::npos) {
            pos += 2;
            continue;
        }
        auto const name = result.substr(pos + 2, end - pos - 2);
        std::string value;
        bool resolved = false;
        // 1. Inline variables take priority over environment variables
        if (auto const it = variables.find(name); it != variables.end()) {
            value = it->second;
            resolved = true;
        }
        // 2. Fall back to OS environment variables (enables Windows vs WSL path differences)
        if (!resolved) {
            // NOLINTNEXTLINE(concurrency-mt-unsafe) -- single-threaded data loading path
            if (char const * env_val = std::getenv(name.c_str()); env_val != nullptr) {
                value = env_val;
                resolved = true;
            }
        }
        if (resolved) {
            // Convert all '\' to '/' in the resolved value before injection
            std::ranges::replace(value, '\\', '/');
            result.replace(pos, end - pos + 1, value);
            pos += value.size();
        } else {
            pos = end + 1;
        }
    }
    return result;
}

namespace {

struct MediaTimeFallbackCandidate {
    std::string key;
    int frame_count{0};
    bool is_video{false};
};

/**
 * @brief Pick the MediaData key whose frame count should define the default @c time TimeFrame.
 */
std::optional<MediaTimeFallbackCandidate> selectMediaForTimeFallback(DataManager & dm) {
    std::vector<MediaTimeFallbackCandidate> candidates;
    for (auto const & key: dm.getKeys<MediaData>()) {
        auto media = dm.getData<MediaData>(key);
        if (!media) {
            continue;
        }
        int const frame_count = media->getTotalFrameCount();
        if (frame_count <= 0) {
            continue;
        }
        candidates.push_back({key, frame_count, dm.getType(key) == DM_DataType::Video});
    }

    if (candidates.empty()) {
        return std::nullopt;
    }

    auto const pick_best = [](std::vector<MediaTimeFallbackCandidate> const & pool) -> std::optional<MediaTimeFallbackCandidate> {
        if (pool.empty()) {
            return std::nullopt;
        }
        auto const * best = &pool.front();
        for (auto const & candidate: pool) {
            if (candidate.frame_count > best->frame_count) {
                best = &candidate;
            }
        }
        return *best;
    };

    std::vector<MediaTimeFallbackCandidate> media_key_pool;
    for (auto const & candidate: candidates) {
        if (candidate.key == "media") {
            media_key_pool.push_back(candidate);
        }
    }
    if (!media_key_pool.empty()) {
        return pick_best(media_key_pool);
    }

    std::vector<MediaTimeFallbackCandidate> video_pool;
    for (auto const & candidate: candidates) {
        if (candidate.is_video) {
            video_pool.push_back(candidate);
        }
    }
    if (!video_pool.empty()) {
        auto const chosen = pick_best(video_pool);
        if (video_pool.size() > 1 && chosen.has_value()) {
            spdlog::warn(
                    "ensureDefaultTimeFrameFallback: multiple video media keys found; using '{}' "
                    "({} frames) for default 'time' TimeFrame",
                    chosen->key,
                    chosen->frame_count);
        }
        return chosen;
    }

    auto const chosen = pick_best(candidates);
    if (candidates.size() > 1 && chosen.has_value()) {
        spdlog::warn(
                "ensureDefaultTimeFrameFallback: multiple media keys found; using '{}' "
                "({} frames) for default 'time' TimeFrame",
                chosen->key,
                chosen->frame_count);
    }
    return chosen;
}

}// namespace

bool ensureDefaultTimeFrameFallback(DataManager & dm) {
    auto const time_tf = dm.getTime(TimeKey("time"));
    if (!time_tf || time_tf->getTotalFrameCount() > 0) {
        return false;
    }

    auto const chosen = selectMediaForTimeFallback(dm);
    if (!chosen) {
        return false;
    }

    std::vector<int> times(static_cast<std::size_t>(chosen->frame_count));
    std::ranges::iota(times, 0);

    auto new_timeframe = std::make_shared<TimeFrame>(times);
    if (!dm.setTime(TimeKey("time"), new_timeframe, true)) {
        spdlog::error(
                "ensureDefaultTimeFrameFallback: failed to register 'time' TimeFrame from media '{}'",
                chosen->key);
        return false;
    }

    spdlog::info(
            "ensureDefaultTimeFrameFallback: created default 'time' TimeFrame with {} samples from media '{}'",
            chosen->frame_count,
            chosen->key);
    return true;
}

DM_DataType stringToDataType(std::string_view const data_type_str) {
    if (data_type_str == "video") return DM_DataType::Video;
    if (data_type_str == "images") return DM_DataType::Images;
    if (data_type_str == "points") return DM_DataType::Points;
    if (data_type_str == "mask") return DM_DataType::Mask;
    if (data_type_str == "line") return DM_DataType::Line;
    if (data_type_str == "analog") return DM_DataType::Analog;
    if (data_type_str == "ragged_analog") return DM_DataType::RaggedAnalog;
    if (data_type_str == "digital_event") return DM_DataType::DigitalEvent;
    if (data_type_str == "digital_interval") return DM_DataType::DigitalInterval;
    if (data_type_str == "tensor") return DM_DataType::Tensor;
    if (data_type_str == "time") return DM_DataType::Time;
    return DM_DataType::Unknown;
}

std::optional<DM_DataType> parseDataTypeName(std::string_view const name) {
    if (auto const dt = stringToDataType(name); dt != DM_DataType::Unknown) {
        return dt;
    }
    if (name == "PointData") return DM_DataType::Points;
    if (name == "LineData") return DM_DataType::Line;
    if (name == "MaskData") return DM_DataType::Mask;
    if (name == "AnalogTimeSeries") return DM_DataType::Analog;
    if (name == "RaggedAnalogTimeSeries") return DM_DataType::RaggedAnalog;
    if (name == "DigitalEventSeries") return DM_DataType::DigitalEvent;
    if (name == "DigitalIntervalSeries") return DM_DataType::DigitalInterval;
    if (name == "TensorData") return DM_DataType::Tensor;
    if (name == "TimeFrame") return DM_DataType::Time;
    return std::nullopt;
}

/**
 * @brief Parse the top-level JSON `clocks` array into clock names.
 * @param clocks_json JSON value for the `clocks` key.
 * @param out Parsed clock names in declaration order.
 * @return false if `clocks` is not an array of strings.
 */
bool parseDeclaredClockNames(json const & clocks_json, std::vector<std::string> & out) {
    if (!clocks_json.is_array()) {
        std::cerr << "Error: 'clocks' must be a JSON array of clock names" << std::endl;
        return false;
    }

    for (auto const & entry: clocks_json) {
        if (!entry.is_string()) {
            std::cerr << "Error: each entry in 'clocks' must be a string" << std::endl;
            return false;
        }
        out.push_back(entry.get<std::string>());
    }
    return true;
}

/**
 * @brief Register forward-declared empty TimeFrames for each clock name.
 * @param dm DataManager receiving the clock placeholders.
 * @param clock_names Names from the top-level `clocks` array.
 * @pre dm must not be null.
 * @return false if a name duplicates an already-populated TimeFrame or registration fails.
 */
bool registerDeclaredClocks(DataManager * dm, std::vector<std::string> const & clock_names) {
    assert(dm != nullptr && "registerDeclaredClocks: dm must not be null");

    for (auto const & name: clock_names) {
        auto const existing = dm->getTime(TimeKey(name));
        if (existing) {
            if (existing->getTotalFrameCount() > 0) {
                std::cerr << "Error: Cannot forward-declare clock '" << name
                          << "' because a populated TimeFrame already exists" << std::endl;
                return false;
            }
            continue;
        }

        if (!dm->setTime(TimeKey(name), std::make_shared<TimeFrame>(), false)) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Verify that every declared clock was populated during JSON load.
 * @param dm DataManager to inspect.
 * @param clock_names Names from the top-level `clocks` array.
 * @return false if any declared clock is missing or still empty.
 */
bool validateDeclaredClocks(DataManager & dm, std::vector<std::string> const & clock_names) {
    for (auto const & name: clock_names) {
        auto const timeframe = dm.getTime(TimeKey(name));
        if (!timeframe) {
            std::cerr << "Error: Declared clock '" << name << "' was not registered" << std::endl;
            return false;
        }
        if (timeframe->getTotalFrameCount() == 0) {
            std::cerr << "Error: Declared clock '" << name << "' was not populated during load" << std::endl;
            return false;
        }
    }
    return true;
}

std::vector<DataInfo> load_data_from_json_config(DataManager * dm, json const & j, std::string const & base_path, JsonLoadProgressCallback const & progress_callback) {
    std::vector<DataInfo> data_info_list;

    std::map<std::string, std::string> clock_mappings;
    std::vector<std::string> declared_clocks;
    std::unordered_set<std::string> declared_clock_names;
    bool saw_video_in_config = false;

    // Support the extended format where the root is an object rather than a plain array:
    //
    //   {
    //     "variables": { "local": "/data/raw", "shared": "/mnt/shared" },
    //     "data": [ { "filepath": "${local}/video.mp4", ... }, ... ]
    //   }
    //
    // A plain JSON array is accepted unchanged (backward-compatible).
    json resolved;// owns the array when variable substitution is applied
    json const * working_ptr = &j;

    if (j.is_object() && j.contains("data") && j["data"].is_array()) {
        if (j.contains("python")) {
            auto & configurator = jsonPythonEnvironmentConfigurator();
            if (!configurator) {
                std::cerr << "Error: JSON contains a top-level 'python' block, but no Python environment configurator is registered." << std::endl;
                return data_info_list;
            }

            std::string error_message;
            if (!configurator(j["python"], error_message)) {
                std::cerr << "Error: Failed to configure Python environment for JSON loading: "
                          << error_message << std::endl;
                return data_info_list;
            }
        }

        std::map<std::string, std::string> variables;
        if (j.contains("variables") && j["variables"].is_object()) {
            for (auto const & [k, v]: j["variables"].items()) {
                if (v.is_string()) {
                    variables[k] = v.get<std::string>();
                }
            }
        }
        json data_array = j["data"];
        if (j.contains("loops")) {
            data_array = expandDataArrayLoops(data_array, j["loops"]);
        }
        // Always run substitution: inline variables take priority, env vars are the fallback
        auto data_str = data_array.dump();
        data_str = substituteVariablesInJsonString(data_str, variables);
        resolved = json::parse(data_str);
        working_ptr = &resolved;
    }

    if (j.is_object() && j.contains("clocks")) {
        if (!parseDeclaredClockNames(j["clocks"], declared_clocks)) {
            return data_info_list;
        }
        if (!registerDeclaredClocks(dm, declared_clocks)) {
            return data_info_list;
        }
        declared_clock_names.insert(declared_clocks.begin(), declared_clocks.end());
    }

    json const & working = *working_ptr;

    // Count total items to load (excluding transformations which are processed separately)
    int total_items = 0;
    for (auto const & item: working) {
        if (!item.contains("transformations")) {
            total_items++;
        }
    }

    // Report initial progress to show the dialog immediately
    if (progress_callback) {
        bool const should_continue = progress_callback(0, total_items, "Preparing to load data...");
        if (!should_continue) {
            std::cout << "Loading cancelled by user" << std::endl;
            return data_info_list;
        }
    }

    int current_item = 0;

    std::cout << "getting ready to iterate through " << total_items << " items" << std::endl;

    // Iterate through JSON array
    for (auto const & item: working) {

        // Skip transformation objects - they will be processed separately
        if (item.contains("transformations")) {
            continue;
        }

        // Check for "derived" format which doesn't require a filepath
        if (item.contains("format") && item["format"] == "derived") {
            if (!checkRequiredFields(item, {"data_type", "name"})) {
                continue;
            }

            std::string const data_type_str = item["data_type"];
            if (data_type_str != "time") {
                std::cerr << "Error: 'derived' format is only supported for 'time' data type" << std::endl;
                continue;
            }

            std::string const name = item["name"];

            // Get required source_timeframe parameter
            if (!item.contains("source_timeframe")) {
                std::cerr << "Error: 'derived' format requires 'source_timeframe' parameter" << std::endl;
                continue;
            }
            std::string const source_timeframe_name = item["source_timeframe"];
            auto source_timeframe = dm->getTime(TimeKey(source_timeframe_name));
            if (!source_timeframe) {
                std::cerr << "Error: Source timeframe '" << source_timeframe_name << "' not found. "
                          << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                continue;
            }

            std::shared_ptr<TimeFrame> derived_timeframe = nullptr;

            // Determine the source series name and type
            // Support two formats:
            // 1. source_series + source_type (preferred)
            // 2. interval_series or event_series as key names (legacy)
            std::string series_name;
            std::string series_type;

            if (item.contains("source_series") && item.contains("source_type")) {
                series_name = item["source_series"];
                series_type = item["source_type"];
            } else if (item.contains("interval_series")) {
                series_name = item["interval_series"];
                series_type = "interval";
            } else if (item.contains("event_series")) {
                series_name = item["event_series"];
                series_type = "event";
            } else {
                std::cerr << "Error: 'derived' format requires either 'source_series'+'source_type' or "
                          << "'interval_series'/'event_series' parameter" << std::endl;
                continue;
            }

            // Normalize series_type to handle variants like "interval_series" -> "interval"
            if (series_type == "interval_series" || series_type == "interval") {
                auto interval_series = dm->getData<DigitalIntervalSeries>(series_name);
                if (!interval_series) {
                    std::cerr << "Error: Interval series '" << series_name << "' not found. "
                              << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                    continue;
                }

                DerivedTimeFrameFromIntervalsOptions opts;
                opts.source_timeframe = source_timeframe;
                opts.interval_series = interval_series;

                // Get optional edge parameter (default: start)
                std::string const edge_str = item.value("edge", "start");
                if (edge_str == "end") {
                    opts.edge = IntervalEdge::END;
                } else {
                    opts.edge = IntervalEdge::START;
                }

                derived_timeframe = createDerivedTimeFrame(opts);
            } else if (series_type == "event_series" || series_type == "event") {
                auto event_series = dm->getData<DigitalEventSeries>(series_name);
                if (!event_series) {
                    std::cerr << "Error: Event series '" << series_name << "' not found. "
                              << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                    continue;
                }

                DerivedTimeFrameFromEventsOptions opts;
                opts.source_timeframe = source_timeframe;
                opts.event_series = event_series;

                derived_timeframe = createDerivedTimeFrame(opts);
            } else {
                std::cerr << "Error: Unknown source_type '" << series_type << "'. "
                          << "Use 'interval', 'interval_series', 'event', or 'event_series'." << std::endl;
                continue;
            }

            if (derived_timeframe) {
                dm->setTime(TimeKey(name), derived_timeframe, true);
                std::cout << "Created derived TimeFrame '" << name << "'" << std::endl;
            } else {
                std::cerr << "Error: Failed to create derived TimeFrame for " << name << std::endl;
            }

            // Increment progress counter
            current_item++;
            if (progress_callback) {
                std::string const message = "Created derived TimeFrame: " + name;
                bool const should_continue = progress_callback(current_item, total_items, message);
                if (!should_continue) {
                    std::cout << "Loading cancelled by user" << std::endl;
                    return data_info_list;
                }
            }
            continue;
        }

        // Check for "max_value" format which doesn't require a filepath
        if (item.contains("format") && item["format"] == "max_value") {
            if (!checkRequiredFields(item, {"data_type", "name"})) {
                continue;
            }

            std::string const data_type_str = item["data_type"];
            if (data_type_str != "time") {
                std::cerr << "Error: 'max_value' format is only supported for 'time' data type" << std::endl;
                continue;
            }

            std::string const name = item["name"];

            // Get required source_data parameter
            if (!item.contains("source_data")) {
                std::cerr << "Error: 'max_value' format requires 'source_data' parameter" << std::endl;
                continue;
            }

            std::string const source_data_name = item["source_data"];

            // Determine start value (default: 0, but can be 1 if specified)
            int const start_value = item.value("start_value", 0);

            int64_t max_index = -1;

            // Try to get max index from DigitalEventSeries
            auto digital_event = dm->getData<DigitalEventSeries>(source_data_name);
            if (digital_event) {
                if (digital_event->size() > 0) {
                    // Get the last (maximum) TimeFrameIndex
                    auto last_event = *(digital_event->view().end() - 1);
                    max_index = last_event.time().getValue();
                    std::cout << "Found max TimeFrameIndex " << max_index
                              << " in DigitalEventSeries '" << source_data_name << "'" << std::endl;
                } else {
                    std::cerr << "Error: DigitalEventSeries '" << source_data_name
                              << "' is empty, cannot determine max value" << std::endl;
                    continue;
                }
            }

            // Try to get max index from AnalogTimeSeries if not found yet
            if (max_index < 0) {
                auto analog_series = dm->getData<AnalogTimeSeries>(source_data_name);
                if (analog_series) {
                    auto const & time_indices = analog_series->getTimeSeries();
                    if (!time_indices.empty()) {
                        max_index = time_indices.back().getValue();
                        std::cout << "Found max TimeFrameIndex " << max_index
                                  << " in AnalogTimeSeries '" << source_data_name << "'" << std::endl;
                    } else {
                        std::cerr << "Error: AnalogTimeSeries '" << source_data_name
                                  << "' is empty, cannot determine max value" << std::endl;
                        continue;
                    }
                }
            }

            // If still not found, report error
            if (max_index < 0) {
                std::cerr << "Error: Source data '" << source_data_name
                          << "' not found or is not a DigitalEventSeries or AnalogTimeSeries" << std::endl;
                std::cerr << "Make sure the source data is loaded before creating the TimeFrame" << std::endl;
                continue;
            }

            if (max_index < start_value) {
                std::cerr << "Error: start_value (" << start_value << ") exceeds max_index ("
                          << max_index << ") for TimeFrame '" << name << "'" << std::endl;
                continue;
            }

            // Create TimeFrame with values from start_value to max_index
            std::vector<int> time_values;
            auto const num_values = static_cast<std::size_t>(max_index - start_value + 1);
            time_values.reserve(num_values);
            for (int i = start_value; i <= static_cast<int>(max_index); ++i) {
                time_values.push_back(i);
            }

            auto timeframe = std::make_shared<TimeFrame>(time_values);
            dm->setTime(TimeKey(name), timeframe, true);
            std::cout << "Created TimeFrame '" << name << "' with " << time_values.size()
                      << " values [" << start_value << " to " << max_index << "]" << std::endl;

            // Increment progress counter
            current_item++;
            if (progress_callback) {
                std::string const message = "Created max_value TimeFrame: " + name;
                bool const should_continue = progress_callback(current_item, total_items, message);
                if (!should_continue) {
                    std::cout << "Loading cancelled by user" << std::endl;
                    return data_info_list;
                }
            }
            continue;
        }

        if (!checkRequiredFields(item, {"data_type", "name", "filepath"})) {
            continue;// Exit if any required field is missing
        }

        std::string const data_type_str = item["data_type"];
        auto const data_type = stringToDataType(data_type_str);
        if (data_type == DM_DataType::Unknown) {
            std::cout << "Unknown data type: " << data_type_str << std::endl;
            continue;
        }

        std::string const name = item["name"];
        TimeKey const registration_time_key = resolveRegistrationTimeKey(dm, item, declared_clock_names);

        auto file_exists = processFilePath(item["filepath"], base_path);
        if (!file_exists) {
            std::cout << "File does not exist: " << item["filepath"] << std::endl;
            continue;
        }

        std::string const & file_path = file_exists.value();
        std::vector<std::string> batch_loaded_keys;

        switch (data_type) {
            case DM_DataType::Video: {
                saw_video_in_config = true;
                auto media_data = MediaDataFactory::loadMediaData(data_type, file_path, item);
                if (media_data) {
                    auto item_key = item.value("name", "media");
                    dm->setData<MediaData>(item_key, media_data, registration_time_key);
                    recordLoadedFileSource(dm, item_key, file_path, item);
                    data_info_list.push_back({name, "VideoData", ""});
                } else {
                    std::cerr << "Failed to load video data: " << file_path << std::endl;
                }
                break;
            }
#ifdef ENABLE_OPENCV
            case DM_DataType::Images: {
                auto media_data = MediaDataFactory::loadMediaData(data_type, file_path, item);
                if (media_data) {
                    auto item_key = item.value("name", "media");
                    dm->setData<MediaData>(item_key, media_data, registration_time_key);
                    recordLoadedFileSource(dm, item_key, file_path, item);
                    data_info_list.push_back({name, "ImageData", ""});
                } else {
                    std::cerr << "Failed to load image data: " << file_path << std::endl;
                }
                break;
            }
#endif
            case DM_DataType::Points: {

                // Check if this is a DLC CSV format that needs special handling for multiple bodyparts
                if (item.contains("format") && item["format"] == "dlc_csv") {
                    auto multi_point_data = load_multiple_PointData_from_dlc(file_path, item);

                    // For DLC data, let Media_Window assign colors automatically via getColorForIndex
                    // Don't use a single color for all bodyparts

                    for (auto const & [bodypart, point_data]: multi_point_data) {
                        std::string const bodypart_name = name + "_" + bodypart;

                        dm->setData<PointData>(bodypart_name, point_data, registration_time_key);
                        recordLoadedFileSource(dm, bodypart_name, file_path, item);
                        // Use empty color string to let Media_Window auto-assign colors
                        data_info_list.push_back({bodypart_name, "PointData", ""});
                    }
                    break;
                }

                // Use registry system for regular CSV point data
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If plugin loading failed, report the error
                std::cerr << "Error: Failed to load PointData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Mask: {

                // Use registry system for all mask formats (hdf5, image)
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If plugin loading failed, report the error
                std::cerr << "Error: Failed to load MaskData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Line: {

                // Use registry system for all line formats (csv, capnp, hdf5)
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If plugin loading failed, report the error
                std::cerr << "Error: Failed to load LineData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Analog: {

                // Use batch loading for multi-channel binary files
                // Format-centric loaders (BinaryFormatLoader, CSVLoader) handle all formats
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;// Successfully loaded all channels with batch loader
                }

                // Try single-item registry loading for simple cases
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If all loading methods failed, report the error
                std::cerr << "Error: Failed to load AnalogTimeSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::DigitalEvent: {

                // Use batch loading for multi-series CSV files
                // Format-centric loaders (BinaryFormatLoader, CSVLoader) handle all formats
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;// Successfully loaded all series with batch loader
                }

                // Try single-item registry loading for simple cases
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If all loading methods failed, report the error
                std::cerr << "Error: Failed to load DigitalEventSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::DigitalInterval: {

                // Try batch loading first for multi-column binary_state CSV files
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;// Successfully loaded all series with batch loader
                }

                // Use registry system for all digital interval formats (uint16, csv, binary_state)
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;// Successfully loaded with plugin
                }

                // If plugin loading failed, report the error
                std::cerr << "Error: Failed to load DigitalIntervalSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Tensor: {

                // Try loading through the IO registry (handles numpy via DataManagerNumpy)
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }

                std::cerr << "Error: Failed to load TensorData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Time: {
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }

                std::cerr << "Error: Failed to load TimeFrame from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            default:
                std::cout << "Unsupported data type: " << data_type_str << std::endl;
                continue;
        }
        if (item.contains("clock") && item["clock"].is_string()) {
            std::string const clock_str = item["clock"].get<std::string>();
            if (!batch_loaded_keys.empty()) {
                for (auto const & loaded_key: batch_loaded_keys) {
                    if (dm->getTimeKey(loaded_key) != TimeKey(clock_str)) {
                        std::cout << "Deferring clock binding for " << loaded_key << " to " << clock_str << std::endl;
                        clock_mappings[loaded_key] = clock_str;
                    }
                }
            } else {
                bool const skip_base_key = item.contains("format") && item["format"] == "dlc_csv";
                if (!skip_base_key && dm->getTimeKey(name) != TimeKey(clock_str)) {
                    std::cout << "Deferring clock binding for " << name << " to " << clock_str << std::endl;
                    clock_mappings[name] = clock_str;
                }
            }
        }

        // Increment progress counter
        current_item++;

        // Report progress after loading this item
        if (progress_callback) {
            std::string const message = "Loaded " + data_type_str + ": " + name;
            bool const should_continue = progress_callback(current_item, total_items, message);
            if (!should_continue) {
                std::cout << "Loading cancelled by user" << std::endl;
                return data_info_list;
            }
        }
    }

    for (auto const & [data_name, clock_name]: clock_mappings) {
        std::cout << "Data item '" << data_name << "' is mapped to clock '" << clock_name << "'" << std::endl;
        if (!dm->setTimeKey(data_name, TimeKey(clock_name))) {
            std::cerr << "Error: Failed to bind data item '" << data_name << "' to clock '" << clock_name << "'"
                      << std::endl;
            return data_info_list;
        }
    }

    if (!declared_clocks.empty() && !validateDeclaredClocks(*dm, declared_clocks)) {
        return data_info_list;
    }

    // Process all transformation objects found in the JSON array
    for (auto const & item: working) {
        if (item.contains("transformations")) {
            std::cout << "Found transformations section, executing pipeline..." << std::endl;

            try {
                // Create registry and pipeline with proper constructors
                auto registry = std::make_unique<TransformRegistry>();
                TransformPipeline pipeline(dm, registry.get());

                // Load the pipeline configuration from JSON
                if (!pipeline.loadFromJson(item["transformations"])) {
                    std::cerr << "Failed to load pipeline configuration from JSON" << std::endl;
                    continue;
                }

                // Execute the pipeline with a progress callback
                auto result = pipeline.execute([](int step_index, std::string const & step_name, int step_progress, int overall_progress) {
                    std::cout << "Step " << step_index << " ('" << step_name << "'): "
                              << step_progress << "% (Overall: " << overall_progress << "%)" << std::endl;
                });

                if (result.success) {
                    std::cout << "Pipeline executed successfully!" << std::endl;
                    std::cout << "Steps completed: " << result.steps_completed << "/" << result.total_steps << std::endl;
                    std::cout << "Total execution time: " << result.total_execution_time_ms << " ms" << std::endl;
                } else {
                    std::cerr << "Pipeline execution failed: " << result.error_message << std::endl;
                }

            } catch (std::exception const & e) {
                std::cerr << "Exception during pipeline execution: " << e.what() << std::endl;
            }
        }
    }

    ensureDefaultTimeFrameFallback(*dm);
    if (saw_video_in_config && dm->getTime(TimeKey("time"))->getTotalFrameCount() == 0) {
        spdlog::warn(
                "JSON config included video entries but no media with frames was loaded; "
                "default 'time' TimeFrame remains empty. Check file paths, ENABLE_FFMPEG, and decoder output.");
    }

    return data_info_list;
}

std::vector<DataInfo> load_data_from_json_config(DataManager * dm, json const & j, std::string const & base_path) {
    // Call the version with progress callback, passing nullptr
    return load_data_from_json_config(dm, j, base_path, nullptr);
}

std::vector<DataInfo> load_data_from_json_config(DataManager * dm, std::string const & json_filepath, JsonLoadProgressCallback const & progress_callback) {
    // Open JSON file
    std::ifstream ifs(json_filepath);
    if (!ifs.is_open()) {
        std::cerr << "Failed to open JSON file: " << json_filepath << std::endl;
        return {};
    }

    // Parse JSON
    json j;
    ifs >> j;

    // get base path of filepath
    std::string const base_path = std::filesystem::path(json_filepath).parent_path().string();
    return load_data_from_json_config(dm, j, base_path, progress_callback);
}

std::vector<DataInfo> load_data_from_json_config(DataManager * dm, std::string const & json_filepath) {
    // Call the version with progress callback, passing nullptr
    return load_data_from_json_config(dm, json_filepath, nullptr);
}

DM_DataType DataManager::getType(std::string const & key) const {
    auto it = _data.find(key);
    if (it != _data.end()) {
        if (std::holds_alternative<std::shared_ptr<MediaData>>(it->second)) {
            auto media_data = std::get<std::shared_ptr<MediaData>>(it->second);
            switch (media_data->getMediaType()) {
                case MediaData::MediaType::Video:
                    return DM_DataType::Video;
                case MediaData::MediaType::Images:
                    return DM_DataType::Images;
                case MediaData::MediaType::HDF5:
                    // For HDF5, we might need additional logic to determine if it's video or images
                    // For now, defaulting to Video (old behavior)
                    return DM_DataType::Video;
                default:
                    return DM_DataType::Video;// Old behavior for unknown types
            }
        } else if (std::holds_alternative<std::shared_ptr<PointData>>(it->second)) {
            return DM_DataType::Points;
        } else if (std::holds_alternative<std::shared_ptr<LineData>>(it->second)) {
            return DM_DataType::Line;
        } else if (std::holds_alternative<std::shared_ptr<MaskData>>(it->second)) {
            return DM_DataType::Mask;
        } else if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(it->second)) {
            return DM_DataType::Analog;
        } else if (std::holds_alternative<std::shared_ptr<RaggedAnalogTimeSeries>>(it->second)) {
            return DM_DataType::RaggedAnalog;
        } else if (std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(it->second)) {
            return DM_DataType::DigitalEvent;
        } else if (std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(it->second)) {
            return DM_DataType::DigitalInterval;
        } else if (std::holds_alternative<std::shared_ptr<TensorData>>(it->second)) {
            return DM_DataType::Tensor;
        }
        return DM_DataType::Unknown;
    }
    return DM_DataType::Unknown;
}

std::string convert_data_type_to_string(DM_DataType type) {
    switch (type) {
        case DM_DataType::Video:
            return "video";
        case DM_DataType::Images:
            return "images";
        case DM_DataType::Points:
            return "points";
        case DM_DataType::Mask:
            return "mask";
        case DM_DataType::Line:
            return "line";
        case DM_DataType::Analog:
            return "analog";
        case DM_DataType::DigitalEvent:
            return "digital_event";
        case DM_DataType::DigitalInterval:
            return "digital_interval";
        case DM_DataType::Tensor:
            return "tensor";
        case DM_DataType::Time:
            return "time";
        default:
            return "unknown";
    }
}

template std::shared_ptr<AnalogTimeSeries> DataManager::getData<AnalogTimeSeries>(std::string const & key);
template void DataManager::setData<AnalogTimeSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<AnalogTimeSeries>(std::string const & key, std::shared_ptr<AnalogTimeSeries> data, TimeKey const & time_key);

template std::shared_ptr<DigitalEventSeries> DataManager::getData<DigitalEventSeries>(std::string const & key);
template void DataManager::setData<DigitalEventSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<DigitalEventSeries>(std::string const & key, std::shared_ptr<DigitalEventSeries> data, TimeKey const & time_key);

template std::shared_ptr<DigitalIntervalSeries> DataManager::getData<DigitalIntervalSeries>(std::string const & key);
template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<DigitalIntervalSeries>(std::string const & key, std::shared_ptr<DigitalIntervalSeries> data, TimeKey const & time_key);

template std::shared_ptr<LineData> DataManager::getData<LineData>(std::string const & key);
template void DataManager::setData<LineData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<LineData>(std::string const & key, std::shared_ptr<LineData> data, TimeKey const & time_key);

template std::shared_ptr<MaskData> DataManager::getData<MaskData>(std::string const & key);
template void DataManager::setData<MaskData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<MaskData>(std::string const & key, std::shared_ptr<MaskData> data, TimeKey const & time_key);

template std::shared_ptr<MediaData> DataManager::getData<MediaData>(std::string const & key);

template std::shared_ptr<PointData> DataManager::getData<PointData>(std::string const & key);
template void DataManager::setData<PointData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<PointData>(std::string const & key, std::shared_ptr<PointData> data, TimeKey const & time_key);

template std::shared_ptr<TensorData> DataManager::getData<TensorData>(std::string const & key);
template void DataManager::setData<TensorData>(std::string const & key, TimeKey const & time_key);
template void DataManager::setData<TensorData>(std::string const & key, std::shared_ptr<TensorData> data, TimeKey const & time_key);
